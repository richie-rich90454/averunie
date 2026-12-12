#include "AccessibilityPage.h"

#include "pdf/accessibility/PdfRemediationWriter.h"
#include "pdf/accessibility/PdfStructureReport.h"
#include "pdf/security/SignatureInspector.h"
#include "processing/accessibility/AccessibilityEngine.h"
#include "processing/accessibility/ContrastAnalyzer.h"
#include "processing/accessibility/RemediationEngine.h"
#include "ui/accessibility/RemediationDialog.h"
#include "ui/components/ContrastReportWidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <atomic>
#include <exception>
#include <limits>
#include <thread>
#include <utility>

namespace averunie {

QVector<ReadingOrderHint> readingOrderHintsFromStructure(
    const PdfStructureReport &report, const Document &document)
{
    QVector<ReadingOrderHint> hints;
    QHash<int, int> hintByPage;

    for (const StructureElement &element : report.tree.elements) {
        const int pageIndex = element.pageIndex;
        if (pageIndex < 0 || pageIndex >= document.pages.size()) {
            continue;
        }
        const Page &page = document.pages[pageIndex];
        int hintIndex = hintByPage.value(pageIndex, -1);

        for (int mcid : element.mcids) {
            if (mcid < 0) {
                continue;
            }
            // A block's reading order is its 1-based content index, so the
            // 0-based MCID identifies the same content item. Blocks without a
            // reading order are not guessed at.
            const Block *match = nullptr;
            for (const Block &block : page.blocks) {
                if (block.readingOrder == mcid + 1) {
                    match = &block;
                    break;
                }
            }
            if (match == nullptr) {
                continue;
            }
            if (hintIndex < 0) {
                hintIndex = hints.size();
                ReadingOrderHint hint;
                hint.pageIndex = pageIndex;
                hints.append(hint);
                hintByPage.insert(pageIndex, hintIndex);
            }
            QVector<ObjectId> &ids = hints[hintIndex].blockIds;
            if (!ids.contains(match->id)) {
                ids.append(match->id);
            }
        }
    }
    return hints;
}

namespace {

QString confidenceText(const Confidence &confidence)
{
    QString level;
    switch (confidence.level) {
    case ConfidenceLevel::Certain:
        level = QStringLiteral("Certain");
        break;
    case ConfidenceLevel::Probable:
        level = QStringLiteral("Probable");
        break;
    case ConfidenceLevel::Uncertain:
        level = QStringLiteral("Uncertain");
        break;
    case ConfidenceLevel::HumanReviewed:
        level = QStringLiteral("Human reviewed");
        break;
    }

    return QStringLiteral("%1% (%2)").arg(qRound(confidence.value * 100.0)).arg(level);
}

QString locationText(const AccessibilityFinding &finding)
{
    if (finding.pageIndex < 0) {
        return QStringLiteral("Document");
    }
    QString location = QStringLiteral("Page %1").arg(finding.pageIndex + 1);
    if (finding.blockId != 0) {
        location += QStringLiteral(" \u00b7 Block %1").arg(finding.blockId);
    }
    return location;
}

QString section(const QString &title, const QString &body)
{
    if (body.trimmed().isEmpty()) {
        return {};
    }
    return QStringLiteral("<p><b>%1</b><br/>%2</p>").arg(title, body.toHtmlEscaped());
}

bool isPdfDocument(const Document &document)
{
    return document.format.compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0
        || document.mimeType.compare(QStringLiteral("application/pdf"), Qt::CaseInsensitive) == 0;
}

QString ensurePdfSuffix(QString path)
{
    path = path.trimmed();
    if (!path.isEmpty() && QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".pdf");
    }
    return path;
}

bool pathsReferToSameFile(const QString &first, const QString &second)
{
    if (first.trimmed().isEmpty() || second.trimmed().isEmpty()) {
        return false;
    }
    const QString left = QFileInfo(first).absoluteFilePath();
    const QString right = QFileInfo(second).absoluteFilePath();
#ifdef Q_OS_WIN
    return left.compare(right, Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

QString defaultOutputPath(const QString &inputPath)
{
    const QFileInfo input(inputPath);
    QString base = input.completeBaseName();
    if (base.isEmpty()) {
        base = QStringLiteral("document");
    }
    return QDir(input.absolutePath()).filePath(base + QStringLiteral("-remediated.pdf"));
}

QString outputPathProblem(const QString &inputPath, const QString &outputPath)
{
    const QString output = outputPath.trimmed();
    if (output.isEmpty()) {
        return QStringLiteral("Choose where to write the remediated PDF.");
    }
    if (pathsReferToSameFile(inputPath, output)) {
        return QStringLiteral(
            "The output must be a different file; the source document is never overwritten.");
    }
    const QFileInfo info(output);
    if (info.isDir()) {
        return QStringLiteral("The output path is a folder. Choose a file name.");
    }
    if (!info.absoluteDir().exists()) {
        return QStringLiteral("The output folder does not exist.");
    }
    return {};
}

QString locationText(int pageIndex)
{
    return pageIndex < 0 ? QStringLiteral("document level")
                         : QStringLiteral("page %1").arg(pageIndex + 1);
}

/// The part of the in-memory remediation set that the PDF writer can carry out,
/// plus a plain reason for every proposal it cannot.
struct PdfWritePlan
{
    PdfRemediationRequest request;
    QStringList written;
    QStringList skipped;
};

bool hasWriteTargets(const PdfRemediationRequest &request)
{
    return !request.title.isEmpty() || !request.language.isEmpty()
        || !request.figureAltTexts.isEmpty() || !request.headingLevels.isEmpty()
        || !request.tableHeaders.isEmpty() || !request.linkDescriptions.isEmpty()
        || !request.readingOrders.isEmpty();
}

PdfWritePlan buildPdfWritePlan(const Document &document,
                               const QVector<AppliedRemediation> &changes)
{
    PdfWritePlan plan;
    plan.request.inputPath = document.sourcePath;

    // A block is mapped to an MCID only when the mapping is verified: from its
    // sourceReference, or from a unique text match against the page's marked
    // content. A block's reading order is never treated as an MCID.
    // shortcut: the PDF is re-read for every plan build; cache by path and
    // modification time if this ever shows up in profiles.
    QHash<int, PageMcidContent> markedPages;
    QString mappingProblem;
    if (const auto read = readPageMcidContent(document.sourcePath, QString())) {
        markedPages = *read;
    } else {
        mappingProblem = read.error().detail.isEmpty() ? read.error().message
                                                       : read.error().detail;
    }
    const BlockMcidMapping mapping = mapBlocksToMcids(document, markedPages);
    const auto skipReasonFor = [&mapping, &mappingProblem](ObjectId blockId) {
        if (!mappingProblem.isEmpty()) {
            return mappingProblem;
        }
        for (const UnmappedBlock &entry : mapping.unmapped) {
            if (entry.blockId == blockId) {
                return entry.reason;
            }
        }
        return QStringLiteral("The block could not be mapped to a marked-content identifier.");
    };

    const auto blockAt = [&document](int pageIndex, ObjectId blockId) -> const Block * {
        if (pageIndex < 0 || pageIndex >= document.pages.size()) {
            return nullptr;
        }
        for (const Block &block : document.pages[pageIndex].blocks) {
            if (block.id == blockId) {
                return &block;
            }
        }
        return nullptr;
    };
    const auto mcidFor = [&mapping](const Block &block) { return mapping.mcidFor(block.id); };

    for (const AppliedRemediation &change : changes) {
        switch (change.kind) {
        case RemediationKind::SetDocumentTitle:
            if (change.after.trimmed().isEmpty()) {
                plan.skipped << QStringLiteral("Title proposal skipped: the new title is empty.");
            } else {
                plan.request.title = change.after.trimmed();
            }
            break;
        case RemediationKind::SetDocumentLanguage:
        case RemediationKind::SetDocumentMetadata:
            if (change.after.trimmed().isEmpty()) {
                plan.skipped << QStringLiteral(
                    "Language proposal skipped: the new language is empty.");
            } else {
                plan.request.language = change.after.trimmed();
            }
            break;
        case RemediationKind::AddImageAltText: {
            const Block *block = blockAt(change.pageIndex, change.blockId);
            if (block == nullptr || mcidFor(*block) < 0) {
                plan.skipped << QStringLiteral("Image description at %1 skipped: %2")
                                    .arg(locationText(change.pageIndex),
                                         block == nullptr
                                             ? QStringLiteral(
                                                   "the image is no longer in the document.")
                                             : skipReasonFor(block->id));
                break;
            }
            if (change.after.trimmed().isEmpty()) {
                plan.skipped << QStringLiteral(
                    "Image description at %1 skipped: the description is empty.")
                    .arg(locationText(change.pageIndex));
                break;
            }
            FigureAltTextRemediation remediation;
            remediation.pageIndex = change.pageIndex;
            remediation.mcid = mcidFor(*block);
            remediation.altText = change.after.trimmed();
            plan.request.figureAltTexts.append(remediation);
            plan.written << QStringLiteral("Set the image description on page %1.")
                                .arg(change.pageIndex + 1);
            break;
        }
        case RemediationKind::FixHeadingLevel: {
            const Block *block = blockAt(change.pageIndex, change.blockId);
            bool ok = false;
            const int level = change.after.toInt(&ok);
            if (block == nullptr) {
                plan.skipped << QStringLiteral(
                    "Heading change at %1 skipped: the heading is no longer in the document.")
                    .arg(locationText(change.pageIndex));
                break;
            }
            if (mcidFor(*block) < 0) {
                plan.skipped << QStringLiteral("Heading change at %1 skipped: %2")
                                    .arg(locationText(change.pageIndex), skipReasonFor(block->id));
                break;
            }
            if (!ok || level < 1 || level > 6) {
                plan.skipped << QStringLiteral(
                    "Heading change at %1 skipped: the new heading level is invalid.")
                    .arg(locationText(change.pageIndex));
                break;
            }
            HeadingLevelRemediation remediation;
            remediation.pageIndex = change.pageIndex;
            remediation.mcid = mcidFor(*block);
            remediation.level = level;
            plan.request.headingLevels.append(remediation);
            plan.written << QStringLiteral("Set the heading on page %1 to level %2.")
                                .arg(change.pageIndex + 1)
                                .arg(level);
            break;
        }
        case RemediationKind::MarkTableHeaders: {
            const Block *block = blockAt(change.pageIndex, change.blockId);
            if (block == nullptr || mcidFor(*block) < 0) {
                plan.skipped << QStringLiteral("Table header change at %1 skipped: %2")
                                    .arg(locationText(change.pageIndex),
                                         block == nullptr
                                             ? QStringLiteral(
                                                   "the table is no longer in the document.")
                                             : skipReasonFor(block->id));
                break;
            }
            QVector<int> columns;
            for (const TableCell &cell : block->table.cells) {
                if (cell.row == 0 && !columns.contains(cell.column)) {
                    columns.append(cell.column);
                }
            }
            if (columns.isEmpty()) {
                plan.skipped << QStringLiteral(
                    "Table header change at %1 skipped: the first row has no cells.")
                    .arg(locationText(change.pageIndex));
                break;
            }
            TableHeaderRemediation remediation;
            remediation.pageIndex = change.pageIndex;
            remediation.mcid = mcidFor(*block);
            remediation.headerColumns = columns;
            plan.request.tableHeaders.append(remediation);
            plan.written << QStringLiteral("Mark the first row of the table on page %1 as headers.")
                                .arg(change.pageIndex + 1);
            break;
        }
        case RemediationKind::ImproveLinkDescription: {
            const Block *block = blockAt(change.pageIndex, change.blockId);
            if (block == nullptr || mcidFor(*block) < 0) {
                plan.skipped << QStringLiteral("Link description at %1 skipped: %2")
                                    .arg(locationText(change.pageIndex),
                                         block == nullptr
                                             ? QStringLiteral(
                                                   "the link is no longer in the document.")
                                             : skipReasonFor(block->id));
                break;
            }
            if (change.after.trimmed().isEmpty()) {
                plan.skipped << QStringLiteral(
                    "Link description at %1 skipped: the description is empty.")
                    .arg(locationText(change.pageIndex));
                break;
            }
            LinkDescriptionRemediation remediation;
            remediation.pageIndex = change.pageIndex;
            remediation.mcid = mcidFor(*block);
            remediation.description = change.after.trimmed();
            plan.request.linkDescriptions.append(remediation);
            plan.written << QStringLiteral("Set the link description on page %1.")
                                .arg(change.pageIndex + 1);
            break;
        }
        case RemediationKind::ReorderReadingOrder: {
            if (change.pageIndex < 0 || change.pageIndex >= document.pages.size()) {
                plan.skipped << QStringLiteral(
                    "Reading-order change skipped: the page is no longer in the document.");
                break;
            }
            ReadingOrderRemediation remediation;
            remediation.pageIndex = change.pageIndex;
            const QStringList parts =
                change.after.split(QLatin1Char(','), Qt::SkipEmptyParts);
            for (const QString &part : parts) {
                bool ok = false;
                const qulonglong id = part.toULongLong(&ok);
                if (ok) {
                    remediation.blockOrder.append(id);
                }
            }
            for (const Block &block : document.pages[change.pageIndex].blocks) {
                const int mcid = mcidFor(block);
                if (mcid >= 0) {
                    remediation.blockMcids.insert(block.id, mcid);
                }
            }
            if (remediation.blockOrder.isEmpty()) {
                plan.skipped << QStringLiteral(
                    "Reading-order change at %1 skipped: the new order is empty.")
                                    .arg(locationText(change.pageIndex));
                break;
            }
            plan.request.readingOrders.append(remediation);
            plan.written << QStringLiteral(
                "Reorder the structure tree on page %1 to the page content's reading order.")
                                .arg(change.pageIndex + 1);
            break;
        }
        }
    }

    plan.request.setDisplayDocTitle = !plan.request.title.isEmpty();
    if (!plan.request.title.isEmpty()) {
        plan.written << QStringLiteral("Set the document title to \"%1\".")
                            .arg(plan.request.title);
        plan.written << QStringLiteral(
            "Make readers show the document title instead of the file name.");
    }
    if (!plan.request.language.isEmpty()) {
        plan.written << QStringLiteral("Set the document language to %1.")
                            .arg(plan.request.language);
    }
    return plan;
}

void showTextReport(QWidget *parent, const QString &title, const QString &text)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(680, 520);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(12);

    auto *heading = new QLabel(title, &dialog);
    heading->setObjectName(QStringLiteral("sectionTitle"));
    heading->setWordWrap(true);
    auto *view = new QTextBrowser(&dialog);
    view->setOpenExternalLinks(false);
    view->setFrameShape(QFrame::NoFrame);
    view->setAccessibleName(title);
    view->setPlainText(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    layout->addWidget(heading);
    layout->addWidget(view, 1);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}

void showPdfWriteError(QWidget *parent, const Error &error)
{
    QMessageBox box(QMessageBox::Critical,
                    QStringLiteral("The remediated PDF was not written"), error.message,
                    QMessageBox::Ok, parent);
    if (!error.detail.isEmpty()) {
        box.setInformativeText(error.detail);
    }
    box.exec();
}

/// Writes the PDF on a worker thread while an indeterminate progress dialog
/// keeps the window responsive. The writer exposes no cancellation hook, so no
/// Cancel button is offered rather than showing one that does nothing.
Result<PdfRemediationReport> runPdfWriteWithProgress(QWidget *parent,
                                                     const PdfRemediationRequest &request)
{
    QProgressDialog progress(
        QStringLiteral("Writing the remediated PDF and validating the output\u2026"), QString(), 0,
        0, parent);
    progress.setWindowTitle(QStringLiteral("Writing remediated PDF"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    progress.setCancelButton(nullptr);
    progress.setAccessibleName(QStringLiteral("Writing remediated PDF"));

    std::atomic_bool finished{false};
    Result<PdfRemediationReport> result{std::unexpected(Error{})};
    std::thread worker([&result, &finished, request]() {
        try {
            result = PdfRemediationWriter::write(request);
        } catch (const std::exception &exception) {
            result = fail(ErrorCode::General, QStringLiteral("The PDF write failed"),
                          QString::fromUtf8(exception.what()));
        } catch (...) {
            result = fail(ErrorCode::General, QStringLiteral("The PDF write failed"),
                          QStringLiteral("An unknown error occurred."));
        }
        finished.store(true, std::memory_order_release);
    });

    progress.show();
    while (!finished.load(std::memory_order_acquire)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    }
    worker.join();
    progress.close();
    return result;
}

/// Collects the output path, an optional password, and the signature
/// confirmation before anything is written.
class WriteRemediatedPdfDialog : public QDialog
{
public:
    WriteRemediatedPdfDialog(QString inputPath, const QString &summaryHtml,
                             const QString &signatureWarning, bool confirmSignature,
                             QWidget *parent)
        : QDialog(parent)
        , m_inputPath(std::move(inputPath))
    {
        setWindowTitle(QStringLiteral("Write remediated PDF"));
        resize(720, 600);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 20, 24, 20);
        layout->setSpacing(12);

        auto *title = new QLabel(QStringLiteral("Write remediated PDF"), this);
        title->setObjectName(QStringLiteral("sectionTitle"));
        auto *note = new QLabel(
            QStringLiteral("The input file is never modified. Averunie writes a separate output "
                           "PDF and reopens it to verify the result."),
            this);
        note->setObjectName(QStringLiteral("subtle"));
        note->setWordWrap(true);
        layout->addWidget(title);
        layout->addWidget(note);

        auto *summary = new QTextBrowser(this);
        summary->setOpenExternalLinks(false);
        summary->setFrameShape(QFrame::NoFrame);
        summary->setAccessibleName(QStringLiteral("Planned PDF remediations"));
        summary->setHtml(summaryHtml);
        layout->addWidget(summary, 1);

        auto *form = new QFormLayout();
        form->setSpacing(8);
        m_outputEdit = new QLineEdit(this);
        m_outputEdit->setAccessibleName(QStringLiteral("Output PDF path"));
        m_outputEdit->setText(defaultOutputPath(m_inputPath));
        auto *browseButton = new QPushButton(QStringLiteral("Browse\u2026"), this);
        browseButton->setAccessibleName(QStringLiteral("Choose output PDF path"));
        auto *outputRow = new QHBoxLayout();
        outputRow->addWidget(m_outputEdit, 1);
        outputRow->addWidget(browseButton);
        form->addRow(QStringLiteral("Output PDF"), outputRow);

        m_passwordEdit = new QLineEdit(this);
        m_passwordEdit->setEchoMode(QLineEdit::Password);
        m_passwordEdit->setAccessibleName(QStringLiteral("Document password"));
        m_passwordEdit->setPlaceholderText(QStringLiteral("Only needed for an encrypted PDF"));
        form->addRow(QStringLiteral("Password"), m_passwordEdit);
        layout->addLayout(form);

        if (!signatureWarning.isEmpty()) {
            auto *warning = new QLabel(signatureWarning, this);
            warning->setWordWrap(true);
            warning->setTextFormat(Qt::PlainText);
            layout->addWidget(warning);
        }
        if (confirmSignature) {
            m_signatureConfirm = new QCheckBox(
                QStringLiteral("I understand writing this PDF will invalidate its signature"),
                this);
            m_signatureConfirm->setAccessibleName(
                QStringLiteral("Confirm that writing will invalidate the signature"));
            layout->addWidget(m_signatureConfirm);
        }

        m_status = new QLabel(this);
        m_status->setObjectName(QStringLiteral("subtle"));
        m_status->setWordWrap(true);
        layout->addWidget(m_status);

        auto *buttons = new QDialogButtonBox(this);
        m_writeButton = buttons->addButton(QStringLiteral("Write"), QDialogButtonBox::AcceptRole);
        m_writeButton->setObjectName(QStringLiteral("primaryButton"));
        buttons->addButton(QDialogButtonBox::Cancel);
        layout->addWidget(buttons);

        connect(browseButton, &QPushButton::clicked, this, [this] { browse(); });
        connect(m_outputEdit, &QLineEdit::textChanged, this, [this] { updateState(); });
        connect(buttons, &QDialogButtonBox::accepted, this, &WriteRemediatedPdfDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        if (m_signatureConfirm != nullptr) {
            connect(m_signatureConfirm, &QCheckBox::toggled, this, [this] { updateState(); });
        }
        updateState();
    }

    [[nodiscard]] QString outputPath() const { return ensurePdfSuffix(m_outputEdit->text()); }
    [[nodiscard]] QString password() const { return m_passwordEdit->text(); }
    [[nodiscard]] bool signatureConfirmed() const
    {
        return m_signatureConfirm != nullptr && m_signatureConfirm->isChecked();
    }

protected:
    void accept() override
    {
        m_outputEdit->setText(outputPath());
        if (!outputPathProblem(m_inputPath, m_outputEdit->text()).isEmpty()) {
            updateState();
            return;
        }
        QDialog::accept();
    }

private:
    void browse()
    {
        const QString start =
            outputPath().isEmpty() ? defaultOutputPath(m_inputPath) : outputPath();
        const QString chosen = QFileDialog::getSaveFileName(
            this, QStringLiteral("Write remediated PDF"), start,
            QStringLiteral("PDF files (*.pdf)"));
        if (chosen.isEmpty()) {
            return;
        }
        m_outputEdit->setText(ensurePdfSuffix(chosen));
    }

    void updateState()
    {
        const QString problem = outputPathProblem(m_inputPath, m_outputEdit->text());
        bool ready = problem.isEmpty();
        if (!problem.isEmpty()) {
            m_status->setText(problem);
        } else if (m_signatureConfirm != nullptr && !m_signatureConfirm->isChecked()) {
            ready = false;
            m_status->setText(
                QStringLiteral("Confirm that the signature will be invalidated before writing."));
        } else {
            m_status->setText(
                QStringLiteral("Writes %1").arg(QDir::toNativeSeparators(outputPath())));
        }
        m_writeButton->setEnabled(ready);
    }

    QString m_inputPath;
    QLineEdit *m_outputEdit = nullptr;
    QLineEdit *m_passwordEdit = nullptr;
    QCheckBox *m_signatureConfirm = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_writeButton = nullptr;
};

} // namespace

AccessibilityPage::AccessibilityPage(QWidget *parent) : QWidget(parent)
{
    buildUi();
    clearDocument();
}

void AccessibilityPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(32, 28, 32, 28);
    layout->setSpacing(14);

    auto *title = new QLabel(QStringLiteral("Accessibility"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    auto *subtitle = new QLabel(
        QStringLiteral("Inspect a document against explicit accessibility rules. Findings describe potential problems; they are not a PDF/UA certification."),
        this);
    subtitle->setObjectName(QStringLiteral("subtle"));
    subtitle->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto *headerRow = new QHBoxLayout();
    m_documentLabel = new QLabel(this);
    m_documentLabel->setObjectName(QStringLiteral("sectionTitle"));
    m_recheckButton = new QPushButton(QStringLiteral("Re-check"), this);
    m_recheckButton->setObjectName(QStringLiteral("primaryButton"));
    m_remediateButton = new QPushButton(QStringLiteral("Remediate"), this);
    m_writePdfButton = new QPushButton(QStringLiteral("Write remediated PDF..."), this);
    m_writePdfButton->setAccessibleName(QStringLiteral("Write remediated PDF"));
    m_writePdfButton->setVisible(false);
    headerRow->addWidget(m_documentLabel, 1);
    headerRow->addWidget(m_recheckButton);
    headerRow->addWidget(m_remediateButton);
    headerRow->addWidget(m_writePdfButton);
    layout->addLayout(headerRow);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("subtle"));
    m_summaryLabel->setWordWrap(true);
    layout->addWidget(m_summaryLabel);

    auto *filters = new QHBoxLayout();
    filters->setSpacing(8);
    auto *severityLabel = new QLabel(QStringLiteral("Severity"), this);
    m_severityFilter = new QComboBox(this);
    m_severityFilter->addItem(QStringLiteral("All"), -1);
    const FindingSeverity severities[] = {
        FindingSeverity::Critical,
        FindingSeverity::Serious,
        FindingSeverity::Moderate,
        FindingSeverity::Minor,
        FindingSeverity::Info};
    for (const FindingSeverity severity : severities) {
        m_severityFilter->addItem(findingSeverityName(severity), static_cast<int>(severity));
    }
    auto *statusLabel = new QLabel(QStringLiteral("Status"), this);
    m_statusFilter = new QComboBox(this);
    m_statusFilter->addItem(QStringLiteral("All"), -1);
    const FindingStatus statuses[] = {
        FindingStatus::Failed,
        FindingStatus::NeedsReview,
        FindingStatus::Passed,
        FindingStatus::NotApplicable,
        FindingStatus::NotChecked};
    for (const FindingStatus status : statuses) {
        m_statusFilter->addItem(findingStatusName(status), static_cast<int>(status));
    }
    filters->addWidget(severityLabel);
    filters->addWidget(m_severityFilter);
    filters->addSpacing(12);
    filters->addWidget(statusLabel);
    filters->addWidget(m_statusFilter);
    filters->addStretch(1);
    layout->addLayout(filters);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_findingsList = new QListWidget(splitter);
    m_findingsList->setObjectName(QStringLiteral("findingsList"));
    m_findingsList->setAccessibleName(QStringLiteral("Accessibility findings"));
    m_findingsList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_findingsList->setAlternatingRowColors(true);
    m_findingsList->setWordWrap(true);

    auto *detailPanel = new QWidget(splitter);
    auto *detailLayout = new QVBoxLayout(detailPanel);
    detailLayout->setContentsMargins(12, 0, 0, 0);
    detailLayout->setSpacing(8);
    m_detailView = new QTextBrowser(detailPanel);
    m_detailView->setOpenExternalLinks(false);
    m_detailView->setFrameShape(QFrame::NoFrame);
    m_navigateButton = new QPushButton(QStringLiteral("Go to location"), detailPanel);
    m_navigateButton->setEnabled(false);
    detailLayout->addWidget(m_detailView, 1);
    detailLayout->addWidget(m_navigateButton, 0, Qt::AlignRight);

    splitter->addWidget(m_findingsList);
    splitter->addWidget(detailPanel);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({320, 480});
    layout->addWidget(splitter, 1);

    auto *contrastGroup = new QGroupBox(QStringLiteral("Contrast"), this);
    contrastGroup->setAccessibleName(QStringLiteral("Contrast analysis"));
    contrastGroup->setMaximumHeight(260);
    auto *contrastLayout = new QVBoxLayout(contrastGroup);
    contrastLayout->setSpacing(8);

    auto *contrastHeader = new QHBoxLayout();
    m_contrastSummary = new QLabel(
        QStringLiteral("Measure the contrast of colored text against the page background."),
        contrastGroup);
    m_contrastSummary->setObjectName(QStringLiteral("subtle"));
    m_contrastSummary->setWordWrap(true);
    m_contrastButton = new QPushButton(QStringLiteral("Check contrast"), contrastGroup);
    m_contrastButton->setAccessibleName(QStringLiteral("Check text contrast"));
    m_contrastButton->setAccessibleDescription(
        QStringLiteral("Runs the WCAG contrast analysis on the current document."));
    contrastHeader->addWidget(m_contrastSummary, 1);
    contrastHeader->addWidget(m_contrastButton);
    contrastLayout->addLayout(contrastHeader);

    auto *contrastBody = new QHBoxLayout();
    contrastBody->setSpacing(12);
    m_contrastList = new QListWidget(contrastGroup);
    m_contrastList->setAccessibleName(QStringLiteral("Contrast findings"));
    m_contrastList->setAccessibleDescription(QStringLiteral(
        "Contrast results for the current document. Press Enter on a finding to go to its location."));
    m_contrastList->setAlternatingRowColors(true);
    m_contrastList->setWordWrap(true);
    m_contrastList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_contrastReport = new ContrastReportWidget(contrastGroup);
    m_contrastReport->setMinimumWidth(300);
    contrastBody->addWidget(m_contrastList, 1);
    contrastBody->addWidget(m_contrastReport, 1);
    contrastLayout->addLayout(contrastBody);
    layout->addWidget(contrastGroup);

    connect(m_recheckButton, &QPushButton::clicked, this, &AccessibilityPage::runCheck);
    connect(m_remediateButton, &QPushButton::clicked, this, &AccessibilityPage::openRemediation);
    connect(m_writePdfButton, &QPushButton::clicked, this, &AccessibilityPage::writeRemediatedPdf);
    connect(m_severityFilter, &QComboBox::currentIndexChanged, this, &AccessibilityPage::refreshFindings);
    connect(m_statusFilter, &QComboBox::currentIndexChanged, this, &AccessibilityPage::refreshFindings);
    connect(m_findingsList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) {
            clearDetail();
            return;
        }
        showFinding(m_findingsList->item(row)->data(Qt::UserRole).toInt());
    });
    connect(m_findingsList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            navigateToFinding(item->data(Qt::UserRole).toInt());
        }
    });
    connect(m_navigateButton, &QPushButton::clicked, this, [this]() {
        navigateToFinding(m_shownFinding);
    });

