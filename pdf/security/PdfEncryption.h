#pragma once

#include <QString>
#include <QStringList>

#include "core/errors/Result.h"

namespace averunie {

/// The password-based encryption schemes a PDF can use.
///
/// The values mirror the PDF security handler revisions: R2 (RC4 40-bit),
/// R3 (RC4 128-bit), R4 (AES-128 or RC4 128-bit) and R5/R6 (AES-256).
enum class PdfEncryptionAlgorithm
{
    None,
    Rc4_40,
    Rc4_128,
    Aes128,
    Aes256
};

/// Human-readable name, for example "AES-256 (R6)".
[[nodiscard]] QString pdfEncryptionAlgorithmName(PdfEncryptionAlgorithm algorithm);

/// What an encrypted document permits when opened with the user password.
///
/// The owner password always grants everything. These flags are only the
/// restrictions attached to the user password.
struct PdfPermissions
{
    bool print = true;
    /// High-resolution (print-quality) output. Only meaningful when print is on.
    bool printHighQuality = true;
    bool modify = true;
    bool extract = true;
    bool annotate = true;
    bool assemble = true;

    [[nodiscard]] bool operator==(const PdfPermissions &) const = default;
};

struct PdfEncryptRequest
{
    QString inputPath;
    QString outputPath;
    /// Password needed to open the result. It is never logged or stored.
    QString userPassword;
    /// Password that grants full access. It is never logged or stored.
    QString ownerPassword;
    PdfPermissions permissions;

    [[nodiscard]] Status validate() const;
};

struct PdfDecryptRequest
{
    QString inputPath;
    QString outputPath;
    /// Password for the input document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

/// What was done and what was verified afterwards.
///
/// The report never contains a password. `algorithm` is read back from the
/// written file, so it states the scheme qpdf actually selected rather than
/// the one that was requested.
struct PdfEncryptionReport
{
    QString inputPath;
    QString outputPath;
    PdfEncryptionAlgorithm algorithm = PdfEncryptionAlgorithm::None;
    bool encrypted = false;
    bool decrypted = false;
    int inputPageCount = -1;
    int outputPageCount = -1;
    /// The output opens with the password that is supposed to open it.
    bool reopensWithPassword = false;
    /// The output opens with no password at all.
    bool opensWithoutPassword = false;
    /// Effective user-password permissions read back from the output.
    PdfPermissions permissions;
    bool permissionsChecked = false;
    bool textChecked = false;
    bool textMatches = false;
    QStringList notes;

    [[nodiscard]] bool valid() const;
    [[nodiscard]] QString toPlainText() const;
};

/// Creates and removes PDF password protection through qpdf.
///
/// Every operation writes to a separate output; the input is never modified.
/// Protection is never bypassed: a wrong or insufficient password is an error.
/// Without qpdf every operation fails with ExternalToolUnavailable.
class PdfEncryption
{
public:
    PdfEncryption() = default;

    PdfEncryption(const PdfEncryption &) = delete;
    PdfEncryption &operator=(const PdfEncryption &) = delete;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    /// Encrypt the input with a user and an owner password.
    ///
    /// AES-256 (R6) is used, the strongest scheme this qpdf supports. The
    /// output is reopened to verify the password, the permissions, the page
    /// count and, when Qt PDF is available, the text.
    [[nodiscard]] static Result<PdfEncryptionReport> encrypt(const PdfEncryptRequest &request);

    /// Write an unencrypted copy when the password is allowed to.
    ///
    /// The owner password always is. A user password is accepted only when the
    /// document grants modification permission; otherwise the request fails
    /// with PermissionDenied instead of circumventing the restrictions.
    [[nodiscard]] static Result<PdfEncryptionReport> decrypt(const PdfDecryptRequest &request);
};

} // namespace averunie
