#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>

#include <utility>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "formats/archive/ZipArchive.h"

namespace averunie {

/// Safety limits for a single XML part. `allowDocumentType` exists because
/// EPUB XHTML commonly ships a DOCTYPE; the declaration is never fetched, it
/// is only tolerated. Entity references are always rejected.
struct XmlLimits
{
    qint64 maximumBytes = 32LL * 1024 * 1024;
    int maximumDepth = 256;
    bool allowDocumentType = false;
    bool allowEntityReferences = false;
};

/// A QXmlStreamReader wrapper that enforces size, depth, and entity rules.
/// External entities are never resolved by QXmlStreamReader, and this wrapper
/// additionally rejects any entity reference outright.
class SecureXmlReader
{
public:
    explicit SecureXmlReader(QByteArray data, XmlLimits limits = {});

    SecureXmlReader(const SecureXmlReader &) = delete;
    SecureXmlReader &operator=(const SecureXmlReader &) = delete;

    /// Reads the next token, enforcing the limits. Returns false at the end of
    /// the document or after a security or parse failure.
    bool readNext();

    /// Reads the text of the current element and keeps the depth counter
    /// consistent even though child tokens are consumed internally.
    QString readElementText();

    [[nodiscard]] QXmlStreamReader &stream() { return m_reader; }
    [[nodiscard]] const QXmlStreamReader &stream() const { return m_reader; }
    [[nodiscard]] bool hasError() const;
    [[nodiscard]] QString errorString() const;

private:
    void fail(const QString &message);

    QByteArray m_data;
    QXmlStreamReader m_reader;
    XmlLimits m_limits;
    int m_depth = 0;
    bool m_securityFailure = false;
    QString m_securityMessage;
};

/// Returns the value of an attribute by local name, optionally restricted to a
/// prefix. OOXML and ODF both rely heavily on prefixed attributes.
[[nodiscard]] QString xmlAttribute(const QXmlStreamAttributes &attributes, const QString &localName,
                                   const QString &prefix = {});

struct Relationship
{
    QString id;
    QString type;
    QString target;
    bool external = false;
};

/// A ZIP package with helpers for the parts shared by OOXML, ODF, and EPUB.
class OfficePackage
{
public:
    OfficePackage() = default;
    explicit OfficePackage(ZipArchive archive);

    [[nodiscard]] static Result<OfficePackage> open(const QString &path, const ZipLimits &limits = {});

    [[nodiscard]] bool hasPart(const QString &name) const;
    [[nodiscard]] Result<QByteArray> readPart(const QString &name) const;
    [[nodiscard]] Result<QString> readTextPart(const QString &name) const;
    [[nodiscard]] QStringList partNames() const;
    [[nodiscard]] const ZipArchive &archive() const { return m_archive; }

    /// Parses every XML part with the given suffixes through SecureXmlReader
    /// and fails if any part is malformed or violates the XML limits. Adapters
    /// use this so a rejected entity declaration can never be silently
    /// swallowed into an empty document.
    [[nodiscard]] Status validateXmlParts(
        const QStringList &suffixes = {QStringLiteral("xml"), QStringLiteral("rels")},
        XmlLimits limits = {}) const;

    /// Reads the relationships part that belongs to `sourcePart` and resolves
    /// internal targets relative to it.
    [[nodiscard]] Result<QHash<QString, Relationship>> readRelationships(const QString &sourcePart) const;

    /// Resolves a relative part target against the folder of `sourcePart`.
    [[nodiscard]] static QString resolvePart(const QString &sourcePart, const QString &target);
    [[nodiscard]] static QString relationshipsPartFor(const QString &sourcePart);
    [[nodiscard]] static QString mimeTypeForPart(const QString &name);

private:
    ZipArchive m_archive;
};

/// Reads docProps/core.xml from an OOXML package into the canonical metadata.
void readCoreProperties(const OfficePackage &package, Metadata &metadata);

/// Accumulates canonical blocks into pages while keeping ids, reading order,
/// and plain text consistent across every office and EPUB adapter.
class DocumentBuilder
{
public:
    DocumentBuilder(QString path, QString formatId, QString producerId);

    void setMimeType(const QString &mimeType);
    [[nodiscard]] Metadata &metadata() { return m_document.metadata; }

    void startPage(QSizeF sizePoints = QSizeF(595.0, 842.0));
    void addBlock(Block block);
    void addParagraph(const QString &text, BlockType type = BlockType::Paragraph,
                      int headingLevel = 0, int listLevel = 0, const QString &marker = {});
    void addTable(TableData table);
    void addImage(ImageData image);
    void addLink(const QString &uri, const QString &label);
    [[nodiscard]] Document finish();

private:
    void flushPage();

    Document m_document;
    Page m_page;
    ObjectId m_nextId = 1;
    bool m_pageOpen = false;
};

} // namespace averunie
