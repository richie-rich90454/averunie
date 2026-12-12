#include "DocumentWorkspace.h"
#include "PrintJob.h"

#include "pdf/viewer/PageCache.h"
#include "pdf/viewer/PageRenderRequest.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include "PdfSpreadView.h"
#endif
#include "core/services/SettingsService.h"
#include "document/detection/FormatDetector.h"
#include "formats/office/LibreOfficeConverter.h"
#include "pdf/navigation/DocumentOutline.h"
#include "pdf/operations/PdfOperations.h"
#include "pdf/accessibility/PdfStructureReport.h"
#include "pdf/printing/PrintPipeline.h"
#include "pdf/security/SignatureInspector.h"
#include "storage/filesystem/AppPaths.h"
#include "ui/components/AnnotationsPanel.h"
#include "ui/components/AttachmentsPanel.h"
#include "ui/components/BookmarkPanel.h"
#include "ui/components/FormsPanel.h"
#include "ui/components/OutlinePanel.h"
#include "ui/components/SignaturesPanel.h"
#include "ui/pdf/PdfToolsPage.h"
#include "ui/shell/MainWindow.h"

#include <functional>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <string>
#include <thread>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QProgressDialog>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QPalette>
#include <QStyle>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUuid>
#include <QValidator>
#include <QVBoxLayout>

#include <cstdio>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#ifdef AVERUNIE_HAVE_PRINTSUPPORT
#include <QPrintDialog>
#include <QPrinter>
#endif

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfPageNavigator>
#include <QPdfSearchModel>
#include <QPdfView>
#endif

namespace averunie {
namespace {

QToolButton *makeToolButton(const QString &text, const QString &toolTip, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(toolTip);
    button->setAutoRaise(true);
    return button;
}

QLabel *makeSubtleLabel(QWidget *parent)
{
    auto *label = new QLabel(parent);
    label->setObjectName(QStringLiteral("subtle"));
    return label;
}

/// A page number box that also accepts a document page label such as "iv"
/// or "A-3" and resolves it to the physical page.
class PageSpinBox : public QSpinBox
{
public:
    using QSpinBox::QSpinBox;

    std::function<int(const QString &)> pageForLabel;

    QValidator::State validate(QString &input, int &position) const override
    {
        const QValidator::State numeric = QSpinBox::validate(input, position);
        if (numeric != QValidator::Invalid) {
            return numeric;
        }
        return pageForLabel && pageForLabel(input.trimmed()) >= 0
            ? QValidator::Acceptable
            : QValidator::Invalid;
    }

    int valueFromText(const QString &text) const override
    {
        bool ok = false;
        const int number = text.toInt(&ok);
        if (ok) {
            return number;
        }
        if (pageForLabel) {
            const int page = pageForLabel(text.trimmed());
            if (page >= 0) {
                return page + 1;
            }
        }
        return QSpinBox::valueFromText(text);
    }
};

QColor defaultAnnotationColor(AnnotationType type)
{
    switch (type) {
    case AnnotationType::Highlight:
    case AnnotationType::TextNote:
    case AnnotationType::FreeText:
        return QColor(255, 221, 0);
    case AnnotationType::Underline:
    case AnnotationType::StrikeOut:
        return QColor(214, 32, 32);
    case AnnotationType::Square:
    case AnnotationType::Circle:
    case AnnotationType::Ink:
        return QColor(32, 96, 214);
    }
    return QColor(255, 221, 0);
}

/// Bounding box of a normalized ink stroke, kept inside the page and given a
/// minimum thickness so a straight stroke still yields a usable annotation.
QRectF inkBounds(const QVector<QPointF> &points)
{
    if (points.isEmpty()) {
        return {};
    }
    double left = points.first().x();
    double right = left;
    double top = points.first().y();
    double bottom = top;
    for (const QPointF &point : points) {
        left = qMin(left, point.x());
        right = qMax(right, point.x());
        top = qMin(top, point.y());
        bottom = qMax(bottom, point.y());
    }
    constexpr double kMinimumExtent = 0.004;
    QRectF bounds(left, top, qMax(right - left, kMinimumExtent),
                  qMax(bottom - top, kMinimumExtent));
    if (bounds.right() > 1.0) {
        bounds.moveLeft(1.0 - bounds.width());
    }
    if (bounds.bottom() > 1.0) {
        bounds.moveTop(1.0 - bounds.height());
    }
    bounds.moveLeft(qMax(0.0, bounds.left()));
    bounds.moveTop(qMax(0.0, bounds.top()));
    return bounds.intersected(QRectF(0.0, 0.0, 1.0, 1.0));
}

/// Small color and contents editor shown before an annotation is written.
class AnnotationDialog : public QDialog
{
public:
    AnnotationDialog(AnnotationType type, const QString &suggestedContents, QWidget *parent)
        : QDialog(parent), m_type(type), m_color(defaultAnnotationColor(type))
    {
        setWindowTitle(QStringLiteral("Add %1").arg(annotationTypeName(type)));
        setAccessibleName(windowTitle());
        setModal(true);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 14, 14, 14);
        layout->setSpacing(10);

        auto *form = new QFormLayout();
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

        m_colorButton = new QPushButton(this);
        m_colorButton->setAccessibleName(QStringLiteral("Annotation color"));
        m_colorButton->setToolTip(QStringLiteral("Choose the annotation color"));
        updateColorButton();
        connect(m_colorButton, &QPushButton::clicked, this, [this]() {
            const QColor chosen = QColorDialog::getColor(
                m_color, this, QStringLiteral("Annotation color"));
            if (chosen.isValid()) {
                m_color = chosen;
                updateColorButton();
            }
        });
        form->addRow(QStringLiteral("Color"), m_colorButton);

        m_contents = new QPlainTextEdit(this);
        m_contents->setAccessibleName(QStringLiteral("Annotation contents"));
        m_contents->setAccessibleDescription(QStringLiteral(
            "Text stored with the annotation. Required for notes and free text."));
        m_contents->setPlaceholderText(
            m_type == AnnotationType::TextNote || m_type == AnnotationType::FreeText
                ? QStringLiteral("Note text (required)")
                : QStringLiteral("Optional comment"));
        m_contents->setPlainText(suggestedContents);
        m_contents->setMaximumHeight(100);
        form->addRow(QStringLiteral("Contents"), m_contents);

        layout->addLayout(form);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                            this);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);

        resize(380, 200);
    }

    [[nodiscard]] QColor color() const { return m_color; }
    [[nodiscard]] QString contents() const { return m_contents->toPlainText().trimmed(); }

private:
    void updateColorButton()
    {
        m_colorButton->setText(m_color.name());
        QPixmap swatch(18, 18);
        swatch.fill(m_color);
        m_colorButton->setIcon(QIcon(swatch));
    }

    AnnotationType m_type;
    QColor m_color;
    QPushButton *m_colorButton = nullptr;
    QPlainTextEdit *m_contents = nullptr;
};

/// Shows the outcome of an annotation write together with its preservation
/// report. A write that lost structure is never presented as a plain success:
/// the title says so, every warning is listed, and the dialog stays open until
/// the user dismisses it. Returns true when the user asked to open the output.
bool showAnnotationWriteResult(QWidget *parent, const AnnotationWriteReport &report)
{
    const PreservationSummary preservation = report.preservation.summaryStruct();
    const bool losses = report.preservation.hasUnexpectedLosses();
    const bool warned = losses || !report.preservationWarnings.isEmpty();

    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("annotationWriteResult"));
    dialog.setWindowTitle(losses
        ? QStringLiteral("Annotation written with preservation losses")
        : (warned ? QStringLiteral("Annotation written with warnings")
                  : QStringLiteral("Annotations written")));
    dialog.setAccessibleName(dialog.windowTitle());
    dialog.setAccessibleDescription(QStringLiteral(
        "Preservation report for the annotated copy, including its output path."));
    dialog.setModal(true);

    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);

    // The banner takes its colors from the palette so it follows the theme.
    auto *banner = new QFrame(&dialog);
    banner->setObjectName(QStringLiteral("annotationWriteBanner"));
    banner->setAutoFillBackground(true);
    QPalette bannerPalette = banner->palette();
    bannerPalette.setColor(QPalette::Window, bannerPalette.color(QPalette::ToolTipBase));
    bannerPalette.setColor(QPalette::WindowText, bannerPalette.color(QPalette::ToolTipText));
    banner->setPalette(bannerPalette);
    auto *bannerLayout = new QHBoxLayout(banner);
    bannerLayout->setContentsMargins(10, 8, 10, 8);
    bannerLayout->setSpacing(8);

    auto *icon = new QLabel(banner);
    icon->setPixmap(banner->style()
                       ->standardIcon(warned ? QStyle::SP_MessageBoxWarning
                                             : QStyle::SP_MessageBoxInformation)
                       .pixmap(24, 24));
    icon->setAccessibleName(QStringLiteral("Write status icon"));
    auto *title = new QLabel(dialog.windowTitle(), banner);
    title->setWordWrap(true);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    bannerLayout->addWidget(icon, 0, Qt::AlignTop);
    bannerLayout->addWidget(title, 1);
    layout->addWidget(banner);

    auto *summary = new QLabel(&dialog);
    summary->setObjectName(QStringLiteral("annotationWriteSummary"));
    summary->setAccessibleName(QStringLiteral("Preservation summary"));
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary->setText(preservation.checked
        ? QStringLiteral("%1 preserved \u00b7 %2 changed \u00b7 %3 expected \u00b7 %4 lost")
              .arg(preservation.preserved)
              .arg(preservation.changed)
              .arg(preservation.expected)
              .arg(preservation.lost)
        : QStringLiteral("Preservation was not checked."));
    layout->addWidget(summary);

    auto *path = new QLabel(
        QStringLiteral("Output: %1").arg(QDir::toNativeSeparators(report.outputPath)), &dialog);
    path->setObjectName(QStringLiteral("annotationWriteOutputPath"));
    path->setAccessibleName(QStringLiteral("Output path"));
    path->setWordWrap(true);
    path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(path);

    QStringList details;
    if (!report.warning.isEmpty()) {
        details << report.warning;
    }
    details << (preservation.checked ? preservation.headline
                                     : QStringLiteral("Preservation was not checked."));
    if (!report.preservationWarnings.isEmpty()) {
        details << QString();
        details << QStringLiteral("Warnings (%1)").arg(report.preservationWarnings.size());
        for (const QString &warning : report.preservationWarnings) {
            details << QStringLiteral("\u2022 ") + warning;
        }
    }
    QStringList problems;
    for (const PreservationFinding &finding : report.preservation.findings) {
        if (finding.state != PreservationState::Preserved
            && finding.state != PreservationState::Expected) {
            problems << finding.summaryLine();
        }
    }
    if (!problems.isEmpty()) {
        details << QString();
        details << QStringLiteral("Changed or lost items");
        details += problems;
    }

    auto *detailsView = new QTextBrowser(&dialog);
    detailsView->setObjectName(QStringLiteral("annotationWriteDetails"));
    detailsView->setAccessibleName(QStringLiteral("Preservation details and warnings"));
    detailsView->setAccessibleDescription(QStringLiteral(
        "Every warning and every changed or lost item reported for the annotated copy."));
    detailsView->setFrameShape(QFrame::StyledPanel);
    detailsView->setPlainText(details.join(QLatin1Char('\n')));
    layout->addWidget(detailsView, 1);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto *openButton = new QPushButton(QStringLiteral("Open output"), &dialog);
    openButton->setAccessibleName(QStringLiteral("Open the annotated PDF in a new tab"));
    openButton->setEnabled(QFileInfo::exists(report.outputPath));
    auto *closeButton = new QPushButton(QStringLiteral("Close"), &dialog);
    closeButton->setAccessibleName(QStringLiteral("Dismiss the annotation result"));
    closeButton->setDefault(true);
    buttons->addWidget(openButton);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    bool openRequested = false;
    QObject::connect(openButton, &QPushButton::clicked, &dialog, [&dialog, &openRequested]() {
        openRequested = true;
        dialog.accept();
    });
    QObject::connect(closeButton, &QPushButton::clicked, &dialog, &QDialog::accept);

    dialog.resize(540, 400);
    dialog.exec();
    return openRequested;
}

/// One normalized rectangle per selected text line, clamped to the page.
QVector<QRectF> normalizedSelectionLines(const QPdfSelection &selection,
                                         const QSizeF &pageSize)
{
    QVector<QRectF> lines;
    if (pageSize.width() <= 0.0 || pageSize.height() <= 0.0) {
        return lines;
    }
    const QRectF page(0.0, 0.0, pageSize.width(), pageSize.height());
    for (const QPolygonF &bound : selection.bounds()) {
        const QRectF line = bound.boundingRect().intersected(page);
        if (line.width() <= 0.0 || line.height() <= 0.0) {
            continue;
        }
        lines.append(QRectF(line.x() / pageSize.width(), line.y() / pageSize.height(),
                            line.width() / pageSize.width(), line.height() / pageSize.height()));
    }
    if (lines.isEmpty()) {
        const QRectF hull = selection.boundingRectangle().intersected(page);
        if (hull.width() > 0.0 && hull.height() > 0.0) {
            lines.append(QRectF(hull.x() / pageSize.width(), hull.y() / pageSize.height(),
                                hull.width() / pageSize.width(),
                                hull.height() / pageSize.height()));
        }
    }
    return lines;
}

/// Formats the Office adapter can structurally read and LibreOffice can render.
bool isOfficeDocumentFormat(const QString &format)
{
    static const QSet<QString> formats = {
        QStringLiteral("docx"), QStringLiteral("xlsx"), QStringLiteral("pptx"),
        QStringLiteral("odt"), QStringLiteral("ods"), QStringLiteral("odp"),
    };
    return formats.contains(format);
}

struct ConversionOutcome
{
    Result<QString> result{std::unexpected(Error{})};
    bool cancelled = false;
};

/// Runs an Office-to-PDF conversion on a worker thread while a cancellable
/// progress dialog keeps the GUI responsive. The job receives the cancel flag
/// the dialog sets; it must not touch widgets.
ConversionOutcome runConversionWithProgress(
    QWidget *parent, const QString &title,
    const std::function<Result<QString>(const std::atomic_bool &)> &job)
{
    QProgressDialog progress(QStringLiteral("Converting\u2026"), QStringLiteral("Cancel"),
                             0, 0, parent);
    progress.setWindowTitle(title);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    progress.setAccessibleName(title);

    std::atomic_bool cancel{false};
    std::atomic_bool finished{false};
    Result<QString> result{std::unexpected(Error{})};
    std::thread worker([&result, &finished, &cancel, &job]() {
        try {
            result = job(cancel);
        } catch (const std::exception &exception) {
            result = fail(ErrorCode::General, QStringLiteral("The conversion failed"),
                          QString::fromUtf8(exception.what()));
        } catch (...) {
            result = fail(ErrorCode::General, QStringLiteral("The conversion failed"),
                          QStringLiteral("An unknown error occurred."));
        }
        finished.store(true, std::memory_order_release);
    });

    progress.show();
    while (!finished.load(std::memory_order_acquire)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
        if (progress.wasCanceled()) {
            cancel.store(true, std::memory_order_relaxed);
        }
    }
    worker.join();
    progress.close();
    return {std::move(result), cancel.load()};
}