    connect(m_contrastButton, &QPushButton::clicked, this, &AccessibilityPage::runContrastCheck);
    connect(m_contrastList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) {
            m_contrastReport->clear();
            return;
        }
        showContrastFinding(m_contrastList->item(row)->data(Qt::UserRole).toInt());
    });
    connect(m_contrastList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            navigateToContrastFinding(item->data(Qt::UserRole).toInt());
        }
    });
    connect(m_contrastList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (item != nullptr) {
            navigateToContrastFinding(item->data(Qt::UserRole).toInt());
        }
    });
}

void AccessibilityPage::setDocument(const Document &document)
{
    m_document = document;
    m_hasDocument = true;
    m_appliedChanges.clear();
    m_structureHints.clear();

    QString name = document.displayName;
    if (name.isEmpty()) {
        name = QFileInfo(document.sourcePath).fileName();
    }
    m_documentLabel->setText(name.isEmpty() ? QStringLiteral("Untitled document") : name);
    m_recheckButton->setEnabled(true);
    m_remediateButton->setEnabled(true);
    m_severityFilter->setEnabled(true);
    m_statusFilter->setEnabled(true);
    m_contrastButton->setEnabled(true);
    updateWriteButton();
    runCheck();
    runContrastCheck();
}

void AccessibilityPage::clearDocument()
{
    m_document = {};
    m_hasDocument = false;
    m_findings.clear();
    m_contrastFindings.clear();
    m_appliedChanges.clear();
    m_structureHints.clear();
    m_documentLabel->setText(QStringLiteral("No document open"));
    m_recheckButton->setEnabled(false);
    m_remediateButton->setEnabled(false);
    m_severityFilter->setEnabled(false);
    m_statusFilter->setEnabled(false);
    m_contrastButton->setEnabled(false);
    m_findingsList->clear();
    m_contrastList->clear();
    m_contrastReport->clear();
    m_contrastSummary->setText(
        QStringLiteral("Open a document to measure the contrast of its text."));
    clearDetail();
    updateWriteButton();
    refreshSummary();
}

