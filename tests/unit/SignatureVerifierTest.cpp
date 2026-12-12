#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QTemporaryDir>
#include <QVector>

#include <utility>

#include "pdf/security/SignatureVerifier.h"

#ifdef AVERUNIE_HAVE_OPENSSL
#include <openssl/cms.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#endif

namespace {

using averunie::CertificateTrust;
using averunie::parseSignatureDictionary;
using averunie::PdfSignatureDictionary;
using averunie::PdfSignatureVerification;
using averunie::verifyDetachedCms;
using averunie::verifySignature;

// ---------------------------------------------------------------------------
// Structural parsing (no crypto needed)
// ---------------------------------------------------------------------------

TEST(SignatureDictionaryParsing, ExtractsSignatureKeys)
{
    const QByteArray text =
        "<< /Type /Sig /Filter /Adobe.PPKLite "
        "/SubFilter /adbe.pkcs7.detached "
        "/ByteRange [0 120 240 80] /Contents <01020304ff> "
        "/M (D:20240101000000Z) /Name (Ada Lovelace) /Reason (Approved) >>";
    const auto dictionary =
        parseSignatureDictionary(text, QStringLiteral("approval"));
    ASSERT_TRUE(dictionary) << dictionary.error().toString().toStdString();
    EXPECT_EQ(dictionary->fieldName, QStringLiteral("approval"));
    EXPECT_TRUE(dictionary->present);
    EXPECT_EQ(dictionary->filter, QStringLiteral("Adobe.PPKLite"));
    EXPECT_EQ(dictionary->subFilter, QStringLiteral("adbe.pkcs7.detached"));
    EXPECT_EQ(dictionary->byteRange, (QVector<qint64>{0, 120, 240, 80}));
    EXPECT_EQ(dictionary->contents, QByteArray::fromHex("01020304ff"));
    EXPECT_EQ(dictionary->signingTime, QStringLiteral("D:20240101000000Z"));
    EXPECT_EQ(dictionary->signerName, QStringLiteral("Ada Lovelace"));
    EXPECT_EQ(dictionary->reason, QStringLiteral("Approved"));
}

TEST(SignatureDictionaryParsing, SkipsUnknownValuesAndHandlesEscapes)
{
    const QByteArray text =
        "<< /Type /Sig /Unknown [1 2 << /A (nested) >>] "
        "/Name (A\\(B\\) C) /Contents <00ff> >>";
    const auto dictionary = parseSignatureDictionary(text);
    ASSERT_TRUE(dictionary) << dictionary.error().toString().toStdString();
    EXPECT_EQ(dictionary->signerName, QStringLiteral("A(B) C"));
    EXPECT_EQ(dictionary->contents, QByteArray::fromHex("00ff"));
    EXPECT_TRUE(dictionary->byteRange.isEmpty());
}

TEST(SignatureDictionaryParsing, RejectsNonDictionary)
{
    EXPECT_FALSE(parseSignatureDictionary("not a dictionary"));
    EXPECT_FALSE(parseSignatureDictionary("<< /Name (unterminated)"));
}

#ifdef AVERUNIE_HAVE_OPENSSL

// ---------------------------------------------------------------------------
// Cryptographic verification with a freshly generated self-signed identity
// ---------------------------------------------------------------------------

struct TestCertificate
{
    X509 *certificate = nullptr;
    EVP_PKEY *key = nullptr;

