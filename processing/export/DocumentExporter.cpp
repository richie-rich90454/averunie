#include "DocumentExporter.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSaveFile>
#include <QTextLayout>
#include <QTextOption>
#include <QXmlStreamReader>

#include <algorithm>
#include <array>
#include <optional>

#if defined(AVERUNIE_HAVE_QT_PDF)
#include <QPdfDocument>
#endif

#if defined(AVERUNIE_HAVE_ZLIB)
#include <zlib.h>
#endif

namespace averunie {
namespace {

struct RenderedFile
{
    QString name;
    QByteArray data;
};

struct RenderOutcome
{
    QString content;
    /// Set for binary formats (PDF, EPUB, DOCX); takes precedence over content.
    QByteArray binary;
    /// Set for multi-file formats; each entry becomes one file in the output directory.
    QVector<RenderedFile> files;
    QString error;
    std::optional<ErrorCode> errorCode;
    ContentSummary summary;
    QVector<UnsupportedFeature> unsupported;
    QStringList warnings;
    int expectedRecords = 0;
};

QString blockText(const Block &block)
{
    if (!block.text.isEmpty()) {
        return block.text;
    }
    QStringList parts;
    for (const TextSpan &span : block.spans) {
        if (!span.text.isEmpty()) {
            parts << span.text;
        }
    }
    return parts.join(QLatin1Char(' '));
}

QString listItemText(const ListItem &item)
{
    QStringList parts;
    for (const TextSpan &span : item.spans) {
        if (!span.text.isEmpty()) {
            parts << span.text;
        }
    }
    return parts.join(QLatin1Char(' '));
}

int tableRowCount(const TableData &table)
{
    int rows = table.rows;
    for (const TableCell &cell : table.cells) {
        rows = qMax(rows, cell.row + qMax(1, cell.rowSpan));
    }
    return rows;
}

int tableColumnCount(const TableData &table)
{
    int columns = table.columns;
    for (const TableCell &cell : table.cells) {
        columns = qMax(columns, cell.column + qMax(1, cell.columnSpan));
    }
    return columns;
}

QString blockTypeName(BlockType type)
{
    switch (type) {
    case BlockType::Paragraph: return QStringLiteral("paragraph");
    case BlockType::Heading: return QStringLiteral("heading");
    case BlockType::List: return QStringLiteral("list");
    case BlockType::Table: return QStringLiteral("table");
    case BlockType::Image: return QStringLiteral("image");
    case BlockType::Link: return QStringLiteral("link");
    case BlockType::Footnote: return QStringLiteral("footnote");
    case BlockType::Caption: return QStringLiteral("caption");
    case BlockType::Formula: return QStringLiteral("formula");
    case BlockType::FormField: return QStringLiteral("formField");
    case BlockType::Annotation: return QStringLiteral("annotation");
    case BlockType::Separator: return QStringLiteral("separator");
    }
    return QStringLiteral("paragraph");
}

QString provenanceName(Provenance provenance)
{
    switch (provenance) {
    case Provenance::Original: return QStringLiteral("original");
    case Provenance::Extracted: return QStringLiteral("extracted");
    case Provenance::Normalized: return QStringLiteral("normalized");
    case Provenance::Ocr: return QStringLiteral("ocr");
    case Provenance::Inferred: return QStringLiteral("inferred");
    case Provenance::UserModified: return QStringLiteral("userModified");
    case Provenance::Exported: return QStringLiteral("exported");
    }
    return QStringLiteral("original");
}

QString confidenceLevelName(ConfidenceLevel level)
{
    switch (level) {
    case ConfidenceLevel::Certain: return QStringLiteral("certain");
    case ConfidenceLevel::Probable: return QStringLiteral("probable");
    case ConfidenceLevel::Uncertain: return QStringLiteral("uncertain");
    case ConfidenceLevel::HumanReviewed: return QStringLiteral("humanReviewed");
    }
    return QStringLiteral("certain");
}

void noteUnsupported(QVector<UnsupportedFeature> &items, const QString &feature, const QString &reason)
{
    for (UnsupportedFeature &item : items) {
        if (item.feature == feature) {
            ++item.occurrences;
            return;
        }
    }
    items.append(UnsupportedFeature{feature, reason, 1});
}

void countBlock(ContentSummary &summary, const Block &block)
{
    ++summary.blocks;
    switch (block.type) {
    case BlockType::Heading:
        ++summary.headings;
        break;
    case BlockType::Paragraph:
        ++summary.paragraphs;
        break;
    case BlockType::List:
        ++summary.lists;
        summary.listItems += block.listItems.isEmpty()
            ? (block.text.isEmpty() ? 0 : 1)
            : static_cast<int>(block.listItems.size());
        break;
    case BlockType::Table:
        ++summary.tables;
        summary.tableRows += tableRowCount(block.table);
        break;
    case BlockType::Image:
        ++summary.images;
        break;
    case BlockType::Link:
        ++summary.links;
        break;
    case BlockType::Footnote:
        ++summary.footnotes;
        break;
    case BlockType::Formula:
        ++summary.formulas;
        break;
    default:
        break;
    }
}

QString escapeHtml(const QString &text)
{
    return text.toHtmlEscaped();
}

QString escapeMarkdown(const QString &text)
{
    const QString special = QStringLiteral("\\`*_{}[]<>|#");
    QString escaped;
    escaped.reserve(text.size());
    for (const QChar character : text) {
        if (special.contains(character)) {
            escaped += QLatin1Char('\\');
        }
        escaped += character;
    }
    return escaped;
}

QString csvField(const QString &value)
{
    const bool needsQuotes = value.contains(QLatin1Char(',')) || value.contains(QLatin1Char('"'))
        || value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r'));
    if (!needsQuotes) {
        return value;
    }
    QString quoted = value;
    quoted.replace(QStringLiteral("\""), QStringLiteral("\"\""));
    return QStringLiteral("\"") + quoted + QStringLiteral("\"");
}

QString cleanUri(const QString &uri, QStringList &warnings)
{
    const QString trimmed = uri.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    const QString scheme = trimmed.section(QLatin1Char(':'), 0, 0).trimmed().toLower();
    if (scheme == QStringLiteral("javascript") || scheme == QStringLiteral("vbscript")
        || scheme == QStringLiteral("data")) {
        warnings << QStringLiteral("A link using the \"%1\" scheme was removed.").arg(scheme);
        return {};
    }
    return trimmed;
}

QString element(const QString &tag, const QString &attributes, const QString &content)
{
    return QStringLiteral("<") + tag + attributes + QStringLiteral(">") + content
        + QStringLiteral("</") + tag + QStringLiteral(">");
}

QString renderTableHtml(const Block &block, RenderOutcome &outcome)
{
    const TableData &table = block.table;
    const int rows = tableRowCount(table);
    const int columns = tableColumnCount(table);
    QStringList parts;
    parts << QStringLiteral("<table data-block-id=\"%1\">")
                 .arg(QString::number(static_cast<qulonglong>(block.id)));
    if (!table.caption.isEmpty()) {
        parts << element(QStringLiteral("caption"), {}, escapeHtml(table.caption));
    }
    bool hasHeader = false;
    for (int row = 0; row < rows; ++row) {
        parts << QStringLiteral("<tr>");
        for (int column = 0; column < columns; ++column) {
            const TableCell *cell = table.cell(row, column);
            if (cell == nullptr) {
                continue;
            }
            const QString tag = cell->header ? QStringLiteral("th") : QStringLiteral("td");
            QString attributes;
            if (cell->header) {
                hasHeader = true;
                const QString scope = row == 0
                    ? QStringLiteral("col")
                    : (column == 0 ? QStringLiteral("row") : QStringLiteral("col"));
                attributes += QStringLiteral(" scope=\"%1\"").arg(scope);
            }
            if (cell->rowSpan > 1) {
                attributes += QStringLiteral(" rowspan=\"%1\"").arg(cell->rowSpan);
            }
            if (cell->columnSpan > 1) {
                attributes += QStringLiteral(" colspan=\"%1\"").arg(cell->columnSpan);
            }
            parts << element(tag, attributes, escapeHtml(cell->text));
        }
        parts << QStringLiteral("</tr>");
    }
    parts << QStringLiteral("</table>");
    if (!hasHeader && rows > 0) {
        outcome.warnings << QStringLiteral(
            "A table has no header cells; screen readers cannot announce row or column names.");
    }
    return parts.join(QLatin1Char('\n'));
}

QString renderListHtml(const Block &block, RenderOutcome &outcome)
{
    QStringList items;
    bool ordered = false;
    if (!block.listItems.isEmpty()) {
        const QString marker = block.listItems.first().marker.trimmed();
        ordered = !marker.isEmpty()
            && (marker.at(0).isDigit() || marker.endsWith(QLatin1Char('.')));
        for (const ListItem &item : block.listItems) {
            if (item.level > 0) {
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Nested list structure"),
                                QStringLiteral("Nested list levels were flattened into a single list."));
            }
            items << element(QStringLiteral("li"), {}, escapeHtml(listItemText(item)));
        }
    } else {
        items << element(QStringLiteral("li"), {}, escapeHtml(blockText(block)));
    }
    const QString tag = ordered ? QStringLiteral("ol") : QStringLiteral("ul");
    const QString open = QStringLiteral("<%1 data-block-id=\"%2\">")
                             .arg(tag, QString::number(static_cast<qulonglong>(block.id)));
    const QString close = QStringLiteral("</%1>").arg(tag);
    return open + QStringLiteral("\n") + items.join(QLatin1Char('\n'))
        + QStringLiteral("\n") + close;
}

QString renderBlockHtml(const Block &block, RenderOutcome &outcome, bool xhtml = false)
{
    const QString id = QString::number(static_cast<qulonglong>(block.id));
    const QString blockAttribute = QStringLiteral(" data-block-id=\"%1\"").arg(id);

    switch (block.type) {
    case BlockType::Heading: {
        int level = block.headingLevel;
        if (level < 1 || level > 6) {
            level = 2;
            outcome.warnings << QStringLiteral(
                "A heading had no valid level and was exported as level 2.");
        }
        return element(QStringLiteral("h%1").arg(level), blockAttribute,
                       escapeHtml(blockText(block)));
    }
    case BlockType::Paragraph:
        return element(QStringLiteral("p"), blockAttribute, escapeHtml(blockText(block)));
    case BlockType::List:
        return renderListHtml(block, outcome);
    case BlockType::Table:
        return renderTableHtml(block, outcome);
    case BlockType::Image: {
        QString alt = block.image.altText;
        if (alt.isEmpty()) {
            alt = blockText(block);
            if (alt.isEmpty()) {
                alt = QStringLiteral("Image");
            }
            outcome.warnings << QStringLiteral(
                "An image has no alternative text; a placeholder was exported.");
        }
        QString source = block.image.sourceReference;
        if (source.isEmpty()) {
            source = block.sourceReference;
        }
        QStringList content;
        content << QStringLiteral("<img src=\"%1\" alt=\"%2\"%3>")
                       .arg(escapeHtml(source), escapeHtml(alt),
                            xhtml ? QStringLiteral(" /") : QString());
        if (!block.text.isEmpty() && block.text != alt) {
            content << element(QStringLiteral("figcaption"), {}, escapeHtml(block.text));
        }
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Embedded image data"),
                        QStringLiteral("Only the image reference and alternative text were exported, not the image bytes."));
        return element(QStringLiteral("figure"), blockAttribute, content.join(QLatin1Char('\n')));
    }
    case BlockType::Link: {
        const QString uri = cleanUri(block.link.uri, outcome.warnings);
        const QString label = block.link.label.isEmpty() ? blockText(block) : block.link.label;
        const QString content = uri.isEmpty()
            ? escapeHtml(label)
            : QStringLiteral("<a href=\"%1\">%2</a>").arg(escapeHtml(uri), escapeHtml(label));
        return element(QStringLiteral("p"), blockAttribute, content);
    }
    case BlockType::Footnote:
        return element(QStringLiteral("aside"),
                       QStringLiteral(" class=\"footnote\"") + blockAttribute,
                       escapeHtml(blockText(block)));
    case BlockType::Caption:
        return element(QStringLiteral("p"),
                       QStringLiteral(" class=\"caption\"") + blockAttribute,
                       escapeHtml(blockText(block)));
    case BlockType::Formula:
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Mathematical structure"),
                        QStringLiteral("Formula text was preserved, but its mathematical markup was not."));
        return element(QStringLiteral("p"),
                       QStringLiteral(" class=\"formula\"") + blockAttribute,
                       escapeHtml(blockText(block)));
    case BlockType::FormField:
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Interactive form fields"),
                        QStringLiteral("Form field behavior was not exported; only its text was written."));
        return element(QStringLiteral("p"),
                       QStringLiteral(" class=\"form-field\"") + blockAttribute,
                       escapeHtml(blockText(block)));
    case BlockType::Annotation:
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Annotation behavior"),
                        QStringLiteral("Annotation text was exported without its interactive behavior or geometry."));
        return element(QStringLiteral("aside"),
                       QStringLiteral(" class=\"annotation\"") + blockAttribute,
                       escapeHtml(blockText(block)));
    case BlockType::Separator:
        return QStringLiteral("<hr data-block-id=\"%1\"%2>")
            .arg(id, xhtml ? QStringLiteral(" /") : QString());
    }
    return {};
}