constexpr int kStructurePageRole = Qt::UserRole;/// The inspector is a summary, not a full dump: very large tagged files stay
/// responsive because only the first rows are materialized.
constexpr int kMaxStructureRows = 2000;
/// A page label read that takes longer is abandoned: a malformed PDF must not
/// pin a worker thread or a result slot forever.
constexpr int kPageLabelTimeoutMs = 5000;

/// Thumbnails have their own budget so they never displace full page renders.
constexpr qint64 kThumbnailCacheBudgetBytes = 32LL * 1024 * 1024;
constexpr int kThumbnailWidth = 136;
/// Pages rendered just outside the visible rows, so a small scroll is instant.
constexpr int kThumbnailPrefetch = 3;
/// Icons kept this far outside the visible rows before they are released.
constexpr int kThumbnailRetentionMargin = 6;
/// Before the list has laid out, only the first screenful is requested.
constexpr int kThumbnailFallbackPages = 6;
constexpr int kThumbnailMaxTargetHeight = 512;

/// Pixel size for one thumbnail: fixed width, aspect preserved, and a height
/// cap so an extreme page cannot allocate an unbounded image.
QSize thumbnailTargetSize(const QSizeF &pointSize)
{
    if (pointSize.isEmpty() || pointSize.width() <= 0.0 || pointSize.height() <= 0.0) {
        return QSize(kThumbnailWidth, 180);
    }
    double width = kThumbnailWidth;
    double height = width * pointSize.height() / pointSize.width();
    if (height > kThumbnailMaxTargetHeight) {
        width *= kThumbnailMaxTargetHeight / height;
        height = kThumbnailMaxTargetHeight;
    }
    return QSize(qMax(1, qRound(width)), qMax(1, qRound(height)));
}

QString thumbnailCacheKey(const QString &documentPath, int page, const QSize &target)
{
    PageRenderRequest request;
    request.documentPath = documentPath;
    request.pageIndex = page;
    request.targetSize = target;
    request.rotation = 0;
    request.zoom = 1.0;
    return request.cacheKey();
}

QString orDash(const QString &text)
{
    return text.trimmed().isEmpty() ? QStringLiteral("\u2014") : text;
}

/// Replaces `target` with `source` in one step, so a reader never sees a
/// half-written PDF. Both files live in the same directory.
bool replaceFileAtomically(const QString &source, const QString &target)
{
#ifdef Q_OS_WIN
    const std::wstring from = QDir::toNativeSeparators(source).toStdWString();
    const std::wstring to = QDir::toNativeSeparators(target).toStdWString();
    return MoveFileExW(const_cast<wchar_t *>(from.c_str()),
                       const_cast<wchar_t *>(to.c_str()),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(QFile::encodeName(source).constData(),
                       QFile::encodeName(target).constData()) == 0;
#endif
}

void addStructureBranch(QTreeWidget *tree, const PdfStructureTree &structure, int elementIndex,
                        QTreeWidgetItem *parentItem, QSet<int> &visited, int depth, int &shown)
{
    if (shown >= kMaxStructureRows || depth > 128) {
        return;
    }
    if (elementIndex < 0 || elementIndex >= structure.elements.size()
        || visited.contains(elementIndex)) {
        return;
    }
    const StructureElement &element = structure.elements.at(elementIndex);
    visited.insert(elementIndex);

    auto *item = parentItem != nullptr ? new QTreeWidgetItem(parentItem)
                                       : new QTreeWidgetItem(tree);
    QString role = element.role.isEmpty() ? structureRoleName(element.roleKind) : element.role;
    if (element.malformed) {
        role += QStringLiteral(" (malformed)");
    }
    item->setText(0, role);
    item->setText(1, element.pageIndex >= 0 ? QString::number(element.pageIndex + 1)
                                           : QStringLiteral("\u2014"));
    item->setText(2, orDash(element.altText));
    item->setText(3, orDash(element.language));

    QString tooltip = structureRoleName(element.roleKind);
    if (element.headingLevel > 0) {
        tooltip += QStringLiteral(" \u00b7 level %1").arg(element.headingLevel);
    }
    if (element.pageIndex >= 0) {
        tooltip += QStringLiteral(" \u00b7 page %1").arg(element.pageIndex + 1);
    }
    if (!element.tooltip.isEmpty()) {
        tooltip += QStringLiteral("\n") + element.tooltip;
    }
    if (!element.altText.isEmpty()) {
        tooltip += QStringLiteral("\nAlt: ") + element.altText;
    }
    if (element.malformed) {
        tooltip += QStringLiteral("\nA child reference was cyclic, duplicated or out of bounds.");
    }
    for (int column = 0; column < 4; ++column) {
        item->setToolTip(column, tooltip);
    }

    ++shown;
    for (const int child : element.children) {
        addStructureBranch(tree, structure, child, item, visited, depth + 1, shown);
    }
}

int populateStructureTree(QTreeWidget *tree, const PdfStructureTree &structure)
{
    tree->clear();
    QVector<int> roots = structure.roots;
    if (roots.isEmpty()) {
        for (int index = 0; index < structure.elements.size(); ++index) {
            if (structure.elements.at(index).parent < 0) {
                roots.append(index);
            }
        }
    }
    QSet<int> visited;
    int shown = 0;
    for (const int root : roots) {
        addStructureBranch(tree, structure, root, nullptr, visited, 0, shown);
    }
    // Two levels give the document/part/section shape without expanding a
    // multi-thousand-element tree.
    tree->expandToDepth(1);
    return shown;
}

void populateFindingsTree(QTreeWidget *tree, const QVector<AccessibilityFinding> &findings)
{
    tree->clear();
    const QVector<FindingStatus> groups = {FindingStatus::Failed, FindingStatus::NeedsReview,
                                           FindingStatus::Passed, FindingStatus::NotApplicable,
                                           FindingStatus::NotChecked};
    for (const FindingStatus status : groups) {
        QVector<const AccessibilityFinding *> matching;
        for (const AccessibilityFinding &finding : findings) {
            if (finding.status == status) {
                matching.append(&finding);
            }
        }
        if (matching.isEmpty()) {
            continue;
        }

        auto *group = new QTreeWidgetItem(tree);
        group->setText(0, QStringLiteral("%1 (%2)").arg(findingStatusName(status))
                              .arg(matching.size()));
        group->setFirstColumnSpanned(true);
        QFont groupFont = group->font(0);
        groupFont.setBold(true);
        group->setFont(0, groupFont);
        group->setFlags(group->flags() & ~Qt::ItemIsSelectable);
        group->setExpanded(status == FindingStatus::Failed
                           || status == FindingStatus::NeedsReview);

        for (const AccessibilityFinding *finding : matching) {
            auto *item = new QTreeWidgetItem(group);
            item->setText(0, finding->title);
            item->setText(1, findingSeverityName(finding->severity));
            item->setText(2, finding->explanation.isEmpty() ? finding->description
                                                           : finding->explanation);
            item->setData(0, kStructurePageRole, finding->pageIndex);

            QString tooltip = finding->description;
            if (!finding->evidence.isEmpty()) {
                tooltip += QStringLiteral("\nEvidence: ") + finding->evidence;
            }
            if (!finding->remediation.isEmpty()) {
                tooltip += QStringLiteral("\nRemediation: ") + finding->remediation;
            }
            tooltip += finding->pageIndex >= 0
                ? QStringLiteral("\nPage %1. Select to go there.").arg(finding->pageIndex + 1)
                : QStringLiteral("\nDocument-level finding.");
            for (int column = 0; column < 3; ++column) {
                item->setToolTip(column, tooltip);
            }
        }
    }
}

} // namespace

DocumentWorkspace::DocumentWorkspace(BookmarkService *bookmarkService, QWidget *parent,
                                     SettingsService *settings)
    : QWidget(parent), m_bookmarkService(bookmarkService), m_settings(settings)
{
    buildUi();
}

DocumentWorkspace::~DocumentWorkspace()
{
    // Stop every background producer before the widgets it reports to die.
    cancelThumbnailRendering();
    cancelPageLabels();
    if (m_structureThread.joinable()) {
        m_structureThread.request_stop();
        m_structureThread.join();
    }
#ifdef AVERUNIE_HAVE_QT_PDF
    releasePdfViews();
    delete m_pdfDocument;
    m_pdfDocument = nullptr;
#endif
    removeRotationTempFile();
}

void DocumentWorkspace::buildUi()
{
    m_thumbnailCache = std::make_unique<PageCache>(kThumbnailCacheBudgetBytes);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *header = new QWidget(this);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(14, 8, 14, 8);
    headerLayout->setSpacing(10);
    auto *titleColumn = new QVBoxLayout();
    titleColumn->setSpacing(1);
    m_documentTitle = new QLabel(header);
    m_documentTitle->setObjectName(QStringLiteral("sectionTitle"));
    m_documentSubtitle = makeSubtleLabel(header);
    titleColumn->addWidget(m_documentTitle);
    titleColumn->addWidget(m_documentSubtitle);
    headerLayout->addLayout(titleColumn);
    headerLayout->addStretch(1);

    auto *toolbarWidget = new QWidget(this);
    auto *toolbarLayout = new QHBoxLayout(toolbarWidget);
    toolbarLayout->setContentsMargins(14, 4, 14, 6);
    toolbarLayout->setSpacing(4);
    buildToolbar(toolbarWidget, toolbarLayout);

    layout->addWidget(header);
    layout->addWidget(toolbarWidget);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    m_thumbnailList = new QListWidget(splitter);
    m_thumbnailList->setObjectName(QStringLiteral("thumbnailList"));
    m_thumbnailList->setAccessibleName(QStringLiteral("Page thumbnails"));
    m_thumbnailList->setFixedWidth(168);
    m_thumbnailList->setIconSize(QSize(kThumbnailWidth, 180));
    m_thumbnailList->setUniformItemSizes(true);
    m_thumbnailList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    connect(m_thumbnailList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0) {
            goToPage(row);
        }
    });
    connect(m_thumbnailList->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) { updateThumbnailRange(); });

    m_thumbnailTimer = new QTimer(this);
    m_thumbnailTimer->setSingleShot(true);
    m_thumbnailTimer->setInterval(0);
    connect(m_thumbnailTimer, &QTimer::timeout, this, &DocumentWorkspace::renderNextThumbnail);

    m_viewerStack = new QStackedWidget(splitter);

    m_emptyView = new QWidget(m_viewerStack);
    auto *emptyLayout = new QVBoxLayout(m_emptyView);
    emptyLayout->addStretch(1);
    auto *emptyTitle = new QLabel(QStringLiteral("No document open"), m_emptyView);
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyTitle->setObjectName(QStringLiteral("pageTitle"));
    auto *emptyHint = makeSubtleLabel(m_emptyView);
    emptyHint->setText(QStringLiteral("Open a document to start reading, inspecting, or processing it."));
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyTitle);
    emptyLayout->addWidget(emptyHint);
    emptyLayout->addStretch(1);
    m_viewerStack->addWidget(m_emptyView);

    m_textView = new QTextBrowser(m_viewerStack);
    m_textView->setOpenExternalLinks(false);
    m_textView->setFrameShape(QFrame::NoFrame);
    m_viewerStack->addWidget(m_textView);

    m_imageView = new QLabel(m_viewerStack);
    m_imageView->setAlignment(Qt::AlignCenter);
    m_imageView->setBackgroundRole(QPalette::Base);
    m_imageView->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_viewerStack->addWidget(m_imageView);

#ifdef AVERUNIE_HAVE_QT_PDF
    m_pdfDocument = new QPdfDocument(this);
    m_pdfView = new QPdfView(m_viewerStack);
    m_pdfView->setPageMode(QPdfView::PageMode::MultiPage);
    m_pdfView->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    m_searchModel = new QPdfSearchModel(this);
    m_searchModel->setDocument(m_pdfDocument);
    m_pdfView->setSearchModel(m_searchModel);
    // The search model counts matches asynchronously, so the status text must
    // follow countChanged instead of being computed once when text changes.
    connect(m_searchModel, &QPdfSearchModel::countChanged, this,
            &DocumentWorkspace::refreshSearchStatus);
    connect(m_pdfView->pageNavigator(), &QPdfPageNavigator::currentPageChanged, this,
            &DocumentWorkspace::handlePageChange);
    m_viewerStack->addWidget(m_pdfView);

    m_spreadView = new PdfSpreadView(m_viewerStack);
    m_spreadView->setSearchModel(m_searchModel);
    m_spreadView->onCurrentPageChanged = [this](int page) { handlePageChange(page); };
    m_viewerStack->addWidget(m_spreadView);

    createAnnotationLayer();
#endif
    m_inspector = new QTabWidget(splitter);
    m_inspector->setObjectName(QStringLiteral("documentInspector"));
    m_inspector->setAccessibleName(QStringLiteral("Document inspector"));
    m_inspector->setMinimumWidth(250);

    m_detailsView = new QTextBrowser(m_inspector);
    m_detailsView->setFrameShape(QFrame::NoFrame);
    m_textInspector = new QTextBrowser(m_inspector);
    m_textInspector->setFrameShape(QFrame::NoFrame);
    m_outlinePanel = new OutlinePanel(m_inspector);
    m_formsPanel = new FormsPanel(m_inspector);
    m_signaturesPanel = new SignaturesPanel(m_inspector);
    m_annotationsPanel = new AnnotationsPanel(m_inspector);
    m_attachmentsPanel = new AttachmentsPanel(m_inspector);
    buildStructurePanel();
    m_inspector->addTab(m_detailsView, QStringLiteral("Details"));
    m_inspector->addTab(m_textInspector, QStringLiteral("Text"));
    m_inspector->addTab(m_outlinePanel, QStringLiteral("Outline"));
    m_inspector->addTab(m_structurePanel, QStringLiteral("Structure"));
    m_inspector->addTab(m_formsPanel, QStringLiteral("Forms"));
    m_inspector->addTab(m_signaturesPanel, QStringLiteral("Signatures"));
    m_inspector->addTab(m_annotationsPanel, QStringLiteral("Annotations"));
    m_inspector->addTab(m_attachmentsPanel, QStringLiteral("Attachments"));
    connect(m_annotationsPanel, &AnnotationsPanel::pageActivated, this, &DocumentWorkspace::goToPage);
    if (m_bookmarkService != nullptr) {
        m_bookmarkPanel = new BookmarkPanel(m_bookmarkService, m_inspector);
        m_inspector->addTab(m_bookmarkPanel, QStringLiteral("Bookmarks"));
        connect(m_bookmarkPanel, &BookmarkPanel::navigateToPage, this, &DocumentWorkspace::goToPage);
    }
    connect(m_outlinePanel, &OutlinePanel::navigateToPage, this, &DocumentWorkspace::goToPage);

    splitter->addWidget(m_thumbnailList);
    splitter->addWidget(m_viewerStack);
    splitter->addWidget(m_inspector);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({168, 760, 270});

    layout->addWidget(splitter, 1);

    clear();
}

