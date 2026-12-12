#include "SignatureVerifier.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#endif

// wincrypt.h defines X509_NAME and friends as macros, which breaks OpenSSL's
// headers. Include the Windows headers first and drop the clashing names.
#if defined(_WIN32) && defined(AVERUNIE_HAVE_OPENSSL)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#undef X509_NAME
#endif

#ifdef AVERUNIE_HAVE_OPENSSL
#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/cms.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/objects.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#endif

namespace averunie {
namespace {

// Bounds for hostile input. A signature is normally a few kilobytes; anything
// near these limits is already abnormal.
constexpr qint64 kMaxSignatureBytes = 16 * 1024 * 1024;
constexpr qint64 kMaxDictionaryText = kMaxSignatureBytes * 2 + 64 * 1024;
constexpr int kMaxSignatureFields = 64;
constexpr int kMaxFieldDepth = 64;
constexpr int kMaxPageCount = 200000;

bool isPdfWhitespace(char c)
{
    return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}

bool isPdfDelimiter(char c)
{
    switch (c) {
    case '(':
    case ')':
    case '<':
    case '>':
    case '[':
    case ']':
    case '{':
    case '}':
    case '/':
    case '%':
        return true;
    default:
        return false;
    }
}

/// A minimal PDF token scanner: just enough to read a /V dictionary.
class PdfSyntaxScanner
{
public:
    explicit PdfSyntaxScanner(QByteArrayView text) : m_text(text) {}