RenderOutcome renderPlainText(const Document &document)
{
    RenderOutcome outcome;
    QStringList pageTexts;
    for (const Page &page : document.pages) {
        QStringList lines;
        for (const Block &block : page.blocks) {
            countBlock(outcome.summary, block);
            switch (block.type) {
            case BlockType::Heading:
            case BlockType::Paragraph:
                lines << blockText(block) << QString();
                break;
            case BlockType::List:
                if (block.listItems.isEmpty()) {
                    lines << QStringLiteral("- ") + blockText(block);
                } else {
                    for (const ListItem &item : block.listItems) {
                        const int indent = 2 * qMax(0, item.level);
                        const QString marker = item.marker.isEmpty() ? QStringLiteral("-") : item.marker;
                        lines << QString(indent, QLatin1Char(' ')) + marker + QLatin1Char(' ')
                                 + listItemText(item);
                    }
                }
                break;
            case BlockType::Table: {
                if (!block.table.caption.isEmpty()) {
                    lines << block.table.caption;
                }
                const int rows = tableRowCount(block.table);
                const int columns = tableColumnCount(block.table);
                for (int row = 0; row < rows; ++row) {
                    QStringList cells;
                    for (int column = 0; column < columns; ++column) {
                        const TableCell *cell = block.table.cell(row, column);
                        cells << (cell != nullptr ? cell->text : QString());
                    }
                    lines << cells.join(QLatin1Char('\t'));
                }
                lines << QString();
                break;
            }
            case BlockType::Image: {
                const QString alt = block.image.altText.isEmpty()
                    ? blockText(block)
                    : block.image.altText;
                lines << QStringLiteral("[Image: %1]").arg(
                    alt.isEmpty() ? QStringLiteral("no alternative text") : alt);
                if (!block.image.sourceReference.isEmpty()) {
                    lines << block.image.sourceReference;
                }
                break;
            }
            case BlockType::Link:
                lines << QStringLiteral("%1 (%2)")
                             .arg(block.link.label.isEmpty() ? blockText(block) : block.link.label,
                                  block.link.uri);
                break;
            case BlockType::Footnote:
                lines << QStringLiteral("[Footnote] ") + blockText(block);
                break;
            case BlockType::Caption:
                lines << blockText(block);
                break;
            case BlockType::Formula:
                lines << blockText(block);
                break;
            case BlockType::FormField:
                lines << QStringLiteral("[Form field] ") + blockText(block);
                break;
            case BlockType::Annotation:
                lines << QStringLiteral("[Annotation] ") + blockText(block);
                break;
            case BlockType::Separator:
                lines << QStringLiteral("----------------------------------------");
                break;
            }
        }
        if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
            lines << page.plainText;
            ++outcome.summary.blocks;
            ++outcome.summary.paragraphs;
        }
        pageTexts << lines.join(QLatin1Char('\n'));
    }
    outcome.summary.pages = static_cast<int>(document.pages.size());
    const QString joined = pageTexts.join(QStringLiteral("\n\n"));
    if (joined.trimmed().isEmpty()) {
        outcome.error = QStringLiteral("The document contains no readable text to export.");
    } else {
        outcome.content = joined + QLatin1Char('\n');
    }

    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Layout and styling"),
                    QStringLiteral("Plain text does not preserve page layout, fonts, colors, or emphasis."));
    if (outcome.summary.images > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Image data"),
                        QStringLiteral("Only image references and alternative text were written, not the image bytes."));
    }
    if (outcome.summary.formulas > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Mathematical structure"),
                        QStringLiteral("Formula text was preserved without its mathematical markup."));
    }
    if (outcome.summary.tables > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Exact table structure"),
                        QStringLiteral("Tab-separated columns approximate the table; merged cells and header semantics are not preserved."));
    }
    return outcome;
}

QString markdownTable(const Block &block, RenderOutcome &outcome)
{
    const int rows = tableRowCount(block.table);
    const int columns = tableColumnCount(block.table);
    if (rows == 0 || columns == 0) {
        return {};
    }
    QStringList lines;
    if (!block.table.caption.isEmpty()) {
        lines << QStringLiteral("**%1**").arg(escapeMarkdown(block.table.caption)) << QString();
    }
    for (int row = 0; row < rows; ++row) {
        QStringList cells;
        for (int column = 0; column < columns; ++column) {
            const TableCell *cell = block.table.cell(row, column);
            QString text = cell != nullptr ? cell->text : QString();
            text.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
            cells << escapeMarkdown(text);
        }
        lines << QStringLiteral("| %1 |").arg(cells.join(QStringLiteral(" | ")));
        if (row == 0) {
            QStringList separators;
            for (int column = 0; column < columns; ++column) {
                separators << QStringLiteral("---");
            }
            lines << QStringLiteral("| %1 |").arg(separators.join(QStringLiteral(" | ")));
        }
    }
    bool header = false;
    for (int column = 0; column < columns; ++column) {
        const TableCell *cell = block.table.cell(0, column);
        if (cell != nullptr && cell->header) {
            header = true;
            break;
        }
    }
    if (!header) {
        outcome.warnings << QStringLiteral(
            "A table without header cells was exported with its first row treated as the Markdown header.");
    }
    return lines.join(QLatin1Char('\n'));
}

RenderOutcome renderMarkdown(const Document &document)
{
    RenderOutcome outcome;
    QStringList lines;
    for (const Page &page : document.pages) {
        for (const Block &block : page.blocks) {
            countBlock(outcome.summary, block);
            switch (block.type) {
            case BlockType::Heading:
                lines << QStringLiteral("#").repeated(qBound(1, block.headingLevel, 6))
                             + QLatin1Char(' ') + escapeMarkdown(blockText(block))
                      << QString();
                break;
            case BlockType::Paragraph:
                lines << escapeMarkdown(blockText(block)) << QString();
                break;
            case BlockType::List:
                if (block.listItems.isEmpty()) {
                    lines << QStringLiteral("- ") + escapeMarkdown(blockText(block));
                } else {
                    for (const ListItem &item : block.listItems) {
                        const QString marker = item.marker.isEmpty() ? QStringLiteral("-") : item.marker;
                        lines << QString(2 * qMax(0, item.level), QLatin1Char(' ')) + marker
                                     + QLatin1Char(' ') + escapeMarkdown(listItemText(item));
                    }
                }
                lines << QString();
                break;
            case BlockType::Table:
                lines << markdownTable(block, outcome) << QString();
                break;
            case BlockType::Image: {
                const QString alt = block.image.altText.isEmpty()
                    ? QStringLiteral("Image")
                    : block.image.altText;
                if (block.image.altText.isEmpty()) {
                    outcome.warnings << QStringLiteral(
                        "An image has no alternative text; a placeholder was used.");
                }
                const QString source = block.image.sourceReference;
                const QString destination = source.contains(QLatin1Char(' '))
                    ? QStringLiteral("<%1>").arg(source)
                    : source;
                lines << QStringLiteral("![%1](%2)")
                             .arg(escapeMarkdown(alt), destination)
                      << QString();
                break;
            }
            case BlockType::Link:
                lines << QStringLiteral("[%1](%2)")
                             .arg(escapeMarkdown(block.link.label.isEmpty()
                                                     ? blockText(block)
                                                     : block.link.label),
                                  block.link.uri)
                      << QString();
                break;
            case BlockType::Footnote:
                lines << QStringLiteral("> **Footnote:** ") + escapeMarkdown(blockText(block))
                      << QString();
                break;
            case BlockType::Caption:
                lines << escapeMarkdown(blockText(block)) << QString();
                break;
            case BlockType::Formula:
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Mathematical structure"),
                                QStringLiteral("Formula text was preserved without its mathematical markup."));
                lines << QStringLiteral("> **Formula:** ") + escapeMarkdown(blockText(block))
                      << QString();
                break;
            case BlockType::FormField:
                lines << QStringLiteral("> **Form field:** ") + escapeMarkdown(blockText(block))
                      << QString();
                break;
            case BlockType::Annotation:
                lines << QStringLiteral("> **Annotation:** ") + escapeMarkdown(blockText(block))
                      << QString();
                break;
            case BlockType::Separator:
                lines << QStringLiteral("---") << QString();
                break;
            }
        }
        if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
            lines << escapeMarkdown(page.plainText) << QString();
            ++outcome.summary.blocks;
            ++outcome.summary.paragraphs;
        }
    }
    outcome.summary.pages = static_cast<int>(document.pages.size());
    const QString joined = lines.join(QLatin1Char('\n'));
    if (joined.trimmed().isEmpty()) {
        outcome.error = QStringLiteral("The document contains no readable text to export.");
    } else {
        outcome.content = joined.trimmed() + QLatin1Char('\n');
    }

    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Exact layout and styling"),
                    QStringLiteral("Markdown does not preserve page geometry, fonts, colors, or emphasis."));
    if (outcome.summary.images > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Image data"),
                        QStringLiteral("Images are linked by reference; their bytes were not embedded."));
    }
    if (outcome.summary.formulas > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Mathematical structure"),
                        QStringLiteral("Formula text was preserved without its mathematical markup."));
    }
    if (outcome.summary.tables > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Exact table structure"),
                        QStringLiteral("Markdown tables cannot represent merged cells or header-less tables exactly."));
    }
    return outcome;
}

RenderOutcome renderHtml(const Document &document)
{
    RenderOutcome outcome;
    QStringList html;
    const QString title = !document.metadata.title.isEmpty()
        ? document.metadata.title
        : (!document.displayName.isEmpty() ? document.displayName
                                           : QStringLiteral("Exported document"));
    const QString language = document.metadata.language.isEmpty()
        ? QStringLiteral("und")
        : document.metadata.language;
    if (document.metadata.language.isEmpty()) {
        outcome.warnings << QStringLiteral(
            "The document language is unknown; the HTML declares lang=\"und\".");
    }

    html << QStringLiteral("<!DOCTYPE html>");
    html << QStringLiteral("<html lang=\"%1\">").arg(escapeHtml(language));
    html << QStringLiteral("<head>");
    html << QStringLiteral("<meta charset=\"utf-8\">");
    html << QStringLiteral("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">");
    html << QStringLiteral("<title>%1</title>").arg(escapeHtml(title));
    html << QStringLiteral("</head>");
    html << QStringLiteral("<body>");
    html << QStringLiteral("<main>");

    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        const Page &page = document.pages.at(pageIndex);
        html << QStringLiteral("<section class=\"page\" aria-label=\"Page %1\">")
                    .arg(QString::number(pageIndex + 1));
        if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
            QString paragraph = escapeHtml(page.plainText);
            paragraph.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
            html << element(QStringLiteral("p"), QStringLiteral(" data-block-id=\"0\""),
                            paragraph);
            ++outcome.summary.blocks;
            ++outcome.summary.paragraphs;
        }
        for (const Block &block : page.blocks) {
            countBlock(outcome.summary, block);
            html << renderBlockHtml(block, outcome);
        }
        html << QStringLiteral("</section>");
    }

    html << QStringLiteral("</main>");
    html << QStringLiteral("</body>");
    html << QStringLiteral("</html>");

    outcome.summary.pages = static_cast<int>(document.pages.size());
    outcome.content = html.join(QLatin1Char('\n')) + QLatin1Char('\n');
    outcome.expectedRecords = outcome.summary.blocks;

    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Original page layout and styling"),
                    QStringLiteral("HTML preserves structure and reading order, not page geometry, fonts, or colors."));
    if (!document.outline.empty()) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Document outline"),
                        QStringLiteral("The outline and bookmarks were not included in the HTML export."));
    }
    if (!document.formFields.isEmpty()) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Interactive form fields"),
                        QStringLiteral("Form fields were not included in the HTML export."));
    }
    if (!document.annotations.isEmpty()) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Annotation behavior"),
                        QStringLiteral("Annotations were not included in the HTML export."));
    }
    return outcome;
}

RenderOutcome renderCsv(const Document &document)
{
    RenderOutcome outcome;
    QStringList records;
    int tables = 0;
    for (const Page &page : document.pages) {
        for (const Block &block : page.blocks) {
            if (block.type != BlockType::Table) {
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Non-table content"),
                                QStringLiteral("CSV exports table data only; text, headings, lists, and images were not exported."));
                continue;
            }
            countBlock(outcome.summary, block);
            ++tables;
            if (!block.table.caption.isEmpty()) {
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Table captions"),
                                QStringLiteral("CSV has no place for table captions."));
            }
            const int rows = tableRowCount(block.table);
            const int columns = tableColumnCount(block.table);
            if (rows == 0 || columns == 0) {
                outcome.warnings << QStringLiteral("A table had no cells and was skipped.");
                continue;
            }
            for (int row = 0; row < rows; ++row) {
                QStringList fields;
                for (int column = 0; column < columns; ++column) {
                    const TableCell *cell = block.table.cell(row, column);
                    if (cell != nullptr && (cell->rowSpan > 1 || cell->columnSpan > 1)) {
                        noteUnsupported(outcome.unsupported,
                                        QStringLiteral("Merged table cells"),
                                        QStringLiteral("Cell spans were flattened into separate CSV fields."));
                    }
                    fields << csvField(cell != nullptr ? cell->text : QString());
                }
                records << fields.join(QLatin1Char(','));
                ++outcome.expectedRecords;
            }
        }
        if (page.blocks.isEmpty() && !page.plainText.trimmed().isEmpty()) {
            noteUnsupported(outcome.unsupported,
                            QStringLiteral("Non-table content"),
                            QStringLiteral("CSV exports table data only; text, headings, lists, and images were not exported."));
        }
    }
    outcome.summary.pages = static_cast<int>(document.pages.size());
    if (tables == 0) {
        outcome.error = QStringLiteral("The document does not contain any tables to export as CSV.");
        return outcome;
    }
    if (tables > 1) {
        outcome.warnings << QStringLiteral(
            "Multiple tables were concatenated into a single CSV file.");
    }
    if (records.isEmpty()) {
        outcome.error = QStringLiteral("The document tables contain no cells to export.");
        return outcome;
    }
    outcome.content = records.join(QLatin1Char('\n')) + QLatin1Char('\n');
    return outcome;
}

QJsonValue jsonNumber(int value)
{
    return QJsonValue(static_cast<double>(value));
}

QJsonObject metadataToJson(const Metadata &metadata)
{
    QJsonObject object;
    object.insert(QStringLiteral("title"), metadata.title);
    object.insert(QStringLiteral("author"), metadata.author);
    object.insert(QStringLiteral("subject"), metadata.subject);
    object.insert(QStringLiteral("keywords"), metadata.keywords);
    object.insert(QStringLiteral("creator"), metadata.creator);
    object.insert(QStringLiteral("producer"), metadata.producer);
    object.insert(QStringLiteral("language"), metadata.language);
    object.insert(QStringLiteral("created"),
                  metadata.created.isValid()
                      ? QJsonValue(metadata.created.toString(Qt::ISODate))
                      : QJsonValue(QJsonValue::Null));
    object.insert(QStringLiteral("modified"),
                  metadata.modified.isValid()
                      ? QJsonValue(metadata.modified.toString(Qt::ISODate))
                      : QJsonValue(QJsonValue::Null));
    object.insert(QStringLiteral("pageCount"), jsonNumber(metadata.pageCount));
    return object;
}

