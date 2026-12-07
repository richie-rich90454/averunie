#include "TextAdapter.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextDocument>

namespace averunie {
namespace {

constexpr int kBlocksPerPage = 48;

class DocumentBuilder
{
public:
    explicit DocumentBuilder(const QString &path, const QString &formatId)
    {
        m_document.sourcePath = QFileInfo(path).absoluteFilePath();
        m_document.displayName = QFileInfo(path).fileName();
        m_document.format = formatId;
        m_document.producerAdapter = QStringLiteral("text");
        m_document.provenance = Provenance::Extracted;
        m_page.index = 0;
    }

    void addBlock(Block block)
    {
        if (m_page.blocks.size() >= kBlocksPerPage) {
            flushPage();
        }
        block.id = m_nextId++;
        block.readingOrder = m_page.blocks.size();
        if (!block.text.isEmpty()) {
            if (!m_page.plainText.isEmpty()) {
                m_page.plainText += QLatin1Char('\n');
            }
            m_page.plainText += block.text;
        }
        m_page.blocks.append(std::move(block));
    }

    void addParagraph(const QString &text, BlockType type = BlockType::Paragraph, int headingLevel = 0)
    {
        if (text.trimmed().isEmpty()) {
            return;
        }
        Block block;
        block.type = type;
        block.text = text;
        block.headingLevel = headingLevel;
        addBlock(std::move(block));
    }

    void addTable(const QVector<QStringList> &rows)
    {
        if (rows.isEmpty()) {
            return;
        }
        Block block;
        block.type = BlockType::Table;
        block.table.rows = rows.size();
        block.table.columns = 0;
        for (int row = 0; row < rows.size(); ++row) {
            block.table.columns = qMax(block.table.columns, rows[row].size());
            for (int column = 0; column < rows[row].size(); ++column) {
                TableCell cell;
                cell.id = m_nextId++;
                cell.row = row;
                cell.column = column;
                cell.header = row == 0;
                cell.text = rows[row][column];
                block.table.cells.append(cell);
            }
        }
        QStringList flat;
        for (const QStringList &row : rows) {
            flat << row.join(QStringLiteral(" | "));
        }
        block.text = flat.join(QLatin1Char('\n'));
        addBlock(std::move(block));
    }

    Document finish()
    {
        flushPage();
        m_document.metadata.pageCount = m_document.pages.size();
        return m_document;
    }

private:
    void flushPage()
    {
        if (m_page.blocks.isEmpty()) {
            return;
        }
        m_page.id = static_cast<ObjectId>(m_document.pages.size() + 1);
        m_page.sizePoints = QSizeF(595.0, 842.0);
        m_document.pages.append(m_page);
        m_page = Page{};
        m_page.index = m_document.pages.size();
    }

    Document m_document;
    Page m_page;
    ObjectId m_nextId = 1;
};

QString decodeFileContents(const QByteArray &data)
{
    QStringDecoder decoder(QStringDecoder::Utf8);
    QString text = decoder.decode(data);
    if (decoder.hasError()) {
        return QString::fromLatin1(data);
    }
    return text;
}

void parseMarkdown(DocumentBuilder &builder, const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    QString paragraph;
    QVector<QStringList> tableRows;
    bool inCodeFence = false;
    QString codeBlock;

    auto flushParagraph = [&]() {
        builder.addParagraph(paragraph.trimmed());
        paragraph.clear();
    };
    auto flushTable = [&]() {
        if (!tableRows.isEmpty()) {
            builder.addTable(tableRows);
            tableRows.clear();
        }
    };

    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("```"))) {
            if (inCodeFence) {
                builder.addParagraph(codeBlock, BlockType::Paragraph);
                codeBlock.clear();
            } else {
                flushParagraph();
                flushTable();
            }
            inCodeFence = !inCodeFence;
            continue;
        }
        if (inCodeFence) {
            codeBlock += line + QLatin1Char('\n');
            continue;
        }
        if (trimmed.startsWith(QLatin1Char('|')) && trimmed.endsWith(QLatin1Char('|'))) {
            flushParagraph();
            QStringList cells;
            const QStringList raw = trimmed.split(QLatin1Char('|'), Qt::SkipEmptyParts);
            for (const QString &cell : raw) {
                cells << cell.trimmed();
            }
            if (!cells.isEmpty() && !cells[0].startsWith(QStringLiteral("---"))
                && !cells[0].startsWith(QStringLiteral(":--"))) {
                tableRows.append(cells);
            }
            continue;
        }
        flushTable();
        int headingLevel = 0;
        if (trimmed.startsWith(QLatin1Char('#'))) {
            while (headingLevel < trimmed.size() && trimmed[headingLevel] == QLatin1Char('#')) {
                ++headingLevel;
            }
            if (headingLevel <= 6 && headingLevel < trimmed.size() && trimmed[headingLevel] == QLatin1Char(' ')) {
                flushParagraph();
                builder.addParagraph(trimmed.mid(headingLevel).trimmed(), BlockType::Heading, headingLevel);
                continue;
            }
        }
        if (trimmed.startsWith(QStringLiteral("- ")) || trimmed.startsWith(QStringLiteral("* "))
            || trimmed.startsWith(QStringLiteral("+ "))) {
            flushParagraph();
            Block block;
            block.type = BlockType::List;
            block.text = trimmed.mid(2).trimmed();
            ListItem item;
            item.level = 0;
            item.marker = trimmed.left(1);
            builder.addBlock(std::move(block));
            continue;
        }
        if (trimmed.isEmpty()) {
            flushParagraph();
            flushTable();
            continue;
        }
        if (!paragraph.isEmpty()) {
            paragraph += QLatin1Char(' ');
        }
        paragraph += trimmed;
    }
    flushParagraph();
    flushTable();
}