    void skipSpace()
    {
        while (!atEnd()) {
            const char c = m_text[m_pos];
            if (c == '%') {
                while (!atEnd() && m_text[m_pos] != '\n' && m_text[m_pos] != '\r') {
                    ++m_pos;
                }
            } else if (isPdfWhitespace(c)) {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    [[nodiscard]] bool atEnd() const { return m_pos >= m_text.size(); }
    [[nodiscard]] char peek() const { return atEnd() ? '\0' : m_text[m_pos]; }

    bool consume(char c)
    {
        if (!atEnd() && m_text[m_pos] == c) {
            ++m_pos;
            return true;
        }
        return false;
    }

    bool consumeWord(const char *word)
    {
        const int length = static_cast<int>(std::strlen(word));
        if (m_pos + length > m_text.size()
            || std::memcmp(m_text.data() + m_pos, word, length) != 0) {
            return false;
        }
        m_pos += length;
        return true;
    }

    QString readName()
    {
        if (!consume('/')) {
            return {};
        }
        QByteArray raw;
        while (!atEnd()) {
            const char c = m_text[m_pos];
            if (isPdfWhitespace(c) || isPdfDelimiter(c)) {
                break;
            }
            if (c == '#' && m_pos + 2 < m_text.size()) {
                bool ok = false;
                const int value = QByteArray(m_text.data() + m_pos + 1, 2).toInt(&ok, 16);
                if (ok) {
                    raw.append(static_cast<char>(value));
                    m_pos += 3;
                    continue;
                }
            }
            raw.append(c);
            ++m_pos;
        }
        return QString::fromLatin1(raw);
    }

    bool readNumber(qint64 &value)
    {
        const int start = m_pos;
        if (peek() == '+' || peek() == '-') {
            ++m_pos;
        }
        while (!atEnd() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') {
            ++m_pos;
        }
        if (m_pos == start) {
            return false;
        }
        bool ok = false;
        value = QByteArray(m_text.data() + start, m_pos - start).toLongLong(&ok);
        return ok;
    }

    bool readString(QByteArray &out)
    {
        out.clear();
        if (peek() == '(') {
            return readLiteralString(out);
        }
        if (peek() == '<'
            && !(m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '<')) {
            return readHexString(out);
        }
        return false;
    }

    bool skipValue(int depth = 0)
    {
        if (depth > kMaxFieldDepth) {
            return false;
        }
        skipSpace();
        if (atEnd()) {
            return false;
        }
        const char c = peek();
        if (c == '/') {
            readName();
            return true;
        }
        if (c == '(') {
            QByteArray ignored;
            return readLiteralString(ignored);
        }
        if (c == '<') {
            if (m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '<') {
                m_pos += 2;
                while (true) {
                    skipSpace();
                    if (consumeWord(">>")) {
                        return true;
                    }
                    if (atEnd() || peek() != '/') {
                        return false;
                    }
                    readName();
                    if (!skipValue(depth + 1)) {
                        return false;
                    }
                }
            }
            QByteArray ignored;
            return readHexString(ignored);
        }
        if (c == '[') {
            ++m_pos;
            while (true) {
                skipSpace();
                if (consume(']')) {
                    return true;
                }
                if (!skipValue(depth + 1)) {
                    return false;
                }
            }
        }
        if (c == ']' || c == '>') {
            return false;
        }
        QByteArray token;
        while (!atEnd() && !isPdfWhitespace(peek()) && !isPdfDelimiter(peek())) {
            token.append(m_text[m_pos++]);
        }
        return !token.isEmpty();
    }

private:
    bool readLiteralString(QByteArray &out)
    {
        if (!consume('(')) {
            return false;
        }
        int depth = 1;
        while (!atEnd() && depth > 0) {
            const char c = m_text[m_pos++];
            if (c == '\\') {
                if (atEnd()) {
                    break;
                }
                const char escaped = m_text[m_pos++];
                switch (escaped) {
                case 'n':
                    out.append('\n');
                    break;
                case 'r':
                    out.append('\r');
                    break;
                case 't':
                    out.append('\t');
                    break;
                case 'b':
                    out.append('\b');
                    break;
                case 'f':
                    out.append('\f');
                    break;
                case '(':
                    out.append('(');
                    break;
                case ')':
                    out.append(')');
                    break;
                case '\\':
                    out.append('\\');
                    break;
                case '\r':
                    if (peek() == '\n') {
                        ++m_pos;
                    }
                    break;
                case '\n':
                    break;
                default:
                    if (escaped >= '0' && escaped <= '7') {
                        int value = escaped - '0';
                        for (int i = 0; i < 2 && !atEnd() && m_text[m_pos] >= '0'
                                        && m_text[m_pos] <= '7';
                             ++i) {
                            value = value * 8 + (m_text[m_pos++] - '0');
                        }
                        out.append(static_cast<char>(value & 0xFF));
                    } else {
                        out.append(escaped);
                    }
                }
            } else if (c == '(') {
                ++depth;
                out.append(c);
            } else if (c == ')') {
                --depth;
                if (depth > 0) {
                    out.append(c);
                }
            } else {
                out.append(c);
            }
        }
        return depth == 0;
    }

    bool readHexString(QByteArray &out)
    {
        if (!consume('<')) {
            return false;
        }
        QByteArray digits;
        while (!atEnd() && peek() != '>') {
            const char c = m_text[m_pos++];
            if (!isPdfWhitespace(c)) {
                digits.append(c);
            }
        }
        if (!consume('>')) {
            return false;
        }
        if (digits.size() % 2 != 0) {
            digits.append('0');
        }
        out = QByteArray::fromHex(digits);
        return true;
    }

    QByteArrayView m_text;
    int m_pos = 0;
};

/// PDF text strings are UTF-16BE with a BOM, UTF-8 with a BOM, or
/// PDFDocEncoding. PDFDocEncoding agrees with Latin-1 across ASCII and most
/// European text, which is enough for the informational signer metadata.
QString decodePdfText(const QByteArray &raw)
{
    if (raw.size() >= 2 && static_cast<unsigned char>(raw.at(0)) == 0xFE
        && static_cast<unsigned char>(raw.at(1)) == 0xFF) {
        QString text;
        text.reserve((raw.size() - 2) / 2);
        for (int i = 2; i + 1 < raw.size(); i += 2) {
            text.append(QChar((static_cast<unsigned char>(raw.at(i)) << 8)
                              | static_cast<unsigned char>(raw.at(i + 1))));
        }
        return text;
    }
    if (raw.size() >= 3 && static_cast<unsigned char>(raw.at(0)) == 0xEF
        && static_cast<unsigned char>(raw.at(1)) == 0xBB
        && static_cast<unsigned char>(raw.at(2)) == 0xBF) {
        return QString::fromUtf8(raw.mid(3));
    }
    return QString::fromLatin1(raw);
}

struct RangeSummary
{
    bool usable = false;
    QVector<QPair<qint64, qint64>> ranges;
    qint64 signedBytes = 0;
    qint64 uncoveredBytes = 0;
    qint64 tailStart = 0;
    qint64 tailLength = 0;
    bool gapMatchesContents = false;
    bool coversWholeFile = false;
    QString detail;
};

bool gapStringMatches(const QByteArray &fileBytes, qint64 offset, qint64 length,
                      const QByteArray &expected)
{
    if (length <= 0 || length > kMaxSignatureBytes * 2 + 8 || offset < 0
        || offset + length > fileBytes.size()) {
        return false;
    }
    PdfSyntaxScanner scanner(QByteArrayView(fileBytes).sliced(offset, length));
    scanner.skipSpace();
    QByteArray value;
    if (!scanner.readString(value)) {
        return false;
    }
    scanner.skipSpace();
    if (!scanner.atEnd()) {
        return false;
    }
    return value == expected;
}

RangeSummary summarizeRanges(const QByteArray &fileBytes,
                             const QVector<qint64> &byteRange,
                             const QByteArray &contents)
{
    RangeSummary summary;
    const qint64 fileSize = static_cast<qint64>(fileBytes.size());
    if (byteRange.size() < 4 || byteRange.size() % 2 != 0) {
        summary.detail = QStringLiteral(
            "The /ByteRange is missing or does not contain start/length pairs.");
        return summary;
    }

    qint64 previousEnd = 0;
    for (int i = 0; i + 1 < byteRange.size(); i += 2) {
        const qint64 start = byteRange.at(i);
        const qint64 length = byteRange.at(i + 1);
        if (start < 0 || length < 0 || start > fileSize || length > fileSize - start) {
            summary.detail = QStringLiteral(
                "The /ByteRange points outside the file.");
            return summary;
        }
        if (start < previousEnd) {
            summary.detail = QStringLiteral(
                "The /ByteRange entries overlap or are out of order.");
            return summary;
        }
        summary.ranges.append({start, length});
        previousEnd = start + length;
    }

    for (const auto &range : std::as_const(summary.ranges)) {
        summary.signedBytes += range.second;
    }

    const qint64 prefix = summary.ranges.first().first;
    const qint64 tailStart = summary.ranges.last().first + summary.ranges.last().second;
    const qint64 tailLength = fileSize - tailStart;
    summary.tailStart = tailStart;
    summary.tailLength = tailLength;

    qint64 extraGapBytes = 0;
    int gapCount = 0;
    qint64 firstGapStart = 0;
    qint64 firstGapLength = 0;
    for (int i = 1; i < summary.ranges.size(); ++i) {
        const qint64 gapStart =
            summary.ranges.at(i - 1).first + summary.ranges.at(i - 1).second;
        const qint64 gapLength = summary.ranges.at(i).first - gapStart;
        if (gapLength > 0) {
            ++gapCount;
            if (gapCount == 1) {
                firstGapStart = gapStart;
                firstGapLength = gapLength;
            } else {
                extraGapBytes += gapLength;
            }
        }
    }

    // The dictionary parser already bounded /Contents.
    summary.usable = true;
    summary.gapMatchesContents =
        gapCount == 1
        && gapStringMatches(fileBytes, firstGapStart, firstGapLength, contents);
    summary.coversWholeFile =
        prefix == 0 && tailLength == 0 && gapCount == 1
        && summary.gapMatchesContents;
    summary.uncoveredBytes = prefix + tailLength + extraGapBytes;
    if (gapCount == 1 && !summary.gapMatchesContents) {
        summary.uncoveredBytes += firstGapLength;
    }

    if (summary.coversWholeFile) {
        summary.detail = QStringLiteral(
            "The byte range covers every file byte exactly once except the "
            "signature contents.");
    } else if (tailLength > 0) {
        summary.detail = QStringLiteral(
            "%1 byte(s) follow the signed range; the file was changed after "
            "signing.").arg(tailLength);
    } else if (prefix > 0) {
        summary.detail = QStringLiteral(
            "%1 byte(s) precede the signed range.").arg(prefix);
    } else {
        summary.detail = QStringLiteral(
            "The /ByteRange does not match the /Contents hole in the file.");
    }
    return summary;
}

bool looksLikeIncrementalUpdate(const QByteArray &tail,
                                const QByteArray &signedEnd)
{
    if (tail.isEmpty()) {
        return false;
    }
    const QByteArray sample =
        tail.size() > 1024 * 1024 ? tail.right(1024 * 1024) : tail;
    const bool hasEof = sample.contains("%%EOF");
    const bool hasStartXref = sample.contains("startxref");
    const bool hasXref = sample.contains("xref") || sample.contains("/XRef");
    const bool hasObject = sample.contains(" obj");
    const bool signedRevisionEnds = signedEnd.trimmed().endsWith("%%EOF");
    return hasEof && hasStartXref && (hasXref || hasObject) && signedRevisionEnds;
}

#ifdef AVERUNIE_HAVE_OPENSSL

struct BioDeleter
{
    void operator()(BIO *bio) const { BIO_free(bio); }
};
struct CmsDeleter
{
    void operator()(CMS_ContentInfo *cms) const { CMS_ContentInfo_free(cms); }
};
struct StoreDeleter
{
    void operator()(X509_STORE *store) const { X509_STORE_free(store); }
};
struct StoreContextDeleter
{
    void operator()(X509_STORE_CTX *context) const { X509_STORE_CTX_free(context); }
};

using BioPtr = std::unique_ptr<BIO, BioDeleter>;
using CmsPtr = std::unique_ptr<CMS_ContentInfo, CmsDeleter>;
using StorePtr = std::unique_ptr<X509_STORE, StoreDeleter>;
using StoreContextPtr = std::unique_ptr<X509_STORE_CTX, StoreContextDeleter>;

QString opensslError()
{
    const unsigned long code = ERR_peek_last_error();
    if (code == 0) {
        return {};
    }
    char buffer[256] = {};
    ERR_error_string_n(code, buffer, sizeof(buffer));
    return QString::fromLatin1(buffer);
}

QString bioText(BIO *bio)
{
    char *data = nullptr;
    const long length = BIO_get_mem_data(bio, &data);
    if (length <= 0 || data == nullptr) {
        return {};
    }
    return QString::fromUtf8(data, static_cast<int>(length)).trimmed();
}

QString nameToText(const X509_NAME *name)
{
    if (name == nullptr) {
        return {};
    }
    BioPtr bio(BIO_new(BIO_s_mem()));
    if (!bio) {
        return {};
    }
    // OpenSSL 3 takes a const name; older LibreSSL builds do not.
    X509_NAME_print_ex(bio.get(), const_cast<X509_NAME *>(name), 0, XN_FLAG_RFC2253);
    return bioText(bio.get());
}

#ifdef _WIN32
void addSystemCertificates(X509_STORE *store, LPCWSTR name)
{
    HCERTSTORE handle = CertOpenSystemStoreW(0, name);
    if (handle == nullptr) {
        return;
    }
    PCCERT_CONTEXT context = nullptr;
    while ((context = CertEnumCertificatesInStore(handle, context)) != nullptr) {
        const unsigned char *encoded = context->pbCertEncoded;
        X509 *certificate =
            d2i_X509(nullptr, &encoded, static_cast<long>(context->cbCertEncoded));
        if (certificate != nullptr) {
            X509_STORE_add_cert(store, certificate);
            X509_free(certificate);
        }
    }
    CertCloseStore(handle, 0);
    // Duplicate and malformed certificates are expected; drop their errors.
    ERR_clear_error();
}
#endif

void loadSystemTrust(X509_STORE *store)
{
#ifdef _WIN32
    addSystemCertificates(store, L"ROOT");
    addSystemCertificates(store, L"CA");
#endif
    X509_STORE_set_default_paths(store);
}

bool isSelfSigned(X509 *certificate)
{
    if (certificate == nullptr) {
        return false;
    }
    if (X509_NAME_cmp(X509_get_subject_name(certificate),
                      X509_get_issuer_name(certificate))
        != 0) {
        return false;
    }
    EVP_PKEY *key = X509_get_pubkey(certificate);
    if (key == nullptr) {
        return false;
    }
    const int verified = X509_verify(certificate, key);
    EVP_PKEY_free(key);
    return verified == 1;
}

void assessTrust(CmsVerification &result, X509 *signer, STACK_OF(X509) *chain,
                 bool checkSystemTrust)
{
    if (!checkSystemTrust) {
        result.trust = CertificateTrust::Unknown;
        result.trustDetail = QStringLiteral("Certificate trust was not checked.");
        return;
    }
    if (signer == nullptr) {
        result.trust = CertificateTrust::Unknown;
        result.trustDetail = QStringLiteral("No signer certificate was found.");
        return;
    }

    StorePtr store(X509_STORE_new());
    StoreContextPtr context(X509_STORE_CTX_new());
    if (!store || !context) {
        result.trust = CertificateTrust::Unknown;
        result.trustDetail = QStringLiteral("The trust store could not be created.");
        return;
    }
    loadSystemTrust(store.get());
    if (X509_STORE_CTX_init(context.get(), store.get(), signer, chain) != 1) {
        result.trust = CertificateTrust::Unknown;
        result.trustDetail = QStringLiteral("The certificate chain could not be checked.");
        ERR_clear_error();
        return;
    }

    const int verified = X509_verify_cert(context.get());
    const int error = X509_STORE_CTX_get_error(context.get());
    if (verified == 1) {
        result.trust = CertificateTrust::Trusted;
        result.trustDetail = QStringLiteral(
            "The signer certificate chains to a root in the system trust store.");
    } else if (isSelfSigned(signer)) {
        result.trust = CertificateTrust::SelfSigned;
        result.trustDetail = QStringLiteral(
            "The signer certificate is self-signed and is not in the system "
            "trust store.");
    } else if (error == X509_V_ERR_CERT_HAS_EXPIRED
               || error == X509_V_ERR_CERT_NOT_YET_VALID
               || error == X509_V_ERR_ERROR_IN_CERT_NOT_BEFORE_FIELD
               || error == X509_V_ERR_ERROR_IN_CERT_NOT_AFTER_FIELD) {
        result.trust = CertificateTrust::Expired;
        result.trustDetail =
            QString::fromLatin1(X509_verify_cert_error_string(error));
    } else {
        result.trust = CertificateTrust::Untrusted;
        result.trustDetail =
            QString::fromLatin1(X509_verify_cert_error_string(error));
    }
    ERR_clear_error();
}

#endif // AVERUNIE_HAVE_OPENSSL

#ifdef AVERUNIE_HAVE_QPDF

QString objectText(QPDFObjectHandle object)
{
    if (object.isString()) {
        try {
            return QString::fromStdString(object.getUTF8Value()).trimmed();
        } catch (const std::exception &) {
            return QString::fromStdString(object.getStringValue()).trimmed();
        }
    }
    if (object.isName()) {
        QString name = QString::fromStdString(object.getName());
        if (name.startsWith(QLatin1Char('/'))) {
            name.remove(0, 1);
        }
        return name;
    }
    return {};
}

struct RawSignatureField
{
    QString name;
    QPDFObjectHandle value;
};

void collectSignatureFields(QPDFObjectHandle node, const QString &prefix,
                            QPDFObjectHandle inheritedType,
                            QPDFObjectHandle inheritedValue, int depth,
                            std::vector<RawSignatureField> &fields)
{
    if (depth > kMaxFieldDepth || !node.isDictionary()
        || static_cast<int>(fields.size()) >= kMaxSignatureFields) {
        return;
    }

    QString name = prefix;
    const QString partial = objectText(node.getKey("/T"));
    if (!partial.isEmpty()) {
        name = prefix.isEmpty() ? partial : prefix + QLatin1Char('.') + partial;
    }

    QPDFObjectHandle type = node.hasKey("/FT") ? node.getKey("/FT") : inheritedType;
    QPDFObjectHandle value = node.hasKey("/V") ? node.getKey("/V") : inheritedValue;

    std::vector<QPDFObjectHandle> children;
    QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            QPDFObjectHandle kid = kids.getArrayItem(index);
            if (kid.isDictionary()
                && (kid.hasKey("/T") || kid.hasKey("/FT") || kid.hasKey("/Kids"))) {
                children.push_back(kid);
            }
        }
    }

    if (children.empty() && type.isName() && objectText(type) == QStringLiteral("Sig")) {
        fields.push_back({name, value});
        return;
    }
    for (QPDFObjectHandle &child : children) {
        collectSignatureFields(child, name, type, value, depth + 1, fields);
    }
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    const std::string secret = password.toStdString();
    pdf.processFile(filename.c_str(), secret.c_str());
}

std::unexpected<Error> openError(const QString &password)
{
    if (password.isEmpty()) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The PDF could not be opened"),
                    QStringLiteral("It may be password protected or damaged. If it "
                                   "is protected, supply the document password."));
    }
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may "
                               "be damaged."));
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

