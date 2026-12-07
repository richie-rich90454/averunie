#include "OdfAdapter.h"

#include <QDateTime>
#include <QFileInfo>
#include <QStringList>

#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

enum class OdfKind
{
    Text,
    Spreadsheet,
    Presentation
};

OdfKind kindForMimeType(const QString &mimeType)
{
    if (mimeType.contains(QLatin1String("spreadsheet"))) {
        return OdfKind::Spreadsheet;
    }
    if (mimeType.contains(QLatin1String("presentation"))) {
        return OdfKind::Presentation;
    }
    return OdfKind::Text;
}

QString mimeTypeForKind(OdfKind kind)
{
    switch (kind) {
    case OdfKind::Spreadsheet:
        return QStringLiteral("application/vnd.oasis.opendocument.spreadsheet");
    case OdfKind::Presentation:
        return QStringLiteral("application/vnd.oasis.opendocument.presentation");
    case OdfKind::Text:
    default:
        return QStringLiteral("application/vnd.oasis.opendocument.text");
    }
}

void readOdfMetadata(const OfficePackage &package, Metadata &metadata)
{
    if (!package.hasPart(QStringLiteral("meta.xml"))) {
        return;
    }
    const Result<QByteArray> data = package.readPart(QStringLiteral("meta.xml"));
    if (!data) {
        return;
    }
    SecureXmlReader reader(*data);
    while (reader.readNext()) {
        if (!reader.stream().isStartElement()) {
            continue;
        }
        const QString name = reader.stream().name().toString();
        const bool known = name == QLatin1String("title") || name == QLatin1String("creator")
            || name == QLatin1String("subject") || name == QLatin1String("description")
            || name == QLatin1String("language") || name == QLatin1String("generator")
            || name == QLatin1String("creation-date") || name == QLatin1String("date")
            || name == QLatin1String("keyword");
        if (!known) {
            continue;
        }
        const QString text = reader.readElementText();
        if (name == QLatin1String("title")) {
            metadata.title = text;
        } else if (name == QLatin1String("creator")) {
            metadata.author = text;
        } else if (name == QLatin1String("subject")) {
            metadata.subject = text;
        } else if (name == QLatin1String("description")) {
            metadata.keywords = text;
        } else if (name == QLatin1String("language")) {
            metadata.language = text;
        } else if (name == QLatin1String("generator")) {
            metadata.creator = text;
        } else if (name == QLatin1String("creation-date")) {
            metadata.created = QDateTime::fromString(text, Qt::ISODate);
        } else if (name == QLatin1String("date")) {
            metadata.modified = QDateTime::fromString(text, Qt::ISODate);
        } else if (name == QLatin1String("keyword")) {
            if (!metadata.keywords.isEmpty()) {
                metadata.keywords += QStringLiteral(", ");
            }
            metadata.keywords += text;
        }
    }
}

class OdfParser
{
public:
    OdfParser(DocumentBuilder &builder, OdfKind kind)
        : m_builder(builder)
        , m_kind(kind)
    {
    }

    void parse(const QByteArray &data);

private:
    void appendText(const QString &text);
    void beginParagraph(int headingLevel = 0);
    void endParagraph();
    void flushCell();
    void flushTable();
    void endFrame();

    DocumentBuilder &m_builder;
    OdfKind m_kind;

    int m_listDepth = 0;
    int m_tableDepth = 0;
    int m_cellDepth = 0;
    int m_rowIndex = -1;
    int m_nextColumn = 0;
    TableData m_table;
    QString m_tableName;

    QString m_cellText;
    QString m_cellValue;
    QString m_cellFormula;
    int m_cellColumnSpan = 1;
    int m_cellRowSpan = 1;
    bool m_cellCovered = false;

    bool m_paragraphOpen = false;
    QString m_paragraphText;
    int m_headingLevel = 0;
    QVector<LinkData> m_links;
    QVector<ImageData> m_images;

    bool m_inHyperlink = false;
    QString m_hyperlinkHref;
    QString m_hyperlinkText;