void parseHtml(DocumentBuilder &builder, const QString &html)
{
    QTextDocument textDocument;
    textDocument.setHtml(html);
    for (QTextBlock block = textDocument.begin(); block.isValid(); block = block.next()) {
        const QString text = block.text().trimmed();
        if (text.isEmpty()) {
            continue;
        }
        const QTextBlockFormat format = block.blockFormat();
        const bool isHeading = format.headingLevel() > 0;
        builder.addParagraph(text, isHeading ? BlockType::Heading : BlockType::Paragraph,
                             isHeading ? format.headingLevel() : 0);
    }
}

/// Minimal RTF text extraction: it keeps readable text and paragraph breaks
/// while skipping font, color, style, and document-information groups. It does
/// not reproduce RTF formatting; the canonical model gets plain paragraphs.
QString parseRtf(const QString &rtf)
{
    QString text;
    int depth = 0;
    int skipDepth = -1;
    int index = 0;
    while (index < rtf.size()) {
        const QChar character = rtf[index];
        if (character == QLatin1Char('{')) {
            ++depth;
            ++index;
            continue;
        }
        if (character == QLatin1Char('}')) {
            if (skipDepth == depth) {
                skipDepth = -1;
            }
            --depth;
            ++index;
            continue;
        }
        if (character != QLatin1Char('\\')) {
            if (skipDepth < 0) {
                text += character;
            }
            ++index;
            continue;
        }

        ++index;
        if (index >= rtf.size()) {
            break;
        }
        const QChar next = rtf[index];
        if (next == QLatin1Char('\\') || next == QLatin1Char('{') || next == QLatin1Char('}')) {
            if (skipDepth < 0) {
                text += next;
            }
            ++index;
            continue;
        }
        if (next == QLatin1Char('\'')) {
            bool ok = false;
            const int value = rtf.mid(index + 1, 2).toInt(&ok, 16);
            if (ok && skipDepth < 0) {
                text += QChar(static_cast<char16_t>(static_cast<unsigned char>(value)));
            }
            index += 3;
            continue;
        }
        if (next == QLatin1Char('*')) {
            skipDepth = depth;
            ++index;
            continue;
        }

        const int wordStart = index;
        while (index < rtf.size() && rtf[index].isLetter()) {
            ++index;
        }
        const QString name = rtf.mid(wordStart, index - wordStart);
        const int parameterStart = index;
        if (index < rtf.size() && rtf[index] == QLatin1Char('-')) {
            ++index;
        }
        while (index < rtf.size() && rtf[index].isDigit()) {
            ++index;
        }
        const bool hasParameter = index > parameterStart;
        const int parameter =
            hasParameter ? rtf.mid(parameterStart, index - parameterStart).toInt() : 0;
        if (index < rtf.size() && rtf[index] == QLatin1Char(' ')) {
            ++index;
        }

        if (skipDepth >= 0) {
            continue;
        }
        if (name == QStringLiteral("fonttbl") || name == QStringLiteral("colortbl")
            || name == QStringLiteral("stylesheet") || name == QStringLiteral("info")
            || name == QStringLiteral("pict") || name == QStringLiteral("header")
            || name == QStringLiteral("footer") || name == QStringLiteral("object")) {
            skipDepth = depth;
        } else if (name == QStringLiteral("par") || name == QStringLiteral("line")) {
            text += QLatin1Char('\n');
        } else if (name == QStringLiteral("tab")) {
            text += QLatin1Char('\t');
        } else if (name == QStringLiteral("u") && hasParameter) {
            const int value = parameter < 0 ? parameter + 65536 : parameter;
            text += QChar(static_cast<char16_t>(value));
            // Skip the ASCII fallback character that follows a \u escape.
            if (index < rtf.size() && rtf[index] != QLatin1Char('\\')
                && rtf[index] != QLatin1Char('{') && rtf[index] != QLatin1Char('}')) {
                ++index;
            }
        }
    }
    return text;
}
void parseDelimited(DocumentBuilder &builder, const QString &text, QChar delimiter)
{
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\r?\n")), Qt::SkipEmptyParts);
    QVector<QStringList> rows;
    rows.reserve(qMin(lines.size(), 500));
    for (const QString &line : lines) {
        QStringList cells = line.split(delimiter);
        for (QString &cell : cells) {
            if (cell.size() >= 2 && cell.startsWith(QLatin1Char('"')) && cell.endsWith(QLatin1Char('"'))) {
                cell = cell.mid(1, cell.size() - 2).replace(QStringLiteral("\"\""), QStringLiteral("\""));
            }
        }
        rows.append(cells);
    }
    builder.addTable(rows);
}

} // namespace