void AccessibilityPage::setStructureHints(const QVector<ReadingOrderHint> &hints)
{
    m_structureHints = hints;
    if (m_hasDocument) {
        runCheck();
    }
}

void AccessibilityPage::runCheck()
{
    if (!m_hasDocument) {
        return;
    }
    const AccessibilityEngine engine;
    m_findings = engine.evaluate(m_document, m_structureHints);
    m_shownFinding = -1;
    refreshFindings();
    refreshSummary();
}

void AccessibilityPage::runContrastCheck()
{
    m_contrastFindings.clear();
    m_contrastList->clear();
    m_contrastReport->clear();

    if (!m_hasDocument) {
        m_contrastSummary->setText(
            QStringLiteral("Open a document to measure the contrast of its text."));
        return;
    }

    const ContrastAnalyzer analyzer;
    m_contrastFindings = analyzer.analyzeDocument(m_document);

    int problems = 0;
    for (int index = 0; index < m_contrastFindings.size(); ++index) {
        const AccessibilityFinding &finding = m_contrastFindings[index];
        if (finding.status == FindingStatus::Failed
            || finding.status == FindingStatus::NeedsReview) {
            ++problems;
        }
        auto *item = new QListWidgetItem(m_contrastList);
        item->setText(QStringLiteral("%1  \u00b7  %2\n%3")
                          .arg(findingStatusName(finding.status), locationText(finding),
                               finding.evidence));
        item->setData(Qt::UserRole, index);
        item->setToolTip(finding.description);
    }

    const QString plural = m_contrastFindings.size() == 1 ? QString() : QStringLiteral("s");
    m_contrastSummary->setText(
        problems == 0
            ? QStringLiteral("%1 contrast finding%2; none need attention.")
                  .arg(m_contrastFindings.size())
                  .arg(plural)
            : QStringLiteral("%1 contrast finding%2; %3 failed or need review.")
                  .arg(m_contrastFindings.size())
                  .arg(plural)
                  .arg(problems));

    if (m_contrastList->count() > 0) {
        m_contrastList->setCurrentRow(0);
    }
}

