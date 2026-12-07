#include "PdfEncryption.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Constants.h>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFWriter.hh>
#endif

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {
namespace {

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

Status validatePaths(const QString &inputPath, const QString &outputPath)
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to process."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the result."));
    }
    if (pathsReferToSameFile(inputPath, outputPath)) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
    }
    return {};
}

QString temporaryPathFor(const QString &outputPath)
{
    return outputPath
        + QStringLiteral(".averunie-%1.tmp")
              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

Status moveIntoPlace(const QString &temporary, const QString &outputPath)
{
    if (QFileInfo::exists(outputPath) && !QFile::remove(outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not replace the existing output"), outputPath);
    }
    if (!QFile::rename(temporary, outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not move the output into place"), outputPath);
    }
    return {};
}

#ifdef AVERUNIE_HAVE_QPDF

/// Owns a password copy and clears it on destruction.
///
/// qpdf copies the bytes it needs, so our copy can be wiped as soon as the
/// call returns. Wiping is best effort: the operating system may have paged the
/// memory elsewhere, and qpdf keeps its own working copies.
class PasswordBytes
{
public:
    explicit PasswordBytes(const QString &text)
        : m_bytes(text.toUtf8())
    {
    }
    ~PasswordBytes() { m_bytes.fill('\0'); }

    PasswordBytes(const PasswordBytes &) = delete;
    PasswordBytes &operator=(const PasswordBytes &) = delete;

    [[nodiscard]] const char *data() const { return m_bytes.constData(); }
    [[nodiscard]] qsizetype size() const { return m_bytes.size(); }

private:
    QByteArray m_bytes;
};

std::unexpected<Error> openError(const QString &password)
{
    if (password.isEmpty()) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The PDF is password protected"),
                    QStringLiteral("Supply the document password to open it."));
    }
    return fail(ErrorCode::PasswordRequired,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may be damaged."));
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    PasswordBytes secret(password);
    pdf.processFile(filename.c_str(), secret.data());
}

PdfEncryptionAlgorithm detectAlgorithm(QPDF &pdf)
{
    int revision = 0;
    int permissions = 0;
    int version = 0;
    QPDF::encryption_method_e streamMethod = QPDF::e_none;
    QPDF::encryption_method_e stringMethod = QPDF::e_none;
    QPDF::encryption_method_e fileMethod = QPDF::e_none;
    if (!pdf.isEncrypted(revision, permissions, version, streamMethod, stringMethod, fileMethod)) {
        return PdfEncryptionAlgorithm::None;
    }
    if (revision <= 2) {
        return PdfEncryptionAlgorithm::Rc4_40;
    }
    if (revision == 3) {
        return PdfEncryptionAlgorithm::Rc4_128;
    }
    if (revision == 4) {
        return streamMethod == QPDF::e_aes ? PdfEncryptionAlgorithm::Aes128
                                          : PdfEncryptionAlgorithm::Rc4_128;
    }
    if (revision == 5 || revision == 6) {
        return PdfEncryptionAlgorithm::Aes256;
    }
    return PdfEncryptionAlgorithm::None;
}

PdfPermissions readPermissions(QPDF &pdf)
{
    PdfPermissions permissions;
    permissions.print = pdf.allowPrintLowRes() || pdf.allowPrintHighRes();
    permissions.printHighQuality = pdf.allowPrintHighRes();
    permissions.modify = pdf.allowModifyOther();
    permissions.extract = pdf.allowExtractAll();
    permissions.annotate = pdf.allowModifyAnnotation() || pdf.allowModifyForm();
    permissions.assemble = pdf.allowModifyAssembly();
    return permissions;
}

qpdf_r3_print_e printPermission(const PdfPermissions &permissions)
{
    if (!permissions.print) {
        return qpdf_r3p_none;
    }
    return permissions.printHighQuality ? qpdf_r3p_full : qpdf_r3p_low;
}

struct TextSnapshot
{
    bool checked = false;
    QStringList pages;
};

TextSnapshot extractText(const QString &path, const QString &password)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    if (!password.isEmpty()) {
        document.setPassword(password);
    }
    if (document.load(path) != QPdfDocument::Error::None) {
        return {};
    }
    TextSnapshot snapshot;
    snapshot.checked = true;
    for (int page = 0; page < document.pageCount(); ++page) {
        snapshot.pages << document.getAllText(page).text();
    }
    return snapshot;
#else
    Q_UNUSED(path);
    Q_UNUSED(password);
    return {};
#endif
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

QString pdfEncryptionAlgorithmName(PdfEncryptionAlgorithm algorithm)
{
    switch (algorithm) {
    case PdfEncryptionAlgorithm::None:
        return QStringLiteral("None");
    case PdfEncryptionAlgorithm::Rc4_40:
        return QStringLiteral("RC4 40-bit (R2)");
    case PdfEncryptionAlgorithm::Rc4_128:
        return QStringLiteral("RC4 128-bit (R3)");
    case PdfEncryptionAlgorithm::Aes128:
        return QStringLiteral("AES-128 (R4)");
    case PdfEncryptionAlgorithm::Aes256:
        return QStringLiteral("AES-256 (R6)");
    }
    return {};
}

Status PdfEncryptRequest::validate() const
{
    if (const Status paths = validatePaths(inputPath, outputPath); !paths) {
        return paths;
    }
    if (userPassword.isEmpty()) {
        return fail(QStringLiteral("No user password"),
                    QStringLiteral("Set the password that readers must supply to open the document."));
    }
    if (ownerPassword.isEmpty()) {
        return fail(QStringLiteral("No owner password"),
                    QStringLiteral("Set the password that grants full access."));
    }
    return {};
}

Status PdfDecryptRequest::validate() const
{
    return validatePaths(inputPath, outputPath);
}

bool PdfEncryptionReport::valid() const
{
    if (inputPageCount < 0 || outputPageCount != inputPageCount) {
        return false;
    }
    if (!reopensWithPassword) {
        return false;
    }
    if (encrypted && opensWithoutPassword) {
        return false;
    }
    if (decrypted && !opensWithoutPassword) {
        return false;
    }
    if (textChecked && !textMatches) {
        return false;
    }
    return true;
}

QString PdfEncryptionReport::toPlainText() const
{
    QStringList lines;
    lines << QStringLiteral("Input: %1").arg(inputPath);
    lines << QStringLiteral("Output: %1").arg(outputPath);
    if (encrypted) {
        lines << QStringLiteral("Action: encrypt");
    } else if (decrypted) {
        lines << QStringLiteral("Action: decrypt");
    }
    lines << QStringLiteral("Encryption: %1").arg(pdfEncryptionAlgorithmName(algorithm));
    if (inputPageCount >= 0) {
        lines << QStringLiteral("Pages: %1 -> %2").arg(inputPageCount).arg(outputPageCount);
    }
    lines << QStringLiteral("Reopens with password: %1")
                 .arg(reopensWithPassword ? QStringLiteral("yes") : QStringLiteral("no"));
    lines << QStringLiteral("Opens without password: %1")
                 .arg(opensWithoutPassword ? QStringLiteral("yes") : QStringLiteral("no"));
    if (permissionsChecked) {
        lines << QStringLiteral("Permissions: print %1, high-quality print %2, modify %3, "
                                "extract %4, annotate %5, assemble %6")
                     .arg(permissions.print ? QStringLiteral("yes") : QStringLiteral("no"),
                          permissions.printHighQuality ? QStringLiteral("yes") : QStringLiteral("no"),
                          permissions.modify ? QStringLiteral("yes") : QStringLiteral("no"),
                          permissions.extract ? QStringLiteral("yes") : QStringLiteral("no"),
                          permissions.annotate ? QStringLiteral("yes") : QStringLiteral("no"),
                          permissions.assemble ? QStringLiteral("yes") : QStringLiteral("no"));
    }
    if (textChecked) {
        lines << QStringLiteral("Text matches: %1")
                     .arg(textMatches ? QStringLiteral("yes") : QStringLiteral("no"));
    }
    lines << notes;
    return lines.join(QLatin1Char('\n'));
}

bool PdfEncryption::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfEncryption::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf, so PDF passwords cannot be set or removed.");
#endif
}

Result<PdfEncryptionReport> PdfEncryption::encrypt(const PdfEncryptRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.inputPath);
    }
    if (!QFileInfo(request.outputPath).absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"),
                    QFileInfo(request.outputPath).absolutePath());
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF encryption is not available"),
                unavailableReason());