    bool m_inFrame = false;
    bool m_frameIsTitle = false;
    bool m_titleUsed = false;
    bool m_inTitle = false;
    bool m_inDescription = false;
    QString m_frameAlt;
    QString m_imageHref;
};

void OdfParser::appendText(const QString &text)
{
    if (m_inTitle || m_inDescription) {
        m_frameAlt += text;
        return;
    }
    if (m_paragraphOpen) {
        m_paragraphText += text;
    }
    if (m_inHyperlink) {
        m_hyperlinkText += text;
    }
}

void OdfParser::beginParagraph(int headingLevel)
{
    m_paragraphOpen = true;
    m_paragraphText.clear();
    m_headingLevel = headingLevel;
    m_links.clear();
    m_images.clear();
}

void OdfParser::endParagraph()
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
    } else if (m_kind == OdfKind::Presentation && m_frameIsTitle && !m_titleUsed
               && !m_paragraphText.trimmed().isEmpty()) {
        m_builder.addParagraph(m_paragraphText, BlockType::Heading, 1);
        m_titleUsed = true;
    } else if (m_headingLevel > 0) {
        m_builder.addParagraph(m_paragraphText, BlockType::Heading, m_headingLevel);
    } else if (m_listDepth > 0) {
        m_builder.addParagraph(m_paragraphText, BlockType::List, 0, m_listDepth - 1);
    } else {
        m_builder.addParagraph(m_paragraphText);
    }
    if (m_cellDepth == 0) {
        for (const ImageData &image : m_images) {
            m_builder.addImage(image);
        }
        for (const LinkData &link : m_links) {
            m_builder.addLink(link.uri, link.label);
        }
    }
    m_paragraphText.clear();
    m_headingLevel = 0;
    m_links.clear();
    m_images.clear();
}

void OdfParser::flushCell()
{
    if (m_cellDepth <= 0 || m_tableDepth != 1) {
        return;
    }
    if (!m_cellCovered) {
        TableCell cell;
        cell.row = m_rowIndex;
        cell.column = m_nextColumn;
        cell.rowSpan = m_cellRowSpan;
        cell.columnSpan = m_cellColumnSpan;
        cell.header = m_rowIndex == 0;
        cell.text = m_cellText.trimmed();
        if (cell.text.isEmpty()) {
            cell.text = m_cellValue;
        }
        if (!m_cellFormula.isEmpty()) {
            cell.text = cell.text.isEmpty()
                ? QStringLiteral("=") + m_cellFormula
                : cell.text + QStringLiteral(" [=") + m_cellFormula + QLatin1Char(']');
        }
        if (!cell.text.isEmpty() || cell.rowSpan > 1 || cell.columnSpan > 1) {
            m_table.cells.append(cell);
        }
        m_nextColumn += m_cellColumnSpan;
    }
    m_cellText.clear();
    m_cellValue.clear();
    m_cellFormula.clear();
    m_cellColumnSpan = 1;
    m_cellRowSpan = 1;
    m_cellCovered = false;
}

void OdfParser::flushTable()
{
    if (!m_table.cells.isEmpty()) {
        int rows = 0;
        int columns = 0;
        for (const TableCell &cell : m_table.cells) {
            rows = qMax(rows, cell.row + cell.rowSpan);
            columns = qMax(columns, cell.column + cell.columnSpan);
        }
        m_table.rows = rows;
        m_table.columns = columns;
        m_table.caption = m_tableName;
        m_builder.addTable(std::move(m_table));
    }
    m_table = TableData{};
    m_rowIndex = -1;
    m_nextColumn = 0;
}

void OdfParser::endFrame()
{
    if (!m_imageHref.isEmpty()) {
        ImageData image;
        image.sourceReference = m_imageHref;
        image.mimeType = OfficePackage::mimeTypeForPart(m_imageHref);
        image.altText = m_frameAlt.trimmed();
        if (m_paragraphOpen) {
            m_images.append(image);
        } else {
            m_builder.addImage(image);
        }
    }
    m_inFrame = false;
    m_frameIsTitle = false;
    m_inTitle = false;
    m_inDescription = false;
    m_frameAlt.clear();
    m_imageHref.clear();
}

