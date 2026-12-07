#include "OfficePackage.h"

#include <QDateTime>
#include <QFileInfo>
#include <QMap>

#include <utility>

namespace averunie {

SecureXmlReader::SecureXmlReader(QByteArray data, XmlLimits limits)
    : m_data(std::move(data))
    , m_reader(m_data)
    , m_limits(limits)
{
    if (static_cast<qint64>(m_data.size()) > m_limits.maximumBytes) {
        fail(QStringLiteral("The XML part is larger than the allowed limit."));
    }
    // QXmlStreamReader never fetches external entities, but it can silently
    // expand internal ones. Reject every entity declaration unless the caller
    // explicitly opted in, which also blocks entity-expansion attacks.
    if (!m_limits.allowEntityReferences && m_data.contains("<!ENTITY")) {
        fail(QStringLiteral("XML entity declarations are not allowed."));
    }
}

void SecureXmlReader::fail(const QString &message)
{
    m_securityFailure = true;
    m_securityMessage = message;
}

bool SecureXmlReader::readNext()
{
    if (m_securityFailure) {
        return false;
    }
    m_reader.readNext();
    const QXmlStreamReader::TokenType token = m_reader.tokenType();
    switch (token) {
    case QXmlStreamReader::DTD:
        if (!m_limits.allowDocumentType) {
            fail(QStringLiteral("XML document type declarations are not allowed."));
            return false;
        }
        break;
    case QXmlStreamReader::EntityReference:
        if (!m_limits.allowEntityReferences) {
            fail(QStringLiteral("XML entity references are not resolved."));
            return false;
        }
        break;
    case QXmlStreamReader::StartElement:
        ++m_depth;
        if (m_depth > m_limits.maximumDepth) {
            fail(QStringLiteral("The XML document is nested too deeply."));
            return false;
        }
        break;
    case QXmlStreamReader::EndElement:
        if (m_depth > 0) {
            --m_depth;
        }
        break;
    case QXmlStreamReader::Invalid:
    case QXmlStreamReader::EndDocument:
        return false;
    default:
        break;
    }
    return !m_reader.hasError();
}

QString SecureXmlReader::readElementText()
{
    const QString text = m_reader.readElementText(QXmlStreamReader::SkipChildElements);
    if (m_depth > 0) {
        --m_depth;
    }
    if (m_reader.hasError()) {
        fail(m_reader.errorString());
    }
    return text;
}

bool SecureXmlReader::hasError() const
{
    return m_securityFailure || m_reader.hasError();
}

QString SecureXmlReader::errorString() const
{
    return m_securityFailure ? m_securityMessage : m_reader.errorString();
}

QString xmlAttribute(const QXmlStreamAttributes &attributes, const QString &localName, const QString &prefix)
{
    for (const QXmlStreamAttribute &attribute : attributes) {
        if (attribute.name() != localName) {
            continue;
        }
        if (!prefix.isEmpty() && attribute.prefix() != prefix) {
            continue;
        }
        return attribute.value().toString();
    }
    return {};
}

OfficePackage::OfficePackage(ZipArchive archive)
    : m_archive(std::move(archive))
{
}

Result<OfficePackage> OfficePackage::open(const QString &path, const ZipLimits &limits)
{
    ZipArchive archive;
    const Status status = archive.open(path, limits);
    if (!status) {
        return std::unexpected(status.error());
    }
    return OfficePackage(std::move(archive));
}

bool OfficePackage::hasPart(const QString &name) const
{
    return m_archive.contains(name);
}

Result<QByteArray> OfficePackage::readPart(const QString &name) const
{
    return m_archive.read(name);
}

Result<QString> OfficePackage::readTextPart(const QString &name) const
{
    const Result<QByteArray> data = m_archive.read(name);
    if (!data) {
        return std::unexpected(data.error());
    }
    return QString::fromUtf8(*data);
}

QStringList OfficePackage::partNames() const
{
    return m_archive.entryNames();
}

Status OfficePackage::validateXmlParts(const QStringList &suffixes, XmlLimits limits) const
{
    for (const QString &name : partNames()) {
        const QString suffix = name.section(QLatin1Char('.'), -1).toLower();
        if (!suffixes.contains(suffix)) {
            continue;
        }
        const Result<QByteArray> data = readPart(name);
        if (!data) {
            return std::unexpected(data.error());
        }
        SecureXmlReader reader(*data, limits);
        while (reader.readNext()) {
        }
        if (reader.hasError()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The document contains invalid XML"),
                        name + QStringLiteral(": ") + reader.errorString());
        }
    }
    return {};
}