#else
    QPDF input;
    try {
        openPdf(input, request.inputPath, {});
    } catch (const std::exception &) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The input PDF is already password protected"),
                    QStringLiteral("Decrypt it first, then encrypt the copy with the new passwords."));
    }

    const QString temporary = temporaryPathFor(request.outputPath);
    try {
        const std::string filename = temporary.toStdString();
        QPDFWriter writer(input, filename.c_str());
        PasswordBytes user(request.userPassword);
        PasswordBytes owner(request.ownerPassword);
        writer.setR6EncryptionParameters(
            user.data(), owner.data(),
            /*allow_accessibility=*/true,
            /*allow_extract=*/request.permissions.extract,
            /*allow_assemble=*/request.permissions.assemble,
            /*allow_annotate_and_form=*/request.permissions.annotate,
            /*allow_form_filling=*/request.permissions.annotate,
            /*allow_modify_other=*/request.permissions.modify,
            printPermission(request.permissions),
            /*encrypt_metadata_aes=*/true);
        writer.write();
    } catch (const std::exception &exception) {
        QFile::remove(temporary);
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF could not be encrypted"),
                    QString::fromUtf8(exception.what()));
    }
    if (const Status status = moveIntoPlace(temporary, request.outputPath); !status) {
        return std::unexpected(status.error());
    }

    PdfEncryptionReport report;
    report.inputPath = request.inputPath;
    report.outputPath = request.outputPath;
    report.encrypted = true;
    report.notes << QStringLiteral("AES-256 (R6) is the strongest scheme qpdf supports; it was requested.");

    try {
        report.inputPageCount = static_cast<int>(input.getAllPages().size());
    } catch (const std::exception &) {
        report.inputPageCount = -1;
    }

    QPDF reopened;
    bool openedWithPassword = true;
    try {
        openPdf(reopened, request.outputPath, request.userPassword);
    } catch (const std::exception &) {
        openedWithPassword = false;
    }
    report.reopensWithPassword = openedWithPassword;
    if (openedWithPassword) {
        report.algorithm = detectAlgorithm(reopened);
        report.permissions = readPermissions(reopened);
        report.permissionsChecked = true;
        try {
            report.outputPageCount = static_cast<int>(reopened.getAllPages().size());
        } catch (const std::exception &) {
            report.outputPageCount = -1;
        }
    }

    bool openedWithoutPassword = true;
    try {
        QPDF plain;
        openPdf(plain, request.outputPath, {});
    } catch (const std::exception &) {
        openedWithoutPassword = false;
    }
    report.opensWithoutPassword = openedWithoutPassword;

    if (!request.permissions.extract) {
        report.notes << QStringLiteral("Text verification was skipped because extraction is not permitted.");
    } else {
        const TextSnapshot original = extractText(request.inputPath, {});
        const TextSnapshot encrypted = extractText(request.outputPath, request.userPassword);
        if (original.checked && encrypted.checked) {
            report.textChecked = true;
            report.textMatches = original.pages == encrypted.pages;
        } else {
            report.notes << QStringLiteral("Text verification was skipped because Qt PDF is unavailable or could not open a file.");
        }
    }

    report.notes << QStringLiteral("Encryption written: %1.")
                        .arg(pdfEncryptionAlgorithmName(report.algorithm));
    if (report.algorithm != PdfEncryptionAlgorithm::Aes256) {
        report.notes << QStringLiteral("Warning: the output is not AES-256 despite the request.");
    }
    if (!openedWithoutPassword) {
        report.notes << QStringLiteral("The output requires a password, as intended.");
    } else {
        report.notes << QStringLiteral("Warning: the output opens without a password.");
    }

    if (!report.reopensWithPassword) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The encrypted output could not be reopened"),
                    QStringLiteral("The file was written to %1 but failed validation.").arg(request.outputPath));
    }
    if (report.outputPageCount != report.inputPageCount) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The encrypted output has a different page count"),
                    QStringLiteral("%1 pages instead of %2.").arg(report.outputPageCount).arg(report.inputPageCount));
    }
    if (report.textChecked && !report.textMatches) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The encrypted output has different text"),
                    request.outputPath);
    }
    return report;