    TestCertificate() = default;
    TestCertificate(const TestCertificate &) = delete;
    TestCertificate &operator=(const TestCertificate &) = delete;
    TestCertificate(TestCertificate &&other) noexcept
        : certificate(std::exchange(other.certificate, nullptr))
        , key(std::exchange(other.key, nullptr))
    {
    }
    TestCertificate &operator=(TestCertificate &&) = delete;
    ~TestCertificate()
    {
        X509_free(certificate);
        EVP_PKEY_free(key);
    }
};

TestCertificate makeSelfSignedCertificate()
{
    TestCertificate identity;
    identity.key = EVP_RSA_gen(2048);
    if (identity.key == nullptr) {
        return identity;
    }
    X509 *certificate = X509_new();
    if (certificate == nullptr) {
        return identity;
    }
    X509_set_version(certificate, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1);
    X509_gmtime_adj(X509_getm_notBefore(certificate), 0);
    X509_gmtime_adj(X509_getm_notAfter(certificate), 24 * 60 * 60);
    X509_set_pubkey(certificate, identity.key);

    // Newer OpenSSL returns a const name from the getter while the mutating
    // functions still take a non-const pointer.
    const X509_NAME *name = X509_get_subject_name(certificate);
    X509_NAME *mutableName = const_cast<X509_NAME *>(name);
    X509_NAME_add_entry_by_txt(
        mutableName, "CN", MBSTRING_ASC,
        reinterpret_cast<const unsigned char *>("Averunie Self-Signed Test"),
        -1, -1, 0);
    X509_set_issuer_name(certificate, mutableName);

    if (X509_sign(certificate, identity.key, EVP_sha256()) <= 0) {
        X509_free(certificate);
        return identity;
    }
    identity.certificate = certificate;
    return identity;
}

QByteArray detachedSignature(X509 *certificate, EVP_PKEY *key,
                             const QByteArray &data)
{
    BIO *input = BIO_new_mem_buf(data.constData(), static_cast<int>(data.size()));
    if (input == nullptr) {
        return {};
    }
    CMS_ContentInfo *cms =
        CMS_sign(certificate, key, nullptr, input, CMS_BINARY | CMS_DETACHED);
    QByteArray der;
    if (cms != nullptr) {
        BIO *output = BIO_new(BIO_s_mem());
        if (output != nullptr) {
            if (i2d_CMS_bio(output, cms) > 0) {
                char *buffer = nullptr;
                const long length = BIO_get_mem_data(output, &buffer);
                der = QByteArray(buffer, static_cast<int>(length));
            }
            BIO_free(output);
        }
        CMS_ContentInfo_free(cms);
    }
    BIO_free(input);
    return der;
}

/// A file-shaped buffer with a /Contents hole, plus the matching dictionary.
struct SignedFileFixture
{
    QByteArray fileBytes;
    PdfSignatureDictionary dictionary;
};

SignedFileFixture buildSignedFile()
{
    SignedFileFixture fixture;
    const QByteArray prefix = "%PDF-1.7\n1 0 obj\n<< /Type /Sig >>\n";
    const QByteArray suffix = "\nendobj\nstartxref\n0\n%%EOF\n";
    const int capacity = 4096;
    const qint64 holeLength = 2 * capacity + 2; // <hex>
    const qint64 firstLength = prefix.size();
    const qint64 secondStart = firstLength + holeLength;
    const qint64 secondLength = suffix.size();

    QByteArray placeholderHex(capacity * 2, '0');
    QByteArray provisional = prefix;
    provisional += '<';
    provisional += placeholderHex;
    provisional += '>';
    provisional += suffix;

    const QByteArray signedData =
        provisional.left(firstLength) + provisional.mid(secondStart);

    TestCertificate identity = makeSelfSignedCertificate();
    if (identity.certificate == nullptr) {
        ADD_FAILURE() << "could not create a self-signed test certificate";
        return fixture;
    }
    const QByteArray der =
        detachedSignature(identity.certificate, identity.key, signedData);
    if (der.isEmpty() || der.size() > capacity) {
        ADD_FAILURE() << "could not create a detached CMS signature";
        return fixture;
    }

    QByteArray padded = der;
    padded.append(QByteArray(capacity - der.size(), '\0'));

    fixture.fileBytes = prefix;
    fixture.fileBytes += '<';
    fixture.fileBytes += padded.toHex();
    fixture.fileBytes += '>';
    fixture.fileBytes += suffix;

    fixture.dictionary.fieldName = QStringLiteral("approval");
    fixture.dictionary.present = true;
    fixture.dictionary.filter = QStringLiteral("Adobe.PPKLite");
    fixture.dictionary.subFilter = QStringLiteral("adbe.pkcs7.detached");
    fixture.dictionary.byteRange =
        QVector<qint64>{0, firstLength, secondStart, secondLength};
    fixture.dictionary.contents = padded;
    return fixture;
}

TEST(CmsVerification, VerifiesDetachedSignatureDirectly)
{
    TestCertificate identity = makeSelfSignedCertificate();
    ASSERT_NE(identity.certificate, nullptr);
    ASSERT_NE(identity.key, nullptr);

    const QByteArray data = QByteArrayLiteral("the signed bytes of a document");
    const QByteArray der =
        detachedSignature(identity.certificate, identity.key, data);
    ASSERT_FALSE(der.isEmpty());

    const auto good = verifyDetachedCms(der, data);
    EXPECT_TRUE(good.cmsParsed);
    EXPECT_TRUE(good.signatureValid) << good.failure.toStdString();
    EXPECT_FALSE(good.digestAlgorithm.isEmpty());
    EXPECT_FALSE(good.signerSubject.isEmpty());
    // A freshly generated self-signed certificate is not trusted.
    EXPECT_EQ(good.trust, CertificateTrust::SelfSigned);
    EXPECT_NE(good.trust, CertificateTrust::Trusted);

    const auto tampered = verifyDetachedCms(der, data + "x");
    EXPECT_TRUE(tampered.cmsParsed);
    EXPECT_FALSE(tampered.signatureValid);
}

TEST(CmsVerification, TrustIsUnknownWhenNotChecked)
{
    TestCertificate identity = makeSelfSignedCertificate();
    ASSERT_NE(identity.certificate, nullptr);
    ASSERT_NE(identity.key, nullptr);
    const QByteArray data = QByteArrayLiteral("bytes");
    const QByteArray der =
        detachedSignature(identity.certificate, identity.key, data);
    ASSERT_FALSE(der.isEmpty());

    const auto result = verifyDetachedCms(der, data, false);
    EXPECT_TRUE(result.signatureValid);
    EXPECT_EQ(result.trust, CertificateTrust::Unknown);
}

TEST(SignatureVerification, VerifiesGoodPdfStyleByteRange)
{
    const SignedFileFixture fixture = buildSignedFile();
    ASSERT_FALSE(fixture.fileBytes.isEmpty());

    const PdfSignatureVerification result =
        verifySignature(fixture.fileBytes, fixture.dictionary);
    EXPECT_TRUE(result.dictionaryParsed);
    EXPECT_TRUE(result.coverage.byteRangeUsable);
    EXPECT_TRUE(result.coverage.gapMatchesContents);
    EXPECT_TRUE(result.coverage.coversWholeFile);
    EXPECT_FALSE(result.coverage.modifiedAfterSigning);
    EXPECT_TRUE(result.cms.cmsParsed) << result.cms.failure.toStdString();
    EXPECT_TRUE(result.cms.signatureValid) << result.cms.failure.toStdString();
    EXPECT_TRUE(result.cryptographicallyVerified());
    EXPECT_FALSE(result.certificateTrusted());
}

TEST(SignatureVerification, DetectsTamperedSignedByte)
{
    SignedFileFixture fixture = buildSignedFile();
    ASSERT_FALSE(fixture.fileBytes.isEmpty());

    fixture.fileBytes[2] = static_cast<char>(fixture.fileBytes.at(2) ^ 0x01);

    const PdfSignatureVerification result =
        verifySignature(fixture.fileBytes, fixture.dictionary);
    EXPECT_TRUE(result.cms.cmsParsed);
    EXPECT_FALSE(result.cms.signatureValid);
    EXPECT_FALSE(result.cryptographicallyVerified());
}

TEST(SignatureVerification, DetectsIncompleteByteRange)
{
    SignedFileFixture fixture = buildSignedFile();
    ASSERT_FALSE(fixture.fileBytes.isEmpty());
    ASSERT_EQ(fixture.dictionary.byteRange.size(), 4);

    fixture.dictionary.byteRange[3] -= 5;

    const PdfSignatureVerification result =
        verifySignature(fixture.fileBytes, fixture.dictionary);
    EXPECT_TRUE(result.coverage.byteRangeUsable);
    EXPECT_FALSE(result.coverage.coversWholeFile);
    EXPECT_TRUE(result.coverage.modifiedAfterSigning);
    EXPECT_GT(result.coverage.uncoveredBytes, 0);
    // The dropped bytes were signed, so the math fails as well.
    EXPECT_FALSE(result.cms.signatureValid);
}

TEST(SignatureVerification, DetectsContentsHoleMismatch)
{
    SignedFileFixture fixture = buildSignedFile();
    ASSERT_FALSE(fixture.fileBytes.isEmpty());

    // Flip one hex digit of the /Contents token. The hole is not part of the
    // signed bytes, so the math still verifies, but the hole no longer holds
    // the /Contents value the dictionary reports.
    const qint64 holeStart = fixture.dictionary.byteRange.at(0)
        + fixture.dictionary.byteRange.at(1);
    fixture.fileBytes[holeStart + 1] =
        fixture.fileBytes.at(holeStart + 1) == '0' ? '1' : '0';

    const PdfSignatureVerification result =
        verifySignature(fixture.fileBytes, fixture.dictionary);
    EXPECT_FALSE(result.coverage.gapMatchesContents);
    EXPECT_FALSE(result.coverage.coversWholeFile);
    EXPECT_TRUE(result.coverage.modifiedAfterSigning);
    EXPECT_TRUE(result.cms.signatureValid);
}

#endif // AVERUNIE_HAVE_OPENSSL

#ifdef AVERUNIE_HAVE_QPDF

QByteArray makeMinimalSignedPdf()
{
    QByteArray body = "%PDF-1.4\n";
    QVector<int> offsets;
    const auto addObject = [&](int number, const QByteArray &object) {
        offsets.append(body.size());
        body += QByteArray::number(number) + " 0 obj\n" + object + "\nendobj\n";
    };
    addObject(1, "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [4 0 R] >> >>");
    addObject(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    addObject(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
    addObject(4,
              "<< /Type /Annot /Subtype /Widget /FT /Sig /T (approval) "
              "/Rect [0 0 100 50] /P 3 0 R /V << /Type /Sig "
              "/Filter /Adobe.PPKLite /SubFilter /adbe.pkcs7.detached "
              "/ByteRange [0 10 20 30] /Contents <00ff> "
              "/M (D:20240101000000Z) /Name (Ada Lovelace) "
              "/Reason (Integration) >> >>");

    const int xrefOffset = body.size();
    body += "xref\n0 5\n0000000000 65535 f \n";
    for (const int offset : offsets) {
        body += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
    }
    body += "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n";
    body += QByteArray::number(xrefOffset) + "\n%%EOF\n";
    return body;
}

TEST(SignatureVerifierDocument, ParsesSignatureFieldThroughQpdf)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("signed.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write(makeMinimalSignedPdf());
    file.close();

    averunie::PdfSignatureVerificationRequest request;
    request.path = path;
    const auto report = averunie::SignatureVerifier::verify(request);
    ASSERT_TRUE(report) << report.error().toString().toStdString();
    EXPECT_TRUE(report->opened);
    ASSERT_EQ(report->signatures.size(), 1);
    const averunie::PdfSignatureVerification &signature =
        report->signatures.first();
    EXPECT_EQ(signature.fieldName, QStringLiteral("approval"));
    EXPECT_TRUE(signature.dictionaryParsed);
    EXPECT_EQ(signature.dictionary.subFilter,
              QStringLiteral("adbe.pkcs7.detached"));
    EXPECT_EQ(signature.dictionary.signerName, QStringLiteral("Ada Lovelace"));
    EXPECT_EQ(signature.dictionary.byteRange, (QVector<qint64>{0, 10, 20, 30}));
    EXPECT_FALSE(signature.cms.signatureValid);
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace
