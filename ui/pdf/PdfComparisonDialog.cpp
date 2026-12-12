// Compiled through PdfToolsPage.cpp: the shared CMake source list is maintained
// outside this change. Add this file to the UI target when that list is next
// edited, and remove the include from PdfToolsPage.cpp.
#include "PdfComparisonDialog.h"

#include <QComboBox>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMetaObject>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSizeF>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {
namespace comparison_detail {

constexpr int kMaxComparisonPages = 1000;
constexpr int kMinRenderWidth = 200;
constexpr int kMaxRenderWidth = 4000;
constexpr double kA4WidthPoints = 595.0;

QString sizeText(const QString &path)
{
    const QFileInfo info(path);
    return info.isFile() ? QLocale().formattedDataSize(info.size())
                         : QStringLiteral("missing");
}

#ifdef AVERUNIE_HAVE_QT_PDF
QString loadErrorText(const QString &path, QPdfDocument::Error error)
{
    const QString name = QFileInfo(path).fileName();
    switch (error) {
    case QPdfDocument::Error::None:
        return {};
    case QPdfDocument::Error::FileNotFound:
        return QStringLiteral("%1 was not found.").arg(name);
    case QPdfDocument::Error::InvalidFileFormat:
        return QStringLiteral("%1 is not a readable PDF.").arg(name);
    case QPdfDocument::Error::IncorrectPassword:
        return QStringLiteral("%1 is password-protected. Comparison needs a document that opens without a password.").arg(name);
    case QPdfDocument::Error::UnsupportedSecurityScheme:
        return QStringLiteral("%1 uses a security scheme Qt PDF cannot open.").arg(name);
    case QPdfDocument::Error::DataNotYetAvailable:
    case QPdfDocument::Error::Unknown:
        break;
    }
    return QStringLiteral("Qt PDF could not open %1. The file may be damaged or unsupported.").arg(name);
}

QImage renderPage(QPdfDocument &document, int page, int width)
{
    if (page < 0 || page >= document.pageCount()) {
        return {};
    }
    const QSizeF points = document.pagePointSize(page);
    QSize target(width, width);
    if (!points.isEmpty() && points.width() > 0.0) {
        target.setHeight(qBound(1, qRound(width * points.height() / points.width()),
                                kMaxRenderWidth * 2));
    }
    return document.render(page, target);
}
#endif

} // namespace comparison_detail

PdfComparisonDialog::PdfComparisonDialog(const PdfComparisonRequest &request, QWidget *parent)
    : QDialog(parent), m_request(request)
{
    setWindowTitle(QStringLiteral("Compare before and after"));
    setAccessibleName(windowTitle());
    setMinimumSize(820, 560);
    buildUi();

    const QFileInfo inputInfo(m_request.inputPath);
    const QFileInfo outputInfo(m_request.outputPath);
    if (!inputInfo.isFile()) {
        appendNote(QStringLiteral("The input file %1 is missing, so there is nothing to compare.")
                       .arg(m_request.inputPath));
    }
    if (!outputInfo.isFile()) {
        appendNote(QStringLiteral("The output file %1 is missing. Run the operation again to create it.")
                       .arg(m_request.outputPath));
    }
    if (inputInfo.isFile() && outputInfo.isFile()) {
        startWorker();
    }
}