QString certificateTrustName(CertificateTrust trust)
{
    switch (trust) {
    case CertificateTrust::Trusted:
        return QStringLiteral("Trusted");
    case CertificateTrust::Untrusted:
        return QStringLiteral("Untrusted");
    case CertificateTrust::SelfSigned:
        return QStringLiteral("Self-signed");
    case CertificateTrust::Expired:
        return QStringLiteral("Expired or not yet valid");
    case CertificateTrust::Unknown:
        break;
    }
    return QStringLiteral("Unknown");
}

Result<PdfSignatureDictionary> parseSignatureDictionary(
    const QByteArray &dictionaryText, const QString &fieldName)
{
    if (dictionaryText.size() > kMaxDictionaryText) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("The signature dictionary is too large"),
                    QStringLiteral("Only signature dictionaries up to %1 bytes "
                                   "are read.")
                        .arg(kMaxDictionaryText));
    }

    PdfSignatureDictionary dictionary;
    dictionary.fieldName = fieldName;

    PdfSyntaxScanner scanner{QByteArrayView(dictionaryText)};
    scanner.skipSpace();
    if (!scanner.consumeWord("<<")) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The signature value is not a PDF dictionary"));
    }

    while (true) {
        scanner.skipSpace();
        if (scanner.consumeWord(">>")) {
            break;
        }
        if (scanner.atEnd() || scanner.peek() != '/') {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The signature dictionary is malformed"));
        }
        const QString key = scanner.readName();
        scanner.skipSpace();

        if (key == QStringLiteral("ByteRange")) {
            if (!scanner.consume('[')) {
                if (!scanner.skipValue()) {
                    return fail(ErrorCode::InvalidDocument,
                                QStringLiteral("The /ByteRange is malformed"));
                }
                continue;
            }
            QVector<qint64> values;
            while (true) {
                scanner.skipSpace();
                if (scanner.consume(']')) {
                    break;
                }
                qint64 value = 0;
                if (!scanner.readNumber(value)) {
                    return fail(ErrorCode::InvalidDocument,
                                QStringLiteral("The /ByteRange is malformed"));
                }
                values.append(value);
            }
            dictionary.byteRange = values;
        } else if (key == QStringLiteral("Contents")) {
            QByteArray value;
            if (!scanner.readString(value)) {
                if (!scanner.skipValue()) {
                    return fail(ErrorCode::InvalidDocument,
                                QStringLiteral("The /Contents is malformed"));
                }
                continue;
            }
            if (value.size() > kMaxSignatureBytes) {
                return fail(ErrorCode::ResourceLimit,
                            QStringLiteral("The signature is too large"),
                            QStringLiteral("Only signatures up to %1 bytes are "
                                           "read.")
                                .arg(kMaxSignatureBytes));
            }
            dictionary.contents = value;
        } else if (key == QStringLiteral("Filter")
                   || key == QStringLiteral("SubFilter")) {
            if (scanner.peek() == '/') {
                const QString name = scanner.readName();
                if (key == QStringLiteral("Filter")) {
                    dictionary.filter = name;
                } else {
                    dictionary.subFilter = name;
                }
            } else if (!scanner.skipValue()) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("The signature dictionary is malformed"));
            }
        } else if (key == QStringLiteral("M") || key == QStringLiteral("Name")
                   || key == QStringLiteral("Reason")) {
            QByteArray raw;
            if (scanner.readString(raw)) {
                const QString text = decodePdfText(raw);
                if (key == QStringLiteral("M")) {
                    dictionary.signingTime = text;
                } else if (key == QStringLiteral("Name")) {
                    dictionary.signerName = text;
                } else {
                    dictionary.reason = text;
                }
            } else if (!scanner.skipValue()) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("The signature dictionary is malformed"));
            }
        } else if (!scanner.skipValue()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The signature dictionary is malformed"));
        }
    }

    dictionary.present = true;
    return dictionary;
}