void DocumentWorkspace::buildToolbar(QWidget *container, QHBoxLayout *layout)
{
    auto *pageLabel = makeSubtleLabel(container);
    pageLabel->setText(QStringLiteral("Page"));
    auto *pageSpin = new PageSpinBox(container);
    pageSpin->pageForLabel = [this](const QString &label) {
        return m_pageLabels.inspected ? m_pageLabels.pageForLabel(label) : -1;
    };
    m_pageSpin = pageSpin;
    m_pageSpin->setObjectName(QStringLiteral("documentPageSpin"));
    m_pageSpin->setMinimum(1);
    m_pageSpin->setMaximum(1);
    m_pageSpin->setFixedWidth(64);
    m_pageSpin->setKeyboardTracking(false);
    m_pageSpin->setAccessibleName(QStringLiteral("Page number or page label"));
    m_pageLabelLabel = makeSubtleLabel(container);
    m_pageLabelLabel->setAccessibleName(QStringLiteral("Page label"));
    m_pageCountLabel = makeSubtleLabel(container);
    m_pageCountLabel->setText(QStringLiteral("of 0"));
    auto *previousButton = makeToolButton(QStringLiteral("\u2190"), QStringLiteral("Previous page"), container);
    auto *nextButton = makeToolButton(QStringLiteral("\u2192"), QStringLiteral("Next page"), container);
    // QPdfView exposes no page rotation in Qt 6.12, and rotating its viewport
    // would desynchronize text selection and search highlighting, so rotation
    // is handed to PDF tools instead of pretending to work in place.
    m_rotateToToolsButton = makeToolButton(
        QStringLiteral("Rotate\u2026"),
        QStringLiteral("Open PDF tools to rotate pages (writes a new file)"), container);
    m_rotateToToolsButton->setAccessibleName(QStringLiteral("Rotate pages in PDF tools"));
    m_rotateToToolsButton->setAccessibleDescription(QStringLiteral(
        "Opens PDF tools with the current document and the Rotate operation selected. "
        "The rotated pages are written to a new PDF; the original is not modified."));

    m_rotateLeftButton = makeToolButton(
        QStringLiteral("\u21ba"), QStringLiteral("Rotate view left"), container);
    m_rotateLeftButton->setAccessibleName(QStringLiteral("Rotate view left"));
    m_rotateRightButton = makeToolButton(
        QStringLiteral("\u21bb"), QStringLiteral("Rotate view right"), container);
    m_rotateRightButton->setAccessibleName(QStringLiteral("Rotate view right"));
    m_resetRotationButton = makeToolButton(
        QStringLiteral("Reset rotation"), QStringLiteral("Reset the view rotation"), container);
    m_resetRotationButton->setAccessibleName(QStringLiteral("Reset view rotation"));
    m_resetRotationButton->setAccessibleDescription(QStringLiteral(
        "Shows the document again without the temporary rotated view. "
        "The file on disk was never changed."));
    m_rotationStatus = makeSubtleLabel(container);
    m_rotationStatus->setAccessibleName(QStringLiteral("View rotation status"));
    m_rotationStatus->setWordWrap(false);

    auto *zoomOutButton = makeToolButton(QStringLiteral("\u2212"), QStringLiteral("Zoom out"), container);
    auto *zoomInButton = makeToolButton(QStringLiteral("+"), QStringLiteral("Zoom in"), container);
    auto *fitWidthButton = makeToolButton(QStringLiteral("Fit width"), QStringLiteral("Fit page width"), container);
    auto *fitPageButton = makeToolButton(QStringLiteral("Fit page"), QStringLiteral("Fit whole page"), container);

    m_layoutSelector = new QComboBox(container);
    m_layoutSelector->setAccessibleName(QStringLiteral("Page layout"));
    m_layoutSelector->setToolTip(QStringLiteral("Page layout"));
    m_layoutSelector->addItem(QStringLiteral("Continuous"), QStringLiteral("continuous"));
    m_layoutSelector->addItem(QStringLiteral("Single page"), QStringLiteral("single"));
    m_layoutSelector->addItem(QStringLiteral("Two pages"), QStringLiteral("spread"));

    m_searchField = new QLineEdit(container);
    m_searchField->setObjectName(QStringLiteral("documentSearchField"));
    m_searchField->setPlaceholderText(QStringLiteral("Search in document"));
    m_searchField->setAccessibleName(QStringLiteral("Search in document"));
    m_searchField->setClearButtonEnabled(true);
    m_searchField->setMaximumWidth(260);
    m_searchStatus = makeSubtleLabel(container);
    m_searchStatus->setObjectName(QStringLiteral("documentSearchStatus"));
    auto *findPreviousButton = makeToolButton(QStringLiteral("\u2191"), QStringLiteral("Previous match"), container);
    auto *findNextButton = makeToolButton(QStringLiteral("\u2193"), QStringLiteral("Next match"), container);

    layout->addWidget(pageLabel);
    layout->addWidget(m_pageSpin);
    layout->addWidget(m_pageLabelLabel);
    layout->addWidget(m_pageCountLabel);
    layout->addWidget(previousButton);
    layout->addWidget(nextButton);
    layout->addWidget(m_rotateToToolsButton);
    layout->addWidget(m_rotateLeftButton);
    layout->addWidget(m_rotateRightButton);
    layout->addWidget(m_resetRotationButton);
    layout->addWidget(m_rotationStatus);
    layout->addSpacing(10);
    layout->addWidget(zoomOutButton);
    layout->addWidget(zoomInButton);
    layout->addWidget(fitWidthButton);
    layout->addWidget(fitPageButton);
    layout->addSpacing(10);
    layout->addWidget(m_layoutSelector);
    layout->addSpacing(10);
    layout->addWidget(m_searchField);
    layout->addWidget(findPreviousButton);
    layout->addWidget(findNextButton);
    layout->addWidget(m_searchStatus);
    layout->addSpacing(10);
    buildAnnotationMenu(layout);

    m_convertToPdfButton = makeToolButton(
        QStringLiteral("Convert to PDF"),
        QStringLiteral("Convert this Office document to PDF with LibreOffice"), container);
    m_convertToPdfButton->setAccessibleName(QStringLiteral("Convert Office document to PDF"));
    m_convertToPdfButton->setAccessibleDescription(QStringLiteral(
        "Renders the full Office layout with a LibreOffice installation you provide. "
        "The structural document stays open while the PDF is created."));
    layout->addWidget(m_convertToPdfButton);
    connect(m_convertToPdfButton, &QToolButton::clicked, this,
            &DocumentWorkspace::convertOfficeDocumentToPdf);

    m_thumbnailCacheStatus = makeSubtleLabel(container);
    m_thumbnailCacheStatus->setAccessibleName(
        QStringLiteral("Thumbnail cache statistics: hits, misses, evictions"));
    m_thumbnailCacheStatus->setAccessibleDescription(QStringLiteral(
        "Counters for the bounded thumbnail cache. Thumbnails are rendered only "
        "for pages near the visible part of the thumbnail list."));
    layout->addWidget(m_thumbnailCacheStatus);
    layout->addStretch(1);

    connect(previousButton, &QToolButton::clicked, this, &DocumentWorkspace::previousPage);
    connect(nextButton, &QToolButton::clicked, this, &DocumentWorkspace::nextPage);
    connect(m_rotateToToolsButton, &QToolButton::clicked, this,
            &DocumentWorkspace::openRotationTools);
    connect(m_rotateLeftButton, &QToolButton::clicked, this,
            &DocumentWorkspace::rotateViewLeft);
    connect(m_rotateRightButton, &QToolButton::clicked, this,
            &DocumentWorkspace::rotateViewRight);
    connect(m_resetRotationButton, &QToolButton::clicked, this,
            &DocumentWorkspace::resetViewRotation);
    connect(zoomInButton, &QToolButton::clicked, this, &DocumentWorkspace::zoomIn);
    connect(zoomOutButton, &QToolButton::clicked, this, &DocumentWorkspace::zoomOut);
    connect(fitWidthButton, &QToolButton::clicked, this, &DocumentWorkspace::fitWidth);
    connect(fitPageButton, &QToolButton::clicked, this, &DocumentWorkspace::fitPage);
    connect(m_layoutSelector, &QComboBox::currentIndexChanged, this,
            [this](int) { applyLayoutMode(); });
    connect(m_pageSpin, &QSpinBox::valueChanged, this, [this](int value) { goToPage(value - 1); });
    connect(m_searchField, &QLineEdit::returnPressed, this, &DocumentWorkspace::findNext);
    connect(m_searchField, &QLineEdit::textChanged, this, &DocumentWorkspace::setSearchText);
    connect(findNextButton, &QToolButton::clicked, this, &DocumentWorkspace::findNext);
    connect(findPreviousButton, &QToolButton::clicked, this, &DocumentWorkspace::findPrevious);
    updateToolbarActions();
}

void DocumentWorkspace::buildAnnotationMenu(QHBoxLayout *layout)
{
    QWidget *container = layout->parentWidget();
    m_annotateButton = new QToolButton(container);
    m_annotateButton->setText(QStringLiteral("Annotate"));
    m_annotateButton->setPopupMode(QToolButton::InstantPopup);
    m_annotateButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_annotateButton->setAccessibleName(QStringLiteral("Annotation tools"));
    m_annotateButton->setAccessibleDescription(QStringLiteral(
        "Add a highlight, underline, strikeout, text note, free text, rectangle, "
        "ellipse, freehand ink, or stamp text annotation to a copy of the document."));

    m_annotateMenu = new QMenu(m_annotateButton);
    m_annotateMenu->setAccessibleName(QStringLiteral("Annotation tools"));
    m_annotateButton->setMenu(m_annotateMenu);

    m_selectTextAction = m_annotateMenu->addAction(QStringLiteral("Select text"));
    m_selectTextAction->setCheckable(true);
    m_selectTextAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+A")));
    m_selectTextAction->setToolTip(
        QStringLiteral("Drag over the PDF to select text, then choose a markup tool"));
    m_annotateMenu->addSeparator();

    m_highlightAction = m_annotateMenu->addAction(QStringLiteral("Highlight"));
    m_highlightAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+H")));
    m_underlineAction = m_annotateMenu->addAction(QStringLiteral("Underline"));
    m_underlineAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+U")));
    m_strikeoutAction = m_annotateMenu->addAction(QStringLiteral("Strikeout"));
    m_strikeoutAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+K")));
    m_annotateMenu->addSeparator();

    m_textNoteAction = m_annotateMenu->addAction(QStringLiteral("Text note"));
    m_textNoteAction->setCheckable(true);
    m_textNoteAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
    m_textNoteAction->setToolTip(
        QStringLiteral("Drag a rectangle to place a text note with a comment"));
    m_freeTextAction = m_annotateMenu->addAction(QStringLiteral("Free text"));
    m_freeTextAction->setCheckable(true);
    m_freeTextAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+F")));
    m_freeTextAction->setToolTip(
        QStringLiteral("Drag a rectangle to type text directly on the page"));
    m_annotateMenu->addSeparator();

    m_squareAction = m_annotateMenu->addAction(QStringLiteral("Rectangle"));
    m_squareAction->setCheckable(true);
    m_squareAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+R")));
    m_squareAction->setToolTip(
        QStringLiteral("Drag a rectangle to add a rectangle (Square) annotation"));
    m_circleAction = m_annotateMenu->addAction(QStringLiteral("Ellipse"));
    m_circleAction->setCheckable(true);
    m_circleAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+E")));
    m_circleAction->setToolTip(
        QStringLiteral("Drag a rectangle to add an ellipse (Circle) annotation"));
    m_inkAction = m_annotateMenu->addAction(QStringLiteral("Freehand ink"));
    m_inkAction->setCheckable(true);
    m_inkAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+I")));
    m_inkAction->setToolTip(QStringLiteral("Draw a freehand stroke for an ink annotation"));
    m_stampAction = m_annotateMenu->addAction(QStringLiteral("Stamp text"));
    m_stampAction->setCheckable(true);
    m_stampAction->setToolTip(QStringLiteral(
        "Drag a rectangle to add a stamp-style text label. The annotation engine has "
        "no bitmap Stamp support, so the label is written as free text."));

    m_annotateMenu->addSeparator();
    m_clearAnnotationSelectionAction = m_annotateMenu->addAction(QStringLiteral("Clear selection"));
    m_clearAnnotationSelectionAction->setShortcut(QKeySequence(Qt::Key_Escape));
    m_clearAnnotationSelectionAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);

    m_annotationStatus = makeSubtleLabel(container);
    m_annotationStatus->setAccessibleName(QStringLiteral("Annotation status"));
    m_annotationStatus->setMinimumWidth(90);

    layout->addWidget(m_annotateButton);
    layout->addWidget(m_annotationStatus);

    const auto deactivate = [this]() {
        const bool stillActive = (m_selectTextAction != nullptr && m_selectTextAction->isChecked())
            || (m_textNoteAction != nullptr && m_textNoteAction->isChecked())
            || (m_freeTextAction != nullptr && m_freeTextAction->isChecked())
            || (m_squareAction != nullptr && m_squareAction->isChecked())
            || (m_circleAction != nullptr && m_circleAction->isChecked())
            || (m_inkAction != nullptr && m_inkAction->isChecked())
            || (m_stampAction != nullptr && m_stampAction->isChecked());
        if (!stillActive) {
#ifdef AVERUNIE_HAVE_QT_PDF
            if (m_annotationLayer != nullptr) {
                m_annotationLayer->setMode(PdfDragSelectionLayer::Mode::Off);
            }
#endif
            showAnnotationStatus(QString());
        }
    };

    connect(m_selectTextAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::Highlight, false);
        } else {
            deactivate();
        }
    });
    connect(m_highlightAction, &QAction::triggered, this, [this]() {
        authorAnnotation(AnnotationType::Highlight, m_annotationPage,
                         m_annotationRectangles, m_annotationText);
    });
    connect(m_underlineAction, &QAction::triggered, this, [this]() {
        authorAnnotation(AnnotationType::Underline, m_annotationPage,
                         m_annotationRectangles, m_annotationText);
    });
    connect(m_strikeoutAction, &QAction::triggered, this, [this]() {
        authorAnnotation(AnnotationType::StrikeOut, m_annotationPage,
                         m_annotationRectangles, m_annotationText);
    });
    connect(m_textNoteAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::TextNote, true);
        } else {
            deactivate();
        }
    });
    connect(m_freeTextAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::FreeText, true);
        } else {
            deactivate();
        }
    });
    connect(m_squareAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::Square, true);
        } else {
            deactivate();
        }
    });
    connect(m_circleAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::Circle, true);
        } else {
            deactivate();
        }
    });
    connect(m_inkAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::Ink, true);
        } else {
            deactivate();
        }
    });
    connect(m_stampAction, &QAction::triggered, this, [this, deactivate](bool checked) {
        if (checked) {
            setAnnotationTool(AnnotationType::FreeText, true, true);
        } else {
            deactivate();
        }
    });
    connect(m_clearAnnotationSelectionAction, &QAction::triggered, this,
            &DocumentWorkspace::clearAnnotationSelection);

    if (!PdfAnnotationWriter::isAvailable()) {
        m_annotateButton->setEnabled(false);
        m_annotateButton->setToolTip(PdfAnnotationWriter::unavailableReason());
    }
    updateAnnotationActions();
}