QJsonObject confidenceToJson(const Confidence &confidence)
{
    QJsonObject object;
    object.insert(QStringLiteral("value"), QJsonValue(confidence.value));
    object.insert(QStringLiteral("level"), confidenceLevelName(confidence.level));
    return object;
}

QJsonObject blockToJson(const Block &block)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"),
                  QString::number(static_cast<qulonglong>(block.id)));
    object.insert(QStringLiteral("type"), blockTypeName(block.type));
    object.insert(QStringLiteral("text"), block.text);
    object.insert(QStringLiteral("headingLevel"), jsonNumber(block.headingLevel));
    object.insert(QStringLiteral("listLevel"), jsonNumber(block.listLevel));
    object.insert(QStringLiteral("readingOrder"), jsonNumber(block.readingOrder));
    object.insert(QStringLiteral("provenance"), provenanceName(block.provenance));
    object.insert(QStringLiteral("sourceReference"), block.sourceReference);
    object.insert(QStringLiteral("confidence"), confidenceToJson(block.confidence));

    if (!block.listItems.isEmpty()) {
        QJsonArray items;
        for (const ListItem &item : block.listItems) {
            QJsonObject itemObject;
            itemObject.insert(QStringLiteral("id"),
                              QString::number(static_cast<qulonglong>(item.id)));
            itemObject.insert(QStringLiteral("level"), jsonNumber(item.level));
            itemObject.insert(QStringLiteral("marker"), item.marker);
            itemObject.insert(QStringLiteral("text"), listItemText(item));
            items.append(itemObject);
        }
        object.insert(QStringLiteral("listItems"), items);
    }

    if (block.type == BlockType::Table) {
        QJsonObject table;
        table.insert(QStringLiteral("rows"), jsonNumber(tableRowCount(block.table)));
        table.insert(QStringLiteral("columns"), jsonNumber(tableColumnCount(block.table)));
        table.insert(QStringLiteral("caption"), block.table.caption);
        QJsonArray cells;
        for (const TableCell &cell : block.table.cells) {
            QJsonObject cellObject;
            cellObject.insert(QStringLiteral("id"),
                              QString::number(static_cast<qulonglong>(cell.id)));
            cellObject.insert(QStringLiteral("row"), jsonNumber(cell.row));
            cellObject.insert(QStringLiteral("column"), jsonNumber(cell.column));
            cellObject.insert(QStringLiteral("rowSpan"), jsonNumber(cell.rowSpan));
            cellObject.insert(QStringLiteral("columnSpan"), jsonNumber(cell.columnSpan));
            cellObject.insert(QStringLiteral("header"), QJsonValue(cell.header));
            cellObject.insert(QStringLiteral("text"), cell.text);
            cells.append(cellObject);
        }
        table.insert(QStringLiteral("cells"), cells);
        object.insert(QStringLiteral("table"), table);
    } else if (block.type == BlockType::Image) {
        QJsonObject image;
        image.insert(QStringLiteral("mimeType"), block.image.mimeType);
        image.insert(QStringLiteral("altText"), block.image.altText);
        image.insert(QStringLiteral("sourceReference"), block.image.sourceReference);
        image.insert(QStringLiteral("width"), QJsonValue(block.image.pixelSize.width()));
        image.insert(QStringLiteral("height"), QJsonValue(block.image.pixelSize.height()));
        object.insert(QStringLiteral("image"), image);
    } else if (block.type == BlockType::Link) {
        QJsonObject link;
        link.insert(QStringLiteral("uri"), block.link.uri);
        link.insert(QStringLiteral("label"), block.link.label);
        link.insert(QStringLiteral("targetPage"), jsonNumber(block.link.targetPage));
        object.insert(QStringLiteral("link"), link);
    }
    return object;
}

QJsonObject outlineToJson(const OutlineItem &item)
{
    QJsonObject object;
    object.insert(QStringLiteral("title"), item.title);
    object.insert(QStringLiteral("pageIndex"), jsonNumber(item.pageIndex));
    QJsonArray children;
    for (const OutlineItem &child : item.children) {
        children.append(outlineToJson(child));
    }
    object.insert(QStringLiteral("children"), children);
    return object;
}

RenderOutcome renderJson(const Document &document)
{
    RenderOutcome outcome;

    QJsonObject root;
    root.insert(QStringLiteral("schema"), QStringLiteral("averunie.document.v1"));
    root.insert(QStringLiteral("sourcePath"), document.sourcePath);
    root.insert(QStringLiteral("displayName"), document.displayName);
    root.insert(QStringLiteral("format"), document.format);
    root.insert(QStringLiteral("mimeType"), document.mimeType);
    root.insert(QStringLiteral("producerAdapter"), document.producerAdapter);
    root.insert(QStringLiteral("provenance"), provenanceName(document.provenance));
    root.insert(QStringLiteral("metadata"), metadataToJson(document.metadata));

    QJsonArray pages;
    bool hasSpans = false;
    for (const Page &page : document.pages) {
        QJsonObject pageObject;
        pageObject.insert(QStringLiteral("id"),
                          QString::number(static_cast<qulonglong>(page.id)));
        pageObject.insert(QStringLiteral("index"), jsonNumber(page.index));
        QJsonObject size;
        size.insert(QStringLiteral("width"), QJsonValue(page.sizePoints.width()));
        size.insert(QStringLiteral("height"), QJsonValue(page.sizePoints.height()));
        pageObject.insert(QStringLiteral("sizePoints"), size);
        pageObject.insert(QStringLiteral("rotation"), jsonNumber(page.rotation));
        pageObject.insert(QStringLiteral("plainText"), page.plainText);
        pageObject.insert(QStringLiteral("textConfidence"), confidenceToJson(page.textConfidence));

        QJsonArray blocks;
        for (const Block &block : page.blocks) {
            countBlock(outcome.summary, block);
            if (!block.spans.isEmpty()) {
                hasSpans = true;
            }
            blocks.append(blockToJson(block));
        }
        pageObject.insert(QStringLiteral("blocks"), blocks);
        pages.append(pageObject);
    }
    root.insert(QStringLiteral("pages"), pages);

    QJsonArray outline;
    for (const OutlineItem &item : document.outline) {
        outline.append(outlineToJson(item));
    }
    root.insert(QStringLiteral("outline"), outline);

    QJsonArray formFields;
    for (const FormField &field : document.formFields) {
        QJsonObject object;
        object.insert(QStringLiteral("id"),
                      QString::number(static_cast<qulonglong>(field.id)));
        object.insert(QStringLiteral("name"), field.name);
        object.insert(QStringLiteral("fieldType"), field.fieldType);
        object.insert(QStringLiteral("value"), field.value);
        object.insert(QStringLiteral("readOnly"), QJsonValue(field.readOnly));
        object.insert(QStringLiteral("required"), QJsonValue(field.required));
        object.insert(QStringLiteral("pageIndex"), jsonNumber(field.pageIndex));
        formFields.append(object);
    }
    root.insert(QStringLiteral("formFields"), formFields);

    QJsonArray annotations;
    for (const Annotation &annotation : document.annotations) {
        QJsonObject object;
        object.insert(QStringLiteral("id"),
                      QString::number(static_cast<qulonglong>(annotation.id)));
        object.insert(QStringLiteral("subtype"), annotation.subtype);
        object.insert(QStringLiteral("contents"), annotation.contents);
        object.insert(QStringLiteral("author"), annotation.author);
        object.insert(QStringLiteral("pageIndex"), jsonNumber(annotation.pageIndex));
        annotations.append(object);
    }
    root.insert(QStringLiteral("annotations"), annotations);

    outcome.summary.pages = static_cast<int>(document.pages.size());
    outcome.expectedRecords = outcome.summary.blocks;
    outcome.content = QString::fromUtf8(
        QJsonDocument(root).toJson(QJsonDocument::Indented));

    if (hasSpans) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Span-level text styling"),
                        QStringLiteral("Fonts, colors, emphasis, and per-span bounds were not exported."));
    }
    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Layout geometry"),
                    QStringLiteral("Block and span bounding boxes were not exported; page size and rotation were."));
    return outcome;
}

RenderOutcome renderReport(const Document &document)
{
    RenderOutcome outcome;
    outcome.summary.pages = static_cast<int>(document.pages.size());
    outcome.summary.notes << QStringLiteral(
        "This report describes the document without exporting its content.");

    const QString title = document.metadata.title.isEmpty()
        ? document.displayName
        : document.metadata.title;

    int blocks = 0;
    int images = 0;
    int imagesWithoutAlt = 0;
    int tables = 0;
    int tablesWithoutHeaders = 0;
    int uncertainBlocks = 0;
    int ocrBlocks = 0;
    int emptyPages = 0;
    int formulas = 0;
    int footnotes = 0;
    int headingSkips = 0;
    int previousHeading = 0;

    for (const Page &page : document.pages) {
        if (page.blocks.isEmpty() && page.plainText.trimmed().isEmpty()) {
            ++emptyPages;
        }
        for (const Block &block : page.blocks) {
            ++blocks;
            if (block.provenance == Provenance::Ocr) {
                ++ocrBlocks;
            }
            if (block.confidence.level == ConfidenceLevel::Uncertain) {
                ++uncertainBlocks;
            }
            switch (block.type) {
            case BlockType::Heading: {
                const int level = qBound(1, block.headingLevel, 6);
                if (previousHeading > 0 && level > previousHeading + 1) {
                    ++headingSkips;
                } else if (previousHeading == 0 && level > 1) {
                    ++headingSkips;
                }
                previousHeading = level;
                break;
            }
            case BlockType::Image:
                ++images;
                if (block.image.altText.isEmpty()) {
                    ++imagesWithoutAlt;
                }
                break;
            case BlockType::Table: {
                ++tables;
                const bool hasHeader = std::any_of(
                    block.table.cells.cbegin(), block.table.cells.cend(),
                    [](const TableCell &cell) { return cell.header; });
                if (!hasHeader) {
                    ++tablesWithoutHeaders;
                }
                break;
            }
            case BlockType::Formula:
                ++formulas;
                break;
            case BlockType::Footnote:
                ++footnotes;
                break;
            default:
                break;
            }
        }
    }

    QStringList lines;
    lines << QStringLiteral("# Accessibility and processing report") << QString();
    lines << QStringLiteral("- **Document:** %1")
                 .arg(title.isEmpty() ? QStringLiteral("Untitled") : title);
    lines << QStringLiteral("- **Source:** %1")
                 .arg(document.sourcePath.isEmpty() ? QStringLiteral("Unknown")
                                                   : document.sourcePath);
    lines << QStringLiteral("- **Format:** %1")
                 .arg(document.format.isEmpty() ? QStringLiteral("Unknown") : document.format);
    lines << QStringLiteral("- **Pages:** %1").arg(document.pageCount());
    lines << QStringLiteral("- **Producer adapter:** %1")
                 .arg(document.producerAdapter.isEmpty() ? QStringLiteral("Unknown")
                                                         : document.producerAdapter);
    lines << QStringLiteral("- **Language:** %1")
                 .arg(document.metadata.language.isEmpty()
                          ? QStringLiteral("Not declared")
                          : document.metadata.language);
    lines << QString();

    lines << QStringLiteral("## Accessibility findings") << QString();
    const auto finding = [&lines](bool passed, const QString &text) {
        lines << QStringLiteral("- [%1] %2")
                     .arg(passed ? QStringLiteral("x") : QStringLiteral(" "), text);
    };
    finding(!document.metadata.language.isEmpty(),
            document.metadata.language.isEmpty()
                ? QStringLiteral("Document language is not declared.")
                : QStringLiteral("Document language is declared (%1).")
                      .arg(document.metadata.language));
    finding(imagesWithoutAlt == 0,
            QStringLiteral("Images without alternative text: %1").arg(imagesWithoutAlt));
    finding(tablesWithoutHeaders == 0,
            QStringLiteral("Tables without header cells: %1").arg(tablesWithoutHeaders));
    finding(headingSkips == 0,
            QStringLiteral("Heading level skips: %1").arg(headingSkips));
    finding(emptyPages == 0,
            QStringLiteral("Empty pages: %1").arg(emptyPages));
    finding(uncertainBlocks == 0,
            QStringLiteral("Blocks with uncertain extraction confidence: %1")
                .arg(uncertainBlocks));
    lines << QString();
    lines << QStringLiteral(
        "These checks are advisory. Nothing in the document was changed.");
    lines << QString();

    lines << QStringLiteral("## Processing notes") << QString();
    lines << QStringLiteral("- Blocks: %1").arg(blocks);
    lines << QStringLiteral("- Images: %1").arg(images);
    lines << QStringLiteral("- Tables: %1").arg(tables);
    lines << QStringLiteral("- Formulas: %1").arg(formulas);
    lines << QStringLiteral("- Footnotes: %1").arg(footnotes);
    lines << QStringLiteral("- Blocks produced by OCR: %1").arg(ocrBlocks);
    lines << QStringLiteral("- Form fields: %1").arg(static_cast<int>(document.formFields.size()));
    lines << QStringLiteral("- Annotations: %1").arg(static_cast<int>(document.annotations.size()));
    lines << QString();

    lines << QStringLiteral("## Export fidelity") << QString();
    lines << QStringLiteral(
        "- Plain text preserves reading order and text, but not layout, styling, or images.");
    lines << QStringLiteral(
        "- Markdown preserves headings, lists, and basic tables, but not exact layout or styling.");
    lines << QStringLiteral(
        "- Accessible HTML preserves structure, table headers, and image alternative text, but not page geometry.");
    lines << QStringLiteral("- CSV preserves table cell text only.");
    lines << QStringLiteral(
        "- JSON preserves metadata and document structure, but not rendered appearance.");
    lines << QString();

    outcome.content = lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
    return outcome;
}

