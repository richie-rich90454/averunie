#include "DocxAdapter.h"

#include <QHash>

#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

int headingLevelForStyle(const QString &styleId, const QHash<QString, QString> &styleNames)
{
    if (styleId.isEmpty()) {
        return 0;
    }
    const QString name = styleNames.value(styleId, styleId);
    const QString lower = name.toLower();
    if (lower.startsWith(QStringLiteral("heading"))) {
        qsizetype index = lower.size();
        while (index > 0 && lower.at(index - 1).isDigit()) {
            --index;
        }
        bool ok = false;
        const int level = lower.mid(index).toInt(&ok);
        return ok && level > 0 ? level : 1;
    }
    if (lower == QLatin1String("title") || lower == QLatin1String("subtitle")) {
        return 1;
    }
    return 0;
}

QHash<QString, QString> readStyleNames(const OfficePackage &package)
{
    QHash<QString, QString> names;
    if (!package.hasPart(QStringLiteral("word/styles.xml"))) {
        return names;
    }
    const Result<QByteArray> data = package.readPart(QStringLiteral("word/styles.xml"));
    if (!data) {
        return names;
    }
    SecureXmlReader reader(*data);
    QString currentId;
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            if (xml.name() == QLatin1String("style")) {
                currentId = xmlAttribute(xml.attributes(), QStringLiteral("styleId"));
            } else if (xml.name() == QLatin1String("name") && !currentId.isEmpty()) {
                names.insert(currentId, xmlAttribute(xml.attributes(), QStringLiteral("val")));
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("style")) {
            currentId.clear();
        }
    }
    return names;
}

class DocxParser
{
public:
    DocxParser(DocumentBuilder &builder, QHash<QString, Relationship> relationships,
               QHash<QString, QString> styleNames)
        : m_builder(builder)
        , m_relationships(std::move(relationships))
        , m_styleNames(std::move(styleNames))
    {
    }

    void parse(const QByteArray &data);

private:
    void appendText(const QString &text);
    void beginParagraph();
    void endParagraph();
    void flushCell();
    void flushTable();
    void flushHyperlink();
    void addDrawingImage();
    [[nodiscard]] int headingLevel() const;

    DocumentBuilder &m_builder;
    QHash<QString, Relationship> m_relationships;
    QHash<QString, QString> m_styleNames;

    int m_tableDepth = 0;
    int m_cellDepth = 0;
    int m_rowIndex = -1;
    int m_nextColumn = 0;
    TableData m_table;
    QString m_cellText;
    int m_cellColumnSpan = 1;
    bool m_cellMergeContinue = false;

    bool m_paragraphOpen = false;
    QString m_paragraphText;
    QString m_paragraphStyle;
    int m_paragraphListLevel = -1;
    QVector<LinkData> m_paragraphLinks;
    QVector<ImageData> m_paragraphImages;

    bool m_inHyperlink = false;
    QString m_hyperlinkId;
    QString m_hyperlinkText;

    bool m_inText = false;
    QString m_drawingBlipId;
    QString m_drawingAltText;
};

void DocxParser::appendText(const QString &text)
{
    if (m_paragraphOpen) {
        m_paragraphText += text;
    }
    if (m_inHyperlink) {
        m_hyperlinkText += text;
    }
}

int DocxParser::headingLevel() const
{
    return headingLevelForStyle(m_paragraphStyle, m_styleNames);
}

void DocxParser::beginParagraph()
{
    m_paragraphOpen = true;
    m_paragraphText.clear();
    m_paragraphStyle.clear();
    m_paragraphListLevel = -1;
    m_paragraphLinks.clear();
    m_paragraphImages.clear();
}

void DocxParser::endParagraph()
{
    if (!m_paragraphOpen) {
        return;
    }
    m_paragraphOpen = false;
    if (m_cellDepth > 0) {
        if (!m_cellText.isEmpty()) {
            m_cellText += QLatin1Char('\n');
        }
        m_cellText += m_paragraphText;
    } else {
        const int level = headingLevel();
        if (level > 0) {
            m_builder.addParagraph(m_paragraphText, BlockType::Heading, level);
        } else if (m_paragraphListLevel >= 0) {
            m_builder.addParagraph(m_paragraphText, BlockType::List, 0, m_paragraphListLevel);
        } else {
            m_builder.addParagraph(m_paragraphText);
        }
        for (const ImageData &image : m_paragraphImages) {
            m_builder.addImage(image);
        }
        for (const LinkData &link : m_paragraphLinks) {
            m_builder.addLink(link.uri, link.label);
        }
    }
    m_paragraphText.clear();
    m_paragraphStyle.clear();
    m_paragraphListLevel = -1;
    m_paragraphLinks.clear();
    m_paragraphImages.clear();
}

