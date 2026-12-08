#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"

namespace averunie {

/// How far the signer certificate can be trusted.
///
/// These values describe the certificate chain only. A Trusted certificate
/// does not mean the signature is valid, and a valid signature does not mean
/// the certificate is trusted.
enum class CertificateTrust
{
    /// Trust was not evaluated, or no signer certificate was available.
    Unknown,
    /// Chains to a root in the OS trust store and is valid right now.
    Trusted,
    /// No chain to a trusted root could be built.
    Untrusted,
    /// Issued by itself and not present in the trust store.
    SelfSigned,
    /// A chain exists but the certificate is outside its validity window.
    Expired
};

[[nodiscard]] QString certificateTrustName(CertificateTrust trust);

/// One signature dictionary (/V) exactly as stored in a PDF.
struct PdfSignatureDictionary
{
    QString fieldName;
    bool present = false;
    /// /Filter, for example "Adobe.PPKLite".
    QString filter;
    /// /SubFilter, for example "adbe.pkcs7.detached".
    QString subFilter;
    /// /Name, the name the signer claimed.
    QString signerName;
    /// /Reason, the reason the signer gave.
    QString reason;
    /// /M, the signing time the signer claimed, as stored.
    QString signingTime;
    /// /ByteRange as the four (or more) integers stored in the file.
    QVector<qint64> byteRange;
    /// Raw bytes of /Contents (the CMS/PKCS#7 blob, including padding).
    QByteArray contents;
};

/// What /ByteRange actually covers in the file bytes.
struct SignatureCoverage
{
    bool byteRangeUsable = false;
    qint64 signedBytes = 0;
    /// Bytes that are neither signed nor the expected /Contents hole.
    qint64 uncoveredBytes = 0;
    /// No prefix, no trailing data, and the only gap is the /Contents value.
    bool coversWholeFile = false;
    /// The gap between the ranges holds exactly the /Contents value.
    bool gapMatchesContents = false;
    /// Bytes exist outside the signed ranges, or the hole does not match.
    ///
    /// This is true for harmless incremental updates (a later signature or
    /// annotation) as well as for suspicious edits. See
    /// trailingDataLooksLikeIncrementalUpdate before drawing conclusions.
    bool modifiedAfterSigning = false;
    /// The trailing bytes contain xref/startxref/%%EOF markers after a signed
    /// revision that itself ended with %%EOF. This is a structural hint only;
    /// it does not prove the update was authorized.
    bool trailingDataLooksLikeIncrementalUpdate = false;
    QString detail;
};

/// Result of verifying a detached CMS/PKCS#7 signature.
///
/// Trust model
/// -----------
/// Two independent questions are answered separately:
///
/// 1. `signatureValid` is cryptographic verification. It proves only that the
///    signed bytes were signed by the private key matching the signer
///    certificate embedded in the signature. It does not prove who the signer
///    is.
/// 2. `trust` is certificate trust. It proves only that the signer certificate
///    chains to a root in the operating system trust store and is within its
///    validity window at the time of checking. It does not prove the signature
///    is valid, that the certificate belongs to the claimed person, or that the
///    document was signed during the validity window.
///
/// Revocation (CRL/OCSP), RFC 3161 timestamp authority validation and trust on
/// first use are NOT performed. A timestamp token is only reported as present.
/// No network resources are fetched. Both answers together still do not prove
/// intent; they are the most this verifier can honestly claim.
struct CmsVerification
{
    bool cmsParsed = false;
    /// The signature math is correct over the supplied bytes.
    bool signatureValid = false;
    QString failure;
    QString digestAlgorithm;
    int signerCount = 0;
    QString signerSubject;
    QString signerIssuer;
    /// The signingTime signed attribute, if the signature carries one.
    QString signingTimeAttribute;
    /// An RFC 3161 timestamp token attribute is present (not validated).
    bool timestampTokenPresent = false;
    CertificateTrust trust = CertificateTrust::Unknown;
    QString trustDetail;
};

/// Verification of one signature field.
struct PdfSignatureVerification
{
    QString fieldName;
    bool dictionaryParsed = false;
    PdfSignatureDictionary dictionary;
    SignatureCoverage coverage;
    CmsVerification cms;

    /// Cryptographic verification only, never certificate trust.
    [[nodiscard]] bool cryptographicallyVerified() const { return cms.signatureValid; }
    [[nodiscard]] bool certificateTrusted() const
    {
        return cms.trust == CertificateTrust::Trusted;
    }
    [[nodiscard]] QString summaryLine() const;
};

struct PdfSignatureVerificationReport
{
    QString path;
    bool opened = false;
    bool checked = false;
    QVector<PdfSignatureVerification> signatures;
    QStringList notes;

    [[nodiscard]] bool anyCryptographicallyVerified() const;
    [[nodiscard]] bool anyCertificateTrusted() const;
    [[nodiscard]] QString summary() const;
};

struct PdfSignatureVerificationRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

/// Parse a /V dictionary written as PDF syntax.
///
/// Only the signature keys are extracted; everything else is skipped. The
/// input is bounded, so this is safe to call on text produced by
/// QPDFObjectHandle::unparseResolved().
[[nodiscard]] Result<PdfSignatureDictionary> parseSignatureDictionary(
    const QByteArray &dictionaryText, const QString &fieldName = {});

/// Check /ByteRange against the file bytes and verify the CMS signature.
///
/// The signature is verified over exactly the bytes the ranges name. Nothing
/// is fetched from the network. Crypto failures are reported in the result,
/// not as an error, so a partially valid signature still yields a full report.
[[nodiscard]] PdfSignatureVerification verifySignature(
    const QByteArray &fileBytes, const PdfSignatureDictionary &dictionary,
    bool checkSystemTrust = true);

/// Verify a detached CMS/PKCS#7 signature over `signedData`.
///
/// Without OpenSSL the result says so in `failure` and `signatureValid` stays
/// false. Certificate trust is only evaluated when `checkSystemTrust` is set.
[[nodiscard]] CmsVerification verifyDetachedCms(
    const QByteArray &cmsDer, const QByteArray &signedData,
    bool checkSystemTrust = true);

/// Cryptographically verifies PDF signatures and reports certificate trust.
///
/// Without qpdf every document-level verification fails with
/// ExternalToolUnavailable. Without OpenSSL the PDF is still inspected but no
/// signature can be cryptographically verified.
class SignatureVerifier
{
public:
    SignatureVerifier() = default;

    /// True only when both qpdf and OpenSSL are part of the build.
    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<PdfSignatureVerificationReport> verify(
        const PdfSignatureVerificationRequest &request);
};

} // namespace averunie