// ---------------------------------------------------------------------------
// Self-contained ZIP writer/reader used by the EPUB and DOCX exporters.
// ---------------------------------------------------------------------------

quint32 crc32Of(const QByteArray &data)
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> values{};
        for (quint32 index = 0; index < 256; ++index) {
            quint32 value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) != 0u ? (value >> 1) ^ 0xEDB88320u : value >> 1;
            }
            values[index] = value;
        }
        return values;
    }();
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        crc = table[(crc ^ static_cast<quint8>(byte)) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

void appendLe16(QByteArray &out, quint16 value)
{
    out.append(static_cast<char>(value & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
}

void appendLe32(QByteArray &out, quint32 value)
{
    out.append(static_cast<char>(value & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
    out.append(static_cast<char>((value >> 16) & 0xFF));
    out.append(static_cast<char>((value >> 24) & 0xFF));
}

quint16 readLe16(const QByteArray &data, qsizetype offset)
{
    if (offset < 0 || offset + 2 > data.size()) {
        return 0;
    }
    return static_cast<quint16>(static_cast<quint8>(data.at(offset))
        | (static_cast<quint16>(static_cast<quint8>(data.at(offset + 1))) << 8));
}

quint32 readLe32(const QByteArray &data, qsizetype offset)
{
    if (offset < 0 || offset + 4 > data.size()) {
        return 0;
    }
    return static_cast<quint32>(static_cast<quint8>(data.at(offset)))
        | (static_cast<quint32>(static_cast<quint8>(data.at(offset + 1))) << 8)
        | (static_cast<quint32>(static_cast<quint8>(data.at(offset + 2))) << 16)
        | (static_cast<quint32>(static_cast<quint8>(data.at(offset + 3))) << 24);
}

void dosDateTime(quint16 &date, quint16 &time)
{
    const QDateTime now = QDateTime::currentDateTime();
    const QDate day = now.date();
    const QTime clock = now.time();
    date = static_cast<quint16>(((day.year() - 1980) << 9) | (day.month() << 5) | day.day());
    time = static_cast<quint16>((clock.hour() << 11) | (clock.minute() << 5) | (clock.second() / 2));
}

class ZipWriter
{
public:
    void addFile(const QString &path, const QByteArray &data, bool compress = true)
    {
        Entry entry;
        entry.name = path.toUtf8();
        entry.crc = crc32Of(data);
        entry.uncompressedSize = static_cast<quint32>(data.size());
        entry.data = data;
        entry.method = 0;
#if defined(AVERUNIE_HAVE_ZLIB)
        if (compress && !data.isEmpty()) {
            uLongf bound = compressBound(static_cast<uLong>(data.size()));
            QByteArray compressed(static_cast<qsizetype>(bound), '\0');
            if (compress2(reinterpret_cast<Bytef *>(compressed.data()), &bound,
                          reinterpret_cast<const Bytef *>(data.constData()),
                          static_cast<uLong>(data.size()), Z_BEST_COMPRESSION) == Z_OK) {
                compressed.resize(static_cast<qsizetype>(bound));
                entry.data = compressed;
                entry.method = 8;
            }
        }
#else
        Q_UNUSED(compress);
#endif
        entry.compressedSize = static_cast<quint32>(entry.data.size());
        m_entries.append(entry);
    }

    QByteArray finish()
    {
        QByteArray archive;
        quint16 date = 0;
        quint16 time = 0;
        dosDateTime(date, time);
        for (Entry &entry : m_entries) {
            entry.offset = static_cast<quint32>(archive.size());
            appendLe32(archive, 0x04034b50u);
            appendLe16(archive, 20);
            appendLe16(archive, 0x0800);
            appendLe16(archive, entry.method);
            appendLe16(archive, time);
            appendLe16(archive, date);
            appendLe32(archive, entry.crc);
            appendLe32(archive, entry.compressedSize);
            appendLe32(archive, entry.uncompressedSize);
            appendLe16(archive, static_cast<quint16>(entry.name.size()));
            appendLe16(archive, 0);
            archive.append(entry.name);
            archive.append(entry.data);
        }
        const quint32 centralStart = static_cast<quint32>(archive.size());
        for (const Entry &entry : m_entries) {
            appendLe32(archive, 0x02014b50u);
            appendLe16(archive, 20);
            appendLe16(archive, 20);
            appendLe16(archive, 0x0800);
            appendLe16(archive, entry.method);
            appendLe16(archive, time);
            appendLe16(archive, date);
            appendLe32(archive, entry.crc);
            appendLe32(archive, entry.compressedSize);
            appendLe32(archive, entry.uncompressedSize);
            appendLe16(archive, static_cast<quint16>(entry.name.size()));
            appendLe16(archive, 0);
            appendLe16(archive, 0);
            appendLe16(archive, 0);
            appendLe16(archive, 0);
            appendLe32(archive, 0);
            appendLe32(archive, entry.offset);
            archive.append(entry.name);
        }
        const quint32 centralSize = static_cast<quint32>(archive.size()) - centralStart;
        appendLe32(archive, 0x06054b50u);
        appendLe16(archive, 0);
        appendLe16(archive, 0);
        appendLe16(archive, static_cast<quint16>(m_entries.size()));
        appendLe16(archive, static_cast<quint16>(m_entries.size()));
        appendLe32(archive, centralSize);
        appendLe32(archive, centralStart);
        appendLe16(archive, 0);
        return archive;
    }

private:
    struct Entry
    {
        QByteArray name;
        QByteArray data;
        quint32 crc = 0;
        quint32 compressedSize = 0;
        quint32 uncompressedSize = 0;
        quint32 offset = 0;
        quint16 method = 0;
    };
    QVector<Entry> m_entries;
};

struct ZipReadEntry
{
    QString name;
    QByteArray data;
    quint16 method = 0;
};

bool readZipArchive(const QByteArray &archive, QVector<ZipReadEntry> &entries, QString &error)
{
    if (archive.size() < 22) {
        error = QStringLiteral("The archive is too small to be a ZIP package.");
        return false;
    }
    qsizetype endRecord = -1;
    const qsizetype minimum = qMax<qsizetype>(0, archive.size() - 65557);
    for (qsizetype index = archive.size() - 22; index >= minimum; --index) {
        if (readLe32(archive, index) == 0x06054b50u) {
            endRecord = index;
            break;
        }
    }
    if (endRecord < 0) {
        error = QStringLiteral("The ZIP end-of-central-directory record was not found.");
        return false;
    }
    const quint16 count = readLe16(archive, endRecord + 10);
    quint32 offset = readLe32(archive, endRecord + 16);
    for (quint16 index = 0; index < count; ++index) {
        if (static_cast<qsizetype>(offset) + 46 > archive.size()
            || readLe32(archive, offset) != 0x02014b50u) {
            error = QStringLiteral("The ZIP central directory is malformed.");
            return false;
        }
        const quint16 method = readLe16(archive, offset + 10);
        const quint32 compressedSize = readLe32(archive, offset + 20);
        const quint32 uncompressedSize = readLe32(archive, offset + 24);
        Q_UNUSED(uncompressedSize);
        const quint16 nameLength = readLe16(archive, offset + 28);
        const quint16 extraLength = readLe16(archive, offset + 30);
        const quint16 commentLength = readLe16(archive, offset + 32);
        const quint32 localOffset = readLe32(archive, offset + 42);
        if (static_cast<qsizetype>(offset) + 46 + nameLength > archive.size()) {
            error = QStringLiteral("A ZIP entry name is out of bounds.");
            return false;
        }
        ZipReadEntry entry;
        entry.name = QString::fromUtf8(archive.mid(static_cast<qsizetype>(offset) + 46, nameLength));
        entry.method = method;
        if (static_cast<qsizetype>(localOffset) + 30 > archive.size()
            || readLe32(archive, localOffset) != 0x04034b50u) {
            error = QStringLiteral("A ZIP local header is malformed.");
            return false;
        }
        const quint16 localName = readLe16(archive, static_cast<qsizetype>(localOffset) + 26);
        const quint16 localExtra = readLe16(archive, static_cast<qsizetype>(localOffset) + 28);
        const qsizetype dataStart = static_cast<qsizetype>(localOffset) + 30 + localName + localExtra;
        if (dataStart + compressedSize > archive.size()) {
            error = QStringLiteral("A ZIP entry points past the end of the archive.");
            return false;
        }
        const QByteArray raw = archive.mid(dataStart, compressedSize);
        if (method == 0) {
            entry.data = raw;
        } else if (method == 8) {
#if defined(AVERUNIE_HAVE_ZLIB)
            QByteArray inflated(static_cast<qsizetype>(uncompressedSize), '\0');
            uLongf inflatedSize = static_cast<uLongf>(uncompressedSize);
            const int status = uncompress(
                reinterpret_cast<Bytef *>(inflated.data()), &inflatedSize,
                reinterpret_cast<const Bytef *>(raw.constData()),
                static_cast<uLong>(raw.size()));
            if (status != Z_OK) {
                error = QStringLiteral("A deflated ZIP entry could not be expanded.");
                return false;
            }
            inflated.resize(static_cast<qsizetype>(inflatedSize));
            entry.data = inflated;
#else
            error = QStringLiteral("The archive uses compression that this build cannot read.");
            return false;
#endif
        } else {
            error = QStringLiteral("The archive uses an unsupported compression method (%1).")
                        .arg(method);
            return false;
        }
        entries.append(entry);
        offset += 46u + nameLength + extraLength + commentLength;
    }
    return true;
}

const ZipReadEntry *findZipEntry(const QVector<ZipReadEntry> &entries, const QString &name)
{
    for (const ZipReadEntry &entry : entries) {
        if (entry.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

QString documentTitleOf(const Document &document)
{
    if (!document.metadata.title.isEmpty()) {
        return document.metadata.title;
    }
    if (!document.displayName.isEmpty()) {
        return document.displayName;
    }
    return QStringLiteral("Exported document");
}

QString documentLanguageOf(const Document &document)
{
    return document.metadata.language.isEmpty() ? QStringLiteral("und")
                                                : document.metadata.language;
}

// ---------------------------------------------------------------------------
// EPUB exporter
// ---------------------------------------------------------------------------

QString renderEpubChapter(const Document &document, int pageIndex, const QString &language,
                          RenderOutcome &outcome)
{
    const Page &page = document.pages.at(pageIndex);
    QStringList body;
    body << QStringLiteral("<h1 class=\"chapter-title\">Page %1</h1>")
                .arg(QString::number(pageIndex + 1));
    if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
        QString paragraph = escapeHtml(page.plainText);
        paragraph.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        body << element(QStringLiteral("p"), QString(), paragraph);
        ++outcome.summary.blocks;
        ++outcome.summary.paragraphs;
    }
    for (const Block &block : page.blocks) {
        countBlock(outcome.summary, block);
        body << renderBlockHtml(block, outcome, true);
    }

    QStringList html;
    html << QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>");
    html << QStringLiteral("<!DOCTYPE html>");
    html << QStringLiteral("<html xmlns=\"http://www.w3.org/1999/xhtml\" "
                           "xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"%1\" xml:lang=\"%1\">")
                .arg(escapeHtml(language));
    html << QStringLiteral("<head>");
    html << QStringLiteral("<meta charset=\"utf-8\" />");
    html << QStringLiteral("<title>Page %1</title>").arg(QString::number(pageIndex + 1));
    html << QStringLiteral("<link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\" />");
    html << QStringLiteral("</head>");
    html << QStringLiteral("<body>");
    html << QStringLiteral("<section epub:type=\"chapter\">");
    html << body.join(QLatin1Char('\n'));
    html << QStringLiteral("</section>");
    html << QStringLiteral("</body>");
    html << QStringLiteral("</html>");
    return html.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

RenderOutcome renderEpub(const Document &document)
{
    RenderOutcome outcome;
    const QString title = documentTitleOf(document);
    const QString language = documentLanguageOf(document);
    if (document.metadata.language.isEmpty()) {
        outcome.warnings << QStringLiteral(
            "The document language is unknown; the EPUB declares lang=\"und\".");
    }

    const int chapterCount = qMax(1, static_cast<int>(document.pages.size()));
    QStringList chapters;
    for (int index = 0; index < chapterCount; ++index) {
        if (index < document.pages.size()) {
            chapters << renderEpubChapter(document, index, language, outcome);
        } else {
            chapters << QStringLiteral(
                "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
                "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>%1</title></head>"
                "<body><h1>%1</h1></body></html>\n").arg(escapeHtml(title));
        }
    }
    outcome.summary.pages = static_cast<int>(document.pages.size());

    QStringList manifest;
    QStringList spine;
    manifest << QStringLiteral(
        "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>");
    manifest << QStringLiteral("<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>");
    for (int index = 0; index < chapters.size(); ++index) {
        manifest << QStringLiteral(
            "<item id=\"chapter%1\" href=\"chapter%1.xhtml\" media-type=\"application/xhtml+xml\"/>")
                        .arg(index + 1);
        spine << QStringLiteral("<itemref idref=\"chapter%1\"/>").arg(index + 1);
    }

    const QString identifier = QStringLiteral("urn:averunie:document:%1")
                                   .arg(static_cast<qulonglong>(document.id));
    const QString modified = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QStringList opf;
    opf << QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>");
    opf << QStringLiteral("<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
                          "unique-identifier=\"pub-id\" xml:lang=\"%1\">").arg(escapeHtml(language));
    opf << QStringLiteral("<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">");
    opf << QStringLiteral("<dc:identifier id=\"pub-id\">%1</dc:identifier>").arg(escapeHtml(identifier));
    opf << QStringLiteral("<dc:title>%1</dc:title>").arg(escapeHtml(title));
    opf << QStringLiteral("<dc:language>%1</dc:language>").arg(escapeHtml(language));
    if (!document.metadata.author.isEmpty()) {
        opf << QStringLiteral("<dc:creator>%1</dc:creator>").arg(escapeHtml(document.metadata.author));
    }
    opf << QStringLiteral("<meta property=\"dcterms:modified\">%1</meta>").arg(modified);
    opf << QStringLiteral("</metadata>");
    opf << QStringLiteral("<manifest>");
    opf << manifest.join(QLatin1Char('\n'));
    opf << QStringLiteral("</manifest>");
    opf << QStringLiteral("<spine>");
    opf << spine.join(QLatin1Char('\n'));
    opf << QStringLiteral("</spine>");
    opf << QStringLiteral("</package>");

    QStringList navItems;
    for (int index = 0; index < chapters.size(); ++index) {
        navItems << QStringLiteral("<li><a href=\"chapter%1.xhtml\">Page %1</a></li>")
                        .arg(index + 1);
    }
    QStringList nav;
    nav << QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>");
    nav << QStringLiteral("<!DOCTYPE html>");
    nav << QStringLiteral("<html xmlns=\"http://www.w3.org/1999/xhtml\" "
                          "xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"%1\" xml:lang=\"%1\">")
               .arg(escapeHtml(language));
    nav << QStringLiteral("<head><meta charset=\"utf-8\" /><title>Contents</title></head>");
    nav << QStringLiteral("<body>");
    nav << QStringLiteral("<nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1><ol>");
    nav << navItems.join(QLatin1Char('\n'));
    nav << QStringLiteral("</ol></nav>");
    nav << QStringLiteral("</body>");
    nav << QStringLiteral("</html>");

    const QString container = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
        "<rootfiles>\n"
        "<rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>\n"
        "</rootfiles>\n"
        "</container>\n");

    const QString style = QStringLiteral(
        "body { font-family: serif; line-height: 1.5; margin: 1em; }\n"
        "h1, h2, h3, h4, h5, h6 { font-family: sans-serif; }\n"
        "table { border-collapse: collapse; margin: 1em 0; }\n"
        "th, td { border: 1px solid #666; padding: 0.25em 0.5em; }\n"
        "th { background: #eee; text-align: left; }\n"
        "figure { margin: 1em 0; }\n"
        ".footnote, .annotation { font-size: 0.9em; color: #444; }\n");

    ZipWriter writer;
    writer.addFile(QStringLiteral("mimetype"), QByteArray("application/epub+zip"), false);
    writer.addFile(QStringLiteral("META-INF/container.xml"), container.toUtf8());
    writer.addFile(QStringLiteral("OEBPS/content.opf"), opf.join(QLatin1Char('\n')).toUtf8());
    writer.addFile(QStringLiteral("OEBPS/nav.xhtml"), nav.join(QLatin1Char('\n')).toUtf8());
    writer.addFile(QStringLiteral("OEBPS/style.css"), style.toUtf8());
    for (int index = 0; index < chapters.size(); ++index) {
        writer.addFile(QStringLiteral("OEBPS/chapter%1.xhtml").arg(index + 1),
                       chapters.at(index).toUtf8());
    }
    outcome.binary = writer.finish();
    outcome.expectedRecords = chapters.size();

    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Original page layout and styling"),
                    QStringLiteral("The EPUB reflows structure and reading order; it does not preserve page geometry, fonts, or colors."));
    if (!document.outline.empty()) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Document outline"),
                        QStringLiteral("The outline and bookmarks were not included in the EPUB navigation."));
    }
    if (!document.formFields.isEmpty()) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Interactive form fields"),
                        QStringLiteral("Form fields were not included in the EPUB export."));
    }
    if (!document.annotations.isEmpty()) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Annotation behavior"),
                        QStringLiteral("Annotations were not included in the EPUB export."));
    }
    return outcome;
}

// ---------------------------------------------------------------------------
// DOCX exporter
// ---------------------------------------------------------------------------

QString docxRun(const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    QStringList runs;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        if (index > 0) {
            runs << QStringLiteral("<w:br/>");
        }
        runs << QStringLiteral("<w:t xml:space=\"preserve\">%1</w:t>")
                    .arg(escapeHtml(lines.at(index)));
    }
    if (runs.isEmpty()) {
        runs << QStringLiteral("<w:t xml:space=\"preserve\"></w:t>");
    }
    return QStringLiteral("<w:r>") + runs.join(QStringLiteral("")) + QStringLiteral("</w:r>");
}