PdfSignatureVerification verifySignature(const QByteArray &fileBytes,
                                         const PdfSignatureDictionary &dictionary,
                                         bool checkSystemTrust)
{
    PdfSignatureVerification result;
    result.fieldName = dictionary.fieldName;
    result.dictionary = dictionary;
    result.dictionaryParsed = dictionary.present;

    const RangeSummary ranges =
        summarizeRanges(fileBytes, dictionary.byteRange, dictionary.contents);
    result.coverage.byteRangeUsable = ranges.usable;
    result.coverage.signedBytes = ranges.signedBytes;
    result.coverage.uncoveredBytes = ranges.uncoveredBytes;
    result.coverage.gapMatchesContents = ranges.gapMatchesContents;
    result.coverage.coversWholeFile = ranges.coversWholeFile;
    result.coverage.detail = ranges.detail;

    if (ranges.usable) {
        result.coverage.modifiedAfterSigning = !ranges.coversWholeFile;
        if (ranges.tailLength > 0) {
            const QByteArray tail =
                fileBytes.mid(ranges.tailStart, ranges.tailLength);
            const qint64 signedEnd = ranges.ranges.last().first + ranges.ranges.last().second;
            const QByteArray signedTail =
                fileBytes.mid(signedEnd - std::min<qint64>(signedEnd, 64),
                              std::min<qint64>(signedEnd, 64));
            result.coverage.trailingDataLooksLikeIncrementalUpdate =
                looksLikeIncrementalUpdate(tail, signedTail);
        }
    }

    if (dictionary.contents.isEmpty()) {
        result.cms.failure =
            QStringLiteral("The signature dictionary has no /Contents.");
        return result;
    }
    if (!dictionary.subFilter.isEmpty()
        && dictionary.subFilter != QStringLiteral("adbe.pkcs7.detached")
        && dictionary.subFilter != QStringLiteral("ETSI.CAdES.detached")) {
        result.cms.failure = QStringLiteral(
            "The /SubFilter \"%1\" is not supported; only detached CMS/PKCS#7 "
            "signatures are verified.").arg(dictionary.subFilter);
        return result;
    }
    if (!ranges.usable) {
        result.cms.failure = QStringLiteral(
            "The byte range is not usable, so the signed bytes cannot be read.");
        return result;
    }

    QByteArray signedData;
    for (const auto &range : std::as_const(ranges.ranges)) {
        signedData.append(fileBytes.constData() + range.first, range.second);
    }
    result.cms = verifyDetachedCms(dictionary.contents, signedData, checkSystemTrust);
    return result;
}