void DocumentWorkspace::setAnnotationTool(AnnotationType type, bool rectangle, bool stamp)
{
    m_annotationToolType = type;
    m_annotationStampTool = stamp;
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_annotationLayer != nullptr) {
        PdfDragSelectionLayer::Mode mode = PdfDragSelectionLayer::Mode::Rectangle;
        if (type == AnnotationType::Ink) {
            mode = PdfDragSelectionLayer::Mode::Ink;
        } else if (!rectangle) {
            mode = PdfDragSelectionLayer::Mode::SelectText;
        }
        m_annotationLayer->setMode(mode);
    }
#endif
    const auto setChecked = [](QAction *action, bool checked) {
        if (action == nullptr) {
            return;
        }
        const QSignalBlocker blocker(action);
        action->setChecked(checked);
    };
    setChecked(m_selectTextAction, !rectangle);
    setChecked(m_textNoteAction, rectangle && !stamp && type == AnnotationType::TextNote);
    setChecked(m_freeTextAction, rectangle && !stamp && type == AnnotationType::FreeText);
    setChecked(m_squareAction, rectangle && type == AnnotationType::Square);
    setChecked(m_circleAction, rectangle && type == AnnotationType::Circle);
    setChecked(m_inkAction, rectangle && type == AnnotationType::Ink);
    setChecked(m_stampAction, stamp);
    if (type == AnnotationType::Ink) {
        showAnnotationStatus(QStringLiteral("Draw a freehand stroke in the PDF."));
    } else if (stamp) {
        showAnnotationStatus(QStringLiteral("Drag a rectangle for a stamp text label."));
    } else {
        showAnnotationStatus(rectangle
            ? QStringLiteral("Drag a rectangle in the PDF for a %1.").arg(annotationTypeName(type))
            : QStringLiteral("Drag over text in the PDF to select it."));
    }
}

void DocumentWorkspace::useTextSelection(int page, const QVector<QRectF> &lines,
                                        const QString &text)
{
    m_annotationPage = lines.isEmpty() ? -1 : page;
    m_annotationRectangles = lines;
    m_annotationText = text;
    updateAnnotationActions();
    if (lines.isEmpty()) {
        showAnnotationStatus(QStringLiteral("No text was found under the selection."));
    } else {
        showAnnotationStatus(QStringLiteral("Selected %1 character%2 on page %3.")
                                 .arg(text.size())
                                 .arg(text.size() == 1 ? QString() : QStringLiteral("s"))
                                 .arg(page + 1));
    }
}

void DocumentWorkspace::updateAnnotationActions()
{
    bool hasDocument = isPdf();
#ifdef AVERUNIE_HAVE_QT_PDF
    const bool spreadActive = m_spreadActive;
#else
    const bool spreadActive = false;
    hasDocument = false;
#endif
    // A rotated view reports page geometry from the temporary copy, which does
    // not match the original file an annotation is written to.
    const bool rotated = m_rotationDegrees != 0;
    const bool available = PdfAnnotationWriter::isAvailable();
    QString unavailableReason;
    if (!available) {
        unavailableReason = PdfAnnotationWriter::unavailableReason();
    } else if (!hasDocument) {
        unavailableReason = QStringLiteral("Open a PDF to add annotations");
    } else if (spreadActive) {
        unavailableReason = QStringLiteral(
            "Switch to continuous or single page layout to annotate");
    } else if (rotated) {
        unavailableReason = QStringLiteral("Reset the view rotation to annotate");
    }
    if (m_annotateButton != nullptr) {
        m_annotateButton->setEnabled(available && hasDocument && !spreadActive && !rotated);
        m_annotateButton->setToolTip(unavailableReason.isEmpty()
            ? QStringLiteral("Annotation tools")
            : unavailableReason);
    }
    const bool canAuthor = available && hasDocument && !spreadActive && !rotated;
    const bool hasSelection = canAuthor && m_annotationPage >= 0
        && !m_annotationRectangles.isEmpty();
    for (QAction *action : {m_highlightAction, m_underlineAction, m_strikeoutAction}) {
        if (action != nullptr) {
            action->setEnabled(hasSelection);
            action->setToolTip(hasSelection
                ? QString()
                : (canAuthor
                       ? QStringLiteral("Select text in the PDF first (Ctrl+Shift+A).")
                       : unavailableReason));
        }
    }
    if (m_selectTextAction != nullptr) {
        m_selectTextAction->setEnabled(canAuthor);
        m_selectTextAction->setToolTip(canAuthor
            ? QStringLiteral("Drag over the PDF to select text, then choose a markup tool")
            : unavailableReason);
    }
    const auto updateTool = [canAuthor, &unavailableReason](QAction *action,
                                                            const QString &tip) {
        if (action == nullptr) {
            return;
        }
        action->setEnabled(canAuthor);
        action->setToolTip(canAuthor ? tip : unavailableReason);
    };
    updateTool(m_textNoteAction,
               QStringLiteral("Drag a rectangle to place a text note with a comment"));
    updateTool(m_freeTextAction,
               QStringLiteral("Drag a rectangle to type text directly on the page"));
    updateTool(m_squareAction,
               QStringLiteral("Drag a rectangle to add a rectangle (Square) annotation"));
    updateTool(m_circleAction,
               QStringLiteral("Drag a rectangle to add an ellipse (Circle) annotation"));
    updateTool(m_inkAction, QStringLiteral("Draw a freehand stroke for an ink annotation"));
    updateTool(m_stampAction, QStringLiteral(
                   "Drag a rectangle to add a stamp-style text label. The annotation engine "
                   "has no bitmap Stamp support, so the label is written as free text."));
    if (m_clearAnnotationSelectionAction != nullptr) {
        m_clearAnnotationSelectionAction->setEnabled(hasSelection);
    }
}

void DocumentWorkspace::clearAnnotationSelection()
{
    m_annotationPage = -1;
    m_annotationRectangles.clear();
    m_annotationText.clear();
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_annotationLayer != nullptr) {
        m_annotationLayer->clearSelection();
    }
#endif
    updateAnnotationActions();
    showAnnotationStatus(QString());
}

void DocumentWorkspace::showAnnotationStatus(const QString &message)
{
    if (m_annotationStatus != nullptr) {
        m_annotationStatus->setText(message);
    }
}

void DocumentWorkspace::authorAnnotation(AnnotationType type, int page,
                                         const QVector<QRectF> &rectangles,
                                         const QString &selectedText,
                                         const QVector<QPointF> &inkPath)
{
    if (!isPdf()) {
        return;
    }
    if (!PdfAnnotationWriter::isAvailable()) {
        QMessageBox::information(this, QStringLiteral("Annotations"),
                                 PdfAnnotationWriter::unavailableReason());
        return;
    }
    if (page < 0 || rectangles.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("Annotations"),
            QStringLiteral("Select text in the PDF first, then choose a markup tool."));
        return;
    }

    AnnotationDialog dialog(type, selectedText.left(400), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString contents = dialog.contents();
    if ((type == AnnotationType::TextNote || type == AnnotationType::FreeText)
        && contents.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Annotations"),
                             QStringLiteral("A text note or free text annotation needs contents."));
        return;
    }

    const QString input = m_document.sourcePath;
    const QFileInfo inputInfo(input);
    const QString suggested = inputInfo.absolutePath() + QLatin1Char('/')
        + inputInfo.completeBaseName() + QStringLiteral("-annotated.pdf");
    const QString output = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save annotated PDF"), suggested,
        QStringLiteral("PDF files (*.pdf)"));
    if (output.isEmpty()) {
        return;
    }
#ifdef Q_OS_WIN
    const bool samePath = QFileInfo(output).absoluteFilePath().compare(
                              inputInfo.absoluteFilePath(), Qt::CaseInsensitive) == 0;
#else
    const bool samePath = QFileInfo(output).absoluteFilePath()
        == inputInfo.absoluteFilePath();
#endif
    if (samePath) {
        QMessageBox::warning(
            this, QStringLiteral("Annotations"),
            QStringLiteral("Choose a different output path: the source document is never overwritten."));
        return;
    }

    bool allowSignatureInvalidation = false;
    if (const auto signatures = SignatureInspector::inspect({input, {}})) {
        if (signatures->isSigned()) {
            const QString warning = signatures->modificationWarning().isEmpty()
                ? signedPdfModificationWarning(signatures->signedFieldCount())
                : signatures->modificationWarning();
            const auto answer = QMessageBox::warning(
                this, QStringLiteral("Signed document"),
                warning + QStringLiteral("\n\nWrite the annotated copy anyway?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes) {
                return;
            }
            allowSignatureInvalidation = true;
        }
    }

    AnnotationWriteRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.allowSignatureInvalidation = allowSignatureInvalidation;
    for (const QRectF &rectangle : rectangles) {
        AnnotationSpec spec;
        spec.type = type;
        spec.pageIndex = page;
        spec.rectangle = rectangle;
        spec.color = dialog.color();
        spec.contents = contents;
        spec.author = m_document.metadata.author;
        spec.creationDate = QDateTime::currentDateTime();
        spec.inkPath = inkPath;
        if (type == AnnotationType::Ink) {
            spec.borderWidth = 2.0;
        }
        request.annotations.append(spec);
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto written = PdfAnnotationWriter::write(request);
    QApplication::restoreOverrideCursor();
    if (!written) {
        QMessageBox::critical(
            this, QStringLiteral("Annotations could not be written"),
            written.error().message
                + (written.error().detail.isEmpty()
                       ? QString()
                       : QStringLiteral("\n\n") + written.error().detail));
        return;
    }

    const bool openOutput = showAnnotationWriteResult(this, *written);
    refreshAnnotationsTab(written->outputPath);
    if (openOutput) {
        emit openDocumentRequested(written->outputPath);
    }
    const QString outputName = QFileInfo(written->outputPath).fileName();
    const QString countText = QStringLiteral("%1 annotation%2")
                                  .arg(written->annotationCount)
                                  .arg(written->annotationCount == 1 ? QString()
                                                                    : QStringLiteral("s"));
    showAnnotationStatus(written->preservation.hasUnexpectedLosses()
        ? QStringLiteral("Wrote %1 to %2 with preservation losses.").arg(countText, outputName)
        : QStringLiteral("Wrote %1 to %2.").arg(countText, outputName));
}

void DocumentWorkspace::refreshAnnotationsTab(const QString &path)
{
    if (m_annotationsPanel == nullptr) {
        return;
    }
    m_annotationsPanel->setDocumentPath(path);
    // AnnotationsPanel owns its inspection button; activating it re-reads the
    // file instead of leaving the list stale after authoring.
    const auto buttons = m_annotationsPanel->findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        if (button->accessibleName().contains(QStringLiteral("Inspect"), Qt::CaseInsensitive)
            || button->text().contains(QStringLiteral("Inspect"), Qt::CaseInsensitive)) {
            button->click();
            break;
        }
    }
}

void DocumentWorkspace::buildStructurePanel()
{
    m_structurePanel = new QWidget(m_inspector);
    m_structurePanel->setObjectName(QStringLiteral("structurePanel"));
    m_structurePanel->setAccessibleName(QStringLiteral("Structure"));
    m_structurePanel->setAccessibleDescription(QStringLiteral(
        "Tagged PDF structure tree and automated accessibility findings. This is not a conformance certification."));

    auto *layout = new QVBoxLayout(m_structurePanel);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *notice = new QFrame(m_structurePanel);
    notice->setObjectName(QStringLiteral("card"));
    auto *noticeLayout = new QVBoxLayout(notice);
    noticeLayout->setContentsMargins(10, 8, 10, 8);
    noticeLayout->setSpacing(3);
    auto *noticeTitle = new QLabel(QStringLiteral("Automated inspection only"), notice);
    noticeTitle->setObjectName(QStringLiteral("sectionTitle"));
    auto *noticeBody = new QLabel(
        QStringLiteral("These checks do not certify PDF/UA conformance. "
                       "A person must review the document before relying on this report."),
        notice);
    noticeBody->setObjectName(QStringLiteral("subtle"));
    noticeBody->setWordWrap(true);
    noticeLayout->addWidget(noticeTitle);
    noticeLayout->addWidget(noticeBody);
    layout->addWidget(notice);

    m_structureSummary = new QLabel(m_structurePanel);
    m_structureSummary->setObjectName(QStringLiteral("subtle"));
    m_structureSummary->setWordWrap(true);
    m_structureSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_structureSummary->setAccessibleName(QStringLiteral("Structure summary"));
    layout->addWidget(m_structureSummary);

    m_structureStatus = new QLabel(m_structurePanel);
    m_structureStatus->setObjectName(QStringLiteral("subtle"));
    m_structureStatus->setWordWrap(true);
    m_structureStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_structureStatus->setAccessibleName(QStringLiteral("Structure status and explanation"));
    layout->addWidget(m_structureStatus);

    auto *splitter = new QSplitter(Qt::Vertical, m_structurePanel);

    auto *structureSection = new QWidget(splitter);
    auto *structureLayout = new QVBoxLayout(structureSection);
    structureLayout->setContentsMargins(0, 0, 0, 0);
    structureLayout->setSpacing(4);
    auto *structureHeader = new QLabel(QStringLiteral("Structure tree"), structureSection);
    structureHeader->setObjectName(QStringLiteral("sectionTitle"));
    m_structureTree = new QTreeWidget(structureSection);
    m_structureTree->setObjectName(QStringLiteral("structureTree"));
    m_structureTree->setColumnCount(4);
    m_structureTree->setHeaderLabels({QStringLiteral("Role"), QStringLiteral("Page"),
                                      QStringLiteral("Alt text"), QStringLiteral("Language")});
    m_structureTree->setUniformRowHeights(true);
    m_structureTree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_structureTree->setAccessibleName(QStringLiteral("Tagged structure tree"));
    m_structureTree->setAccessibleDescription(QStringLiteral(
        "Structure elements in document order with their role, page, alternative text and language."));
    m_structureTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_structureTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_structureTree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_structureTree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    structureLayout->addWidget(structureHeader);
    structureLayout->addWidget(m_structureTree, 1);

    auto *findingsSection = new QWidget(splitter);
    auto *findingsLayout = new QVBoxLayout(findingsSection);
    findingsLayout->setContentsMargins(0, 0, 0, 0);
    findingsLayout->setSpacing(4);
    auto *findingsHeader = new QLabel(QStringLiteral("Findings"), findingsSection);
    findingsHeader->setObjectName(QStringLiteral("sectionTitle"));
    m_findingsTree = new QTreeWidget(findingsSection);
    m_findingsTree->setObjectName(QStringLiteral("structureFindings"));
    m_findingsTree->setColumnCount(3);
    m_findingsTree->setHeaderLabels({QStringLiteral("Check"), QStringLiteral("Severity"),
                                    QStringLiteral("Explanation")});
    m_findingsTree->setWordWrap(true);
    m_findingsTree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_findingsTree->setAccessibleName(QStringLiteral("Structure findings"));
    m_findingsTree->setAccessibleDescription(QStringLiteral(
        "Findings grouped by status. Selecting a finding with a page goes to that page."));
    m_findingsTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_findingsTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_findingsTree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    findingsLayout->addWidget(findingsHeader);
    findingsLayout->addWidget(m_findingsTree, 1);

    splitter->addWidget(structureSection);
    splitter->addWidget(findingsSection);
    splitter->setSizes({360, 260});
    layout->addWidget(splitter, 1);

    connect(m_findingsTree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *current, QTreeWidgetItem *) {
                if (current == nullptr) {
                    return;
                }
                bool resolved = false;
                const int page = current->data(0, kStructurePageRole).toInt(&resolved);
                if (resolved && page >= 0) {
                    goToPage(page);
                }
            });
}