void AccessibilityPage::showContrastFinding(int findingIndex)
{
    m_contrastReport->clear();
    if (findingIndex < 0 || findingIndex >= m_contrastFindings.size()) {
        return;
    }

    const AccessibilityFinding &finding = m_contrastFindings[findingIndex];
    if (finding.pageIndex < 0 || finding.pageIndex >= m_document.pages.size()
        || finding.blockId == 0) {
        return;
    }

    for (const Block &block : m_document.pages[finding.pageIndex].blocks) {
        if (block.id != finding.blockId) {
            continue;
        }
        const TextSpan *worst = nullptr;
        double worstRatio = std::numeric_limits<double>::max();
        for (const TextSpan &span : block.spans) {
            if (!span.color.isValid()) {
                continue;
            }
            const double ratio = ContrastAnalyzer::contrastRatio(span.color, QColor(Qt::white));
            if (worst == nullptr || ratio < worstRatio) {
                worst = &span;
                worstRatio = ratio;
            }
        }
        if (worst != nullptr) {
            const ContrastAnalyzer analyzer;
            m_contrastReport->setResult(analyzer.evaluate(
                worst->color, QColor(Qt::white), worst->fontSize, worst->bold));
        }
        return;
    }
}

void AccessibilityPage::navigateToContrastFinding(int findingIndex)
{
    if (findingIndex < 0 || findingIndex >= m_contrastFindings.size()) {
        return;
    }
    const AccessibilityFinding &finding = m_contrastFindings[findingIndex];
    if (finding.pageIndex < 0) {
        return;
    }
    emit navigateToLocation(finding.pageIndex, static_cast<quint64>(finding.blockId));
}

