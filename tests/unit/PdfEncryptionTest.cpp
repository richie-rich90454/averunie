#include <gtest/gtest.h>

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QTemporaryDir>

#include "pdf/security/PdfEncryption.h"

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace {

using averunie::ErrorCode;
using averunie::PdfDecryptRequest;
using averunie::PdfEncryptRequest;
using averunie::PdfEncryption;
using averunie::PdfEncryptionAlgorithm;
using averunie::PdfEncryptionReport;
using averunie::PdfPermissions;
using averunie::pdfEncryptionAlgorithmName;

constexpr int kPageCount = 2;

void writeTestPdf(const QString &path, int pages = kPageCount)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setTitle(QStringLiteral("Averunie encryption test"));
    QPainter painter(&writer);
    painter.setFont(QFont(QStringLiteral("Helvetica"), 18));
    for (int page = 0; page < pages; ++page) {
        if (page > 0) {
            writer.newPage();
        }
        painter.drawText(QPointF(72, 120),
                         QStringLiteral("Averunie encryption test page %1").arg(page + 1));
    }
    painter.end();
}

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

PdfEncryptRequest encryptRequest(const QString &input, const QString &output,
                                 const QString &user = QStringLiteral("user-secret"),
                                 const QString &owner = QStringLiteral("owner-secret"))
{
    PdfEncryptRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.userPassword = user;
    request.ownerPassword = owner;
    return request;
}

} // namespace

#ifdef AVERUNIE_HAVE_QPDF

TEST(PdfEncryption, IsAvailableInThisBuild)
{
    EXPECT_TRUE(PdfEncryption::isAvailable());
    EXPECT_TRUE(PdfEncryption::unavailableReason().isEmpty());
}

TEST(PdfEncryption, EncryptsWithAes256AndRequiresPassword)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("encrypted.pdf"));
    writeTestPdf(input);

    const QByteArray before = fileHash(input);
    const PdfEncryptionReport report =
        PdfEncryption::encrypt(encryptRequest(input, output)).value();

    ASSERT_TRUE(QFileInfo::exists(output));
    EXPECT_TRUE(report.encrypted);
    EXPECT_FALSE(report.decrypted);
    EXPECT_EQ(report.algorithm, PdfEncryptionAlgorithm::Aes256);
    EXPECT_EQ(pdfEncryptionAlgorithmName(report.algorithm), QStringLiteral("AES-256 (R6)"));
    EXPECT_TRUE(report.reopensWithPassword);
    EXPECT_FALSE(report.opensWithoutPassword);
    EXPECT_EQ(report.inputPageCount, kPageCount);
    EXPECT_EQ(report.outputPageCount, kPageCount);
    EXPECT_TRUE(report.valid());
#ifdef AVERUNIE_HAVE_QT_PDF
    EXPECT_TRUE(report.textChecked);
    EXPECT_TRUE(report.textMatches);
#endif
    EXPECT_EQ(fileHash(input), before);
}

TEST(PdfEncryption, EncryptedFileRejectsAnEmptyPassword)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("encrypted.pdf"));
    writeTestPdf(input);
    ASSERT_TRUE(PdfEncryption::encrypt(encryptRequest(input, output)));

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    EXPECT_NE(document.load(output), QPdfDocument::Error::None);
#endif
}

TEST(PdfEncryption, DecryptsWithTheCorrectPassword)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString encrypted = directory.filePath(QStringLiteral("encrypted.pdf"));
    const QString decrypted = directory.filePath(QStringLiteral("decrypted.pdf"));
    writeTestPdf(input);
    ASSERT_TRUE(PdfEncryption::encrypt(encryptRequest(input, encrypted)));

    const QByteArray encryptedHash = fileHash(encrypted);
    PdfDecryptRequest request;
    request.inputPath = encrypted;
    request.outputPath = decrypted;
    request.password = QStringLiteral("user-secret");

    const PdfEncryptionReport report = PdfEncryption::decrypt(request).value();
    EXPECT_TRUE(report.decrypted);
    EXPECT_EQ(report.algorithm, PdfEncryptionAlgorithm::Aes256);
    EXPECT_TRUE(report.reopensWithPassword);
    EXPECT_TRUE(report.opensWithoutPassword);
    EXPECT_EQ(report.inputPageCount, kPageCount);
    EXPECT_EQ(report.outputPageCount, kPageCount);
    EXPECT_TRUE(report.valid());
#ifdef AVERUNIE_HAVE_QT_PDF
    EXPECT_TRUE(report.textChecked);
    EXPECT_TRUE(report.textMatches);
#endif
    EXPECT_EQ(fileHash(encrypted), encryptedHash);
}