void DocumentWorkspace::display(const Document &document)
{
    // A new document never inherits the previous view's rotation, and its
    // temporary file must be gone before the viewer releases the old one.
    releasePdfViews();
    if (!m_rotationTempPaths.isEmpty()) {
        recreatePdfDocument();
    }
    removeRotationTempFile();
    m_rotationDegrees = 0;

    m_document = document;
    m_hasDocument = true;

    if (document.format != QStringLiteral("pdf")) {
        releasePdfViews();
        m_pageLabels = {};
        updatePageLabelDisplay();
    }
    clearAnnotationSelection();
    updateAnnotationActions();
    updateToolbarActions();
    m_documentTitle->setText(document.displayName);
    m_documentSubtitle->setText(
        QStringLiteral("%1  \u00b7  %2 page%3")
            .arg(FormatDetector::displayNameForId(document.format))
            .arg(document.pageCount())
            .arg(document.pageCount() == 1 ? QString() : QStringLiteral("s")));

    m_pageSpin->setMaximum(qMax(1, document.pageCount()));
    m_pageSpin->setValue(1);
    m_pageCountLabel->setText(QStringLiteral("of %1").arg(document.pageCount()));

    refreshDetails(document);

    if (document.format == QStringLiteral("pdf")) {
        displayPdf(document);
    } else {
        displayGeneric(document);
    }

    resetThumbnails(document);
}

void DocumentWorkspace::displayPdf(const Document &document)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    releasePdfViews();

    QPdfDocument::Error error = m_pdfDocument->load(document.sourcePath);
    if (error != QPdfDocument::Error::None) {
        m_pageLabels = {};
        updatePageLabelDisplay();
        m_viewerStack->setCurrentWidget(m_emptyView);
        m_documentSubtitle->setText(QStringLiteral("The PDF could not be displayed."));
        return;
    }
    m_searchModel->setDocument(m_pdfDocument);
    m_pdfView->setDocument(m_pdfDocument);
    m_pdfView->pageNavigator()->jump(0, QPointF(), 0);
    requestPageLabels(document.sourcePath);
    applyLayoutMode();
    Q_UNUSED(document);
#else
    Q_UNUSED(document);
    m_viewerStack->setCurrentWidget(m_emptyView);
#endif
}

void DocumentWorkspace::displayGeneric(const Document &document)
{
    const QString format = document.format;
    if (format == QStringLiteral("png") || format == QStringLiteral("jpeg")
        || format == QStringLiteral("tiff") || format == QStringLiteral("bmp")
        || format == QStringLiteral("svg")) {
        QPixmap pixmap(document.sourcePath);
        if (!pixmap.isNull()) {
            m_imageView->setPixmap(pixmap);
            m_imageView->setScaledContents(false);
            m_viewerStack->setCurrentWidget(m_imageView);
            return;
        }
    }
    m_textView->setPlainText(document.plainText());
    m_viewerStack->setCurrentWidget(m_textView);
}

void DocumentWorkspace::refreshDetails(const Document &document)
{
    const QList<QPair<QString, QString>> rows = {
        {QStringLiteral("File"), QFileInfo(document.sourcePath).fileName()},
        {QStringLiteral("Format"), document.format},
        {QStringLiteral("Pages"), QString::number(document.pageCount())},
        {QStringLiteral("Title"), document.metadata.title},
        {QStringLiteral("Author"), document.metadata.author},
        {QStringLiteral("Subject"), document.metadata.subject},
        {QStringLiteral("Keywords"), document.metadata.keywords},
        {QStringLiteral("Language"), document.metadata.language},
        {QStringLiteral("Creator"), document.metadata.creator},
        {QStringLiteral("Producer"), document.metadata.producer},
        {QStringLiteral("Created"), document.metadata.created.isValid()
            ? document.metadata.created.toString(Qt::TextDate) : QString()},
        {QStringLiteral("Modified"), document.metadata.modified.isValid()
            ? document.metadata.modified.toString(Qt::TextDate) : QString()},
        {QStringLiteral("Location"), document.sourcePath},
    };
    QString html = QStringLiteral("<table cellspacing='0' cellpadding='4'>");
    for (const auto &[label, value] : rows) {
        html += QStringLiteral("<tr><td style='color:#76767C; padding-right:12px;'>%1</td>"
                               "<td>%2</td></tr>")
                    .arg(label.toHtmlEscaped(),
                         (value.isEmpty() ? QStringLiteral("\u2014") : value).toHtmlEscaped());
    }
    html += QStringLiteral("</table>");
    m_detailsView->setHtml(html);
    m_textInspector->setPlainText(document.plainText());

    if (document.format == QStringLiteral("pdf")) {
        const OutlineExtraction extraction = DocumentOutline::extract(document.sourcePath);
        m_outlinePanel->setOutline(extraction.items, extraction.unavailableReason);
    } else {
        m_outlinePanel->setOutline({}, QStringLiteral("An outline is only available for PDF documents."));
    }

    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setDocument(document.sourcePath);
        m_bookmarkPanel->setCurrentPage(currentPage());
    }

    const bool isPdf = document.format == QStringLiteral("pdf");
    const QList<QWidget *> pdfPanels = {m_formsPanel, m_signaturesPanel,
                                        m_annotationsPanel, m_attachmentsPanel,
                                        m_structurePanel};
    for (QWidget *panel : pdfPanels) {
        const int index = m_inspector->indexOf(panel);
        if (index >= 0) {
            m_inspector->setTabVisible(index, isPdf);
        }
    }
    m_formsPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
    m_signaturesPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
    m_annotationsPanel->setDocumentPath(isPdf ? document.sourcePath : QString());
    m_attachmentsPanel->setDocumentPath(isPdf ? document.sourcePath : QString());

    if (isPdf) {
        requestStructureAnalysis(document.sourcePath);
    } else {
        cancelStructureAnalysis();
        m_structureTree->clear();
        m_findingsTree->clear();
        m_structureSummary->clear();
        showStructureMessage(QStringLiteral(
            "Structure inspection is only available for PDF documents."));
    }
}

void DocumentWorkspace::updateToolbarActions()
{
    updateRotationControls();
    if (m_rotateToToolsButton != nullptr) {
        const bool pdf = m_hasDocument && m_document.format == QStringLiteral("pdf");
        m_rotateToToolsButton->setEnabled(pdf);
        m_rotateToToolsButton->setToolTip(pdf
            ? QStringLiteral("Open PDF tools to rotate pages (writes a new file)")
            : QStringLiteral("Open a PDF to rotate its pages"));
    }
    if (m_convertToPdfButton == nullptr) {
        return;
    }
    const bool office = m_hasDocument && isOfficeDocumentFormat(m_document.format);
    m_convertToPdfButton->setVisible(office);
    if (!office) {
        return;
    }

    LibreOfficeConverter converter;
    if (m_settings != nullptr) {
        converter.loadFromSettings(*m_settings);
    }
    const bool available = converter.isAvailable();
    m_convertToPdfButton->setToolTip(available
        ? QStringLiteral("Convert this Office document to PDF with LibreOffice")
        : QStringLiteral("LibreOffice is not configured: conversion needs a LibreOffice you install"));
    m_convertToPdfButton->setAccessibleDescription(available
        ? QStringLiteral("Renders the document layout to a PDF you choose, then offers to open it in a new tab.")
        : QStringLiteral("Unavailable until a LibreOffice executable is set in Settings. Nothing is downloaded automatically."));
}

void DocumentWorkspace::openRotationTools()
{    if (!isPdf()) {
        return;
    }
    auto *shell = qobject_cast<MainWindow *>(window());
    if (shell == nullptr) {
        return;
    }
    shell->showSection(MainWindow::Section::PdfTools);
    auto *tools = shell->findChild<PdfToolsPage *>();
    if (tools == nullptr) {
        return;
    }

    // PdfToolsPage has no public API for presetting an operation, so its
    // controls are driven the way a user would: by their visible text.
    QWidget *operations = tools;
    if (auto *tabs = tools->findChild<QTabWidget *>()) {
        tabs->setCurrentIndex(0);
        if (tabs->widget(0) != nullptr) {
            operations = tabs->widget(0);
        }
    }

    for (QComboBox *combo : operations->findChildren<QComboBox *>()) {
        const int rotate = combo->findData(static_cast<int>(PageOperation::Rotate));
        if (rotate >= 0) {
            combo->setCurrentIndex(rotate);
        } else {
            const int quarterTurn = combo->findText(QStringLiteral("90 clockwise"));
            if (quarterTurn >= 0) {
                combo->setCurrentIndex(quarterTurn);
            }
        }
    }

    const QString path = QFileInfo(m_document.sourcePath).absoluteFilePath();
    const auto inputLists = operations->findChildren<QListWidget *>();
    if (!inputLists.isEmpty()) {
        QListWidget *list = inputLists.first();
        if (list->findItems(path, Qt::MatchExactly).isEmpty()) {
            list->addItem(path);
        }
        list->setCurrentRow(list->count() - 1);
    }

    const QFileInfo source(path);
    for (QLineEdit *edit : operations->findChildren<QLineEdit *>()) {
        if (!edit->placeholderText().contains(QStringLiteral("Output PDF"))) {
            continue;
        }
        if (edit->text().trimmed().isEmpty()) {
            edit->setText(source.dir().filePath(
                source.completeBaseName() + QStringLiteral("-rotated.pdf")));
        }
        break;
    }

    const auto reports = tools->findChildren<QTextBrowser *>();
    if (!reports.isEmpty()) {
        reports.first()->append(QStringLiteral(
            "Rotation writes a new PDF file; the original document is not modified."));
    }
}

QString DocumentWorkspace::viewPath() const
{
    return m_rotationDegrees != 0 && !m_rotationTempPaths.isEmpty()
        ? m_rotationTempPaths.last()
        : m_document.sourcePath;
}

void DocumentWorkspace::removeRotationTempFile()
{
    for (const QString &path : std::as_const(m_rotationTempPaths)) {
        QFile::remove(path);
        QFile::remove(path + QStringLiteral(".new"));
    }
    m_rotationTempPaths.clear();
    m_rotationToken.clear();
    m_rotationSerial = 0;
}

void DocumentWorkspace::updateRotationControls()
{
    const bool pdf = isPdf();
    const bool qpdf = PdfOperations::isAvailable();
#ifdef AVERUNIE_HAVE_QT_PDF
    const bool viewer = true;
#else
    const bool viewer = false;
#endif
    const bool canRotate = pdf && qpdf && viewer;

    QString unavailable;
    if (!qpdf) {
        unavailable = PdfOperations::unavailableReason();
    } else if (!viewer) {
        unavailable = QStringLiteral("This build has no PDF viewer.");
    } else if (!pdf) {
        unavailable = QStringLiteral("Open a PDF to rotate its view.");
    }

    for (QToolButton *button : {m_rotateLeftButton, m_rotateRightButton}) {
        if (button == nullptr) {
            continue;
        }
        button->setEnabled(canRotate);
        if (!canRotate) {
            button->setToolTip(unavailable);
            button->setAccessibleDescription(unavailable);
            continue;
        }
        const QString tip = button == m_rotateLeftButton
            ? QStringLiteral("Rotate the view 90 degrees counter-clockwise. The file on disk is not changed.")
            : QStringLiteral("Rotate the view 90 degrees clockwise. The file on disk is not changed.");
        button->setToolTip(tip);
        button->setAccessibleDescription(tip);
    }

    const bool rotated = m_rotationDegrees != 0;
    if (m_resetRotationButton != nullptr) {
        m_resetRotationButton->setEnabled(rotated && pdf);
    }
    if (m_rotationStatus == nullptr) {
        return;
    }
    if (rotated) {
        m_rotationStatus->setText(
            QStringLiteral("View rotated %1\u00b0 \u00b7 file on disk unchanged")
                .arg(m_rotationDegrees));
        m_rotationStatus->setToolTip(QStringLiteral(
            "The viewer shows a temporary rotated copy. The document on disk is unchanged."));
    } else {
        m_rotationStatus->clear();
        m_rotationStatus->setToolTip(QString());
    }
}