QString docxParagraph(const QString &text, const QString &style = QString(), int listLevel = -1)
{
    QStringList properties;
    if (!style.isEmpty()) {
        properties << QStringLiteral("<w:pStyle w:val=\"%1\"/>").arg(style);
    }
    if (listLevel >= 0) {
        properties << QStringLiteral(
            "<w:numPr><w:ilvl w:val=\"%1\"/><w:numId w:val=\"1\"/></w:numPr>")
                          .arg(qBound(0, listLevel, 8));
    }
    const QString paragraphProperties = properties.isEmpty()
        ? QString()
        : QStringLiteral("<w:pPr>") + properties.join(QStringLiteral(""))
            + QStringLiteral("</w:pPr>");
    return QStringLiteral("<w:p>") + paragraphProperties + docxRun(text)
        + QStringLiteral("</w:p>");
}

QString docxTableCell(const TableCell *cell, RenderOutcome &outcome)
{
    QStringList properties;
    if (cell != nullptr && (cell->rowSpan > 1 || cell->columnSpan > 1)) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Merged table cells"),
                        QStringLiteral("Cell spans were flattened in the DOCX export."));
        if (cell->columnSpan > 1) {
            properties << QStringLiteral("<w:gridSpan w:val=\"%1\"/>").arg(cell->columnSpan);
        }
    }
    QString content;
    if (cell == nullptr || cell->text.isEmpty()) {
        content = QStringLiteral("<w:p/>");
    } else {
        const QStringList lines = cell->text.split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            content += docxParagraph(line);
        }
    }
    const QString cellProperties = properties.isEmpty()
        ? QString()
        : QStringLiteral("<w:tcPr>") + properties.join(QStringLiteral(""))
            + QStringLiteral("</w:tcPr>");
    return QStringLiteral("<w:tc>") + cellProperties + content + QStringLiteral("</w:tc>");
}

QString docxTable(const Block &block, RenderOutcome &outcome)
{
    const int rows = tableRowCount(block.table);
    const int columns = tableColumnCount(block.table);
    if (rows == 0 || columns == 0) {
        outcome.warnings << QStringLiteral("A table had no cells and was skipped in the DOCX export.");
        return {};
    }
    bool headerOutsideFirstRow = false;
    for (const TableCell &cell : block.table.cells) {
        if (cell.header && cell.row != 0) {
            headerOutsideFirstRow = true;
            break;
        }
    }
    if (headerOutsideFirstRow) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Table header placement"),
                        QStringLiteral("Only the first DOCX table row is treated as a header row."));
    }
    QStringList rowsXml;
    for (int row = 0; row < rows; ++row) {
        QStringList cellsXml;
        for (int column = 0; column < columns; ++column) {
            cellsXml << docxTableCell(block.table.cell(row, column), outcome);
        }
        rowsXml << QStringLiteral("<w:tr>") + cellsXml.join(QStringLiteral(""))
                       + QStringLiteral("</w:tr>");
    }
    QString grid;
    const int columnWidth = qMax(1, 9000 / qMax(1, columns));
    for (int column = 0; column < columns; ++column) {
        grid += QStringLiteral("<w:gridCol w:w=\"%1\"/>").arg(columnWidth);
    }
    return QStringLiteral("<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/></w:tblPr>")
        + QStringLiteral("<w:tblGrid>") + grid + QStringLiteral("</w:tblGrid>")
        + rowsXml.join(QStringLiteral("")) + QStringLiteral("</w:tbl>");
}

RenderOutcome renderDocx(const Document &document)
{
    RenderOutcome outcome;
    QStringList body;
    int generatedBlocks = 0;

    for (const Page &page : document.pages) {
        if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
            body << docxParagraph(page.plainText);
            ++generatedBlocks;
            ++outcome.summary.blocks;
            ++outcome.summary.paragraphs;
        }
        for (const Block &block : page.blocks) {
            countBlock(outcome.summary, block);
            switch (block.type) {
            case BlockType::Heading: {
                int level = block.headingLevel;
                if (level < 1 || level > 6) {
                    level = 2;
                    outcome.warnings << QStringLiteral(
                        "A heading had no valid level and was exported as level 2.");
                }
                body << docxParagraph(blockText(block),
                                      QStringLiteral("Heading%1").arg(level));
                ++generatedBlocks;
                break;
            }
            case BlockType::Paragraph:
                body << docxParagraph(blockText(block));
                ++generatedBlocks;
                break;
            case BlockType::List:
                if (block.listItems.isEmpty()) {
                    body << docxParagraph(blockText(block), QString(), 0);
                    ++generatedBlocks;
                } else {
                    for (const ListItem &item : block.listItems) {
                        body << docxParagraph(listItemText(item), QString(), item.level);
                        ++generatedBlocks;
                    }
                }
                break;
            case BlockType::Table: {
                if (!block.table.caption.isEmpty()) {
                    body << docxParagraph(block.table.caption);
                    ++generatedBlocks;
                }
                const QString tableXml = docxTable(block, outcome);
                if (!tableXml.isEmpty()) {
                    body << tableXml;
                    ++generatedBlocks;
                }
                break;
            }
            case BlockType::Image: {
                QString alt = block.image.altText;
                if (alt.isEmpty()) {
                    alt = blockText(block);
                    if (alt.isEmpty()) {
                        alt = QStringLiteral("no alternative text");
                    }
                    outcome.warnings << QStringLiteral(
                        "An image has no alternative text; a placeholder was exported.");
                }
                body << docxParagraph(QStringLiteral("[Image: %1]").arg(alt));
                ++generatedBlocks;
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Embedded image data"),
                                QStringLiteral("Only the image reference and alternative text were exported, not the image bytes."));
                QString source = block.image.sourceReference;
                if (source.isEmpty()) {
                    source = block.sourceReference;
                }
                if (!source.isEmpty()) {
                    body << docxParagraph(source);
                    ++generatedBlocks;
                }
                break;
            }
            case BlockType::Link: {
                const QString uri = cleanUri(block.link.uri, outcome.warnings);
                const QString label = block.link.label.isEmpty() ? blockText(block)
                                                                : block.link.label;
                body << docxParagraph(uri.isEmpty() ? label
                                                    : QStringLiteral("%1 (%2)").arg(label, uri));
                ++generatedBlocks;
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Hyperlink target"),
                                QStringLiteral("Link text was exported as plain text without a hyperlink relationship."));
                break;
            }
            case BlockType::Footnote:
                body << docxParagraph(QStringLiteral("[Footnote] ") + blockText(block));
                ++generatedBlocks;
                break;
            case BlockType::Caption:
                body << docxParagraph(blockText(block));
                ++generatedBlocks;
                break;
            case BlockType::Formula:
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Mathematical structure"),
                                QStringLiteral("Formula text was preserved without its mathematical markup."));
                body << docxParagraph(blockText(block));
                ++generatedBlocks;
                break;
            case BlockType::FormField:
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Interactive form fields"),
                                QStringLiteral("Form field behavior was not exported; only its text was written."));
                body << docxParagraph(blockText(block));
                ++generatedBlocks;
                break;
            case BlockType::Annotation:
                noteUnsupported(outcome.unsupported,
                                QStringLiteral("Annotation behavior"),
                                QStringLiteral("Annotation text was exported without its interactive behavior or geometry."));
                body << docxParagraph(blockText(block));
                ++generatedBlocks;
                break;
            case BlockType::Separator:
                body << docxParagraph(QStringLiteral("---"));
                ++generatedBlocks;
                break;
            }
        }
    }
    if (body.isEmpty()) {
        body << QStringLiteral("<w:p/>");
        ++generatedBlocks;
    }
    outcome.summary.pages = static_cast<int>(document.pages.size());
    outcome.expectedRecords = generatedBlocks;

    QStringList documentXml;
    documentXml << QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>");
    documentXml << QStringLiteral(
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
    documentXml << QStringLiteral("<w:body>");
    documentXml << body.join(QLatin1Char('\n'));
    documentXml << QStringLiteral(
        "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/>"
        "<w:pgMar w:top=\"1134\" w:right=\"1134\" w:bottom=\"1134\" w:left=\"1134\" "
        "w:header=\"709\" w:footer=\"709\" w:gutter=\"0\"/></w:sectPr>");
    documentXml << QStringLiteral("</w:body>");
    documentXml << QStringLiteral("</w:document>");

    QStringList styles;
    styles << QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>");
    styles << QStringLiteral("<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">");
    styles << QStringLiteral(
        "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\"/>"
        "<w:sz w:val=\"22\"/></w:rPr></w:rPrDefault></w:docDefaults>");
    styles << QStringLiteral(
        "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\">"
        "<w:name w:val=\"Normal\"/></w:style>");
    for (int level = 1; level <= 6; ++level) {
        styles << QStringLiteral(
            "<w:style w:type=\"paragraph\" w:styleId=\"Heading%1\">"
            "<w:name w:val=\"heading %1\"/><w:basedOn w:val=\"Normal\"/>"
            "<w:next w:val=\"Normal\"/><w:pPr><w:outlineLvl w:val=\"%2\"/></w:pPr>"
            "<w:rPr><w:b/><w:sz w:val=\"%3\"/></w:rPr></w:style>")
                       .arg(level)
                       .arg(level - 1)
                       .arg(32 - (level - 1) * 2);
    }
    styles << QStringLiteral("</w:styles>");

    QStringList numbering;
    numbering << QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>");
    numbering << QStringLiteral("<w:numbering xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">");
    numbering << QStringLiteral("<w:abstractNum w:abstractNumId=\"0\">");
    for (int level = 0; level <= 8; ++level) {
        numbering << QStringLiteral(
            "<w:lvl w:ilvl=\"%1\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/>"
            "<w:lvlText w:val=\"\u2022\"/><w:lvlJc w:val=\"left\"/></w:lvl>").arg(level);
    }
    numbering << QStringLiteral("</w:abstractNum>");
    numbering << QStringLiteral("<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
    numbering << QStringLiteral("</w:numbering>");

    const Metadata &metadata = document.metadata;
    const QString created = metadata.created.isValid()
        ? metadata.created.toUTC().toString(Qt::ISODate)
        : QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const QString modified = metadata.modified.isValid()
        ? metadata.modified.toUTC().toString(Qt::ISODate)
        : created;
    QStringList core;
    core << QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>");
    core << QStringLiteral(
        "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
        "xmlns:dcterms=\"http://purl.org/dc/terms/\" "
        "xmlns:dcmitype=\"http://purl.org/dc/dcmitype/\" "
        "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">");
    core << QStringLiteral("<dc:title>%1</dc:title>").arg(escapeHtml(documentTitleOf(document)));
    if (!metadata.author.isEmpty()) {
        core << QStringLiteral("<dc:creator>%1</dc:creator>").arg(escapeHtml(metadata.author));
    }
    if (!metadata.subject.isEmpty()) {
        core << QStringLiteral("<dc:subject>%1</dc:subject>").arg(escapeHtml(metadata.subject));
    }
    if (!metadata.keywords.isEmpty()) {
        core << QStringLiteral("<cp:keywords>%1</cp:keywords>").arg(escapeHtml(metadata.keywords));
    }
    core << QStringLiteral("<dc:language>%1</dc:language>").arg(escapeHtml(documentLanguageOf(document)));
    core << QStringLiteral("<dcterms:created xsi:type=\"dcterms:W3CDTF\">%1</dcterms:created>").arg(created);
    core << QStringLiteral("<dcterms:modified xsi:type=\"dcterms:W3CDTF\">%1</dcterms:modified>").arg(modified);
    core << QStringLiteral("</cp:coreProperties>");

    const QString contentTypes = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\n"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>\n"
        "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>\n"
        "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>\n"
        "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>\n"
        "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>\n"
        "</Types>\n");

    const QString rootRelationships = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>\n"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>\n"
        "</Relationships>\n");

    const QString documentRelationships = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>\n"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/>\n"
        "</Relationships>\n");

    ZipWriter writer;
    writer.addFile(QStringLiteral("[Content_Types].xml"), contentTypes.toUtf8());
    writer.addFile(QStringLiteral("_rels/.rels"), rootRelationships.toUtf8());
    writer.addFile(QStringLiteral("word/document.xml"),
                   documentXml.join(QLatin1Char('\n')).toUtf8());
    writer.addFile(QStringLiteral("word/styles.xml"), styles.join(QLatin1Char('\n')).toUtf8());
    writer.addFile(QStringLiteral("word/numbering.xml"), numbering.join(QLatin1Char('\n')).toUtf8());
    writer.addFile(QStringLiteral("word/_rels/document.xml.rels"),
                   documentRelationships.toUtf8());
    writer.addFile(QStringLiteral("docProps/core.xml"), core.join(QLatin1Char('\n')).toUtf8());
    outcome.binary = writer.finish();

    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Original page layout and styling"),
                    QStringLiteral("The DOCX preserves structure and reading order, not page geometry, fonts, or colors."));
    return outcome;
}