PdfComparisonDialog::~PdfComparisonDialog()
{
    m_cancel.store(true);
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void PdfComparisonDialog::buildUi()
{
    auto *layout = new QVBoxLayout(this);

    QStringList summaryLines;
    summaryLines << QStringLiteral("%1: %2 (%3)")
                        .arg(m_request.inputLabel,
                             QFileInfo(m_request.inputPath).fileName(),
                             comparison_detail::sizeText(m_request.inputPath));
    summaryLines << QStringLiteral("%1: %2 (%3)")
                        .arg(m_request.outputLabel,
                             QFileInfo(m_request.outputPath).fileName(),
                             comparison_detail::sizeText(m_request.outputPath));
    if (!m_request.presetLabel.isEmpty()) {
        summaryLines << m_request.presetLabel;
    }
    summaryLines << m_request.details;
    m_summary = new QLabel(summaryLines.join(QLatin1Char('\n')), this);
    m_summary->setWordWrap(true);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    m_summary->setAccessibleName(QStringLiteral("Comparison summary"));
    layout->addWidget(m_summary);

    m_mismatch = new QLabel(this);
    m_mismatch->setWordWrap(true);
    m_mismatch->setVisible(false);
    m_mismatch->setAccessibleName(QStringLiteral("Page count warning"));
    QFont warningFont = m_mismatch->font();
    warningFont.setBold(true);
    m_mismatch->setFont(warningFont);
    layout->addWidget(m_mismatch);

    auto *navigation = new QHBoxLayout();
    m_previous = new QPushButton(QStringLiteral("Previous page"), this);
    m_previous->setAccessibleName(QStringLiteral("Show the previous page"));
    m_pageSpin = new QSpinBox(this);
    m_pageSpin->setRange(1, 1);
    m_pageSpin->setAccessibleName(QStringLiteral("Page number to compare"));
    m_next = new QPushButton(QStringLiteral("Next page"), this);
    m_next->setAccessibleName(QStringLiteral("Show the next page"));
    m_zoomCombo = new QComboBox(this);
    m_zoomCombo->setAccessibleName(QStringLiteral("Comparison zoom"));
    m_zoomCombo->addItem(QStringLiteral("Fit width"), 0);
    for (const int percent : {50, 75, 100, 150, 200}) {
        m_zoomCombo->addItem(QStringLiteral("%1%").arg(percent), percent);
    }
    navigation->addWidget(m_previous);
    navigation->addWidget(m_pageSpin);
    navigation->addWidget(m_next);
    navigation->addWidget(new QLabel(QStringLiteral("Zoom"), this));
    navigation->addWidget(m_zoomCombo);
    navigation->addStretch(1);
    layout->addLayout(navigation);

    auto *pages = new QHBoxLayout();
    const auto makePane = [this, pages](const QString &caption, QLabel *&imageLabel,
                                        QLabel *&captionLabel) {
        auto *pane = new QWidget(this);
        auto *paneLayout = new QVBoxLayout(pane);
        captionLabel = new QLabel(caption, pane);
        captionLabel->setAccessibleName(caption);
        paneLayout->addWidget(captionLabel);

        auto *scroll = new QScrollArea(pane);
        scroll->setWidgetResizable(false);
        scroll->setAlignment(Qt::AlignCenter);
        scroll->setAccessibleName(caption);
        imageLabel = new QLabel(scroll);
        imageLabel->setAlignment(Qt::AlignCenter);
        imageLabel->setMinimumSize(200, 200);
        imageLabel->setAccessibleName(caption);
        scroll->setWidget(imageLabel);
        paneLayout->addWidget(scroll, 1);
        pages->addWidget(pane, 1);
    };
    makePane(QStringLiteral("%1 page").arg(m_request.inputLabel), m_inputImage, m_inputCaption);
    makePane(QStringLiteral("%1 page").arg(m_request.outputLabel), m_outputImage, m_outputCaption);
    layout->addLayout(pages, 1);

    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    m_note->setObjectName(QStringLiteral("subtle"));
    m_note->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    m_note->setAccessibleName(QStringLiteral("Comparison status"));
    layout->addWidget(m_note);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_close = new QPushButton(QStringLiteral("Close"), this);
    m_close->setAccessibleName(QStringLiteral("Close the comparison"));
    buttons->addWidget(m_close);
    layout->addLayout(buttons);

    connect(m_previous, &QPushButton::clicked, this,
            [this] { m_pageSpin->setValue(m_pageSpin->value() - 1); });
    connect(m_next, &QPushButton::clicked, this,
            [this] { m_pageSpin->setValue(m_pageSpin->value() + 1); });
    connect(m_pageSpin, &QSpinBox::valueChanged, this, [this](int value) {
        m_currentPage = value - 1;
        updateNavigation();
        requestRender();
    });
    connect(m_zoomCombo, &QComboBox::currentIndexChanged, this, [this](int) { requestRender(); });
    connect(m_close, &QPushButton::clicked, this, &QDialog::accept);
    updateNavigation();
}

void PdfComparisonDialog::startWorker()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    const QString input = m_request.inputPath;
    const QString output = m_request.outputPath;
    m_worker = std::thread([this, input, output] {
        QPdfDocument inputDocument;
        QPdfDocument outputDocument;
        const QPdfDocument::Error inputStatus = inputDocument.load(input);
        const QPdfDocument::Error outputStatus = outputDocument.load(output);
        const int inputPages =
            inputStatus == QPdfDocument::Error::None ? inputDocument.pageCount() : -1;
        const int outputPages =
            outputStatus == QPdfDocument::Error::None ? outputDocument.pageCount() : -1;
        const QString inputError = comparison_detail::loadErrorText(input, inputStatus);
        const QString outputError = comparison_detail::loadErrorText(output, outputStatus);

        QMetaObject::invokeMethod(
            this,
            [this, inputPages, outputPages, inputError, outputError] {
                applyDocumentInfo(inputPages, outputPages, inputError, outputError);
            },
            Qt::QueuedConnection);
        if (!inputError.isEmpty() || !outputError.isEmpty()) {
            return;
        }

        for (;;) {
            int page = -1;
            int width = 0;
            int generation = 0;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return m_stop || m_pendingPage >= 0; });
                if (m_stop) {
                    return;
                }
                page = m_pendingPage;
                width = m_pendingWidth;
                generation = m_pendingGeneration;
                m_pendingPage = -1;
            }
            if (m_cancel.load()) {
                return;
            }
            const QImage inputImage = comparison_detail::renderPage(inputDocument, page, width);
            if (m_cancel.load()) {
                return;
            }
            const QImage outputImage = comparison_detail::renderPage(outputDocument, page, width);
            QMetaObject::invokeMethod(
                this,
                [this, generation, page, inputImage, outputImage] {
                    applyRender(generation, page, inputImage, outputImage);
                },
                Qt::QueuedConnection);
        }
    });