void DocumentWorkspace::reloadPdfView(int page, int searchIndex)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_pdfDocument == nullptr || m_pdfView == nullptr) {
        return;
    }
    // Zoom lives on the view, not the document, so it survives the reload;
    // it is captured explicitly because some modes re-apply a default.
    const QPdfView::ZoomMode zoomMode = m_pdfView->zoomMode();
    const qreal zoomFactor = m_pdfView->zoomFactor();
    releasePdfViews();

    const QPdfDocument::Error error = m_pdfDocument->load(viewPath());
    if (error != QPdfDocument::Error::None) {
        m_viewerStack->setCurrentWidget(m_emptyView);
        m_documentSubtitle->setText(QStringLiteral("The PDF could not be displayed."));
        return;
    }
    m_searchModel->setDocument(m_pdfDocument);
    m_pdfView->setDocument(m_pdfDocument);
    m_pdfView->setZoomMode(zoomMode);
    if (zoomMode == QPdfView::ZoomMode::Custom) {
        m_pdfView->setZoomFactor(zoomFactor);
    }
    m_pdfView->pageNavigator()->jump(page, QPointF(), 0);
    m_pdfView->setCurrentSearchResultIndex(searchIndex);

    requestPageLabels(m_document.sourcePath);
    if (m_searchField != nullptr && !m_searchField->text().isEmpty()) {
        m_searchModel->setSearchString(m_searchField->text());
    }
    applyLayoutMode();
    resetThumbnails(m_document);
    handlePageChange(page);
#else
    Q_UNUSED(page)
    Q_UNUSED(searchIndex)
#endif
}

bool DocumentWorkspace::applyViewRotation(int deltaDegrees)
{
    if (!isPdf() || !PdfOperations::isAvailable()) {
        return false;
    }
    const int next = ((m_rotationDegrees + deltaDegrees) % 360 + 360) % 360;
    if (next == m_rotationDegrees) {
        return true;
    }
    if (next == 0) {
        resetViewRotation();
        return true;
    }

    const int total = m_document.pageCount();
    if (total < 1) {
        return false;
    }
    const Result<PageRange> range = PageRange::parse(QStringLiteral("1-"), total);
    if (!range) {
        return false;
    }

    QString tempDir = AppPaths::temporaryDirectory();
    if (tempDir.isEmpty()) {
        tempDir = QDir::tempPath();
    }
    if (!QDir().mkpath(tempDir)) {
        QMessageBox::critical(
            this, QStringLiteral("Rotation failed"),
            QStringLiteral("The temporary folder could not be created: %1").arg(tempDir));
        return false;
    }
    if (m_rotationToken.isEmpty()) {
        m_rotationToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    // A fresh name each turn: the viewer still holds the previous temp PDF
    // open, and Windows refuses to replace a file that is open.
    const QString target = QDir(tempDir).filePath(
        QStringLiteral("averunie-view-%1-%2.pdf").arg(m_rotationToken).arg(++m_rotationSerial));
    const QString staging = target + QStringLiteral(".new");
    QFile::remove(staging);

    RotateRequest request;
    request.inputPath = m_document.sourcePath;
    request.outputPath = staging;
    request.range = *range;
    // The angle is cumulative from the original document, never from the
    // previous rotated copy, so repeated turns cannot compound quality loss.
    request.degrees = next;

    PdfOperations operations;
    const Status status = operations.rotate(request);
    if (!status) {
        QFile::remove(staging);
        QMessageBox::critical(
            this, QStringLiteral("Rotation failed"),
            status.error().message
                + (status.error().detail.isEmpty()
                       ? QString()
                       : QStringLiteral("\n\n") + status.error().detail));
        return false;
    }

    const int page = currentPage();
    const int searchIndex = pdfSearchIndex();
    // The viewer holds the temporary PDF open; release it before replacing
    // the file so the atomic move cannot hit a sharing violation.
    releasePdfViews();
    if (!replaceFileAtomically(staging, target)) {
        QFile::remove(staging);
        reloadPdfView(page, searchIndex);
        QMessageBox::critical(
            this, QStringLiteral("Rotation failed"),
            QStringLiteral("The rotated view could not be stored in the temporary folder."));
        return false;
    }

    m_rotationTempPaths.append(target);
    m_rotationDegrees = next;
    reloadPdfView(page, searchIndex);
    // The viewer has loaded the new copy, so the older ones are closed and can
    // be deleted. Any that are still locked stay listed for the close-time
    // cleanup instead of leaking silently.
    for (int index = m_rotationTempPaths.size() - 2; index >= 0; --index) {
        if (QFile::remove(m_rotationTempPaths.at(index))) {
            m_rotationTempPaths.removeAt(index);
        }
    }
    // Annotation coordinates come from the view document; while it is rotated
    // they no longer match the file annotations are written to.
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_annotationLayer != nullptr) {
        m_annotationLayer->setMode(PdfDragSelectionLayer::Mode::Off);
    }
#endif
    for (QAction *action : {m_selectTextAction, m_textNoteAction, m_freeTextAction}) {
        if (action != nullptr) {
            const QSignalBlocker blocker(action);
            action->setChecked(false);
        }
    }
    clearAnnotationSelection();
    updateRotationControls();
    return true;
}

void DocumentWorkspace::rotateViewLeft()
{
    applyViewRotation(-90);
}

void DocumentWorkspace::rotateViewRight()
{
    applyViewRotation(90);
}

void DocumentWorkspace::resetViewRotation()
{
    if (m_rotationDegrees == 0) {
        return;
    }
    const int page = currentPage();
    const int searchIndex = pdfSearchIndex();
    releasePdfViews();
    if (!m_rotationTempPaths.isEmpty()) {
        recreatePdfDocument();
    }
    removeRotationTempFile();
    m_rotationDegrees = 0;
    reloadPdfView(page, searchIndex);
    updateRotationControls();
}

void DocumentWorkspace::convertOfficeDocumentToPdf()
{
    if (!m_hasDocument || !isOfficeDocumentFormat(m_document.format)) {
        return;
    }

    LibreOfficeConverter converter;
    if (m_settings != nullptr) {
        converter.loadFromSettings(*m_settings);
    }
    if (!converter.isAvailable()) {
        QMessageBox::information(
            this, QStringLiteral("LibreOffice is not configured"),
            QStringLiteral(
                "High-fidelity Office conversion uses a LibreOffice installation that you provide.\n\n"
                "Install LibreOffice yourself, then set the path to soffice.exe (Windows) or "
                "soffice (Linux/macOS) under Settings > Integrations > LibreOffice.\n\n"
                "Averunie neither bundles nor downloads LibreOffice. Without it you can still "
                "read the structural preview of this document."));
        return;
    }

    const QFileInfo inputInfo(m_document.sourcePath);
    const QString suggested = inputInfo.absolutePath() + QLatin1Char('/')
        + inputInfo.completeBaseName() + QStringLiteral(".pdf");
    QString output = QFileDialog::getSaveFileName(
        this, QStringLiteral("Convert to PDF"), suggested,
        QStringLiteral("PDF files (*.pdf)"));
    if (output.isEmpty()) {
        return;
    }
    if (QFileInfo(output).suffix().isEmpty()) {
        output += QStringLiteral(".pdf");
    }
#ifdef Q_OS_WIN
    const bool samePath = QFileInfo(output).absoluteFilePath().compare(
                              inputInfo.absoluteFilePath(), Qt::CaseInsensitive) == 0;
#else
    const bool samePath = QFileInfo(output).absoluteFilePath()
        == inputInfo.absoluteFilePath();
#endif
    if (samePath) {
        QMessageBox::warning(
            this, QStringLiteral("Convert to PDF"),
            QStringLiteral("Choose a different output path: the source document is never overwritten."));
        return;
    }

    const ConversionOutcome outcome = runConversionWithProgress(
        this, QStringLiteral("Converting to PDF"),
        [converter, input = m_document.sourcePath, output](const std::atomic_bool &cancel) {
            LibreOfficeConversionOptions options;
            options.cancelRequested = &cancel;
            return converter.convertToPdf(input, output, options);
        });

    if (!outcome.result) {
        if (outcome.cancelled) {
            QMessageBox::information(this, QStringLiteral("Conversion cancelled"),
                                     QStringLiteral("The conversion was cancelled and no PDF was written."));
        } else {
            QMessageBox::critical(
                this, QStringLiteral("Conversion failed"),
                outcome.result.error().message
                    + (outcome.result.error().detail.isEmpty()
                           ? QString()
                           : QStringLiteral("\n\n") + outcome.result.error().detail));
        }
        return;
    }

    const QString converted = *outcome.result;
    if (const Status validation = LibreOfficeConverter::validatePdfOutput(converted);
        !validation) {
        QMessageBox::critical(
            this, QStringLiteral("Conversion failed"),
            validation.error().message
                + (validation.error().detail.isEmpty()
                       ? QString()
                       : QStringLiteral("\n\n") + validation.error().detail));
        return;
    }

    const auto answer = QMessageBox::question(
        this, QStringLiteral("Conversion complete"),
        QStringLiteral("The PDF was created at:\n%1\n\nOpen it in a new tab?").arg(converted),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer == QMessageBox::Yes) {
        emit openDocumentRequested(converted);
    }
}

void DocumentWorkspace::setStructureTabVisible(bool visible)
{
    if (m_structurePanel == nullptr || m_inspector == nullptr) {
        return;
    }
    const int index = m_inspector->indexOf(m_structurePanel);
    if (index >= 0) {
        m_inspector->setTabVisible(index, visible);
    }
}

void DocumentWorkspace::requestStructureAnalysis(const QString &path)
{
    ++m_structureGeneration;
    m_structureTree->clear();
    m_findingsTree->clear();
    m_structureSummary->clear();
    showStructureMessage(QStringLiteral("Reading the structure tree and running checks\u2026"));

    if (path.trimmed().isEmpty()) {
        m_structurePending = false;
        m_pendingStructurePath.clear();
        return;
    }
    // The newest document wins: an older analysis is stopped and its result is
    // discarded by the generation check.
    m_pendingStructurePath = path;
    m_structurePending = true;
    tryStartStructureAnalysis();
}

void DocumentWorkspace::cancelStructureAnalysis()
{
    ++m_structureGeneration;
    m_structurePending = false;
    m_pendingStructurePath.clear();
    if (m_structureThread.joinable()) {
        m_structureThread.request_stop();
    }
}

void DocumentWorkspace::tryStartStructureAnalysis()
{
    if (!m_structurePending) {
        return;
    }
    if (m_structureRunning.load(std::memory_order_acquire)) {
        if (m_structureThread.joinable()) {
            m_structureThread.request_stop();
        }
        return;
    }
    const QString path = m_pendingStructurePath;
    m_structurePending = false;
    m_pendingStructurePath.clear();
    startStructureThread(path);
}

void DocumentWorkspace::startStructureThread(const QString &path)
{
    m_structureRunning.store(true, std::memory_order_relaxed);
    const int generation = m_structureGeneration;

    m_structureThread = std::jthread([this, generation, path](const std::stop_token stop) {
        PdfStructureReport report;
        QString error;
        bool cancelled = stop.stop_requested();

        if (!cancelled) {
            PdfStructureRequest request;
            request.path = path;
            const Result<PdfStructureTree> tree = PdfStructureReader::read(request);
            cancelled = stop.stop_requested();
            if (!cancelled) {
                if (tree) {
                    report = PdfStructureAnalyzer::evaluate(*tree);
                } else {
                    error = tree.error().toString();
                }
            }
        }

        m_structureRunning.store(false, std::memory_order_relaxed);
        QMetaObject::invokeMethod(
            this,
            [this, generation, cancelled, report = std::move(report), error]() mutable {
                if (!cancelled && generation == m_structureGeneration) {
                    if (error.isEmpty()) {
                        applyStructureReport(report);
                    } else {
                        showStructureMessage(error);
                    }
                }
                tryStartStructureAnalysis();
            },
            Qt::QueuedConnection);
    });
}

void DocumentWorkspace::applyStructureReport(const PdfStructureReport &report)
{
    const PdfStructureTree &tree = report.tree;
    const int shown = populateStructureTree(m_structureTree, tree);

    QStringList summary;
    summary << QStringLiteral("%1 structure element%2")
                   .arg(tree.elementCount())
                   .arg(tree.elementCount() == 1 ? QString() : QStringLiteral("s"));
    summary << QStringLiteral("%1 failed").arg(report.failedCount());
    summary << QStringLiteral("%1 need review").arg(report.needsReviewCount());
    summary << QStringLiteral("%1 passed").arg(report.passedCount());
    m_structureSummary->setText(summary.join(QStringLiteral("  \u00b7  ")));

    QStringList status;
    if (!tree.tagged) {
        status << QStringLiteral(
            "This document has no tagged structure tree, so its content carries no "
            "semantic tags for a screen reader or for these checks to inspect.");
    } else if (tree.isEmpty()) {
        status << QStringLiteral(
            "The document declares a structure tree, but no readable structure elements were found.");
    } else {
        status << QStringLiteral("Tagged structure tree with %1 elements and a maximum depth of %2.")
                      .arg(tree.elementCount())
                      .arg(tree.maxDepth);
    }
    if (shown < tree.elementCount()) {
        status << QStringLiteral("The tree shows the first %1 of %2 elements to stay responsive.")
                      .arg(shown)
                      .arg(tree.elementCount());
    }
    if (tree.cycleDetected) {
        status << QStringLiteral("Cyclic references were detected; the tree stops at the repeat.");
    }
    if (tree.truncatedBranches > 0) {
        status << QStringLiteral("%1 branch(es) were cut off by the size or depth limit.")
                      .arg(tree.truncatedBranches);
    }
    for (const QString &note : report.notes) {
        status << note;
    }
    for (const QString &note : tree.notes) {
        status << note;
    }
    m_structureStatus->setText(status.join(QLatin1Char('\n')));

    populateFindingsTree(m_findingsTree, report.findings);

    m_structurePanel->setAccessibleDescription(
        QStringLiteral("%1. Automated inspection only; this does not certify PDF/UA conformance.")
            .arg(summary.join(QStringLiteral(", "))));
    emit structureReportChanged(report);
}

void DocumentWorkspace::showStructureMessage(const QString &message)
{
    m_structureStatus->setText(message);
}

#ifdef AVERUNIE_HAVE_QT_PDF
void DocumentWorkspace::createAnnotationLayer()
{
    m_annotationLayer = new PdfDragSelectionLayer(m_pdfView, m_pdfDocument);
    m_annotationLayer->onTextSelected =
        [this](int page, const QPdfSelection &selection) {
            const QSizeF pageSize = m_pdfDocument->pagePointSize(page);
            useTextSelection(page, normalizedSelectionLines(selection, pageSize),
                             selection.text());
        };
    m_annotationLayer->onRectangleSelected = [this](int page, const QRectF &rectangle) {
        authorAnnotation(m_annotationToolType, page, {rectangle},
                         m_annotationStampTool ? QStringLiteral("Approved") : QString());
    };
    m_annotationLayer->onPathSelected = [this](int page, const QVector<QPointF> &points) {
        if (points.size() < 2) {
            showAnnotationStatus(QStringLiteral("Draw a longer freehand stroke."));
            return;
        }
        authorAnnotation(AnnotationType::Ink, page, {inkBounds(points)}, QString(), points);
    };
}