Result<QHash<QString, Relationship>> OfficePackage::readRelationships(const QString &sourcePart) const
{
    QHash<QString, Relationship> relationships;
    const QString relsPart = relationshipsPartFor(sourcePart);
    if (!m_archive.contains(relsPart)) {
        return relationships;
    }
    const Result<QByteArray> data = m_archive.read(relsPart);
    if (!data) {
        return std::unexpected(data.error());
    }
    SecureXmlReader reader(*data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (!xml.isStartElement() || xml.name() != QStringLiteral("Relationship")) {
            continue;
        }
        Relationship relationship;
        relationship.id = xmlAttribute(xml.attributes(), QStringLiteral("Id"));
        relationship.type = xmlAttribute(xml.attributes(), QStringLiteral("Type"));
        relationship.target = xmlAttribute(xml.attributes(), QStringLiteral("Target"));
        relationship.external = xmlAttribute(xml.attributes(), QStringLiteral("TargetMode"))
            == QStringLiteral("External");
        if (!relationship.external) {
            relationship.target = resolvePart(sourcePart, relationship.target);
        }
        if (!relationship.id.isEmpty()) {
            relationships.insert(relationship.id, relationship);
        }
    }
    if (reader.hasError()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Could not read the package relationships"), reader.errorString());
    }
    return relationships;
}

QString OfficePackage::resolvePart(const QString &sourcePart, const QString &target)
{
    if (target.isEmpty()) {
        return {};
    }
    if (target.contains(QStringLiteral("://"))) {
        return target;
    }
    QString combined;
    if (target.startsWith(QLatin1Char('/'))) {
        combined = target.mid(1);
    } else {
        const qsizetype slash = sourcePart.lastIndexOf(QLatin1Char('/'));
        const QString base = slash >= 0 ? sourcePart.left(slash) : QString();
        combined = base.isEmpty() ? target : base + QLatin1Char('/') + target;
    }
    QStringList segments;
    for (const QString &segment : combined.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (segment == QLatin1String(".")) {
            continue;
        }
        if (segment == QLatin1String("..")) {
            if (!segments.isEmpty()) {
                segments.removeLast();
            }
            continue;
        }
        segments.append(segment);
    }
    return segments.join(QLatin1Char('/'));
}

QString OfficePackage::relationshipsPartFor(const QString &sourcePart)
{
    const qsizetype slash = sourcePart.lastIndexOf(QLatin1Char('/'));
    const QString directory = slash >= 0 ? sourcePart.left(slash) : QString();
    const QString file = slash >= 0 ? sourcePart.mid(slash + 1) : sourcePart;
    if (file.isEmpty()) {
        return QStringLiteral("_rels/.rels");
    }
    QString result;
    if (!directory.isEmpty()) {
        result += directory;
        result += QLatin1Char('/');
    }
    result += QStringLiteral("_rels/");
    result += file;
    result += QStringLiteral(".rels");
    return result;
}

QString OfficePackage::mimeTypeForPart(const QString &name)
{
    const QString suffix = QFileInfo(name).suffix().toLower();
    if (suffix == QLatin1String("png")) {
        return QStringLiteral("image/png");
    }
    if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")) {
        return QStringLiteral("image/jpeg");
    }
    if (suffix == QLatin1String("gif")) {
        return QStringLiteral("image/gif");
    }
    if (suffix == QLatin1String("svg")) {
        return QStringLiteral("image/svg+xml");
    }
    if (suffix == QLatin1String("tif") || suffix == QLatin1String("tiff")) {
        return QStringLiteral("image/tiff");
    }
    if (suffix == QLatin1String("bmp")) {
        return QStringLiteral("image/bmp");
    }
    if (suffix == QLatin1String("webp")) {
        return QStringLiteral("image/webp");
    }
    if (suffix == QLatin1String("emf")) {
        return QStringLiteral("image/emf");
    }
    if (suffix == QLatin1String("wmf")) {
        return QStringLiteral("image/wmf");
    }
    if (suffix == QLatin1String("xhtml") || suffix == QLatin1String("html")) {
        return QStringLiteral("application/xhtml+xml");
    }
    return QStringLiteral("application/octet-stream");
}