#else
    appendNote(QStringLiteral("Qt PDF is not available in this build, so pages cannot be rendered. The summary above still shows the file sizes."));
#endif
}

void PdfComparisonDialog::requestRender()
{
    if (m_inputPages < 0 || m_outputPages < 0) {
        return;
    }
    const int width = renderWidth();
    {
        const std::lock_guard lock(m_mutex);
        m_pendingPage = m_currentPage;
        m_pendingWidth = width;
        m_pendingGeneration = ++m_generation;
    }
    m_wake.notify_one();
}

void PdfComparisonDialog::applyDocumentInfo(int inputPages, int outputPages,
                                            const QString &inputError,
                                            const QString &outputError)
{
    m_inputPages = inputPages;
    m_outputPages = outputPages;
    if (!inputError.isEmpty()) {
        appendNote(inputError);
    }
    if (!outputError.isEmpty()) {
        appendNote(outputError);
    }
    if (inputPages < 0 || outputPages < 0) {
        m_pageSpin->setEnabled(false);
        m_previous->setEnabled(false);
        m_next->setEnabled(false);
        m_zoomCombo->setEnabled(false);
        return;
    }

    if (inputPages != outputPages) {
        m_mismatch->setText(
            QStringLiteral("Warning: the page counts differ. %1 has %2 pages and %3 has %4. "
                           "A page that exists on only one side is shown as empty.")
                .arg(m_request.inputLabel)
                .arg(inputPages)
                .arg(m_request.outputLabel)
                .arg(outputPages));
        m_mismatch->setVisible(true);
    } else {
        m_mismatch->setVisible(false);
    }

    const int largest = std::max(inputPages, outputPages);
    if (largest > comparison_detail::kMaxComparisonPages) {
        appendNote(QStringLiteral("Comparison is limited to the first %1 pages of a document.")
                       .arg(comparison_detail::kMaxComparisonPages));
    }
    const int shown = std::min(largest, comparison_detail::kMaxComparisonPages);

    m_pageSpin->blockSignals(true);
    m_pageSpin->setRange(1, std::max(1, shown));
    m_pageSpin->setValue(1);
    m_pageSpin->blockSignals(false);
    m_currentPage = 0;
    updateNavigation();
    requestRender();
}

void PdfComparisonDialog::applyRender(int generation, int page, const QImage &input,
                                      const QImage &output)
{
    if (generation != m_generation || page != m_currentPage) {
        return;
    }
    const auto show = [page](QLabel *label, const QImage &image, int pages,
                            const QString &name) {
        if (image.isNull()) {
            label->setPixmap(QPixmap());
            label->setText(pages >= 0 && page >= pages
                               ? QStringLiteral("Page %1 is not in %2 (%3 pages).")
                                     .arg(page + 1)
                                     .arg(name)
                                     .arg(pages)
                               : QStringLiteral("Page %1 could not be rendered.").arg(page + 1));
            return;
        }
        label->setText(QString());
        label->setPixmap(QPixmap::fromImage(image));
        label->adjustSize();
    };
    show(m_inputImage, input, m_inputPages, m_request.inputLabel);
    show(m_outputImage, output, m_outputPages, m_request.outputLabel);
}

void PdfComparisonDialog::updateNavigation()
{
    const int page = m_pageSpin->value();
    m_previous->setEnabled(page > 1);
    m_next->setEnabled(page < m_pageSpin->maximum());
    const auto caption = [page](const QString &name, int pages) {
        return QStringLiteral("%1 - page %2 of %3")
            .arg(name)
            .arg(page)
            .arg(pages < 0 ? QStringLiteral("?") : QString::number(pages));
    };
    m_inputCaption->setText(caption(m_request.inputLabel, m_inputPages));
    m_outputCaption->setText(caption(m_request.outputLabel, m_outputPages));
}

void PdfComparisonDialog::appendNote(const QString &note)
{
    if (m_note == nullptr || note.isEmpty()) {
        return;
    }
    const QString existing = m_note->text();
    m_note->setText(existing.isEmpty() ? note : existing + QLatin1Char('\n') + note);
}

int PdfComparisonDialog::renderWidth() const
{
    const int percent = m_zoomCombo->currentData().toInt();
    if (percent > 0) {
        return qBound(comparison_detail::kMinRenderWidth,
                      qRound(comparison_detail::kA4WidthPoints * percent / 100.0),
                      comparison_detail::kMaxRenderWidth);
    }
    int available = 400;
    if (m_inputImage != nullptr && m_inputImage->parentWidget() != nullptr) {
        available = m_inputImage->parentWidget()->width() - 24;
    }
    return qBound(comparison_detail::kMinRenderWidth, available,
                  comparison_detail::kMaxRenderWidth);
}

void PdfComparisonDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    if (m_zoomCombo != nullptr && m_zoomCombo->currentData().toInt() == 0) {
        requestRender();
    }
}

} // namespace averunie
