#pragma once

#include <QString>
#include <QStringList>

#include <optional>

#include "core/errors/Result.h"
#include "pdf/metadata/PdfMetadataEditor.h"

namespace averunie {

enum class PdfEncryptionState
{
    Unknown,
    NotEncrypted,
    Encrypted
};

[[nodiscard]] inline QString pdfEncryptionStateName(PdfEncryptionState state)
{
    switch (state) {
    case PdfEncryptionState::Unknown:
        return QStringLiteral("Unknown");
    case PdfEncryptionState::NotEncrypted:
        return QStringLiteral("Not encrypted");
    case PdfEncryptionState::Encrypted:
        return QStringLiteral("Encrypted");
    }
    return QStringLiteral("Unknown");
}

/// A structured view of what a PDF exposes.
///
/// The `checked` flags distinguish "checked and absent" from "the backend
/// cannot tell". Qt PDF alone cannot report encryption, XMP, or attachments,
/// so those stay unchecked instead of being reported as absent.
struct PdfMetadataInspection
{
    QString path;
    bool opened = false;
    bool inspectedWithQpdf = false;
    PdfEncryptionState encryption = PdfEncryptionState::Unknown;
    bool passwordSupplied = false;
    /// -1 when no backend could report it.
    int pageCount = -1;

    PdfInfoMetadata info;

    bool xmpChecked = false;
    bool xmpPresent = false;
    std::optional<QString> xmp;

    bool attachmentsChecked = false;
    bool attachmentsPresent = false;
    QStringList embeddedFileNames;

    /// What could not be inspected, in plain language.
    QStringList notes;

    [[nodiscard]] bool isEncrypted() const { return encryption == PdfEncryptionState::Encrypted; }
    [[nodiscard]] QString summary() const;
};

struct PdfInspectionRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;
    /// Read the XMP packet itself, not just whether it exists.
    bool includeXmp = true;

    [[nodiscard]] Status validate() const;
};

/// Inspects PDF metadata with qpdf when it is available and falls back to what
/// Qt PDF can report otherwise.
class PdfMetadataInspector
{
public:
    PdfMetadataInspector() = default;

    [[nodiscard]] static bool isQpdfAvailable();
    [[nodiscard]] static bool isQtPdfAvailable();

    [[nodiscard]] static Result<PdfMetadataInspection> inspect(const PdfInspectionRequest &request);
};

} // namespace averunie
