#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <optional>

#include "core/errors/Result.h"

namespace averunie {

/// The standard entries of the PDF information dictionary.
///
/// Dates are kept as raw PDF date strings ("D:YYYYMMDD...") so a round trip
/// preserves the original timezone offset. Use parsedCreationDate() and
/// parsedModificationDate() for a QDateTime view.
struct PdfInfoMetadata
{
    QString title;
    QString author;
    QString subject;
    QString keywords;
    QString creator;
    QString producer;
    QString creationDate;
    QString modificationDate;

    [[nodiscard]] bool isEmpty() const;
    [[nodiscard]] std::optional<QDateTime> parsedCreationDate() const;
    [[nodiscard]] std::optional<QDateTime> parsedModificationDate() const;

    /// Trims every field in place; whitespace-only values become empty.
    void trim();
    [[nodiscard]] PdfInfoMetadata trimmed() const;

    [[nodiscard]] bool operator==(const PdfInfoMetadata &) const = default;
};

/// Parse a PDF date string such as "D:20240101120000+01'00'".
///
/// Partial dates are accepted ("D:2024"), a missing "D:" prefix is tolerated,
/// and "Z" or a missing offset means UTC. Returns an invalid QDateTime when the
/// text cannot be interpreted as a PDF date.
[[nodiscard]] QDateTime parsePdfDate(const QString &text);

/// Format a QDateTime as a PDF date string, keeping its UTC offset.
/// Returns an empty string for an invalid QDateTime.
[[nodiscard]] QString formatPdfDate(const QDateTime &dateTime);

/// The information dictionary entries the editor can write, in display order.
enum class PdfInfoField
{
    Title,
    Author,
    Subject,
    Keywords,
    Creator,
    Producer,
    CreationDate,
    ModificationDate
};

/// The PDF key, for example "/Title" or "/ModDate".
[[nodiscard]] QString pdfInfoFieldKey(PdfInfoField field);
/// The human-readable name, for example "Title".
[[nodiscard]] QString pdfInfoFieldName(PdfInfoField field);
/// The value stored in the metadata struct for this field.
[[nodiscard]] QString pdfInfoFieldValue(const PdfInfoMetadata &metadata, PdfInfoField field);

/// What was read from a PDF: the info dictionary and the XMP packet, if any.
struct PdfMetadataSnapshot
{
    PdfInfoMetadata info;
    /// The raw XMP packet, or nullopt when the document has none.
    std::optional<QString> xmp;

    [[nodiscard]] bool hasXmp() const { return xmp.has_value(); }
};

struct PdfMetadataEditRequest
{
    QString inputPath;
    QString outputPath;
    /// Fields to write. An empty value removes that entry.
    PdfInfoMetadata metadata;
    /// Password for an encrypted input. It is never logged or stored.
    QString password;
    /// Rewrite the XMP packet from the info fields when the document has one.
    bool updateXmp = true;

    [[nodiscard]] Status validate() const;
};

struct PdfMetadataRemovalRequest
{
    QString inputPath;
    QString outputPath;
    QString password;

    [[nodiscard]] Status validate() const;
};

struct PdfMetadataEditReport
{
    QString inputPath;
    QString outputPath;
    bool infoRemoved = false;
    bool xmpRemoved = false;
    bool xmpUpdated = false;
    QStringList appliedFields;
    /// Set by removal: the honest caveat about what remains.
    QString warning;

    [[nodiscard]] QString toPlainText() const;
};

/// The warning shown after metadata removal.
///
/// Removing the information dictionary and XMP does not sanitize a document.
/// Embedded files, annotations, signatures, object-level leftovers, and
/// incremental updates can still carry identifiers.
[[nodiscard]] QString metadataRemovalWarning();

/// Reads and writes PDF metadata through qpdf.
///
/// Every write goes to a separate output path; the input is never modified.
/// Without qpdf every operation fails with ExternalToolUnavailable.
class PdfMetadataEditor
{
public:
    PdfMetadataEditor() = default;

    PdfMetadataEditor(const PdfMetadataEditor &) = delete;
    PdfMetadataEditor &operator=(const PdfMetadataEditor &) = delete;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    /// Read the info dictionary and XMP packet. The password is used only to
    /// open the document.
    [[nodiscard]] Result<PdfMetadataSnapshot> read(const QString &path,
                                                  const QString &password = {}) const;

    [[nodiscard]] Result<PdfMetadataEditReport> edit(const PdfMetadataEditRequest &request) const;

    /// Strip the info dictionary and XMP packet, writing a new file.
    [[nodiscard]] Result<PdfMetadataEditReport> removeMetadata(
        const PdfMetadataRemovalRequest &request) const;
};

} // namespace averunie