void AccessibilityPage::openRemediation()
{
    if (!m_hasDocument) {
        return;
    }
    const RemediationEngine engine;
    const QVector<RemediationProposal> proposals = engine.buildProposals(m_document, m_findings);
    if (proposals.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("No automatic remediation"),
            QStringLiteral("None of the current findings can be remediated automatically. "
                           "Findings that need human review must be fixed in the source document."));
        return;
    }
    auto *dialog = new RemediationDialog(m_document, proposals, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &RemediationDialog::applied, this, [this, dialog](const Document &document) {
        m_document = document;
        m_appliedChanges += dialog->undoLog();
        updateWriteButton();
        runCheck();
    });
    dialog->open();
}

void AccessibilityPage::updateWriteButton()
{
    if (m_writePdfButton == nullptr) {
        return;
    }

    const bool pdf = m_hasDocument && isPdfDocument(m_document);
    const bool offer = pdf && !m_appliedChanges.isEmpty();
    m_writePdfButton->setVisible(offer);
    if (!offer) {
        m_writePdfButton->setEnabled(false);
        m_writePdfButton->setToolTip({});
        m_writePdfButton->setAccessibleDescription({});
        return;
    }

    if (!PdfRemediationWriter::isAvailable()) {
        const QString reason = PdfRemediationWriter::unavailableReason();
        m_writePdfButton->setEnabled(false);
        m_writePdfButton->setToolTip(reason);
        m_writePdfButton->setAccessibleDescription(reason);
        return;
    }
    const PdfWritePlan plan = buildPdfWritePlan(m_document, m_appliedChanges);
    if (!hasWriteTargets(plan.request)) {
        const QString reason =
            QStringLiteral("None of the applied remediations can be written to a PDF. "
                           "Apply a title, language, structure, or reading-order remediation first.");
        m_writePdfButton->setEnabled(false);
        m_writePdfButton->setToolTip(reason);
        m_writePdfButton->setAccessibleDescription(reason);
        return;
    }

    const QString description = QStringLiteral(
        "Writes the applied remediations to a new PDF. The source document is never modified.");
    m_writePdfButton->setEnabled(true);
    m_writePdfButton->setToolTip(description);
    m_writePdfButton->setAccessibleDescription(description);
}