#endif
}

Result<PdfEncryptionReport> PdfEncryption::decrypt(const PdfDecryptRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.inputPath);
    }
    if (!QFileInfo(request.outputPath).absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"),
                    QFileInfo(request.outputPath).absolutePath());
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF decryption is not available"),
                unavailableReason());
#else
    QPDF input;
    try {
        openPdf(input, request.inputPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    PdfEncryptionReport report;
    report.inputPath = request.inputPath;
    report.outputPath = request.outputPath;
    report.decrypted = input.isEncrypted();
    report.algorithm = detectAlgorithm(input);

    if (report.decrypted && !input.ownerPasswordMatched() && !input.allowModifyAll()) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("The password does not allow removing protection"),
                    QStringLiteral("Use the owner password, or a password that grants modification permission."));
    }

    try {
        report.inputPageCount = static_cast<int>(input.getAllPages().size());
    } catch (const std::exception &) {
        report.inputPageCount = -1;
    }

    const QString temporary = temporaryPathFor(request.outputPath);
    try {
        const std::string filename = temporary.toStdString();
        QPDFWriter writer(input, filename.c_str());
        writer.setPreserveEncryption(false);
        writer.write();
    } catch (const std::exception &exception) {
        QFile::remove(temporary);
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF could not be decrypted"),
                    QString::fromUtf8(exception.what()));
    }
    if (const Status status = moveIntoPlace(temporary, request.outputPath); !status) {
        return std::unexpected(status.error());
    }

    QPDF reopened;
    bool openedWithoutPassword = true;
    try {
        openPdf(reopened, request.outputPath, {});
    } catch (const std::exception &) {
        openedWithoutPassword = false;
    }
    report.reopensWithPassword = openedWithoutPassword;
    report.opensWithoutPassword = openedWithoutPassword && !reopened.isEncrypted();
    if (openedWithoutPassword) {
        try {
            report.outputPageCount = static_cast<int>(reopened.getAllPages().size());
        } catch (const std::exception &) {
            report.outputPageCount = -1;
        }
    }

    const TextSnapshot original = extractText(request.inputPath, request.password);
    const TextSnapshot result = extractText(request.outputPath, {});
    if (original.checked && result.checked) {
        report.textChecked = true;
        report.textMatches = original.pages == result.pages;
    } else {
        report.notes << QStringLiteral("Text verification was skipped because Qt PDF is unavailable or could not open a file.");
    }

    report.notes << QStringLiteral("Input encryption was: %1.")
                        .arg(pdfEncryptionAlgorithmName(report.algorithm));
    if (!report.decrypted) {
        report.notes << QStringLiteral("The input was not encrypted; an unencrypted copy was written.");
    }

    if (!report.opensWithoutPassword) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The decrypted output is still protected"),
                    request.outputPath);
    }
    if (report.outputPageCount != report.inputPageCount) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The decrypted output has a different page count"),
                    QStringLiteral("%1 pages instead of %2.").arg(report.outputPageCount).arg(report.inputPageCount));
    }
    if (report.textChecked && !report.textMatches) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The decrypted output has different text"),
                    request.outputPath);
    }
    return report;
#endif
}

} // namespace averunie