void DocumentWorkspace::recreatePdfDocument()
{
    // QPdfDocument keeps the file open until the object dies, so closing it is
    // not enough to release a temporary rotated copy on Windows.
    delete m_annotationLayer;
    m_annotationLayer = nullptr;
    delete m_pdfDocument;
    m_pdfDocument = new QPdfDocument(this);
    if (m_searchModel != nullptr) {
        m_searchModel->setDocument(m_pdfDocument);
    }
    createAnnotationLayer();
}
#endif

void DocumentWorkspace::releasePdfViews()
{
    // Detaching the document invalidates every queued render and every
    // in-flight structure/label read for the old file.
    cancelThumbnailRendering();
    cancelPageLabels();
#ifdef AVERUNIE_HAVE_QT_PDF
    m_spreadActive = false;
    if (m_spreadView != nullptr) {
        m_spreadView->setDocument(nullptr);
    }
    if (m_pdfView != nullptr) {
        QSignalBlocker blocker(m_pdfView->pageNavigator());
        m_pdfView->setDocument(nullptr);
    }
    if (m_searchModel != nullptr) {
        m_searchModel->setDocument(nullptr);
    }
    if (m_pdfDocument != nullptr) {
        m_pdfDocument->close();
    }
#endif
}

void DocumentWorkspace::clear()
{
    m_hasDocument = false;
    m_document = {};
    m_documentTitle->setText(QStringLiteral("Document"));
    m_documentSubtitle->setText(QStringLiteral("Open a document to begin"));
    m_pageSpin->setMaximum(1);
    m_pageSpin->setValue(1);
    m_pageCountLabel->setText(QStringLiteral("of 0"));
    m_pageLabels = {};
    updatePageLabelDisplay();
    cancelThumbnailRendering();
    if (m_thumbnailCache != nullptr) {
        m_thumbnailCache->clear();
    }
    m_thumbnailPageCount = 0;
    m_thumbnailList->clear();
    updateThumbnailCacheStatus();
    m_searchField->clear();
    m_searchStatus->clear();
    m_viewerStack->setCurrentWidget(m_emptyView);
    releasePdfViews();
    if (!m_rotationTempPaths.isEmpty()) {
        recreatePdfDocument();
    }
    removeRotationTempFile();
    m_rotationDegrees = 0;
    m_detailsView->clear();
    m_textInspector->clear();
    m_outlinePanel->clear();
    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setDocument(QString());
    }
    m_formsPanel->setDocumentPath(QString());
    m_signaturesPanel->setDocumentPath(QString());
    m_annotationsPanel->setDocumentPath(QString());
    m_attachmentsPanel->setDocumentPath(QString());
    cancelStructureAnalysis();
    m_structureTree->clear();
    m_findingsTree->clear();
    m_structureSummary->clear();
    showStructureMessage(QStringLiteral("Open a PDF to inspect its structure."));
    setStructureTabVisible(false);
    clearAnnotationSelection();
    updateAnnotationActions();
    updateToolbarActions();
    emit documentCleared();
}

bool DocumentWorkspace::isPdf() const
{
    return m_hasDocument && m_document.format == QStringLiteral("pdf");
}

int DocumentWorkspace::currentPage() const
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf()) {
        if (m_spreadActive && m_spreadView != nullptr) {
            return m_spreadView->currentPage();
        }
        if (m_pdfView != nullptr) {
            return m_pdfView->pageNavigator()->currentPage();
        }
    }
#endif
    return m_pageSpin->value() - 1;
}

int DocumentWorkspace::pageCount() const
{
    return m_hasDocument ? m_document.pageCount() : 0;
}

void DocumentWorkspace::handlePageChange(int page)
{
    if (!m_hasDocument) {
        return;
    }
    // A navigator can still emit the old page while a document is being
    // swapped; clamp it so stale signals never write out-of-range UI state.
    page = qBound(0, page, qMax(0, pageCount() - 1));
    prioritizeThumbnailQueue(page);
    if (m_pageSpin != nullptr && m_pageSpin->value() != page + 1) {
        QSignalBlocker blocker(m_pageSpin);
        m_pageSpin->setValue(page + 1);
    }
    if (m_thumbnailList != nullptr && m_thumbnailList->currentRow() != page) {
        QSignalBlocker blocker(m_thumbnailList);
        m_thumbnailList->setCurrentRow(page);
    }
    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setCurrentPage(page);
    }
    updatePageLabelDisplay();
    if (!m_thumbnailDocumentPath.isEmpty()) {
        // Recompute the visible window on every page change so queued renders
        // for pages the reader has moved away from are dropped immediately.
        updateThumbnailRange();
    }
    emit pageChanged(page, pageCount());
}

void DocumentWorkspace::applyLayoutMode()
{
    if (m_layoutSelector == nullptr) {
        return;
    }
    const QString mode = m_layoutSelector->currentData().toString();
#ifdef AVERUNIE_HAVE_QT_PDF
    if (!isPdf() || m_pdfView == nullptr || m_spreadView == nullptr) {
        return;
    }
    const int page = currentPage();
    const int searchIndex = pdfSearchIndex();
    if (mode == QStringLiteral("spread")) {
        m_spreadActive = true;
        m_spreadView->setDocument(m_pdfDocument);
        m_spreadView->setSearchModel(m_searchModel);
        m_spreadView->goToPage(page);
        m_spreadView->setCurrentSearchResultIndex(searchIndex);
        m_viewerStack->setCurrentWidget(m_spreadView);
        m_spreadView->focusPage();
    } else {
        const int target = m_spreadActive ? m_spreadView->currentPage() : page;
        m_spreadActive = false;
        m_spreadView->setDocument(nullptr);
        m_pdfView->setPageMode(mode == QStringLiteral("single")
            ? QPdfView::PageMode::SinglePage
            : QPdfView::PageMode::MultiPage);
        m_viewerStack->setCurrentWidget(m_pdfView);
        m_pdfView->setCurrentSearchResultIndex(searchIndex);
        m_pdfView->pageNavigator()->jump(target, QPointF(), 0);
        m_pdfView->setFocus();
    }
#else
    Q_UNUSED(mode)
#endif
    updateAnnotationActions();
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_spreadActive && m_annotationLayer != nullptr) {
        m_annotationLayer->setMode(PdfDragSelectionLayer::Mode::Off);
    }
#endif
}

int DocumentWorkspace::pdfSearchIndex() const
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_spreadActive && m_spreadView != nullptr) {
        return m_spreadView->currentSearchResultIndex();
    }
    if (m_pdfView != nullptr) {
        return m_pdfView->currentSearchResultIndex();
    }
#endif
    return 0;
}

void DocumentWorkspace::setPdfSearchIndex(int index)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->setCurrentSearchResultIndex(index);
    } else if (m_pdfView != nullptr) {
        m_pdfView->setCurrentSearchResultIndex(index);
    }
#else
    Q_UNUSED(index)
#endif
}

void DocumentWorkspace::focusSearch()
{
    if (m_searchField == nullptr) {
        return;
    }
    m_searchField->setFocus(Qt::ShortcutFocusReason);
    m_searchField->selectAll();
}

void DocumentWorkspace::goToPage(int pageIndex)
{
    if (!m_hasDocument) {
        return;
    }
    const int clamped = qBound(0, pageIndex, qMax(0, pageCount() - 1));
    m_pageSpin->setValue(clamped + 1);
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf()) {
        if (m_spreadActive && m_spreadView != nullptr) {
            m_spreadView->goToPage(clamped);
        } else if (m_pdfView != nullptr) {
            m_pdfView->pageNavigator()->jump(clamped, QPointF(), 0);
        }
    }
#endif
    if (!isPdf() && m_textView != nullptr) {
        m_textView->verticalScrollBar()->setValue(
            m_textView->verticalScrollBar()->maximum() * clamped / qMax(1, pageCount()));
    }
}

void DocumentWorkspace::nextPage()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->nextPage();
        return;
    }
#endif
    goToPage(currentPage() + 1);
}

void DocumentWorkspace::previousPage()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->previousPage();
        return;
    }
#endif
    goToPage(currentPage() - 1);
}

void DocumentWorkspace::zoomIn()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->zoomIn();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::Custom);
        m_pdfView->setZoomFactor(qMin(6.0, m_pdfView->zoomFactor() * 1.2));
    }
#endif
}

void DocumentWorkspace::zoomOut()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->zoomOut();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::Custom);
        m_pdfView->setZoomFactor(qMax(0.1, m_pdfView->zoomFactor() / 1.2));
    }
#endif
}

void DocumentWorkspace::fitWidth()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->fitWidth();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    }
#endif
}

void DocumentWorkspace::fitPage()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_spreadActive && m_spreadView != nullptr) {
        m_spreadView->fitPage();
        return;
    }
    if (isPdf() && m_pdfView != nullptr) {
        m_pdfView->setZoomMode(QPdfView::ZoomMode::FitInView);
    }
#endif
}

void DocumentWorkspace::setSearchText(const QString &text)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_searchModel != nullptr) {
        m_searchModel->setSearchString(text);
        refreshSearchStatus();
    } else
#endif
    {
        m_searchStatus->clear();
    }
}

void DocumentWorkspace::refreshSearchStatus()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    const int matches = m_searchModel != nullptr ? m_searchModel->count() : 0;
#else
    const int matches = 0;
#endif
    if (m_searchStatus == nullptr || m_searchField == nullptr) {
        return;
    }
    const QString text = m_searchField->text();
    m_searchStatus->setText(text.isEmpty()
        ? QString()
        : QStringLiteral("%1 match%2").arg(matches).arg(matches == 1 ? QString() : QStringLiteral("es")));
}

void DocumentWorkspace::findNext()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_searchModel != nullptr && m_searchModel->count() > 0) {
        const int next = (pdfSearchIndex() + 1) % m_searchModel->count();
        if (m_spreadActive) {
            goToPage(m_searchModel->resultAtIndex(next).page());
        }
        setPdfSearchIndex(next);
    }
#endif
}

void DocumentWorkspace::findPrevious()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_searchModel != nullptr && m_searchModel->count() > 0) {
        const int count = m_searchModel->count();
        const int previous = (pdfSearchIndex() - 1 + count) % count;
        if (m_spreadActive) {
            goToPage(m_searchModel->resultAtIndex(previous).page());
        }
        setPdfSearchIndex(previous);
    }
#endif
}

void DocumentWorkspace::requestPageLabels(const QString &path)
{
    cancelPageLabels();
    m_pageLabels = {};
    if (PageLabelReader::isAvailable()) {
        m_pageLabels.reason = QStringLiteral("Reading page labels\u2026");
    }
    updatePageLabelDisplay();

    if (path.trimmed().isEmpty()) {
        return;
    }

    auto job = std::make_shared<PageLabelJob>();
    m_pageLabelJob = job;
    const int generation = m_pageLabelGeneration;

    m_pageLabelThread = std::jthread([this, job, generation, path](const std::stop_token stop) {
        if (stop.stop_requested()) {
            return;
        }
        // The qpdf read cannot be interrupted, so it runs on a nested thread:
        // this supervisor waits for it with a deadline and then returns, which
        // keeps document changes and shutdown from blocking on it. The reader
        // only touches `job`, never this widget.
        std::thread([job, path] {
            PageLabelMapping mapping;
            try {
                PageLabelRequest request;
                request.path = path;
                const Result<PageLabelMapping> result = PageLabelReader::read(request);
                if (result) {
                    mapping = *result;
                } else {
                    mapping.inspected = false;
                    mapping.reason = result.error().toString();
                }
            } catch (const std::exception &exception) {
                mapping = {};
                mapping.inspected = false;
                mapping.reason = QString::fromUtf8(exception.what());
            } catch (...) {
                mapping = {};
                mapping.inspected = false;
                mapping.reason = QStringLiteral("The page labels could not be read.");
            }
            {
                std::lock_guard<std::mutex> lock(job->mutex);
                if (job->abandoned) {
                    return;
                }
                job->mapping = std::move(mapping);
                job->done = true;
            }
            job->condition.notify_all();
        }).detach();

        bool completed = false;
        {
            std::unique_lock<std::mutex> lock(job->mutex);
            completed = job->condition.wait_for(
                lock, stop, std::chrono::milliseconds(kPageLabelTimeoutMs),
                [&job] { return job->done; });
            if (!completed) {
                job->abandoned = true;
            }
        }
        if (stop.stop_requested()) {
            return;
        }

        PageLabelMapping mapping;
        if (completed) {
            std::lock_guard<std::mutex> lock(job->mutex);
            mapping = job->mapping;
        }
        QMetaObject::invokeMethod(
            this,
            [this, generation, completed, mapping = std::move(mapping)]() mutable {
                if (generation != m_pageLabelGeneration) {
                    return;
                }
                if (completed) {
                    m_pageLabels = std::move(mapping);
                } else {
                    m_pageLabels = {};
                    m_pageLabels.inspected = false;
                    m_pageLabels.reason = QStringLiteral(
                        "Reading page labels took too long, so pages use their physical numbers.");
                }
                updatePageLabelDisplay();
                refreshThumbnailLabels();
            },
            Qt::QueuedConnection);
    });
}

void DocumentWorkspace::cancelPageLabels()
{
    ++m_pageLabelGeneration;
    if (m_pageLabelThread.joinable()) {
        m_pageLabelThread.request_stop();
    }
    if (m_pageLabelJob) {
        {
            std::lock_guard<std::mutex> lock(m_pageLabelJob->mutex);
            m_pageLabelJob->abandoned = true;
        }
        m_pageLabelJob->condition.notify_all();
    }
    if (m_pageLabelThread.joinable()) {
        m_pageLabelThread.join();
    }
    m_pageLabelJob.reset();
}

QString DocumentWorkspace::thumbnailText(int page) const
{
    const QString physical = QString::number(page + 1);
    const QString label = m_pageLabels.inspected && !m_pageLabels.isEmpty()
        ? m_pageLabels.labelForPage(page)
        : QString();
    QString text = QStringLiteral("Page %1").arg(physical);
    if (!label.isEmpty() && label != physical) {
        text += QStringLiteral(" \u00b7 %1").arg(label);
    }
    return text;
}

void DocumentWorkspace::refreshThumbnailLabels()
{
    if (m_thumbnailList == nullptr) {
        return;
    }
    for (int row = 0; row < m_thumbnailList->count(); ++row) {
        QListWidgetItem *item = m_thumbnailList->item(row);
        item->setText(thumbnailText(item->data(Qt::UserRole).toInt()));
    }
}

