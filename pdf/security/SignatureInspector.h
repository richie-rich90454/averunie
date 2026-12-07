#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"

namespace averunie {

/// One signature field found in a PDF.
///
/// Only what the file structure exposes is recorded. Certificate trust and
/// cryptographic validity are not checked here.
struct PdfSignatureField
{
    QString fullyQualifiedName;
    int pageIndex = -1;
    bool signatureDictionaryPresent = false;
    QString signerName;
    QString reason;
    /// The raw /M signing time, as stored.
    QString signingTime;
    QString filter;
    QString subFilter;
    bool byteRangePresent = false;
    /// True when /ByteRange spans the whole file, which suggests the signature
    /// was applied to the final revision rather than to an earlier one.
    bool coversWholeDocument = false;

    [[nodiscard]] QString summaryLine() const;
};

/// The result of inspecting a PDF's signatures.
struct PdfSignatureInspection
{
    QString path;
    bool opened = false;
    bool inspectedWithQpdf = false;
    /// Whether signature fields were looked for.
    bool checked = false;
    QVector<PdfSignatureField> signatures;
    QStringList notes;

    [[nodiscard]] bool isSigned() const;
    [[nodiscard]] int signedFieldCount() const;
    /// The warning to show before any modification; empty when unsigned.
    [[nodiscard]] QString modificationWarning() const;
    [[nodiscard]] QString summary() const;
};

struct PdfSignatureInspectionRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

/// Whether a /ByteRange entry spans the whole file.
///
/// The entry is four integers: start and length of the first range, then start
/// and length of the second. The signed bytes exclude the /Contents hole
/// between them.
[[nodiscard]] bool byteRangeCoversWholeFile(const QVector<qint64> &byteRange, qint64 fileSize);

/// The warning shown before modifying a signed PDF.
///
/// It deliberately does not claim the signature was verified: Averunie can see
/// the signature structures but has no certificate trust or signature
/// validation subsystem.
[[nodiscard]] QString signedPdfModificationWarning(int signatureCount = 1);

/// Detects signature fields and signed documents through qpdf.
///
/// Without qpdf every inspection fails with ExternalToolUnavailable.
class SignatureInspector
{
public:
    SignatureInspector() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<PdfSignatureInspection> inspect(
        const PdfSignatureInspectionRequest &request);
};

} // namespace averunie