// ---------------------------------------------------------------------------
// PDF exporter
// ---------------------------------------------------------------------------

class PdfRenderer
{
public:
    PdfRenderer(QPainter &painter, QPdfWriter &writer, RenderOutcome &outcome)
        : m_painter(painter)
        , m_writer(writer)
        , m_outcome(outcome)
    {
        m_content = QRectF(0, 0, writer.width(), writer.height()).adjusted(40, 40, -40, -40);
        m_y = m_content.top();
        m_baseFont = painter.font();
        m_baseFont.setPointSizeF(10.0);
    }

    void render(const Document &document)
    {
        for (const Page &page : document.pages) {
            if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
                drawText(page.plainText, m_baseFont, Qt::black);
                ++m_outcome.summary.blocks;
                ++m_outcome.summary.paragraphs;
            }
            for (const Block &block : page.blocks) {
                countBlock(m_outcome.summary, block);
                renderBlock(block);
            }
        }
        m_outcome.summary.pages = static_cast<int>(document.pages.size());
        noteUnsupported(m_outcome.unsupported,
                        QStringLiteral("Original page layout and styling"),
                        QStringLiteral("The PDF is re-rendered from structure; source page geometry, fonts, and colors are not reproduced."));
        if (!document.outline.empty()) {
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Document outline"),
                            QStringLiteral("Outline bookmarks were not included in the PDF export."));
        }
        if (!document.formFields.isEmpty()) {
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Interactive form fields"),
                            QStringLiteral("Form fields were not included in the PDF export."));
        }
        if (!document.annotations.isEmpty()) {
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Annotation behavior"),
                            QStringLiteral("Annotations were not included in the PDF export."));
        }
    }

private:
    void ensureSpace(qreal height)
    {
        if (m_y + height > m_content.bottom() && m_y > m_content.top()) {
            m_writer.newPage();
            m_y = m_content.top();
        }
    }

    qreal drawText(const QString &text, const QFont &font, const QColor &color,
                   qreal indent = 0.0, const QString &marker = QString())
    {
        const qreal startY = m_y;
        const qreal width = qMax(20.0, m_content.width() - indent);
        m_painter.setFont(font);
        m_painter.setPen(color);
        bool firstLine = true;
        const QStringList paragraphs = text.split(QLatin1Char('\n'));
        for (const QString &paragraph : paragraphs) {
            if (paragraph.isEmpty()) {
                const qreal height = QFontMetricsF(font).height();
                ensureSpace(height);
                m_y += height;
                firstLine = false;
                continue;
            }
            QTextLayout layout(paragraph, font);
            QTextOption option;
            option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(option);
            layout.beginLayout();
            while (true) {
                QTextLine line = layout.createLine();
                if (!line.isValid()) {
                    break;
                }
                line.setLineWidth(width);
                const qreal height = line.height();
                ensureSpace(height);
                if (firstLine && !marker.isEmpty()) {
                    m_painter.drawText(QPointF(m_content.left() + indent - 18.0,
                                               m_y + line.ascent()),
                                       marker);
                    firstLine = false;
                }
                line.draw(&m_painter, QPointF(m_content.left() + indent, m_y));
                m_y += height;
            }
            layout.endLayout();
        }
        m_y += 4.0;
        return m_y - startY;
    }

    void renderBlock(const Block &block)
    {
        switch (block.type) {
        case BlockType::Heading: {
            QFont font = m_baseFont;
            font.setBold(true);
            font.setPointSizeF(qMax(13.0, 22.0 - 2.0 * qBound(1, block.headingLevel, 6)));
            m_y += 6.0;
            drawText(blockText(block), font, Qt::black);
            m_y += 2.0;
            break;
        }
        case BlockType::Paragraph:
            drawText(blockText(block), m_baseFont, Qt::black);
            break;
        case BlockType::List:
            if (block.listItems.isEmpty()) {
                drawText(blockText(block), m_baseFont, Qt::black, 12.0, QStringLiteral("-"));
            } else {
                for (const ListItem &item : block.listItems) {
                    const QString marker = item.marker.isEmpty() ? QStringLiteral("-")
                                                                : item.marker;
                    drawText(listItemText(item), m_baseFont, Qt::black,
                             12.0 + 16.0 * qMax(0, item.level), marker);
                }
            }
            m_y += 2.0;
            break;
        case BlockType::Table:
            renderTable(block);
            break;
        case BlockType::Image: {
            QString alt = block.image.altText;
            if (alt.isEmpty()) {
                alt = blockText(block);
                if (alt.isEmpty()) {
                    alt = QStringLiteral("no alternative text");
                }
                m_outcome.warnings << QStringLiteral(
                    "An image has no alternative text; a placeholder was exported.");
            }
            QFont font = m_baseFont;
            font.setItalic(true);
            drawText(QStringLiteral("[Image: %1]").arg(alt), font, QColor(80, 80, 80));
            QString source = block.image.sourceReference;
            if (source.isEmpty()) {
                source = block.sourceReference;
            }
            if (!source.isEmpty()) {
                QFont small = m_baseFont;
                small.setPointSizeF(8.0);
                drawText(source, small, QColor(110, 110, 110), 12.0);
            }
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Embedded image data"),
                            QStringLiteral("Only the image reference and alternative text were exported, not the image bytes."));
            break;
        }
        case BlockType::Link: {
            const QString uri = cleanUri(block.link.uri, m_outcome.warnings);
            const QString label = block.link.label.isEmpty() ? blockText(block)
                                                            : block.link.label;
            drawText(uri.isEmpty() ? label : QStringLiteral("%1 (%2)").arg(label, uri),
                     m_baseFont, QColor(0, 0, 160));
            break;
        }
        case BlockType::Footnote: {
            QFont font = m_baseFont;
            font.setPointSizeF(8.5);
            drawText(QStringLiteral("Footnote: ") + blockText(block), font, QColor(70, 70, 70));
            break;
        }
        case BlockType::Caption: {
            QFont font = m_baseFont;
            font.setItalic(true);
            drawText(blockText(block), font, QColor(60, 60, 60));
            break;
        }
        case BlockType::Formula:
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Mathematical structure"),
                            QStringLiteral("Formula text was preserved without its mathematical markup."));
            drawText(blockText(block), m_baseFont, Qt::black);
            break;
        case BlockType::FormField:
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Interactive form fields"),
                            QStringLiteral("Form field behavior was not exported; only its text was written."));
            drawText(QStringLiteral("[Form field] ") + blockText(block), m_baseFont, Qt::black);
            break;
        case BlockType::Annotation:
            noteUnsupported(m_outcome.unsupported,
                            QStringLiteral("Annotation behavior"),
                            QStringLiteral("Annotation text was exported without its interactive behavior or geometry."));
            drawText(QStringLiteral("[Annotation] ") + blockText(block), m_baseFont,
                     QColor(70, 70, 70));
            break;
        case BlockType::Separator:
            ensureSpace(12.0);
            m_painter.setPen(QColor(120, 120, 120));
            m_painter.drawLine(QPointF(m_content.left(), m_y),
                               QPointF(m_content.right(), m_y));
            m_y += 12.0;
            break;
        }
    }

    void renderTable(const Block &block)
    {
        const TableData &table = block.table;
        const int rows = tableRowCount(table);
        const int columns = tableColumnCount(table);
        if (rows == 0 || columns == 0) {
            m_outcome.warnings << QStringLiteral("A table had no cells and was skipped.");
            return;
        }
        if (!table.caption.isEmpty()) {
            QFont captionFont = m_baseFont;
            captionFont.setItalic(true);
            drawText(table.caption, captionFont, QColor(60, 60, 60));
        }
        QFont cellFont = m_baseFont;
        cellFont.setPointSizeF(8.5);
        QFont headerFont = cellFont;
        headerFont.setBold(true);
        const qreal columnWidth = m_content.width() / columns;
        const QFontMetricsF metrics(cellFont);
        bool hasHeader = false;
        for (int row = 0; row < rows; ++row) {
            qreal rowHeight = metrics.height() + 6.0;
            for (int column = 0; column < columns; ++column) {
                const TableCell *cell = table.cell(row, column);
                if (cell == nullptr) {
                    continue;
                }
                if (cell->header) {
                    hasHeader = true;
                }
                if (cell->rowSpan > 1 || cell->columnSpan > 1) {
                    noteUnsupported(m_outcome.unsupported,
                                    QStringLiteral("Merged table cells"),
                                    QStringLiteral("Cell spans were drawn as separate cells in the PDF export."));
                }
                const QRectF textRect(0, 0, columnWidth - 6.0, 100000.0);
                rowHeight = qMax(rowHeight, metrics.boundingRect(
                    textRect, Qt::TextWordWrap, cell->text).height() + 6.0);
            }
            rowHeight = qMin(rowHeight, m_content.height());
            ensureSpace(rowHeight);
            for (int column = 0; column < columns; ++column) {
                const QRectF cellRect(m_content.left() + column * columnWidth, m_y,
                                      columnWidth, rowHeight);
                const TableCell *cell = table.cell(row, column);
                if (cell != nullptr && cell->header) {
                    m_painter.fillRect(cellRect, QColor(235, 235, 235));
                }
                m_painter.setPen(QColor(120, 120, 120));
                m_painter.drawRect(cellRect);
                if (cell != nullptr && !cell->text.isEmpty()) {
                    m_painter.setFont(cell->header ? headerFont : cellFont);
                    m_painter.setPen(Qt::black);
                    m_painter.drawText(cellRect.adjusted(3, 3, -3, -3),
                                       Qt::TextWordWrap | Qt::AlignTop, cell->text);
                }
            }
            m_y += rowHeight;
        }
        if (!hasHeader) {
            m_outcome.warnings << QStringLiteral(
                "A table has no header cells; screen readers cannot announce row or column names.");
        }
        m_y += 4.0;
    }

    QPainter &m_painter;
    QPdfWriter &m_writer;
    RenderOutcome &m_outcome;
    QRectF m_content;
    qreal m_y = 0.0;
    QFont m_baseFont;
};

RenderOutcome renderPdf(const Document &document)
{
    RenderOutcome outcome;
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    {
        QPdfWriter writer(&buffer);
        writer.setResolution(72);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setTitle(documentTitleOf(document));
        writer.setCreator(QStringLiteral("Averunie"));
        QPainter painter;
        if (!painter.begin(&writer)) {
            outcome.error = QStringLiteral("Could not start the PDF renderer.");
            return outcome;
        }
        PdfRenderer renderer(painter, writer, outcome);
        renderer.render(document);
        painter.end();
    }
    buffer.close();
    outcome.binary = buffer.data();
    if (outcome.binary.isEmpty()) {
        outcome.error = QStringLiteral("The PDF renderer produced no output.");
    }
    return outcome;
}

// ---------------------------------------------------------------------------
// Image-based exporters
// ---------------------------------------------------------------------------