void DocumentWorkspace::updatePageLabelDisplay()
{
    if (m_pageLabelLabel == nullptr || m_pageSpin == nullptr || m_pageCountLabel == nullptr) {
        return;
    }
    if (!m_hasDocument || !isPdf()) {
        m_pageLabelLabel->clear();
        m_pageSpin->setToolTip(QString());
        m_pageLabelLabel->setToolTip(QString());
        m_pageCountLabel->setToolTip(QString());
        return;
    }

    const int page = currentPage();
    const QString physical = QString::number(page + 1);
    const QString label = m_pageLabels.inspected && !m_pageLabels.isEmpty()
        ? m_pageLabels.labelForPage(page)
        : QString();
    if (!label.isEmpty() && label != physical) {
        m_pageLabelLabel->setText(QStringLiteral("\u00b7 %1").arg(label));
    } else {
        m_pageLabelLabel->clear();
    }

    QString tooltip;
    if (!m_pageLabels.inspected) {
        tooltip = m_pageLabels.reason.isEmpty() ? PageLabelReader::unavailableReason()
                                               : m_pageLabels.reason;
    } else if (m_pageLabels.isEmpty()) {
        tooltip = QStringLiteral(
            "This document defines no page labels; pages use their physical numbers.");
    } else {
        tooltip = QStringLiteral("Page %1 is labelled %2. Type a page number or label.")
                      .arg(physical, m_pageLabels.labelForPage(page));
    }
    m_pageSpin->setToolTip(tooltip);
    m_pageLabelLabel->setToolTip(tooltip);
    m_pageCountLabel->setToolTip(tooltip);
}

void DocumentWorkspace::resetThumbnails(const Document &document)
{
    cancelThumbnailRendering();
    m_thumbnailDocumentPath = document.sourcePath;
    if (m_thumbnailCache != nullptr) {
        m_thumbnailCache->clear();
    }
    m_thumbnailList->clear();
    m_thumbnailPageCount = document.pageCount();

    int itemHeight = 190;
#ifdef AVERUNIE_HAVE_QT_PDF
    if (isPdf() && m_pdfDocument != nullptr && m_thumbnailPageCount > 0) {
        const QSizeF pointSize = m_pdfDocument->pagePointSize(0);
        if (!pointSize.isEmpty() && pointSize.width() > 0.0) {
            const int previewHeight = qRound(
                kThumbnailWidth * pointSize.height() / pointSize.width());
            itemHeight = qBound(80, previewHeight + 24, 600);
        }
    }
#endif
    // Every page gets a lightweight item, but no image: a 1000-page document
    // builds instantly and the icons are filled in from the visible range.
    for (int page = 0; page < m_thumbnailPageCount; ++page) {
        auto *item = new QListWidgetItem(thumbnailText(page));
        item->setData(Qt::UserRole, page);
        item->setSizeHint(QSize(150, itemHeight));
        m_thumbnailList->addItem(item);
    }

    updateThumbnailCacheStatus();
    updateThumbnailRange();
}

void DocumentWorkspace::cancelThumbnailRendering()
{
    ++m_thumbnailGeneration;
    m_thumbnailDocumentPath.clear();
    m_thumbnailQueue.clear();
    m_queuedThumbnails.clear();
    m_loadedThumbnails.clear();
    if (m_thumbnailTimer != nullptr) {
        m_thumbnailTimer->stop();
    }
}

void DocumentWorkspace::prioritizeThumbnailQueue(int page)
{
    if (m_thumbnailQueue.size() < 2) {
        return;
    }
    // Nearest pages first: a quick page change renders what is on screen
    // before the prefetched neighbours.
    std::stable_sort(m_thumbnailQueue.begin(), m_thumbnailQueue.end(),
                     [page](int left, int right) {
                         return qAbs(left - page) < qAbs(right - page);
                     });
}

void DocumentWorkspace::updateThumbnailRange()
{
    if (m_thumbnailList == nullptr) {
        return;
    }
    const int count = m_thumbnailList->count();
    if (count == 0) {
        return;
    }

    const int viewportHeight = m_thumbnailList->viewport()->height();
    const QModelIndex top = m_thumbnailList->indexAt(QPoint(4, 2));
    const QModelIndex bottom = m_thumbnailList->indexAt(
        QPoint(4, qMax(2, viewportHeight - 2)));

    int first = 0;
    int last = 0;
    if (!top.isValid() && !bottom.isValid()) {
        // The list has not been laid out yet; do not mistake that for "all
        // pages are visible".
        last = qMin(count - 1, kThumbnailFallbackPages - 1);
    } else {
        first = top.isValid() ? top.row() : 0;
        last = bottom.isValid() ? bottom.row() : count - 1;
        if (last < first) {
            last = first;
        }
    }

    const int requestFirst = qMax(0, first - kThumbnailPrefetch);
    const int requestLast = qMin(count - 1, last + kThumbnailPrefetch);
    for (int page = requestFirst; page <= requestLast; ++page) {
        ensureThumbnail(page);
    }

    const int keepFirst = qMax(0, first - kThumbnailRetentionMargin);
    const int keepLast = qMin(count - 1, last + kThumbnailRetentionMargin);
    QVector<int> release;
    for (const int page : m_loadedThumbnails) {
        if (page < keepFirst || page > keepLast) {
            release.append(page);
        }
    }
    for (const int page : release) {
        if (QListWidgetItem *item = m_thumbnailList->item(page)) {
            item->setIcon(QIcon());
        }
        m_loadedThumbnails.remove(page);
    }

    // Drop queued renders that scrolled away: a fast scroll must not leave a
    // long tail of offscreen pages to render (and evict the visible ones).
    if (!m_thumbnailQueue.isEmpty()) {
        QList<int> kept;
        kept.reserve(m_thumbnailQueue.size());
        for (const int page : m_thumbnailQueue) {
            if (page >= keepFirst && page <= keepLast) {
                kept.append(page);
            } else {
                m_queuedThumbnails.remove(page);
            }
        }
        m_thumbnailQueue = kept;
    }
    const int anchor = m_thumbnailList->currentRow();
    prioritizeThumbnailQueue(anchor >= 0 ? anchor : first);
    updateThumbnailCacheStatus();
}

void DocumentWorkspace::ensureThumbnail(int page)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (!isPdf() || m_pdfDocument == nullptr || m_thumbnailCache == nullptr
        || m_thumbnailList == nullptr || m_thumbnailDocumentPath.isEmpty()) {
        return;
    }
    if (page < 0 || page >= m_thumbnailList->count() || m_loadedThumbnails.contains(page)
        || m_queuedThumbnails.contains(page)) {
        return;
    }
    const QSizeF pointSize = m_pdfDocument->pagePointSize(page);
    if (pointSize.isEmpty()) {
        return;
    }
    const QSize target = thumbnailTargetSize(pointSize);
    const QString key = thumbnailCacheKey(m_thumbnailDocumentPath, page, target);
    if (m_thumbnailCache->contains(key)) {
        if (const std::optional<QImage> cached = m_thumbnailCache->get(key)) {
            applyThumbnailIcon(page, *cached);
        }
    } else {
        enqueueThumbnail(page);
    }
#else
    Q_UNUSED(page)
#endif
}

void DocumentWorkspace::enqueueThumbnail(int page)
{
    if (m_queuedThumbnails.contains(page)) {
        return;
    }
    m_queuedThumbnails.insert(page);
    m_thumbnailQueue.append(page);
    if (m_thumbnailTimer != nullptr && !m_thumbnailTimer->isActive()) {
        m_thumbnailTimer->start();
    }
}

void DocumentWorkspace::applyThumbnailIcon(int page, const QImage &image)
{
    if (m_thumbnailList == nullptr || image.isNull() || page < 0
        || page >= m_thumbnailPageCount) {
        return;
    }
    QListWidgetItem *item = m_thumbnailList->item(page);
    if (item == nullptr) {
        return;
    }
    item->setIcon(QIcon(QPixmap::fromImage(image)));
    m_loadedThumbnails.insert(page);
    m_queuedThumbnails.remove(page);
}

void DocumentWorkspace::updateThumbnailCacheStatus()
{
    if (m_thumbnailCacheStatus == nullptr) {
        return;
    }
    if (!m_hasDocument || !isPdf() || m_thumbnailCache == nullptr) {
        m_thumbnailCacheStatus->clear();
        m_thumbnailCacheStatus->setToolTip(QString());
        return;
    }
    const PageCacheStats stats = m_thumbnailCache->statistics();
    // PageCache enforces the budget on every insertion; this keeps a future
    // regression visible in debug builds instead of silently growing memory.
    Q_ASSERT(stats.budgetBytes == 0 || stats.bytes <= stats.budgetBytes);
    const double usedMb = static_cast<double>(stats.bytes) / (1024.0 * 1024.0);
    const double budgetMb = static_cast<double>(stats.budgetBytes) / (1024.0 * 1024.0);
    m_thumbnailCacheStatus->setText(
        QStringLiteral("Thumbs %1 hit \u00b7 %2 miss \u00b7 %3 evicted \u00b7 %4/%5 MB")
            .arg(stats.hits)
            .arg(stats.misses)
            .arg(stats.evictions)
            .arg(QString::number(usedMb, 'f', 1))
            .arg(QString::number(budgetMb, 'f', 0)));
    m_thumbnailCacheStatus->setToolTip(
        QStringLiteral("Thumbnail cache (LRU, %1 MB budget): %2 hits, %3 misses, "
                       "%4 evictions, %5 rejection(s). %6 MB in use across %7 "
                       "thumbnail(s). Icons are retained only within %8 rows of the "
                       "visible range; full-page images are cached separately by "
                       "the PDF viewer and released when the document is detached.")
            .arg(QString::number(budgetMb, 'f', 0))
            .arg(stats.hits)
            .arg(stats.misses)
            .arg(stats.evictions)
            .arg(stats.rejections)
            .arg(QString::number(usedMb, 'f', 1))
            .arg(stats.entries)
            .arg(kThumbnailRetentionMargin));
}

void DocumentWorkspace::renderNextThumbnail()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    if (!isPdf() || m_pdfDocument == nullptr || m_thumbnailCache == nullptr
        || m_thumbnailQueue.isEmpty() || m_thumbnailDocumentPath.isEmpty()) {
        return;
    }
    const int generation = m_thumbnailGeneration;
    const QString documentPath = m_thumbnailDocumentPath;
    const int page = m_thumbnailQueue.takeFirst();
    m_queuedThumbnails.remove(page);
    if (page >= 0 && page < m_thumbnailPageCount) {
        const QSizeF pointSize = m_pdfDocument->pagePointSize(page);
        if (!pointSize.isEmpty()) {
            const QSize target = thumbnailTargetSize(pointSize);
            const QString key = thumbnailCacheKey(documentPath, page, target);
            const QImage image = m_pdfDocument->render(page, target);
            // A document switch or a new retention window may have happened
            // while the page was rendering; never let that result reach the
            // new document's list or cache.
            if (!image.isNull() && generation == m_thumbnailGeneration
                && documentPath == m_thumbnailDocumentPath) {
                m_thumbnailCache->insert(key, image);
                applyThumbnailIcon(page, image);
            }
        }
    }
    updateThumbnailCacheStatus();
    // One page per event-loop turn keeps the window responsive while a long
    // visible range fills in.
    if (!m_thumbnailQueue.isEmpty()) {
        m_thumbnailTimer->start();
    }
#else
    m_thumbnailQueue.clear();
    m_queuedThumbnails.clear();
#endif
}

void DocumentWorkspace::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateThumbnailRange();
}

void DocumentWorkspace::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateThumbnailRange();
}

void DocumentWorkspace::printDocument()
{
#ifndef AVERUNIE_HAVE_PRINTSUPPORT
    QMessageBox::information(this, QStringLiteral("Print"),
                             QStringLiteral("Printing is unavailable in this build."));
#else
    if (!m_hasDocument) {
        QMessageBox::information(this, QStringLiteral("Print"),
                                 QStringLiteral("Open a document first."));
        return;
    }

    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle(QStringLiteral("Print document"));
    if (!isPdf()) {
        // The pipeline lays out text as one flowing document; page ranges are
        // only honored for PDF input, so do not pretend otherwise.
        dialog.setOption(QAbstractPrintDialog::PrintPageRange, false);
    }
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    PrintOptions options;
    options.pageRanges = printer.pageRanges().toString();
    if (options.pageRanges.isEmpty() && printer.fromPage() > 0
        && printer.toPage() >= printer.fromPage()) {
        options.pageRanges = QStringLiteral("%1-%2")
                                 .arg(printer.fromPage())
                                 .arg(printer.toPage());
    }
    PrintPipeline pipeline(options);

    if (isPdf()) {
#ifdef AVERUNIE_HAVE_QT_PDF
        const auto parsed = PrintPipeline::parsePageRanges(
            options.pageRanges, m_pdfDocument->pageCount());
        if (!parsed) {
            QMessageBox::warning(
                this, QStringLiteral("Print"),
                QStringLiteral("The page range is not valid: %1").arg(parsed.error().toString()));
            return;
        }
        const PrintJobOutcome outcome = runPrintJobWithProgress(
            this, QStringLiteral("Printing"),
            [this, &printer, &pipeline](std::stop_token token) {
                return pipeline.printPdf(viewPath(), printer, token);
            });
        if (!outcome.result) {
            if (outcome.cancelled) {
                QMessageBox::information(this, QStringLiteral("Print"),
                                         QStringLiteral("The print job was cancelled."));
            } else {
                QMessageBox::critical(
                    this, QStringLiteral("Printing failed"),
                    outcome.result.error().message
                        + (outcome.result.error().detail.isEmpty()
                               ? QString()
                               : QStringLiteral("\n\n") + outcome.result.error().detail));
            }
        }
#endif
        return;
    }

    const std::unique_ptr<QTextDocument> layout(m_textView->document()->clone());
    const PrintJobOutcome outcome = runPrintJobWithProgress(
        this, QStringLiteral("Printing"),
        [&printer, &pipeline, &layout](std::stop_token token) {
            return pipeline.printText(*layout, printer, token);
        });
    if (!outcome.result) {
        if (outcome.cancelled) {
            QMessageBox::information(this, QStringLiteral("Print"),
                                     QStringLiteral("The print job was cancelled."));
        } else {
            QMessageBox::critical(
                this, QStringLiteral("Printing failed"),
                outcome.result.error().message
                    + (outcome.result.error().detail.isEmpty()
                           ? QString()
                           : QStringLiteral("\n\n") + outcome.result.error().detail));
        }
    }
#endif
}

} // namespace averunie

#ifdef AVERUNIE_HAVE_QT_PDF
// The shared CMake source list is maintained outside this change, so the
// spread view's translation unit is compiled as part of this one.
#endif
