#pragma once

#include <QByteArray>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"
#include "pdf/metadata/PdfMetadataEditor.h"
#include "pdf/metadata/PdfMetadataInspector.h"

namespace averunie {

/// How one preservable item fared between two snapshots.
enum class PreservationState
{
    Preserved,
    Changed,
    /// The change is the one the operation asked for, for example the pages a
    /// delete or extract removes. It is reported, but it is not a loss.
    Expected,
    Lost
};

[[nodiscard]] QString preservationStateName(PreservationState state);

/// One comparison result, with the values that produced it.
struct PreservationFinding
{
    /// A stable label such as "Pages", "Outline entries", "Document language"
    /// or "Metadata: Title".
    QString item;
    PreservationState state = PreservationState::Preserved;
    QString before;
    QString after;
    /// Plain-language reason. Always set for Changed, Expected and Lost.
    QString explanation;

    [[nodiscard]] QString summaryLine() const;
};

/// What an operation was allowed to change, so the diff can tell a planned
/// change from an unexplained loss.
///
/// Page operations document their expectation in PdfOperations.h. Annotation
/// writing sets expectAnnotationAdditions and checkPageContent.
struct PreservationExpectation
{
    /// Human-readable operation name, used in explanations and the summary.
    QString operation;
    /// The page count the operation intends to produce, or -1 when the page
    /// count is not expected to change in a known way.
    int expectedPageCount = -1;
    /// Added annotations are classified Expected instead of Changed.
    bool expectAnnotationAdditions = false;
    /// Compare the decoded page content streams as well.
    bool checkPageContent = false;
};

/// Optional extra work for a snapshot.
struct SnapshotOptions
{
    /// Hash each page's decoded content stream, so an unchanged page body can
    /// be proven. Costs one stream decode per page.
    bool includePageContent = false;
};

/// Everything a rewrite should carry over from one PDF.
///
/// Counts and names are recorded, not the full objects: the snapshot is meant
/// to prove preservation, not to be an editable copy of the document. A field
/// left at its default means the backend could not report it.
struct DocumentSnapshot
{
    QString path;
    bool opened = false;
    int pageCount = -1;
    QVector<QSizeF> pageSizes;
    /// SHA-256 of each page's decoded /Contents, or empty when the snapshot was
    /// taken without SnapshotOptions::includePageContent.
    QVector<QByteArray> pageContentHashes;
    int outlineEntryCount = 0;
    int linkAnnotationCount = 0;
    QStringList formFieldNames;
    /// "page N: Subtype" for every non-widget, non-link annotation.
    QStringList annotationKeys;
    QStringList attachmentNames;
    /// The catalog /Lang value, empty when the document declares none.
    QString documentLanguage;
    PdfInfoMetadata metadata;
    /// Fully qualified names of signature fields and signed fields.
    QStringList signatureFieldNames;
    PdfEncryptionState encryption = PdfEncryptionState::Unknown;
    QStringList notes;

    [[nodiscard]] bool hasSignatureFields() const { return !signatureFieldNames.isEmpty(); }
};

/// A display-ready roll-up of a PreservationDiff.
///
/// This is the structured API a UI can render later: counts per state, the
/// items that were lost, and warnings for every unexplained loss.
struct PreservationSummary
{
    bool checked = false;
    QString operation;
    int pagesBefore = -1;
    int pagesAfter = -1;
    int preserved = 0;
    int changed = 0;
    int expected = 0;
    int lost = 0;
    bool pagesExpected = false;
    bool pagesLost = false;
    QStringList lostItems;
    QStringList changedItems;
    /// One line per unexplained loss, plus an entry when nothing was checked.
    QStringList warnings;
    /// One-line headline for a status bar.
    QString headline;
    /// Full display block: headline, every non-preserved finding, warnings.
    QStringList lines;

    [[nodiscard]] bool hasUnexpectedLosses() const { return lost > 0; }
};

/// The classified difference between two snapshots.
struct PreservationDiff
{
    bool checked = false;
    /// The operation name from the expectation, empty for a plain comparison.
    QString operation;
    int pagesBefore = -1;
    int pagesAfter = -1;
    QVector<PreservationFinding> findings;

    [[nodiscard]] bool hasChanges() const;
    [[nodiscard]] bool hasLosses() const;
    [[nodiscard]] bool pagesLost() const;
    [[nodiscard]] bool signaturesLost() const;
    /// True when any finding is Lost, that is, a change the operation did not
    /// ask for.
    [[nodiscard]] bool hasUnexpectedLosses() const;
    [[nodiscard]] int count(PreservationState state) const;
    /// One line per Changed or Lost finding; empty when everything survived.
    [[nodiscard]] QStringList problems() const;
    /// One line per Lost finding (and per unchecked comparison).
    [[nodiscard]] QStringList warnings() const;
    [[nodiscard]] PreservationSummary summaryStruct() const;
    [[nodiscard]] QString summary() const;
};

/// Snapshots and compares the structure a PDF rewrite must preserve.
///
/// This is the report-only API: `snapshot` and `compare` never write a file, so
/// a caller can show the preservation report before deciding to rewrite
/// anything. Encryption, signatures, attachments and the outline are read
/// through qpdf; without qpdf every snapshot fails with
/// ExternalToolUnavailable instead of pretending the document is empty.
class DocumentPreservation
{
public:
    DocumentPreservation() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<DocumentSnapshot> snapshot(const QString &path,
                                                           const QString &password = {},
                                                           const SnapshotOptions &options = {});

    /// Classify every item. Items reported by both snapshots as equal are
    /// Preserved; differing values are Changed; values that disappeared are
    /// Lost. Signatures are treated as Lost whenever the document bytes were
    /// rewritten, because a rewrite invalidates the signed byte ranges even if
    /// the field dictionaries survive.
    [[nodiscard]] static PreservationDiff compare(const DocumentSnapshot &before,
                                                  const DocumentSnapshot &after);

    /// Same as compare, but a change the operation asked for is classified
    /// Expected instead of Lost. Only the page count is ever excused: outline,
    /// links, forms, annotations, attachments, language and metadata that
    /// disappear are still reported as Lost.
    [[nodiscard]] static PreservationDiff compare(const DocumentSnapshot &before,
                                                  const DocumentSnapshot &after,
                                                  const PreservationExpectation &expectation);
};

} // namespace averunie