QSize pagePixelSize(const QSizeF &points, const ExportOptions &options)
{
    constexpr qreal kRenderScale = 2.0; // ~144 dpi for vector-quality text
    qreal width = qMax(1.0, points.width() * kRenderScale);
    qreal height = qMax(1.0, points.height() * kRenderScale);
    if (options.maximumImageDimension > 0) {
        const qreal largest = qMax(width, height);
        if (largest > options.maximumImageDimension) {
            const qreal factor = options.maximumImageDimension / largest;
            width *= factor;
            height *= factor;
        }
    }
    return QSize(qMax(1, qRound(width)), qMax(1, qRound(height)));
}

/// Rough, deterministic test for photographic pages: saturated, varied pixels
/// win over near-white text pages.
bool looksPhotoLike(const QImage &image)
{
    if (image.isNull()) {
        return false;
    }
    const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
    int samples = 0;
    int colorful = 0;
    qint64 saturationSum = 0;
    for (int y = 0; y < rgb.height(); y += 8) {
        const auto *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < rgb.width(); x += 8) {
            const QColor color(line[x]);
            const int saturation = color.hsvSaturation();
            ++samples;
            saturationSum += saturation;
            if (saturation > 40) {
                ++colorful;
            }
        }
    }
    return samples > 0 && colorful * 10 > samples && saturationSum > samples * 20LL;
}

#if defined(AVERUNIE_HAVE_QT_PDF)
bool openSourcePdf(const Document &document, QPdfDocument &pdf, RenderOutcome &outcome)
{
    const QFileInfo source(document.sourcePath);
    if (document.sourcePath.isEmpty() || !source.exists() || !source.isFile()) {
        outcome.error = QStringLiteral(
            "The source document is not available, so its pages cannot be rendered.");
        outcome.errorCode = ErrorCode::FileNotFound;
        return false;
    }
    if (pdf.load(document.sourcePath) != QPdfDocument::Error::None) {
        outcome.error = QStringLiteral(
            "The source document cannot be rendered as pages; only PDF sources support image export.");
        outcome.errorCode = ErrorCode::UnsupportedFormat;
        return false;
    }
    return true;
}
#endif

int boundedPageCount(int pageCount, const ExportOptions &options, RenderOutcome &outcome)
{
    if (options.maximumPages > 0 && pageCount > options.maximumPages) {
        outcome.error = QStringLiteral(
            "The document has %1 pages, which exceeds the export limit of %2 pages.")
                            .arg(pageCount)
                            .arg(options.maximumPages);
        outcome.errorCode = ErrorCode::ResourceLimit;
        return -1;
    }
    return pageCount;
}

RenderOutcome renderOriginalImagePdf(const Document &document, const ExportOptions &options)
{
    RenderOutcome outcome;
#if defined(AVERUNIE_HAVE_QT_PDF)
    QPdfDocument pdf;
    if (!openSourcePdf(document, pdf, outcome)) {
        return outcome;
    }
    const int pageCount = boundedPageCount(pdf.pageCount(), options, outcome);
    if (pageCount < 0) {
        return outcome;
    }
    if (pageCount == 0) {
        outcome.error = QStringLiteral("The source document has no pages to export.");
        return outcome;
    }

    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    {
        QPdfWriter writer(&buffer);
        writer.setResolution(72);
        writer.setPageSize(QPageSize(pdf.pagePointSize(0), QPageSize::Point));
        writer.setTitle(documentTitleOf(document));
        writer.setCreator(QStringLiteral("Averunie"));
        QPainter painter;
        if (!painter.begin(&writer)) {
            outcome.error = QStringLiteral("Could not start the PDF renderer.");
            return outcome;
        }
        for (int index = 0; index < pageCount; ++index) {
            const QSizeF size = pdf.pagePointSize(index);
            if (index > 0) {
                writer.setPageSize(QPageSize(size, QPageSize::Point));
                writer.newPage();
            }
            const QImage image = pdf.render(index, pagePixelSize(size, options));
            if (image.isNull()) {
                outcome.warnings << QStringLiteral(
                    "Page %1 could not be rendered and was left blank.").arg(index + 1);
                continue;
            }
            painter.drawImage(QRectF(QPointF(0, 0), size), image);
        }
        painter.end();
    }
    buffer.close();

    outcome.binary = buffer.data();
    outcome.summary.pages = pageCount;
    outcome.expectedRecords = pageCount;
    if (outcome.binary.isEmpty()) {
        outcome.error = QStringLiteral("The PDF renderer produced no output.");
    }
    noteUnsupported(outcome.unsupported,
                    QStringLiteral("Selectable text"),
                    QStringLiteral("Each page is an image without an invisible text layer, so its text is not selectable or searchable."));
#else
    Q_UNUSED(document);
    Q_UNUSED(options);
    outcome.error = QStringLiteral(
        "Original-image PDF export requires Qt PDF, which is not available in this build.");
    outcome.errorCode = ErrorCode::UnsupportedFormat;
#endif
    return outcome;
}

RenderOutcome renderPageImages(const Document &document, const ExportOptions &options)
{
    RenderOutcome outcome;
#if defined(AVERUNIE_HAVE_QT_PDF)
    QPdfDocument pdf;
    if (!openSourcePdf(document, pdf, outcome)) {
        return outcome;
    }
    const int pageCount = boundedPageCount(pdf.pageCount(), options, outcome);
    if (pageCount < 0) {
        return outcome;
    }
    for (int index = 0; index < pageCount; ++index) {
        const QImage image = pdf.render(index, pagePixelSize(pdf.pagePointSize(index), options));
        if (image.isNull()) {
            outcome.warnings << QStringLiteral(
                "Page %1 could not be rendered and was skipped.").arg(index + 1);
            continue;
        }
        const bool photo = looksPhotoLike(image);
        RenderedFile file;
        file.name = QStringLiteral("page-%1.%2")
                        .arg(index + 1, 3, 10, QLatin1Char('0'))
                        .arg(photo ? QStringLiteral("jpg") : QStringLiteral("png"));
        QBuffer buffer(&file.data);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, photo ? "JPEG" : "PNG", photo ? 90 : -1)) {
            outcome.warnings << QStringLiteral(
                "Page %1 could not be encoded and was skipped.").arg(index + 1);
            continue;
        }
        outcome.files.append(file);
    }
    outcome.summary.pages = static_cast<int>(outcome.files.size());
    outcome.expectedRecords = static_cast<int>(outcome.files.size());
    if (outcome.files.isEmpty()) {
        outcome.error = QStringLiteral("No page could be rendered as an image.");
    }
#else
    Q_UNUSED(document);
    Q_UNUSED(options);
    outcome.error = QStringLiteral(
        "Page images require Qt PDF to render the source pages, and it is not available in this build.");
    outcome.errorCode = ErrorCode::UnsupportedFormat;
#endif
    return outcome;
}

RenderOutcome renderExtractedImages(const Document &document)
{
    RenderOutcome outcome;
    int index = 0;
    int skipped = 0;
    for (const Page &page : document.pages) {
        for (const Block &block : page.blocks) {
            if (block.type != BlockType::Image) {
                continue;
            }
            QString reference = block.image.sourceReference;
            if (reference.isEmpty()) {
                reference = block.sourceReference;
            }
            if (reference.isEmpty()) {
                ++skipped;
                outcome.warnings << QStringLiteral(
                    "An image block has no source reference and was skipped.");
                continue;
            }
            QFileInfo info(reference);
            if (info.isRelative() && !document.sourcePath.isEmpty()) {
                info = QFileInfo(QFileInfo(document.sourcePath).absoluteDir().filePath(reference));
            }
            QImage image;
            if (info.exists() && info.isFile()) {
                image.load(info.absoluteFilePath());
            }
            if (image.isNull()) {
                ++skipped;
                outcome.warnings << QStringLiteral(
                    "Image reference \"%1\" could not be resolved in the source and was skipped.")
                                        .arg(reference);
                continue;
            }
            QFile source(info.absoluteFilePath());
            if (!source.open(QIODevice::ReadOnly)) {
                ++skipped;
                outcome.warnings << QStringLiteral(
                    "Image reference \"%1\" could not be read and was skipped.").arg(reference);
                continue;
            }
            QString suffix = info.suffix().toLower();
            if (suffix.isEmpty()) {
                suffix = QStringLiteral("png");
            }
            RenderedFile file;
            file.name = QStringLiteral("image-%1.%2")
                            .arg(++index, 3, 10, QLatin1Char('0'))
                            .arg(suffix);
            file.data = source.readAll();
            outcome.files.append(file);
            ++outcome.summary.blocks;
            ++outcome.summary.images;
        }
    }
    outcome.summary.pages = static_cast<int>(document.pages.size());
    outcome.expectedRecords = static_cast<int>(outcome.files.size());
    if (skipped > 0) {
        noteUnsupported(outcome.unsupported,
                        QStringLiteral("Unavailable image data"),
                        QStringLiteral("Image references the source does not provide were skipped, not fabricated."));
    }
    if (outcome.files.isEmpty()) {
        outcome.error = skipped > 0
            ? QStringLiteral("None of the referenced images could be obtained from the source document.")
            : QStringLiteral("The document contains no image blocks to export.");
    }
    return outcome;
}

RenderOutcome render(const Document &document, ExportFormat format,
                     const ExportOptions &options)
{
    switch (format) {
    case ExportFormat::PlainText:
        return renderPlainText(document);
    case ExportFormat::Markdown:
        return renderMarkdown(document);
    case ExportFormat::AccessibleHtml:
        return renderHtml(document);
    case ExportFormat::Csv:
        return renderCsv(document);
    case ExportFormat::Json:
        return renderJson(document);
    case ExportFormat::AccessibilityReport:
        return renderReport(document);
    case ExportFormat::Pdf:
        return renderPdf(document);
    case ExportFormat::Epub:
        return renderEpub(document);
    case ExportFormat::Docx:
        return renderDocx(document);
    case ExportFormat::OriginalImagePdf:
        return renderOriginalImagePdf(document, options);
    case ExportFormat::PageImages:
        return renderPageImages(document, options);
    case ExportFormat::ExtractedImages:
        return renderExtractedImages(document);
    }
    return {};
}

int countCsvRecords(const QString &content)
{
    int records = 0;
    bool inQuotes = false;
    bool hasData = false;
    for (qsizetype index = 0; index < content.size(); ++index) {
        const QChar character = content.at(index);
        if (inQuotes) {
            if (character == QLatin1Char('"')) {
                if (index + 1 < content.size() && content.at(index + 1) == QLatin1Char('"')) {
                    ++index;
                } else {
                    inQuotes = false;
                }
            }
        } else if (character == QLatin1Char('"')) {
            inQuotes = true;
            hasData = true;
        } else if (character == QLatin1Char('\n')) {
            ++records;
            hasData = false;
        } else if (character != QLatin1Char('\r')) {
            hasData = true;
        }
    }
    if (hasData) {
        ++records;
    }
    return records;
}

int countDocxBlocks(const QByteArray &xml, bool &ok)
{
    QXmlStreamReader reader(xml);
    int blocks = 0;
    int tableDepth = 0;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const auto name = reader.name();
            if (name == QLatin1String("tbl")) {
                if (tableDepth == 0) {
                    ++blocks;
                }
                ++tableDepth;
            } else if (name == QLatin1String("p") && tableDepth == 0) {
                ++blocks;
            }
        } else if (reader.isEndElement() && reader.name() == QLatin1String("tbl")) {
            --tableDepth;
        }
    }
    ok = !reader.hasError();
    return blocks;
}