CmsVerification verifyDetachedCms(const QByteArray &cmsDer,
                                  const QByteArray &signedData,
                                  bool checkSystemTrust)
{
    CmsVerification result;
#ifndef AVERUNIE_HAVE_OPENSSL
    Q_UNUSED(signedData);
    Q_UNUSED(checkSystemTrust);
    result.failure = QStringLiteral(
        "This build was compiled without OpenSSL, so signatures cannot be "
        "cryptographically verified.");
    return result;
#else
    if (cmsDer.isEmpty()) {
        result.failure = QStringLiteral("The signature contains no data.");
        return result;
    }
    if (cmsDer.size() > kMaxSignatureBytes) {
        result.failure = QStringLiteral("The signature is too large.");
        return result;
    }

    const unsigned char *cursor =
        reinterpret_cast<const unsigned char *>(cmsDer.constData());
    CmsPtr cms(d2i_CMS_ContentInfo(nullptr, &cursor, cmsDer.size()));
    if (!cms) {
        result.failure =
            QStringLiteral("The signature data is not a CMS/PKCS#7 structure.");
        ERR_clear_error();
        return result;
    }
    result.cmsParsed = true;

    STACK_OF(CMS_SignerInfo) *signers = CMS_get0_SignerInfos(cms.get());
    result.signerCount = signers ? sk_CMS_SignerInfo_num(signers) : 0;

    // The embedded certificates are kept for the math check and trust check.
    STACK_OF(X509) *chain = CMS_get1_certs(cms.get());

    {
        BioPtr input(BIO_new_mem_buf(signedData.constData(), signedData.size()));
        BioPtr output(BIO_new(BIO_s_mem()));
        StorePtr mathStore(X509_STORE_new());
        if (chain != nullptr && mathStore) {
            for (int i = 0; i < sk_X509_num(chain); ++i) {
                X509_STORE_add_cert(mathStore.get(), sk_X509_value(chain, i));
            }
            ERR_clear_error();
        }
        const int verified =
            input && output
            ? CMS_verify(cms.get(), chain, mathStore.get(), input.get(),
                         output.get(), CMS_BINARY | CMS_NO_SIGNER_CERT_VERIFY)
            : 0;
        result.signatureValid = verified == 1;
        if (!result.signatureValid) {
            result.failure = opensslError();
            if (result.failure.isEmpty()) {
                result.failure = QStringLiteral(
                    "The signature does not match the signed bytes.");
            }
        }
        ERR_clear_error();
    }

    if (signers != nullptr && sk_CMS_SignerInfo_num(signers) > 0) {
        CMS_SignerInfo *signerInfo = sk_CMS_SignerInfo_value(signers, 0);
        X509_ALGOR *digestAlgorithm = nullptr;
        X509_ALGOR *signatureAlgorithm = nullptr;
        X509 *signer = nullptr;
        EVP_PKEY *key = nullptr;
        CMS_SignerInfo_get0_algs(signerInfo, &key, &signer, &digestAlgorithm,
                                 &signatureAlgorithm);
        if (digestAlgorithm != nullptr) {
            const ASN1_OBJECT *object = nullptr;
            X509_ALGOR_get0(&object, nullptr, nullptr, digestAlgorithm);
            if (object != nullptr) {
                const int nid = OBJ_obj2nid(object);
                if (nid != NID_undef) {
                    const char *longName = OBJ_nid2ln(nid);
                    const char *shortName = OBJ_nid2sn(nid);
                    result.digestAlgorithm =
                        longName ? QString::fromLatin1(longName)
                                 : QString::fromLatin1(shortName ? shortName : "");
                }
            }
        }
        if (signer != nullptr) {
            result.signerSubject = nameToText(X509_get_subject_name(signer));
            result.signerIssuer = nameToText(X509_get_issuer_name(signer));
        }

        const int signingTimeIndex =
            CMS_signed_get_attr_by_NID(signerInfo, NID_pkcs9_signingTime, -1);
        if (signingTimeIndex >= 0) {
            X509_ATTRIBUTE *attribute =
                CMS_signed_get_attr(signerInfo, signingTimeIndex);
            const ASN1_TYPE *value =
                attribute ? X509_ATTRIBUTE_get0_type(attribute, 0) : nullptr;
            ASN1_TIME *time = nullptr;
            if (value != nullptr) {
                if (value->type == V_ASN1_UTCTIME) {
                    time = value->value.utctime;
                } else if (value->type == V_ASN1_GENERALIZEDTIME) {
                    time = value->value.generalizedtime;
                }
            }
            if (time != nullptr) {
                BioPtr text(BIO_new(BIO_s_mem()));
                if (text) {
                    ASN1_TIME_print(text.get(), time);
                    result.signingTimeAttribute = bioText(text.get());
                }
            }
        }
        result.timestampTokenPresent =
            CMS_unsigned_get_attr_by_OBJ(
                signerInfo, OBJ_nid2obj(NID_id_smime_aa_timeStampToken), -1)
            >= 0;

        assessTrust(result, signer, chain, checkSystemTrust);
    }

    if (chain != nullptr) {
        sk_X509_pop_free(chain, X509_free);
    }
    return result;
#endif
}