TEST(PdfEncryption, RejectsAWrongPassword)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString encrypted = directory.filePath(QStringLiteral("encrypted.pdf"));
    const QString decrypted = directory.filePath(QStringLiteral("decrypted.pdf"));
    writeTestPdf(input);
    ASSERT_TRUE(PdfEncryption::encrypt(encryptRequest(input, encrypted)));

    PdfDecryptRequest request;
    request.inputPath = encrypted;
    request.outputPath = decrypted;
    request.password = QStringLiteral("wrong-password");

    const auto result = PdfEncryption::decrypt(request);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::PasswordRequired);
    EXPECT_FALSE(result.error().message.isEmpty());
    EXPECT_FALSE(QFileInfo::exists(decrypted));
}

TEST(PdfEncryption, ReportsTheEffectivePermissions)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString encrypted = directory.filePath(QStringLiteral("encrypted.pdf"));
    const QString decrypted = directory.filePath(QStringLiteral("decrypted.pdf"));
    writeTestPdf(input);

    PdfEncryptRequest request = encryptRequest(input, encrypted);
    request.permissions.print = true;
    request.permissions.printHighQuality = false;
    request.permissions.modify = false;
    request.permissions.extract = true;
    request.permissions.annotate = false;
    request.permissions.assemble = false;

    const PdfEncryptionReport report = PdfEncryption::encrypt(request).value();
    ASSERT_TRUE(report.permissionsChecked);
    EXPECT_TRUE(report.permissions.print);
    EXPECT_FALSE(report.permissions.printHighQuality);
    EXPECT_FALSE(report.permissions.modify);
    EXPECT_TRUE(report.permissions.extract);
    EXPECT_FALSE(report.permissions.annotate);
    EXPECT_FALSE(report.permissions.assemble);
    EXPECT_TRUE(report.toPlainText().contains(QStringLiteral("Permissions:")));

    // A user password cannot remove protection it is not allowed to modify.
    PdfDecryptRequest userRequest;
    userRequest.inputPath = encrypted;
    userRequest.outputPath = decrypted;
    userRequest.password = QStringLiteral("user-secret");
    const auto denied = PdfEncryption::decrypt(userRequest);
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error().code, ErrorCode::PermissionDenied);
    EXPECT_FALSE(QFileInfo::exists(decrypted));

    // The owner password grants full access.
    userRequest.password = QStringLiteral("owner-secret");
    const PdfEncryptionReport ownerReport = PdfEncryption::decrypt(userRequest).value();
    EXPECT_TRUE(ownerReport.opensWithoutPassword);
    EXPECT_TRUE(ownerReport.valid());
}

TEST(PdfEncryption, RejectsInvalidRequests)
{
    EXPECT_FALSE(PdfEncryptRequest{}.validate());

    PdfEncryptRequest request;
    request.inputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(request.validate());

    request.outputPath = QStringLiteral("out.pdf");
    EXPECT_FALSE(request.validate()); // no user password

    request.userPassword = QStringLiteral("user");
    EXPECT_FALSE(request.validate()); // no owner password

    request.ownerPassword = QStringLiteral("owner");
    EXPECT_TRUE(request.validate());

    request.outputPath = request.inputPath;
    EXPECT_FALSE(request.validate()); // would overwrite the input

    EXPECT_FALSE(PdfDecryptRequest{}.validate());
    PdfDecryptRequest decrypt;
    decrypt.inputPath = QStringLiteral("in.pdf");
    EXPECT_FALSE(decrypt.validate());
    decrypt.outputPath = QStringLiteral("out.pdf");
    EXPECT_TRUE(decrypt.validate());
    decrypt.outputPath = decrypt.inputPath;
    EXPECT_FALSE(decrypt.validate());

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    PdfEncryptRequest missing = encryptRequest(directory.filePath(QStringLiteral("missing.pdf")),
                                               directory.filePath(QStringLiteral("out.pdf")));
    const auto result = PdfEncryption::encrypt(missing);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::FileNotFound);
}

TEST(PdfEncryption, DecryptingAnUnencryptedPdfWritesAPlainCopy)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("copy.pdf"));
    writeTestPdf(input);

    PdfDecryptRequest request;
    request.inputPath = input;
    request.outputPath = output;
    const PdfEncryptionReport report = PdfEncryption::decrypt(request).value();
    EXPECT_FALSE(report.decrypted);
    EXPECT_EQ(report.algorithm, PdfEncryptionAlgorithm::None);
    EXPECT_TRUE(report.opensWithoutPassword);
    EXPECT_TRUE(report.valid());
}

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

#else

TEST(PdfEncryption, IsUnavailableWithoutQpdf)
{
    EXPECT_FALSE(PdfEncryption::isAvailable());
    EXPECT_FALSE(PdfEncryption::unavailableReason().isEmpty());
}

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

#endif
