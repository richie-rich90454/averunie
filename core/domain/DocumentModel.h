#pragma once

#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>
#include <vector>

namespace averunie {

/// Stable identifier for an object inside a document model.
using ObjectId = std::uint64_t;

/// Where a piece of content came from. Averunie never silently replaces the
/// original representation of a document with a derived one.
enum class Provenance
{
    Original,     ///< Read directly from the source document.
    Extracted,    ///< Recovered from the source by a parser.
    Normalized,   ///< Rewritten into a canonical form.
    Ocr,          ///< Produced by optical character recognition.
    Inferred,     ///< Produced by layout or structure heuristics.
    UserModified, ///< Edited by a human.
    Exported      ///< Written to an output file.
};

enum class ConfidenceLevel
{
    Certain,
    Probable,
    Uncertain,
    HumanReviewed
};

struct Confidence
{
    double value = 1.0;
    ConfidenceLevel level = ConfidenceLevel::Certain;

    [[nodiscard]] static Confidence certain()
    {
        return {1.0, ConfidenceLevel::Certain};
    }

    [[nodiscard]] static Confidence fromValue(double value)
    {
        if (value >= 0.95) {
            return {value, ConfidenceLevel::Certain};
        }
        if (value >= 0.75) {
            return {value, ConfidenceLevel::Probable};
        }
        return {value, ConfidenceLevel::Uncertain};
    }
};

/// Geometry for an object. Normalized coordinates are relative to the page and
/// use a top-left origin, which keeps them independent of page size and
/// rotation. Source coordinates preserve the original document space.
struct Bounds
{
    QRectF normalized;
    QRectF source;
    bool valid = false;
};

enum class BlockType
{
    Paragraph,
    Heading,
    List,
    Table,
    Image,
    Link,
    Footnote,
    Caption,
    Formula,
    FormField,
    Annotation,
    Separator
};

struct TextSpan
{
    ObjectId id = 0;
    QString text;
    QString fontFamily;
    double fontSize = 0.0;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    QColor color;
    Bounds bounds;
    Confidence confidence;
};

struct ListItem
{
    ObjectId id = 0;
    int level = 0;
    QString marker;
    QVector<TextSpan> spans;
};

struct TableCell
{
    ObjectId id = 0;
    int row = 0;
    int column = 0;
    int rowSpan = 1;
    int columnSpan = 1;
    bool header = false;
    QString text;
    Bounds bounds;
};

struct TableData
{
    int rows = 0;
    int columns = 0;
    QString caption;
    QVector<TableCell> cells;

    [[nodiscard]] const TableCell *cell(int row, int column) const
    {
        for (const TableCell &cell : cells) {
            if (cell.row == row && cell.column == column) {
                return &cell;
            }
        }
        return nullptr;
    }
};

struct ImageData
{
    QSizeF pixelSize;
    QString mimeType;
    QString altText;
    /// Reference into the source document, never the raw bytes.
    QString sourceReference;
};

struct LinkData
{
    QString uri;
    QString label;
    int targetPage = -1;
};

/// One structural unit of a page. A block owns its text spans and any
/// type-specific payload; only the payload that matches `type` is meaningful.
struct Block
{
    ObjectId id = 0;
    BlockType type = BlockType::Paragraph;
    QString text;
    int headingLevel = 0;
    int listLevel = 0;
    QVector<TextSpan> spans;
    QVector<ListItem> listItems;
    TableData table;
    ImageData image;
    LinkData link;
    Bounds bounds;
    int readingOrder = -1;
    Provenance provenance = Provenance::Original;
    Confidence confidence;
    QString sourceReference;
};

struct Page
{
    ObjectId id = 0;
    int index = 0;
    QSizeF sizePoints{595.0, 842.0};
    int rotation = 0;
    QVector<Block> blocks;
    QString plainText;
    Confidence textConfidence;
};

struct Metadata
{
    QString title;
    QString author;
    QString subject;
    QString keywords;
    QString creator;
    QString producer;
    QString language;
    QDateTime created;
    QDateTime modified;
    int pageCount = 0;

    [[nodiscard]] bool isEmpty() const
    {
        return title.isEmpty() && author.isEmpty() && subject.isEmpty()
            && keywords.isEmpty() && creator.isEmpty() && producer.isEmpty()
            && language.isEmpty() && !created.isValid() && !modified.isValid();
    }
};

struct OutlineItem
{
    QString title;
    int pageIndex = -1;
    std::vector<OutlineItem> children;
};

/// A form field discovered in the source document.
struct FormField
{
    ObjectId id = 0;
    QString name;
    QString fieldType;
    QString value;
    bool readOnly = false;
    bool required = false;
    int pageIndex = -1;
};

/// An annotation discovered in the source document.
struct Annotation
{
    ObjectId id = 0;
    QString subtype;
    QString contents;
    QString author;
    int pageIndex = -1;
    Bounds bounds;
};

/// The canonical, format-independent document representation.
///
/// It is intentionally a value type: adapters produce it, engines consume it,
/// and the original file is always kept on disk as the source of truth.
struct Document
{
    ObjectId id = 0;
    QString sourcePath;
    QString displayName;
    QString format;
    QString mimeType;
    Metadata metadata;
    QVector<Page> pages;
    std::vector<OutlineItem> outline;
    QVector<FormField> formFields;
    QVector<Annotation> annotations;
    Provenance provenance = Provenance::Original;
    QString producerAdapter;

    [[nodiscard]] bool isValid() const { return !sourcePath.isEmpty() && !format.isEmpty(); }
    [[nodiscard]] int pageCount() const { return pages.size(); }

    [[nodiscard]] QString plainText() const
    {
        QString result;
        for (const Page &page : pages) {
            if (!result.isEmpty()) {
                result += QLatin1Char('\n');
            }
            result += page.plainText;
        }
        return result;
    }
};

} // namespace averunie