QString PdfSignatureVerification::summaryLine() const
{
    QStringList parts;
    parts << (fieldName.isEmpty() ? QStringLiteral("(unnamed field)") : fieldName);
    if (!dictionaryParsed) {
        parts << QStringLiteral("signature dictionary not parsed");
        return parts.join(QStringLiteral(", "));
    }
    parts << (cms.signatureValid ? QStringLiteral("cryptographically verified")
                                : QStringLiteral("NOT cryptographically verified"));
    parts << QStringLiteral("certificate: %1").arg(certificateTrustName(cms.trust));
    if (!cms.digestAlgorithm.isEmpty()) {
        parts << cms.digestAlgorithm;
    }
    if (!coverage.coversWholeFile) {
        parts << QStringLiteral("does not cover the whole file");
    }
    return parts.join(QStringLiteral(", "));
}

bool PdfSignatureVerificationReport::anyCryptographicallyVerified() const
{
    for (const PdfSignatureVerification &signature : signatures) {
        if (signature.cryptographicallyVerified()) {
            return true;
        }
    }
    return false;
}

bool PdfSignatureVerificationReport::anyCertificateTrusted() const
{
    for (const PdfSignatureVerification &signature : signatures) {
        if (signature.certificateTrusted()) {
            return true;
        }
    }
    return false;
}