void DocxParser::flushCell()
{
    if (m_cellDepth <= 0 || m_tableDepth != 1) {
        return;
    }
    if (m_cellMergeContinue) {
        for (qsizetype index = m_table.cells.size() - 1; index >= 0; --index) {
            TableCell &existing = m_table.cells[index];
            if (existing.column == m_nextColumn && existing.row < m_rowIndex) {
                ++existing.rowSpan;
                break;
            }
        }
    } else {
        TableCell cell;
        cell.row = m_rowIndex;
        cell.column = m_nextColumn;
        cell.columnSpan = m_cellColumnSpan;
        cell.header = m_rowIndex == 0;
        cell.text = m_cellText.trimmed();
        m_table.cells.append(cell);
    }
    m_nextColumn += m_cellColumnSpan;
    m_cellText.clear();
    m_cellColumnSpan = 1;
    m_cellMergeContinue = false;
}

void DocxParser::flushTable()
{
    if (m_table.cells.isEmpty()) {
        m_table = TableData{};
        return;
    }
    int rows = 0;
    int columns = 0;
    for (const TableCell &cell : m_table.cells) {
        rows = qMax(rows, cell.row + cell.rowSpan);
        columns = qMax(columns, cell.column + cell.columnSpan);
    }
    m_table.rows = rows;
    m_table.columns = columns;
    m_builder.addTable(std::move(m_table));
    m_table = TableData{};
    m_rowIndex = -1;
    m_nextColumn = 0;
}

void DocxParser::flushHyperlink()
{
    if (!m_inHyperlink) {
        return;
    }
    const auto relationship = m_relationships.constFind(m_hyperlinkId);
    if (relationship != m_relationships.constEnd()) {
        LinkData link;
        link.uri = relationship->target;
        link.label = m_hyperlinkText.trimmed();
        m_paragraphLinks.append(link);
    }
    m_inHyperlink = false;
    m_hyperlinkId.clear();
    m_hyperlinkText.clear();
}

void DocxParser::addDrawingImage()
{
    if (m_drawingBlipId.isEmpty()) {
        return;
    }
    const auto relationship = m_relationships.constFind(m_drawingBlipId);
    if (relationship == m_relationships.constEnd()) {
        return;
    }
    ImageData image;
    image.sourceReference = relationship->target;
    image.mimeType = OfficePackage::mimeTypeForPart(relationship->target);
    image.altText = m_drawingAltText;
    m_paragraphImages.append(image);
    m_drawingBlipId.clear();
}