void OdfParser::parse(const QByteArray &data)
{
    SecureXmlReader reader(data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            const QXmlStreamAttributes attributes = xml.attributes();
            if (name == QLatin1String("h")) {
                bool ok = false;
                const int level = xmlAttribute(attributes, QStringLiteral("outline-level")).toInt(&ok);
                beginParagraph(ok && level > 0 ? level : 1);
            } else if (name == QLatin1String("p")) {
                beginParagraph();
            } else if (name == QLatin1String("list")) {
                ++m_listDepth;
            } else if (name == QLatin1String("table")) {
                ++m_tableDepth;
                if (m_tableDepth == 1) {
                    m_table = TableData{};
                    m_tableName = xmlAttribute(attributes, QStringLiteral("name"));
                    if (m_kind == OdfKind::Spreadsheet) {
                        m_builder.startPage();
                        m_builder.addParagraph(m_tableName, BlockType::Heading, 1);
                    }
                }
            } else if (name == QLatin1String("table-row") && m_tableDepth == 1) {
                ++m_rowIndex;
                m_nextColumn = 0;
            } else if (name == QLatin1String("table-cell") && m_tableDepth == 1) {
                ++m_cellDepth;
                m_cellText.clear();
                m_cellValue.clear();
                m_cellFormula.clear();
                m_cellColumnSpan = 1;
                m_cellRowSpan = 1;
                m_cellCovered = false;
                bool ok = false;
                const int columns =
                    xmlAttribute(attributes, QStringLiteral("number-columns-spanned")).toInt(&ok);
                if (ok && columns > 0) {
                    m_cellColumnSpan = columns;
                }
                const int rows =
                    xmlAttribute(attributes, QStringLiteral("number-rows-spanned")).toInt(&ok);
                if (ok && rows > 0) {
                    m_cellRowSpan = rows;
                }
                m_cellValue = xmlAttribute(attributes, QStringLiteral("value"), QStringLiteral("office"));
                if (m_cellValue.isEmpty()) {
                    m_cellValue = xmlAttribute(attributes, QStringLiteral("date-value"), QStringLiteral("office"));
                }
                if (m_cellValue.isEmpty()) {
                    m_cellValue = xmlAttribute(attributes, QStringLiteral("boolean-value"), QStringLiteral("office"));
                }
                if (m_cellValue.isEmpty()) {
                    m_cellValue = xmlAttribute(attributes, QStringLiteral("string-value"), QStringLiteral("office"));
                }
                m_cellFormula = xmlAttribute(attributes, QStringLiteral("formula"), QStringLiteral("table"));
            } else if (name == QLatin1String("covered-table-cell") && m_tableDepth == 1) {
                ++m_cellDepth;
                m_cellCovered = true;
                m_cellText.clear();
                m_cellColumnSpan = 1;
                m_cellRowSpan = 1;
            } else if (name == QLatin1String("a")) {
                m_inHyperlink = true;
                m_hyperlinkHref = xmlAttribute(attributes, QStringLiteral("href"), QStringLiteral("xlink"));
                m_hyperlinkText.clear();
            } else if (name == QLatin1String("frame")) {
                m_inFrame = true;
                m_frameIsTitle =
                    xmlAttribute(attributes, QStringLiteral("class"), QStringLiteral("presentation"))
                    == QLatin1String("title");
                m_frameAlt.clear();
            } else if (name == QLatin1String("image") && m_inFrame) {
                m_imageHref = xmlAttribute(attributes, QStringLiteral("href"), QStringLiteral("xlink"));
            } else if (name == QLatin1String("title") && m_inFrame) {
                m_inTitle = true;
            } else if (name == QLatin1String("desc") && m_inFrame) {
                m_inDescription = true;
            } else if (name == QLatin1String("page")) {
                m_builder.startPage(m_kind == OdfKind::Presentation ? QSizeF(720.0, 540.0)
                                                                    : QSizeF(595.0, 842.0));
                m_titleUsed = false;
            } else if (name == QLatin1String("tab")) {
                appendText(QStringLiteral("\t"));
            } else if (name == QLatin1String("line-break")) {
                appendText(QStringLiteral("\n"));
            } else if (name == QLatin1String("s")) {
                bool ok = false;
                const int count = xmlAttribute(attributes, QStringLiteral("c")).toInt(&ok);
                appendText(QString(ok && count > 0 ? count : 1, QLatin1Char(' ')));
            } else if (name == QLatin1String("t") || name == QLatin1String("span")) {
                // Inline containers: their character data is handled below.
            }
        } else if (xml.isEndElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("p") || name == QLatin1String("h")) {
                endParagraph();
            } else if (name == QLatin1String("list")) {
                if (m_listDepth > 0) {
                    --m_listDepth;
                }
            } else if (name == QLatin1String("table-cell") && m_tableDepth == 1) {
                flushCell();
                --m_cellDepth;
            } else if (name == QLatin1String("covered-table-cell") && m_tableDepth == 1) {
                flushCell();
                --m_cellDepth;
            } else if (name == QLatin1String("table")) {
                if (m_tableDepth == 1) {
                    flushTable();
                }
                --m_tableDepth;
            } else if (name == QLatin1String("a")) {
                if (m_inHyperlink && !m_hyperlinkHref.isEmpty()) {
                    LinkData link;
                    link.uri = m_hyperlinkHref;
                    link.label = m_hyperlinkText.trimmed();
                    m_links.append(link);
                }
                m_inHyperlink = false;
                m_hyperlinkHref.clear();
                m_hyperlinkText.clear();
            } else if (name == QLatin1String("frame")) {
                endFrame();
            } else if (name == QLatin1String("title")) {
                m_inTitle = false;
            } else if (name == QLatin1String("desc")) {
                m_inDescription = false;
            }
        } else if (xml.isCharacters() && !xml.isWhitespace()) {
            appendText(xml.text().toString());
        }
    }
}

} // namespace