bool TextAdapter::supports(DocumentFormat format) const
{
    switch (format) {
    case DocumentFormat::Text:
    case DocumentFormat::Markdown:
    case DocumentFormat::Html:
    case DocumentFormat::Csv:
    case DocumentFormat::Tsv:
    case DocumentFormat::Xml:
    case DocumentFormat::Json:
    case DocumentFormat::Yaml:
    case DocumentFormat::Rtf:
        return true;
    default:
        return false;
    }
}

AdapterCapabilities TextAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canExtractText = true;
    capabilities.canReadStructure = true;
    capabilities.notes << QStringLiteral("Table structure is preserved for CSV and TSV input.");
    capabilities.notes << QStringLiteral("HTML is read through a rich-text parser; scripts are never executed.");
    return capabilities;
}

Result<Document> TextAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("Could not open the document"),
                    QStringLiteral("%1: %2").arg(path, file.errorString()));
    }
    const QByteArray data = file.readAll();
    const FormatInfo info = FormatDetector::detect(path);
    const QString text = decodeFileContents(data);
    DocumentBuilder builder(path, info.id);

    switch (info.format) {
    case DocumentFormat::Markdown:
        parseMarkdown(builder, text);
        break;
    case DocumentFormat::Html:
        parseHtml(builder, text);
        break;
    case DocumentFormat::Csv:
        parseDelimited(builder, text, QLatin1Char(','));
        break;
    case DocumentFormat::Tsv:
        parseDelimited(builder, text, QLatin1Char('\t'));
        break;
    case DocumentFormat::Rtf: {
        const QString plain = parseRtf(text);
        const QStringList paragraphs = plain.split(QRegularExpression(QStringLiteral("\r?\n")),
                                                  Qt::SkipEmptyParts);
        for (const QString &paragraph : paragraphs) {
            builder.addParagraph(paragraph.trimmed());
        }
        break;
    }
    default: {
        const QStringList paragraphs = text.split(QRegularExpression(QStringLiteral("\r?\n\r?\n")),
                                                  Qt::SkipEmptyParts);
        for (const QString &paragraph : paragraphs) {
            builder.addParagraph(paragraph.trimmed());
        }
        break;
    }
    }

    Document document = builder.finish();
    document.mimeType = info.mimeType;
    if (document.pages.isEmpty()) {
        Page page;
        page.id = 1;
        page.index = 0;
        page.plainText = text;
        document.pages.append(page);
        document.metadata.pageCount = 1;
    }
    return document;
}

} // namespace averunie

