// Compiled through PdfToolsPage.cpp: the shared CMake source list is maintained
// outside this change. Add this file to the UI target when that list is next
// edited, and remove the include from PdfToolsPage.cpp.
#include "PagePreviewDialog.h"

#include <QDialogButtonBox>
#include <QFileInfo>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QMap>
#include <QMetaObject>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QTextBrowser>
#include <QTransform>
#include <QVBoxLayout>

#include <map>
#include <memory>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {
namespace {

constexpr int kThumbnailWidth = 96;
constexpr int kThumbnailMaxHeight = 144;
constexpr int kMaxThumbnails = 60;

#ifdef AVERUNIE_HAVE_QT_PDF
QString sizeText(const QSizeF &size)
{
    return QStringLiteral("%1 x %2 pt")
        .arg(size.width(), 0, 'g', 6)
        .arg(size.height(), 0, 'g', 6);
}

QImage rotated(const QImage &image, int degrees)
{
    const int normalized = ((degrees % 360) + 360) % 360;
    if (normalized == 0 || image.isNull()) {
        return image;
    }
    QTransform transform;
    transform.rotate(normalized);
    return image.transformed(transform, Qt::SmoothTransformation);
}

QString metaValue(QPdfDocument &document, QPdfDocument::MetaDataField field)
{
    return document.metaData(field).toString().trimmed();
}
#endif

} // namespace

PagePreviewDialog::PagePreviewDialog(const PagePreviewModel &model, QWidget *parent)
    : QDialog(parent), m_model(model)
{
    setWindowTitle(m_model.title.isEmpty() ? QStringLiteral("Preview") : m_model.title);
    setAccessibleName(windowTitle());
    buildUi();
    startRendering();
}

