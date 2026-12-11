#pragma once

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
    /// Plain-language reason. Always set for Changed and Lost findings.
    QString explanation;

    [[nodiscard]] QString summaryLine() const;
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

/// The classified difference between two snapshots.
struct PreservationDiff
{
    bool checked = false;
    QVector<PreservationFinding> findings;

    [[nodiscard]] bool hasChanges() const;
    [[nodiscard]] bool hasLosses() const;
    [[nodiscard]] bool pagesLost() const;
    [[nodiscard]] bool signaturesLost() const;
    [[nodiscard]] int count(PreservationState state) const;
    /// One line per Changed or Lost finding; empty when everything survived.
    [[nodiscard]] QStringList problems() const;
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
                                                           const QString &password = {});

    /// Classify every item. Items reported by both snapshots as equal are
    /// Preserved; differing values are Changed; values that disappeared are
    /// Lost. Signatures are treated as Lost whenever the document bytes were
    /// rewritten, because a rewrite invalidates the signed byte ranges even if
    /// the field dictionaries survive.
    [[nodiscard]] static PreservationDiff compare(const DocumentSnapshot &before,
                                                  const DocumentSnapshot &after);
};

} // namespace averunie