ValidationStatus validateOutput(const QString &path, ExportFormat format,
                                const RenderOutcome &outcome)
{
    ValidationStatus status;
    const QFileInfo info(path);
    if (!info.exists()) {
        status.failures << QStringLiteral("The output file does not exist.");
        return status;
    }
    status.checks << QStringLiteral("The output file exists.");
    if (info.size() <= 0) {
        status.failures << QStringLiteral("The output file is empty.");
        return status;
    }
    status.checks << QStringLiteral("The output file is not empty (%1 bytes).")
                         .arg(info.size());

    switch (format) {
    case ExportFormat::AccessibleHtml: {
        const int markers = static_cast<int>(
            outcome.content.count(QStringLiteral("data-block-id=\"")));
        if (markers == outcome.expectedRecords) {
            status.checks << QStringLiteral("The HTML contains %1 block element(s).")
                                 .arg(markers);
        } else {
            status.failures << QStringLiteral(
                "Expected %1 HTML block element(s) but found %2.")
                .arg(outcome.expectedRecords)
                .arg(markers);
        }
        if (!outcome.content.contains(QStringLiteral("</html>"))) {
            status.failures << QStringLiteral("The HTML document is incomplete.");
        } else {
            status.checks << QStringLiteral("The HTML document is complete.");
        }
        break;
    }
    case ExportFormat::Csv: {
        const int records = countCsvRecords(outcome.content);
        if (records == outcome.expectedRecords) {
            status.checks << QStringLiteral("The CSV contains %1 record(s).").arg(records);
        } else {
            status.failures << QStringLiteral("Expected %1 CSV record(s) but found %2.")
                                   .arg(outcome.expectedRecords)
                                   .arg(records);
        }
        break;
    }
    case ExportFormat::Json: {
        QJsonParseError error;
        const QJsonDocument json = QJsonDocument::fromJson(outcome.content.toUtf8(), &error);
        if (error.error != QJsonParseError::NoError || !json.isObject()) {
            status.failures << QStringLiteral("The JSON output could not be parsed: %1")
                                   .arg(error.errorString());
            break;
        }
        status.checks << QStringLiteral("The JSON output parses as an object.");
        int blocks = 0;
        const QJsonArray pages = json.object().value(QStringLiteral("pages")).toArray();
        for (const QJsonValue &page : pages) {
            blocks += static_cast<int>(
                page.toObject().value(QStringLiteral("blocks")).toArray().size());
        }
        if (blocks == outcome.expectedRecords) {
            status.checks << QStringLiteral("The JSON contains %1 block(s).").arg(blocks);
        } else {
            status.failures << QStringLiteral("Expected %1 JSON block(s) but found %2.")
                                   .arg(outcome.expectedRecords)
                                   .arg(blocks);
        }
        break;
    }
    case ExportFormat::Pdf:
    case ExportFormat::OriginalImagePdf: {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            status.failures << QStringLiteral("The PDF output could not be read back.");
            break;
        }
        const QByteArray data = file.readAll();
        if (!data.startsWith("%PDF-")) {
            status.failures << QStringLiteral("The output does not start with a PDF header.");
        } else {
            status.checks << QStringLiteral("The output starts with a PDF header.");
        }
#if defined(AVERUNIE_HAVE_QT_PDF)
        QPdfDocument pdf;
        const QPdfDocument::Error error = pdf.load(path);
        if (error != QPdfDocument::Error::None) {
            status.failures << QStringLiteral("The PDF could not be reopened (error %1).")
                                   .arg(static_cast<int>(error));
        } else if (pdf.pageCount() < 1) {
            status.failures << QStringLiteral("The PDF contains no pages.");
        } else {
            status.checks << QStringLiteral("The PDF reopened with %1 page(s).")
                                 .arg(pdf.pageCount());
            if (outcome.expectedRecords > 0 && pdf.pageCount() != outcome.expectedRecords) {
                status.failures << QStringLiteral("Expected %1 PDF page(s) but found %2.")
                                       .arg(outcome.expectedRecords)
                                       .arg(pdf.pageCount());
            }
            if (format == ExportFormat::OriginalImagePdf) {
                QString text;
                for (int index = 0; index < pdf.pageCount(); ++index) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
                    text += pdf.getAllText(index).text();
#else
                    text += pdf.getSelection(index, QPointF(0, 0), pdf.pagePointSize(index)).text();
#endif
                }
                if (!text.trimmed().isEmpty()) {
                    status.failures << QStringLiteral(
                        "The original-image PDF contains extractable text.");
                } else {
                    status.checks << QStringLiteral("The PDF contains no extractable text.");
                }
            }
        }
#endif
        break;
    }
    case ExportFormat::Epub: {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            status.failures << QStringLiteral("The EPUB output could not be read back.");
            break;
        }
        QVector<ZipReadEntry> entries;
        QString error;
        if (!readZipArchive(file.readAll(), entries, error)) {
            status.failures << QStringLiteral("The EPUB package could not be reopened: %1")
                                   .arg(error);
            break;
        }
        status.checks << QStringLiteral("The EPUB package reopened as a ZIP archive.");
        if (entries.isEmpty() || entries.first().name != QStringLiteral("mimetype")) {
            status.failures << QStringLiteral("The first EPUB entry is not \"mimetype\".");
        } else if (entries.first().method != 0) {
            status.failures << QStringLiteral("The EPUB mimetype entry is compressed.");
        } else if (entries.first().data != QByteArray("application/epub+zip")) {
            status.failures << QStringLiteral("The EPUB mimetype entry has the wrong value.");
        } else {
            status.checks << QStringLiteral(
                "The EPUB mimetype entry is first, stored, and correct.");
        }
        const QStringList required{
            QStringLiteral("META-INF/container.xml"),
            QStringLiteral("OEBPS/content.opf"),
            QStringLiteral("OEBPS/nav.xhtml"),
            QStringLiteral("OEBPS/style.css"),
            QStringLiteral("OEBPS/chapter1.xhtml")};
        for (const QString &name : required) {
            const ZipReadEntry *entry = findZipEntry(entries, name);
            if (entry == nullptr) {
                status.failures << QStringLiteral("The EPUB package is missing \"%1\".")
                                       .arg(name);
            } else {
                status.checks << QStringLiteral("The EPUB package contains \"%1\".")
                                     .arg(name);
            }
        }
        const ZipReadEntry *chapter = findZipEntry(entries, QStringLiteral("OEBPS/chapter1.xhtml"));
        if (chapter != nullptr && !chapter->data.contains("</html>")) {
            status.failures << QStringLiteral("The first EPUB chapter is incomplete.");
        }
        break;
    }
    case ExportFormat::Docx: {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            status.failures << QStringLiteral("The DOCX output could not be read back.");
            break;
        }
        QVector<ZipReadEntry> entries;
        QString error;
        if (!readZipArchive(file.readAll(), entries, error)) {
            status.failures << QStringLiteral("The DOCX package could not be reopened: %1")
                                   .arg(error);
            break;
        }
        status.checks << QStringLiteral("The DOCX package reopened as a ZIP archive.");
        const QStringList required{
            QStringLiteral("[Content_Types].xml"),
            QStringLiteral("_rels/.rels"),
            QStringLiteral("word/document.xml"),
            QStringLiteral("docProps/core.xml")};
        for (const QString &name : required) {
            if (findZipEntry(entries, name) == nullptr) {
                status.failures << QStringLiteral("The DOCX package is missing \"%1\".")
                                       .arg(name);
            } else {
                status.checks << QStringLiteral("The DOCX package contains \"%1\".")
                                     .arg(name);
            }
        }
        const ZipReadEntry *documentEntry = findZipEntry(entries, QStringLiteral("word/document.xml"));
        if (documentEntry != nullptr) {
            bool ok = false;
            const int blocks = countDocxBlocks(documentEntry->data, ok);
            if (!ok) {
                status.failures << QStringLiteral("word/document.xml is not well-formed XML.");
            } else if (blocks != outcome.expectedRecords) {
                status.failures << QStringLiteral("Expected %1 DOCX block(s) but found %2.")
                                       .arg(outcome.expectedRecords)
                                       .arg(blocks);
            } else {
                status.checks << QStringLiteral("word/document.xml contains %1 block(s).")
                                     .arg(blocks);
            }
        }
        break;
    }
    case ExportFormat::PlainText:
    case ExportFormat::Markdown:
    case ExportFormat::AccessibilityReport:
        if (outcome.content.trimmed().isEmpty()) {
            status.failures << QStringLiteral("The output contains no readable text.");
        } else {
            status.checks << QStringLiteral("The output contains readable text.");
        }
        break;
    case ExportFormat::PageImages:
    case ExportFormat::ExtractedImages:
        // Multi-file outputs are validated by validateMultiFileOutput.
        break;
    }

    status.passed = status.failures.isEmpty();
    return status;
}

ValidationStatus validateMultiFileOutput(const QStringList &paths, ExportFormat format,
                                         const RenderOutcome &outcome)
{
    ValidationStatus status;
    if (paths.isEmpty()) {
        status.failures << QStringLiteral("No output files were written.");
        return status;
    }
    if (paths.size() != outcome.files.size()) {
        status.failures << QStringLiteral("Expected %1 output file(s) but wrote %2.")
                               .arg(outcome.files.size())
                               .arg(paths.size());
    }
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (!info.exists()) {
            status.failures << QStringLiteral("The output file does not exist: %1")
                                   .arg(info.fileName());
            continue;
        }
        if (info.size() <= 0) {
            status.failures << QStringLiteral("The output file is empty: %1")
                                   .arg(info.fileName());
            continue;
        }
        if (format == ExportFormat::PageImages || format == ExportFormat::ExtractedImages) {
            QImageReader reader(path);
            const QSize size = reader.size();
            if (!size.isValid() || size.isEmpty()) {
                status.failures << QStringLiteral("%1 is not a readable image: %2")
                                       .arg(info.fileName(), reader.errorString());
            } else {
                status.checks << QStringLiteral("%1 is a readable %2x%3 image.")
                                     .arg(info.fileName())
                                     .arg(size.width())
                                     .arg(size.height());
            }
        }
    }
    status.passed = status.failures.isEmpty();
    return status;
}

} // namespace

ExportResult DocumentExporter::exportDocument(const Document &document,
                                              ExportFormat format,
                                              const QString &outputPath,
                                              const ExportOptions &options) const
{
    ExportResult result;
    result.format = format;
    result.outputPath = outputPath;
    result.documentTitle = document.metadata.title.isEmpty()
        ? document.displayName
        : document.metadata.title;

    if (outputPath.trimmed().isEmpty()) {
        const QString message = QStringLiteral("No output path was provided.");
        result.warnings << message;
        result.validation.failures << message;
        return result;
    }

    const bool multiFile = isMultiFile(format);
    if (multiFile) {
        const QFileInfo target(outputPath);
        if (target.exists() && !target.isDir()) {
            const QString message = QStringLiteral(
                "The output path must be a directory for this format.");
            result.warnings << message;
            result.validation.failures << message;
            return result;
        }
        if (!target.exists() && !QDir().mkpath(outputPath)) {
            const QString message = QStringLiteral(
                "The output directory could not be created: %1").arg(outputPath);
            result.warnings << message;
            result.validation.failures << message;
            return result;
        }
    } else {
        const QFileInfo target(outputPath);
        if (target.isDir()) {
            const QString message = QStringLiteral("The output path is a directory.");
            result.warnings << message;
            result.validation.failures << message;
            return result;
        }
        if (!target.absoluteDir().exists()) {
            const QString message = QStringLiteral(
                "The output directory does not exist: %1").arg(target.absolutePath());
            result.warnings << message;
            result.validation.failures << message;
            return result;
        }
    }

    const RenderOutcome outcome = render(document, format, options);
    result.preserved = outcome.summary;
    result.unsupported = outcome.unsupported;
    result.warnings = outcome.warnings;

    if (!outcome.error.isEmpty()) {
        result.errorCode = outcome.errorCode;
        result.warnings << outcome.error;
        result.validation.failures << outcome.error;
        return result;
    }

    if (multiFile) {
        const QDir directory(outputPath);
        QStringList written;
        qint64 totalBytes = 0;
        for (const RenderedFile &rendered : outcome.files) {
            const QString path = directory.filePath(rendered.name);
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly)) {
                result.warnings << QStringLiteral("Could not open the output file: %1")
                                       .arg(file.errorString());
                continue;
            }
            if (file.write(rendered.data) != static_cast<qint64>(rendered.data.size())
                || !file.commit()) {
                result.warnings << QStringLiteral("Could not write the output file: %1")
                                       .arg(file.errorString());
                continue;
            }
            written << path;
            totalBytes += rendered.data.size();
        }
        result.outputFiles = written;
        result.byteCount = totalBytes;
        result.written = !written.isEmpty();
        if (written.size() != outcome.files.size()) {
            result.warnings << QStringLiteral(
                "Some of the %1 output file(s) could not be written.").arg(outcome.files.size());
        }
        result.validation = validateMultiFileOutput(written, format, outcome);
        if (!result.validation.passed) {
            result.warnings << QStringLiteral(
                "The output was written but did not pass validation.");
        }
        return result;
    }

    const bool textOutput = outcome.binary.isEmpty();
    const QByteArray bytes = textOutput ? outcome.content.toUtf8() : outcome.binary;

    QSaveFile file(outputPath);
    QIODevice::OpenMode mode = QIODevice::WriteOnly;
    if (textOutput) {
        mode |= QIODevice::Text;
    }
    if (!file.open(mode)) {
        const QString message = QStringLiteral("Could not open the output file: %1")
                                    .arg(file.errorString());
        result.warnings << message;
        result.validation.failures << message;
        return result;
    }

    const qint64 written = file.write(bytes);
    if (written != static_cast<qint64>(bytes.size())) {
        const QString message = QStringLiteral("Could not write the output file: %1")
                                    .arg(file.errorString());
        file.cancelWriting();
        result.warnings << message;
        result.validation.failures << message;
        return result;
    }
    if (!file.commit()) {
        const QString message = QStringLiteral("Could not finish the output file: %1")
                                    .arg(file.errorString());
        result.warnings << message;
        result.validation.failures << message;
        return result;
    }

    result.written = true;
    result.byteCount = static_cast<qint64>(bytes.size());
    result.validation = validateOutput(outputPath, format, outcome);
    if (!result.validation.passed) {
        result.warnings << QStringLiteral(
            "The output was written but did not pass validation.");
    }
    return result;
}

QString DocumentExporter::defaultExtension(ExportFormat format)
{
    switch (format) {
    case ExportFormat::PlainText: return QStringLiteral("txt");
    case ExportFormat::Markdown: return QStringLiteral("md");
    case ExportFormat::AccessibleHtml: return QStringLiteral("html");
    case ExportFormat::Csv: return QStringLiteral("csv");
    case ExportFormat::Json: return QStringLiteral("json");
    case ExportFormat::AccessibilityReport: return QStringLiteral("md");
    case ExportFormat::Pdf: return QStringLiteral("pdf");
    case ExportFormat::Epub: return QStringLiteral("epub");
    case ExportFormat::Docx: return QStringLiteral("docx");
    case ExportFormat::OriginalImagePdf: return QStringLiteral("pdf");
    case ExportFormat::PageImages: return QStringLiteral("png");
    case ExportFormat::ExtractedImages: return QStringLiteral("png");
    }
    return QStringLiteral("txt");
}

QString DocumentExporter::formatName(ExportFormat format)
{
    switch (format) {
    case ExportFormat::PlainText: return QStringLiteral("Plain text");
    case ExportFormat::Markdown: return QStringLiteral("Markdown");
    case ExportFormat::AccessibleHtml: return QStringLiteral("Accessible HTML");
    case ExportFormat::Csv: return QStringLiteral("CSV");
    case ExportFormat::Json: return QStringLiteral("JSON");
    case ExportFormat::AccessibilityReport:
        return QStringLiteral("Accessibility and processing report");
    case ExportFormat::Pdf: return QStringLiteral("PDF");
    case ExportFormat::Epub: return QStringLiteral("EPUB");
    case ExportFormat::Docx: return QStringLiteral("Word document (DOCX)");
    case ExportFormat::OriginalImagePdf: return QStringLiteral("Original-image PDF");
    case ExportFormat::PageImages: return QStringLiteral("Page images");
    case ExportFormat::ExtractedImages: return QStringLiteral("Extracted images");
    }
    return QStringLiteral("Plain text");
}

bool DocumentExporter::isMultiFile(ExportFormat format)
{
    return format == ExportFormat::PageImages || format == ExportFormat::ExtractedImages;
}

} // namespace averunie