PagePreviewDialog::~PagePreviewDialog()
{
    m_cancel.store(true);
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void PagePreviewDialog::buildUi()
{
    setMinimumSize(640, 480);

    auto *layout = new QVBoxLayout(this);

    m_summaryLabel = new QLabel(m_model.summary, this);
    m_summaryLabel->setWordWrap(true);
    m_summaryLabel->setAccessibleName(QStringLiteral("Preview summary"));
    layout->addWidget(m_summaryLabel);

    if (m_model.structureOnly) {
        m_detailsView = new QTextBrowser(this);
        m_detailsView->setAccessibleName(QStringLiteral("Structural summary"));
        m_detailsView->setPlainText(m_model.details.join(QLatin1Char('\n')));
        layout->addWidget(m_detailsView, 1);
    } else {
        m_pageList = new QListWidget(this);
        m_pageList->setViewMode(QListView::IconMode);
        m_pageList->setIconSize(QSize(kThumbnailWidth, kThumbnailMaxHeight));
        m_pageList->setGridSize(QSize(kThumbnailWidth + 24, kThumbnailMaxHeight + 36));
        m_pageList->setResizeMode(QListView::Adjust);
        m_pageList->setMovement(QListView::Static);
        m_pageList->setUniformItemSizes(true);
        m_pageList->setWordWrap(true);
        m_pageList->setAccessibleName(QStringLiteral("Resulting page sequence"));
        for (const PreviewPage &page : m_model.pages) {
            auto *item = new QListWidgetItem(page.label, m_pageList);
            if (page.source < 0) {
                item->setToolTip(QStringLiteral("Blank page"));
            } else if (page.source < m_model.sources.size()) {
                item->setToolTip(m_model.sources.at(page.source).path);
            }
        }
        layout->addWidget(m_pageList, 1);
        if (m_model.pages.size() > kMaxThumbnails) {
            m_model.details << QStringLiteral("Thumbnails are limited to the first %1 of %2 pages; the list still shows the full order.")
                                   .arg(kMaxThumbnails)
                                   .arg(m_model.pages.size());
        }
    }

    if (!m_model.details.isEmpty() && m_detailsView == nullptr) {
        auto *details = new QLabel(m_model.details.join(QLatin1Char('\n')), this);
        details->setWordWrap(true);
        details->setObjectName(QStringLiteral("subtle"));
        details->setAccessibleName(QStringLiteral("Preview details"));
        layout->addWidget(details);
    }

    m_noteLabel = new QLabel(this);
    m_noteLabel->setWordWrap(true);
    m_noteLabel->setObjectName(QStringLiteral("subtle"));
    m_noteLabel->setAccessibleName(QStringLiteral("Preview status"));
    layout->addWidget(m_noteLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    if (QPushButton *accept = buttons->button(QDialogButtonBox::Ok)) {
        accept->setText(QStringLiteral("Accept"));
        accept->setAccessibleName(QStringLiteral("Accept preview"));
    }
    if (QPushButton *cancel = buttons->button(QDialogButtonBox::Cancel)) {
        cancel->setText(QStringLiteral("Cancel"));
        cancel->setAccessibleName(QStringLiteral("Cancel preview"));
    }
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void PagePreviewDialog::startRendering()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    m_worker = std::thread([this] {
        if (!m_model.structurePath.isEmpty()) {
            QPdfDocument document;
            const QString path = m_model.structurePath;
            if (document.load(path) != QPdfDocument::Error::None) {
                const QString note = QStringLiteral("Qt PDF could not open %1, so page sizes and metadata are unavailable.")
                                         .arg(QFileInfo(path).fileName());
                QMetaObject::invokeMethod(this, [this, note] { appendNote(note); }, Qt::QueuedConnection);
                QMetaObject::invokeMethod(this, [this] { finishRendering(); }, Qt::QueuedConnection);
                return;
            }

            QStringList lines = m_model.details;
            const int pageCount = document.pageCount();
            lines << QStringLiteral("Pages: %1").arg(pageCount);

            QMap<QString, int> sizes;
            for (int index = 0; index < pageCount; ++index) {
                if (m_cancel.load()) {
                    return;
                }
                ++sizes[sizeText(document.pagePointSize(index))];
            }
            if (!sizes.isEmpty()) {
                lines << QStringLiteral("Page sizes:");
                for (auto it = sizes.cbegin(); it != sizes.cend(); ++it) {
                    lines << QStringLiteral("  %1 (%2 pages)").arg(it.key()).arg(it.value());
                }
            }

            struct MetaEntry
            {
                QPdfDocument::MetaDataField field;
                const char *label;
            };
            const MetaEntry entries[] = {
                {QPdfDocument::MetaDataField::Title, "Title"},
                {QPdfDocument::MetaDataField::Author, "Author"},
                {QPdfDocument::MetaDataField::Subject, "Subject"},
                {QPdfDocument::MetaDataField::Keywords, "Keywords"},
                {QPdfDocument::MetaDataField::Creator, "Creator"},
                {QPdfDocument::MetaDataField::Producer, "Producer"},
                {QPdfDocument::MetaDataField::CreationDate, "Created"},
                {QPdfDocument::MetaDataField::ModificationDate, "Modified"},
            };
            bool anyMetadata = false;
            for (const MetaEntry &entry : entries) {
                const QString value = metaValue(document, entry.field);
                if (!value.isEmpty()) {
                    lines << QStringLiteral("%1: %2").arg(QString::fromLatin1(entry.label), value);
                    anyMetadata = true;
                }
            }
            if (!anyMetadata) {
                lines << QStringLiteral("Metadata: none");
            }

            const QString text = lines.join(QLatin1Char('\n'));
            QMetaObject::invokeMethod(this, [this, text] {
                if (m_detailsView != nullptr) {
                    m_detailsView->setPlainText(text);
                }
            }, Qt::QueuedConnection);
            QMetaObject::invokeMethod(this, [this] { finishRendering(); }, Qt::QueuedConnection);
            return;
        }

        std::map<int, std::unique_ptr<QPdfDocument>> documents;
        QSet<int> failed;
        int rendered = 0;
        for (int index = 0; index < m_model.pages.size() && rendered < kMaxThumbnails; ++index) {
            if (m_cancel.load()) {
                return;
            }
            const PreviewPage &page = m_model.pages.at(index);
            if (page.source < 0 || page.source >= m_model.sources.size()) {
                continue;
            }

            auto &document = documents[page.source];
            if (!document) {
                document = std::make_unique<QPdfDocument>();
                const QString path = m_model.sources.at(page.source).path;
                if (document->load(path) != QPdfDocument::Error::None) {
                    document.reset();
                    if (!failed.contains(page.source)) {
                        failed.insert(page.source);
                        const QString note = QStringLiteral("Qt PDF could not open %1, so its thumbnails are not shown.")
                                                 .arg(QFileInfo(path).fileName());
                        QMetaObject::invokeMethod(this, [this, note] { appendNote(note); }, Qt::QueuedConnection);
                    }
                    continue;
                }
            }
            if (!document || page.page < 0 || page.page >= document->pageCount()) {
                continue;
            }

            const QSizeF points = document->pagePointSize(page.page);
            QSize target(kThumbnailWidth, kThumbnailMaxHeight);
            if (!points.isEmpty() && points.width() > 0.0) {
                target.setHeight(qBound(1, int(kThumbnailWidth * points.height() / points.width()),
                                        kThumbnailMaxHeight));
            }
            const QImage image = rotated(document->render(page.page, target), page.rotation);
            if (image.isNull()) {
                continue;
            }
            ++rendered;
            QMetaObject::invokeMethod(this, [this, index, image] { setThumbnail(index, image); },
                                      Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(this, [this] { finishRendering(); }, Qt::QueuedConnection);
    });
#else
    appendNote(QStringLiteral("Qt PDF is not available in this build, so thumbnails and document structure cannot be shown."));
    finishRendering();
#endif
}

void PagePreviewDialog::setThumbnail(int index, const QImage &image)
{
    if (m_pageList == nullptr || index < 0 || index >= m_pageList->count() || image.isNull()) {
        return;
    }
    m_pageList->item(index)->setIcon(QIcon(QPixmap::fromImage(image)));
}

void PagePreviewDialog::appendNote(const QString &note)
{
    if (m_noteLabel == nullptr || note.isEmpty()) {
        return;
    }
    const QString existing = m_noteLabel->text();
    m_noteLabel->setText(existing.isEmpty() ? note : existing + QLatin1Char('\n') + note);
}

void PagePreviewDialog::finishRendering()
{
    if (m_cancel.load()) {
        return;
    }
    if (m_model.pages.isEmpty() && m_model.structurePath.isEmpty() && !m_model.structureOnly) {
        appendNote(QStringLiteral("There are no pages to preview."));
    }
}

} // namespace averunie