QString PdfSignatureVerificationReport::summary() const
{
    QStringList lines;
    lines << QStringLiteral("File: %1").arg(path);
    lines << (opened ? QStringLiteral("Opened: yes.") : QStringLiteral("Opened: no."));
    if (!checked) {
        lines << QStringLiteral("Signatures: not verified.");
        return lines.join(QLatin1Char('\n'));
    }
    lines << QStringLiteral("Signature fields: %1.").arg(static_cast<int>(signatures.size()));
    for (const PdfSignatureVerification &signature : signatures) {
        lines << QStringLiteral("- %1").arg(signature.summaryLine());
    }
    lines << QStringLiteral(
        "Cryptographic validity and certificate trust are reported separately: "
        "a valid signature does not make the certificate trusted, and a trusted "
        "certificate does not make the signature valid.");
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PdfSignatureVerificationRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to verify."));
    }
    return {};
}

bool SignatureVerifier::isAvailable()
{
#if defined(AVERUNIE_HAVE_QPDF) && defined(AVERUNIE_HAVE_OPENSSL)
    return true;
#else
    return false;
#endif
}

QString SignatureVerifier::unavailableReason()
{
#if !defined(AVERUNIE_HAVE_QPDF)
    return QStringLiteral(
        "This build was compiled without qpdf. Install qpdf and rebuild to "
        "verify PDF signatures.");
#elif !defined(AVERUNIE_HAVE_OPENSSL)
    return QStringLiteral(
        "This build was compiled without OpenSSL, so signatures cannot be "
        "cryptographically verified.");
#else
    return {};
#endif
}