void DocxParser::parse(const QByteArray &data)
{
    SecureXmlReader reader(data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            const QXmlStreamAttributes attributes = xml.attributes();
            if (name == QLatin1String("p")) {
                beginParagraph();
            } else if (name == QLatin1String("tbl")) {
                ++m_tableDepth;
            } else if (name == QLatin1String("tr") && m_tableDepth == 1) {
                ++m_rowIndex;
                m_nextColumn = 0;
            } else if (name == QLatin1String("tc") && m_tableDepth == 1) {
                ++m_cellDepth;
                m_cellText.clear();
                m_cellColumnSpan = 1;
                m_cellMergeContinue = false;
            } else if (name == QLatin1String("gridSpan") && m_cellDepth > 0) {
                bool ok = false;
                const int span = xmlAttribute(attributes, QStringLiteral("val")).toInt(&ok);
                if (ok && span > 0) {
                    m_cellColumnSpan = span;
                }
            } else if (name == QLatin1String("vMerge") && m_cellDepth > 0) {
                const QString value = xmlAttribute(attributes, QStringLiteral("val"));
                m_cellMergeContinue = value.isEmpty() || value == QLatin1String("continue");
            } else if (name == QLatin1String("pStyle")) {
                m_paragraphStyle = xmlAttribute(attributes, QStringLiteral("val"));
            } else if (name == QLatin1String("numPr")) {
                if (m_paragraphListLevel < 0) {
                    m_paragraphListLevel = 0;
                }
            } else if (name == QLatin1String("ilvl")) {
                bool ok = false;
                const int level = xmlAttribute(attributes, QStringLiteral("val")).toInt(&ok);
                if (ok) {
                    m_paragraphListLevel = level;
                }
            } else if (name == QLatin1String("hyperlink")) {
                m_inHyperlink = true;
                m_hyperlinkId = xmlAttribute(attributes, QStringLiteral("id"), QStringLiteral("r"));
                m_hyperlinkText.clear();
            } else if (name == QLatin1String("t")) {
                m_inText = true;
            } else if (name == QLatin1String("tab")) {
                appendText(QStringLiteral("\t"));
            } else if (name == QLatin1String("br")) {
                appendText(QStringLiteral("\n"));
            } else if (name == QLatin1String("drawing")) {
                m_drawingBlipId.clear();
                m_drawingAltText.clear();
            } else if (name == QLatin1String("docPr") || name == QLatin1String("cNvPr")) {
                const QString description = xmlAttribute(attributes, QStringLiteral("descr"));
                if (!description.isEmpty()) {
                    m_drawingAltText = description;
                }
            } else if (name == QLatin1String("blip")) {
                m_drawingBlipId = xmlAttribute(attributes, QStringLiteral("embed"), QStringLiteral("r"));
                if (m_drawingBlipId.isEmpty()) {
                    m_drawingBlipId = xmlAttribute(attributes, QStringLiteral("id"), QStringLiteral("r"));
                }
            } else if (name == QLatin1String("imagedata")) {
                m_drawingBlipId = xmlAttribute(attributes, QStringLiteral("id"), QStringLiteral("r"));
            }
        } else if (xml.isEndElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("p")) {
                endParagraph();
            } else if (name == QLatin1String("tc") && m_tableDepth == 1) {
                flushCell();
                --m_cellDepth;
            } else if (name == QLatin1String("tbl")) {
                if (m_tableDepth == 1) {
                    flushTable();
                }
                --m_tableDepth;
            } else if (name == QLatin1String("t")) {
                m_inText = false;
            } else if (name == QLatin1String("hyperlink")) {
                flushHyperlink();
            } else if (name == QLatin1String("drawing") || name == QLatin1String("pict")) {
                addDrawingImage();
            }
        } else if (xml.isCharacters() && m_inText) {
            appendText(xml.text().toString());
        }
    }
}

} // namespace

AdapterCapabilities DocxAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canExtractImages = true;
    capabilities.canInspectAccessibility = true;
    capabilities.notes << QStringLiteral("Images are reported as package references, not rendered.");
    capabilities.notes << QStringLiteral("Page layout is not reconstructed; structure and reading order are.");
    return capabilities;
}

Result<Document> DocxAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    const Result<OfficePackage> package = OfficePackage::open(path);
    if (!package) {
        return std::unexpected(package.error());
    }
    if (!package->hasPart(QStringLiteral("[Content_Types].xml"))) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The package is missing [Content_Types].xml"));
    }
    if (auto status = package->validateXmlParts(); !status) {
        return std::unexpected(status.error());
    }
    DocumentBuilder builder(path, QStringLiteral("docx"), id());
    builder.setMimeType(QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document"));
    readCoreProperties(*package, builder.metadata());

    QString documentPart = QStringLiteral("word/document.xml");
    const Result<QHash<QString, Relationship>> rootRelationships = package->readRelationships(QString());
    if (!rootRelationships) {
        return std::unexpected(rootRelationships.error());
    }
    for (const Relationship &relationship : *rootRelationships) {
        if (!relationship.external && relationship.type.endsWith(QStringLiteral("/officeDocument"))) {
            documentPart = relationship.target;
            break;
        }
    }
    if (!package->hasPart(documentPart)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The Word package has no main document part"), documentPart);
    }
    const Result<QByteArray> documentData = package->readPart(documentPart);
    if (!documentData) {
        return std::unexpected(documentData.error());
    }
    const Result<QHash<QString, Relationship>> relationships = package->readRelationships(documentPart);
    if (!relationships) {
        return std::unexpected(relationships.error());
    }
    DocxParser parser(builder, *relationships, readStyleNames(*package));
    parser.parse(*documentData);
    return builder.finish();
}

} // namespace averunie