bool OdfAdapter::supports(DocumentFormat format) const
{
    switch (format) {
    case DocumentFormat::Odt:
    case DocumentFormat::Ods:
    case DocumentFormat::Odp:
        return true;
    default:
        return false;
    }
}

AdapterCapabilities OdfAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canExtractImages = true;
    capabilities.canInspectAccessibility = true;
    capabilities.notes << QStringLiteral("ODT, ODS, and ODP are read structurally; layout is not rendered.");
    capabilities.notes << QStringLiteral("Images are reported as package references, not rendered.");
    return capabilities;
}

Result<Document> OdfAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    const Result<OfficePackage> package = OfficePackage::open(path);
    if (!package) {
        return std::unexpected(package.error());
    }
    if (auto status = package->validateXmlParts(); !status) {
        return std::unexpected(status.error());
    }
    OdfKind kind = OdfKind::Text;
    const Result<QString> mimeType = package->readTextPart(QStringLiteral("mimetype"));
    if (mimeType) {
        kind = kindForMimeType(mimeType->trimmed());
    } else {
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix == QLatin1String("ods")) {
            kind = OdfKind::Spreadsheet;
        } else if (suffix == QLatin1String("odp")) {
            kind = OdfKind::Presentation;
        }
    }

    const QString formatId = kind == OdfKind::Spreadsheet ? QStringLiteral("ods")
        : kind == OdfKind::Presentation                    ? QStringLiteral("odp")
                                                           : QStringLiteral("odt");
    DocumentBuilder builder(path, formatId, id());
    builder.setMimeType(mimeTypeForKind(kind));
    readOdfMetadata(*package, builder.metadata());

    if (!package->hasPart(QStringLiteral("content.xml"))) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The OpenDocument package has no content part"));
    }
    const Result<QByteArray> content = package->readPart(QStringLiteral("content.xml"));
    if (!content) {
        return std::unexpected(content.error());
    }
    OdfParser parser(builder, kind);
    parser.parse(*content);
    return builder.finish();
}

} // namespace averunie

