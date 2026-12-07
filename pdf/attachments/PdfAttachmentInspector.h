#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

#include "core/errors/Result.h"

namespace averunie {

/// The broad families Averunie can tell apart. Anything else stays Unknown.
enum class AttachmentKind
{
    Unknown,
    Document,
    Image,
    Audio,
    Video,
    Archive,
    Executable,
    Script,
    Other
};

/// Classify an embedded file by its file name and, when the PDF records one,
/// its MIME type. Executable and script extensions win over a benign MIME type.
[[nodiscard]] AttachmentKind classifyAttachment(const QString &name, const QString &mimeType = {});
[[nodiscard]] QString attachmentKindName(AttachmentKind kind);
/// True for executables and scripts: the kinds that need an explicit warning.
[[nodiscard]] bool isExecutableAttachment(const QString &name, const QString &mimeType = {});

/// Whether a stored attachment name can be used as a single file name.
///
/// Rejects empty names, path separators, drive or stream colons, dot names,
/// control characters and Windows device names, so extraction can never escape
/// the chosen directory.
[[nodiscard]] bool isSafeAttachmentFileName(const QString &name);

/// Hard limit on one extracted attachment. Larger files are refused instead of
/// being written to disk.
inline constexpr qint64 kMaxAttachmentExtractBytes = 256LL * 1024 * 1024;

/// One embedded file as discovered in a PDF.
struct PdfAttachment
{
    QString name;
    QString description;
    /// Uncompressed size in bytes, or -1 when the file does not record it.
    qint64 size = -1;
    QString mimeType;
    /// Raw PDF date strings, as stored, for example "D:20240131120000+01'00'".
    QString creationDate;
    QString modificationDate;
    /// True when the file is part of the document's portfolio collection.
    bool portfolioItem = false;

    [[nodiscard]] AttachmentKind kind() const { return classifyAttachment(name, mimeType); }
    [[nodiscard]] bool isExecutable() const { return isExecutableAttachment(name, mimeType); }
    [[nodiscard]] QString sizeText() const;
};

/// The result of inspecting a PDF's embedded files.
///
/// The `checked` flag distinguishes "checked and absent" from "the backend
/// could not tell". Without qpdf nothing is inspected.
struct PdfAttachmentInspection
{
    QString path;
    bool opened = false;
    bool inspectedWithQpdf = false;
    bool checked = false;
    /// True when the document carries a /Collection dictionary.
    bool isPortfolio = false;
    QVector<PdfAttachment> attachments;
    QStringList notes;

    [[nodiscard]] bool hasAttachments() const { return !attachments.isEmpty(); }
    [[nodiscard]] int count() const { return static_cast<int>(attachments.size()); }
    [[nodiscard]] QString summary() const;
};

struct PdfAttachmentInspectionRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

struct PdfAttachmentExtractionRequest
{
    QString pdfPath;
    /// The stored name of the attachment, exactly as listed.
    QString attachmentName;
    /// An existing directory the user chose.
    QString destinationDirectory;
    QString password;
    /// Per-extraction size limit.
    qint64 maxBytes = kMaxAttachmentExtractBytes;

    [[nodiscard]] Status validate() const;
};

/// Lists and extracts PDF embedded files through qpdf.
///
/// Extraction writes to a user-chosen directory and never opens or runs the
/// extracted file. Without qpdf every operation fails with
/// ExternalToolUnavailable.
class PdfAttachmentInspector
{
public:
    PdfAttachmentInspector() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<PdfAttachmentInspection> inspect(
        const PdfAttachmentInspectionRequest &request);

    /// Extract one attachment and return the path it was written to. An
    /// existing file is never overwritten.
    [[nodiscard]] static Result<QString> extract(const PdfAttachmentExtractionRequest &request);
};

} // namespace averunie