Result<PdfSignatureVerificationReport> SignatureVerifier::verify(
    const PdfSignatureVerificationRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"),
                    request.path);
    }

    PdfSignatureVerificationReport report;
    report.path = QFileInfo(request.path).absoluteFilePath();

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF signature verification is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.path, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        report.opened = true;
        report.checked = true;

        QPDFObjectHandle root = pdf.getRoot();
        QPDFObjectHandle pages = root.getKey("/Pages");
        if (pages.isDictionary()) {
            QPDFObjectHandle count = pages.getKey("/Count");
            if (count.isInteger() && count.getIntValue() > kMaxPageCount) {
                return fail(ErrorCode::ResourceLimit,
                            QStringLiteral("The PDF has too many pages"),
                            QStringLiteral("Only documents up to %1 pages are "
                                           "verified.")
                                .arg(kMaxPageCount));
            }
        }

        QFile file(request.path);
        if (!file.open(QIODevice::ReadOnly)) {
            return fail(ErrorCode::PermissionDenied,
                        QStringLiteral("The PDF could not be read"),
                        file.errorString());
        }
        const QByteArray fileBytes = file.readAll();
        if (fileBytes.size() != file.size()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The PDF could not be read completely"),
                        file.errorString());
        }

        std::vector<RawSignatureField> fields;
        QPDFObjectHandle acroForm = root.getKey("/AcroForm");
        if (!acroForm.isDictionary()) {
            report.notes << QStringLiteral(
                "No AcroForm was found. Signatures that are not attached to form "
                "fields are not reported.");
        } else {
            QPDFObjectHandle entries = acroForm.getKey("/Fields");
            if (entries.isArray()) {
                for (int index = 0; index < entries.getArrayNItems(); ++index) {
                    collectSignatureFields(entries.getArrayItem(index), QString(),
                                            {}, {}, 0, fields);
                }
            }
            if (fields.empty()) {
                report.notes << QStringLiteral("No signature fields were found.");
            }
        }

        for (const RawSignatureField &field : fields) {
            PdfSignatureVerification entry;
            entry.fieldName = field.name;
            if (!field.value.isDictionary()) {
                report.notes << QStringLiteral(
                    "The signature field \"%1\" is empty; the document is not "
                    "signed there.").arg(field.name);
                report.signatures.push_back(entry);
                continue;
            }

            std::string dictionaryText;
            try {
                dictionaryText = field.value.unparseResolved();
            } catch (const std::exception &exception) {
                report.notes << QStringLiteral(
                    "The signature dictionary of \"%1\" could not be read: %2")
                                    .arg(field.name,
                                         QString::fromUtf8(exception.what()));
                report.signatures.push_back(entry);
                continue;
            }
            if (static_cast<qint64>(dictionaryText.size()) > kMaxDictionaryText) {
                report.notes << QStringLiteral(
                    "The signature dictionary of \"%1\" is too large and was "
                    "skipped.").arg(field.name);
                report.signatures.push_back(entry);
                continue;
            }

            const auto dictionary = parseSignatureDictionary(
                QByteArray::fromStdString(dictionaryText), field.name);
            if (!dictionary) {
                report.notes << QStringLiteral(
                    "The signature dictionary of \"%1\" could not be parsed: %2")
                                    .arg(field.name, dictionary.error().toString());
                report.signatures.push_back(entry);
                continue;
            }
            report.signatures.push_back(verifySignature(fileBytes, *dictionary));
        }
        return report;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF signatures could not be verified"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