void readCoreProperties(const OfficePackage &package, Metadata &metadata)
{
    if (!package.hasPart(QStringLiteral("docProps/core.xml"))) {
        return;
    }
    const Result<QByteArray> data = package.readPart(QStringLiteral("docProps/core.xml"));
    if (!data) {
        return;
    }
    SecureXmlReader reader(*data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (!xml.isStartElement() || xml.name() == QStringLiteral("coreProperties")) {
            continue;
        }
        const QString name = xml.name().toString();
        const QString text = reader.readElementText();
        if (name == QLatin1String("title")) {
            metadata.title = text;
        } else if (name == QLatin1String("creator")) {
            metadata.author = text;
        } else if (name == QLatin1String("lastModifiedBy") && metadata.author.isEmpty()) {
            metadata.author = text;
        } else if (name == QLatin1String("subject")) {
            metadata.subject = text;
        } else if (name == QLatin1String("keywords")) {
            metadata.keywords = text;
        } else if (name == QLatin1String("language")) {
            metadata.language = text;
        } else if (name == QLatin1String("created")) {
            metadata.created = QDateTime::fromString(text, Qt::ISODate);
        } else if (name == QLatin1String("modified")) {
            metadata.modified = QDateTime::fromString(text, Qt::ISODate);
        }
    }
}

DocumentBuilder::DocumentBuilder(QString path, QString formatId, QString producerId)
{
    m_document.sourcePath = QFileInfo(path).absoluteFilePath();
    m_document.displayName = QFileInfo(path).fileName();
    m_document.format = std::move(formatId);
    m_document.producerAdapter = std::move(producerId);
    m_document.provenance = Provenance::Extracted;
    m_page.index = 0;
}

void DocumentBuilder::setMimeType(const QString &mimeType)
{
    m_document.mimeType = mimeType;
}

void DocumentBuilder::startPage(QSizeF sizePoints)
{
    if (m_pageOpen) {
        flushPage();
    }
    m_page = Page{};
    m_page.index = static_cast<int>(m_document.pages.size());
    m_page.sizePoints = sizePoints;
    m_pageOpen = true;
}

void DocumentBuilder::flushPage()
{
    if (!m_pageOpen) {
        return;
    }
    m_page.id = static_cast<ObjectId>(m_document.pages.size() + 1);
    m_document.pages.append(std::move(m_page));
    m_page = Page{};
    m_pageOpen = false;
}

void DocumentBuilder::addBlock(Block block)
{
    if (!m_pageOpen) {
        startPage();
    }
    block.id = m_nextId++;
    block.readingOrder = static_cast<int>(m_page.blocks.size());
    if (!block.text.isEmpty()) {
        if (!m_page.plainText.isEmpty()) {
            m_page.plainText += QLatin1Char('\n');
        }
        m_page.plainText += block.text;
    }
    m_page.blocks.append(std::move(block));
}

void DocumentBuilder::addParagraph(const QString &text, BlockType type, int headingLevel,
                                   int listLevel, const QString &marker)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    Block block;
    block.type = type;
    block.text = trimmed;
    block.headingLevel = headingLevel;
    block.listLevel = listLevel;
    if (type == BlockType::List) {
        ListItem item;
        item.id = m_nextId++;
        item.level = listLevel;
        item.marker = marker;
        TextSpan span;
        span.text = trimmed;
        item.spans.append(span);
        block.listItems.append(item);
    }
    addBlock(std::move(block));
}

void DocumentBuilder::addTable(TableData table)
{
    if (table.cells.isEmpty()) {
        return;
    }
    QMap<int, QMap<int, QString>> grid;
    for (TableCell &cell : table.cells) {
        if (cell.id == 0) {
            cell.id = m_nextId++;
        }
        if (!cell.text.isEmpty()) {
            grid[cell.row].insert(cell.column, cell.text);
        }
    }
    QStringList lines;
    for (auto row = grid.cbegin(); row != grid.cend(); ++row) {
        QStringList parts;
        for (auto column = row.value().cbegin(); column != row.value().cend(); ++column) {
            parts << column.value();
        }
        if (!parts.isEmpty()) {
            lines << parts.join(QStringLiteral(" | "));
        }
    }
    Block block;
    block.type = BlockType::Table;
    block.table = std::move(table);
    block.text = lines.join(QLatin1Char('\n'));
    addBlock(std::move(block));
}

void DocumentBuilder::addImage(ImageData image)
{
    Block block;
    block.type = BlockType::Image;
    block.text = image.altText;
    block.image = std::move(image);
    addBlock(std::move(block));
}

void DocumentBuilder::addLink(const QString &uri, const QString &label)
{
    if (uri.isEmpty()) {
        return;
    }
    Block block;
    block.type = BlockType::Link;
    block.text = label;
    block.link.uri = uri;
    block.link.label = label;
    addBlock(std::move(block));
}

Document DocumentBuilder::finish()
{
    flushPage();
    if (m_document.pages.isEmpty()) {
        Page page;
        page.id = 1;
        page.index = 0;
        m_document.pages.append(page);
    }
    m_document.metadata.pageCount = static_cast<int>(m_document.pages.size());
    return std::move(m_document);
}

} // namespace averunie