void AccessibilityPage::writeRemediatedPdf()
{
    if (!m_hasDocument || !isPdfDocument(m_document) || m_appliedChanges.isEmpty()) {
        return;
    }
    if (!PdfRemediationWriter::isAvailable()) {
        QMessageBox::information(this, QStringLiteral("PDF writing is not available"),
                                 PdfRemediationWriter::unavailableReason());
        return;
    }

    PdfWritePlan plan = buildPdfWritePlan(m_document, m_appliedChanges);
    if (!hasWriteTargets(plan.request)) {
        QMessageBox::information(
            this, QStringLiteral("Nothing to write"),
            QStringLiteral("The applied remediations cannot be written to a PDF.\n\n%1")
                .arg(plan.skipped.join(QLatin1Char('\n'))));
        return;
    }

    bool signaturePresent = false;
    QString signatureWarning;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const Result<PdfSignatureInspection> inspection =
        SignatureInspector::inspect({m_document.sourcePath, QString()});
    QApplication::restoreOverrideCursor();
    if (inspection) {
        signaturePresent = inspection->isSigned();
        if (signaturePresent) {
            signatureWarning = inspection->modificationWarning();
            if (signatureWarning.isEmpty()) {
                signatureWarning = signedPdfModificationWarning(inspection->signedFieldCount());
            }
        }
    } else {
        signatureWarning =
            QStringLiteral("Averunie could not check the document for signatures: %1 "
                           "If the document is signed, the write will be refused.")
                .arg(inspection.error().toString());
    }

    QString summary = QStringLiteral("<p><b>Will be written</b></p><ul>");
    for (const QString &line : std::as_const(plan.written)) {
        summary += QStringLiteral("<li>%1</li>").arg(line.toHtmlEscaped());
    }
    summary += QStringLiteral("</ul>");
    if (!plan.skipped.isEmpty()) {
        summary += QStringLiteral("<p><b>Will be skipped</b></p><ul>");
        for (const QString &line : std::as_const(plan.skipped)) {
            summary += QStringLiteral("<li>%1</li>").arg(line.toHtmlEscaped());
        }
        summary += QStringLiteral("</ul>");
    }
    summary += QStringLiteral("<p>Input: %1<br/>The output is written to a separate file.</p>")
                    .arg(QDir::toNativeSeparators(m_document.sourcePath).toHtmlEscaped());

    WriteRemediatedPdfDialog dialog(m_document.sourcePath, summary, signatureWarning,
                                   signaturePresent, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    plan.request.outputPath = dialog.outputPath();
    plan.request.password = dialog.password();
    plan.request.allowSignatureInvalidation = signaturePresent && dialog.signatureConfirmed();

    const Result<PdfRemediationReport> result = runPdfWriteWithProgress(this, plan.request);
    if (!result) {
        showPdfWriteError(this, result.error());
        return;
    }

    const PdfRemediationReport &report = *result;
    QStringList lines;
    lines << QStringLiteral("The remediated PDF was written.");
    lines << QString();
    lines << report.summary();
    if (!plan.skipped.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("In-memory proposals that were not written:");
        lines << plan.skipped;
    }
    lines << QString();
    lines << (report.outputReopened
                  ? QStringLiteral("Output validation: the written PDF was reopened and its "
                                   "values read back.")
                  : QStringLiteral("Output validation: not performed."));
    showTextReport(this, QStringLiteral("Remediated PDF written"), lines.join(QLatin1Char('\n')));
}

void AccessibilityPage::refreshSummary()
{
    if (!m_hasDocument) {
        m_summaryLabel->setText(QStringLiteral("Open a document to inspect its accessibility."));
        return;
    }

    int failed = 0;
    int needsReview = 0;
    int passed = 0;
    int notApplicable = 0;
    int notChecked = 0;
    for (const AccessibilityFinding &finding : m_findings) {
        switch (finding.status) {
        case FindingStatus::Failed:
            ++failed;
            break;
        case FindingStatus::NeedsReview:
            ++needsReview;
            break;
        case FindingStatus::Passed:
            ++passed;
            break;
        case FindingStatus::NotApplicable:
            ++notApplicable;
            break;
        case FindingStatus::NotChecked:
            ++notChecked;
            break;
        }
    }

    m_summaryLabel->setText(
        QStringLiteral("%1 page%2  \u00b7  %3 finding%4: %5 failed, %6 need review, %7 passed, %8 not applicable, %9 not checked")
            .arg(m_document.pageCount())
            .arg(m_document.pageCount() == 1 ? QString() : QStringLiteral("s"))
            .arg(m_findings.size())
            .arg(m_findings.size() == 1 ? QString() : QStringLiteral("s"))
            .arg(failed)
            .arg(needsReview)
            .arg(passed)
            .arg(notApplicable)
            .arg(notChecked));
}

void AccessibilityPage::refreshFindings()
{
    const int previous = m_shownFinding;
    const int severityValue = m_severityFilter->currentData().toInt();
    const int statusValue = m_statusFilter->currentData().toInt();

    m_findingsList->clear();
    for (int index = 0; index < m_findings.size(); ++index) {
        const AccessibilityFinding &finding = m_findings[index];
        if (severityValue >= 0 && static_cast<int>(finding.severity) != severityValue) {
            continue;
        }
        if (statusValue >= 0 && static_cast<int>(finding.status) != statusValue) {
            continue;
        }
        auto *item = new QListWidgetItem(m_findingsList);
        item->setText(QStringLiteral("%1  \u00b7  %2\n%3  \u00b7  %4")
                          .arg(findingStatusName(finding.status),
                               findingSeverityName(finding.severity),
                               finding.title,
                               locationText(finding)));
        item->setData(Qt::UserRole, index);
        item->setToolTip(finding.description);
    }

    if (previous >= 0) {
        for (int row = 0; row < m_findingsList->count(); ++row) {
            if (m_findingsList->item(row)->data(Qt::UserRole).toInt() == previous) {
                m_findingsList->setCurrentRow(row);
                return;
            }
        }
    }
    if (m_findingsList->count() > 0) {
        m_findingsList->setCurrentRow(0);
    } else {
        clearDetail();
    }
}

void AccessibilityPage::showFinding(int findingIndex)
{
    if (findingIndex < 0 || findingIndex >= m_findings.size()) {
        clearDetail();
        return;
    }

    m_shownFinding = findingIndex;
    const AccessibilityFinding &finding = m_findings[findingIndex];
    m_navigateButton->setEnabled(finding.pageIndex >= 0);

    QString html;
    html += QStringLiteral("<p style=\"font-size:15px; font-weight:600;\">%1</p>")
                .arg(finding.title.toHtmlEscaped());
    html += QStringLiteral("<p>%1</p>").arg(finding.description.toHtmlEscaped());
    html += QStringLiteral("<p><b>Rule:</b> %1<br/><b>Severity:</b> %2<br/><b>Status:</b> %3<br/><b>Location:</b> %4<br/><b>Confidence:</b> %5<br/><b>Review:</b> %6</p>")
                .arg(finding.ruleId.toHtmlEscaped(),
                     findingSeverityName(finding.severity),
                     findingStatusName(finding.status),
                     locationText(finding).toHtmlEscaped(),
                     confidenceText(finding.confidence),
                     finding.reviewStatus.toHtmlEscaped());
    html += section(QStringLiteral("Evidence"), finding.evidence);
    html += section(QStringLiteral("Explanation"), finding.explanation);
    html += section(QStringLiteral("Remediation"), finding.remediation);
    m_detailView->setHtml(html);
}

void AccessibilityPage::clearDetail()
{
    m_shownFinding = -1;
    m_navigateButton->setEnabled(false);
    m_detailView->setHtml(
        QStringLiteral("<p>Select a finding to see its evidence, explanation, and remediation.</p>"));
}

void AccessibilityPage::navigateToFinding(int findingIndex)
{
    if (findingIndex < 0 || findingIndex >= m_findings.size()) {
        return;
    }
    const AccessibilityFinding &finding = m_findings[findingIndex];
    if (finding.pageIndex < 0) {
        return;
    }
    emit navigateToLocation(finding.pageIndex, static_cast<quint64>(finding.blockId));
}

} // namespace averunie
