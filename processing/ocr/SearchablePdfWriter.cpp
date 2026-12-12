#include "SearchablePdfWriter.h"

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLibraryInfo>
#include <QList>
#include <QPainter>
#include <QVector>

#include <algorithm>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

namespace averunie {
namespace {

// ---------------------------------------------------------------------------
// Byte-level helpers
// ---------------------------------------------------------------------------

quint16 readU16(const QByteArray &data, int offset)
{
    if (offset < 0 || offset + 2 > data.size()) {
        return 0;
    }
    return static_cast<quint16>((static_cast<quint8>(data.at(offset)) << 8)
                                | static_cast<quint8>(data.at(offset + 1)));
}

quint32 readU32(const QByteArray &data, int offset)
{
    if (offset < 0 || offset + 4 > data.size()) {
        return 0;
    }
    return (static_cast<quint32>(static_cast<quint8>(data.at(offset))) << 24)
        | (static_cast<quint32>(static_cast<quint8>(data.at(offset + 1))) << 16)
        | (static_cast<quint32>(static_cast<quint8>(data.at(offset + 2))) << 8)
        | static_cast<quint32>(static_cast<quint8>(data.at(offset + 3)));
}

QByteArray pdfNumber(double value)
{
    return QByteArray::number(value, 'f', 4);
}

/// Escapes a PDF literal string. Parentheses and backslashes are the only
/// bytes that can terminate or corrupt the string.
QByteArray pdfLiteralString(const QByteArray &bytes)
{
    QByteArray out;
    out.reserve(bytes.size() + 2);
    out.append('(');
    for (const char raw : bytes) {
        switch (raw) {
        case '(':
        case ')':
        case '\\':
            out.append('\\');
            out.append(raw);
            break;
        case '\r':
            out.append("\\r");
            break;
        case '\n':
            out.append("\\n");
            break;
        default:
            out.append(raw);
            break;
        }
    }
    out.append(')');
    return out;
}

/// Text metadata is written as PDFDocEncoding when it fits in Latin-1 and as a
/// UTF-16BE hex string with a byte order mark otherwise.
QByteArray pdfTextString(const QString &text)
{
    bool latin1 = true;
    for (const QChar ch : text) {
        if (ch.unicode() > 0xFF) {
            latin1 = false;
            break;
        }
    }
    if (latin1) {
        QByteArray bytes;
        bytes.reserve(text.size());
        for (const QChar ch : text) {
            bytes.append(static_cast<char>(ch.unicode()));
        }
        return pdfLiteralString(bytes);
    }
    QByteArray bytes;
    bytes.reserve(2 + text.size() * 2);
    bytes.append(static_cast<char>(0xFE));
    bytes.append(static_cast<char>(0xFF));
    for (const QChar ch : text) {
        bytes.append(static_cast<char>(ch.unicode() >> 8));
        bytes.append(static_cast<char>(ch.unicode() & 0xFF));
    }
    return '<' + bytes.toHex() + '>';
}

// ---------------------------------------------------------------------------
// PDF object builder
// ---------------------------------------------------------------------------

class PdfBuilder
{
public:
    PdfBuilder() { m_objects.append(QByteArray()); }

    int reserveObject()
    {
        m_objects.append(QByteArray());
        return static_cast<int>(m_objects.size()) - 1;
    }

    void setObject(int id, const QByteArray &body)
    {
        if (id > 0 && id < m_objects.size()) {
            m_objects[id] = body;
        }
    }

    int addObject(const QByteArray &body)
    {
        m_objects.append(body);
        return static_cast<int>(m_objects.size()) - 1;
    }

    int addStream(const QByteArray &dictionary, const QByteArray &data)
    {
        QByteArray body;
        body.append("<< ");
        body.append(dictionary);
        if (!dictionary.isEmpty()) {
            body.append(' ');
        }
        body.append("/Length ");
        body.append(QByteArray::number(static_cast<qlonglong>(data.size())));
        body.append(" >>\nstream\n");
        body.append(data);
        body.append("\nendstream");
        return addObject(body);
    }

    [[nodiscard]] QByteArray finish(int rootObject, int infoObject) const
    {
        QByteArray out;
        out.append("%PDF-1.7\n");
        out.append('%');
        out.append(static_cast<char>(0xE2));
        out.append(static_cast<char>(0xE3));
        out.append(static_cast<char>(0xCF));
        out.append(static_cast<char>(0xD3));
        out.append('\n');

        const int count = static_cast<int>(m_objects.size());
        QVector<qlonglong> offsets(count, 0);
        for (int i = 1; i < count; ++i) {
            offsets[i] = out.size();
            out.append(QByteArray::number(i));
            out.append(" 0 obj\n");
            out.append(m_objects.at(i));
            out.append("\nendobj\n");
        }

        const qlonglong xrefOffset = out.size();
        out.append("xref\n0 ");
        out.append(QByteArray::number(count));
        out.append('\n');
        out.append("0000000000 65535 f\r\n");
        for (int i = 1; i < count; ++i) {
            out.append(QByteArray::number(offsets.at(i)).rightJustified(10, '0'));
            out.append(" 00000 n\r\n");
        }
        out.append("trailer\n<< /Size ");
        out.append(QByteArray::number(count));
        out.append(" /Root ");
        out.append(QByteArray::number(rootObject));
        out.append(" 0 R /Info ");
        out.append(QByteArray::number(infoObject));
        out.append(" 0 R >>\nstartxref\n");
        out.append(QByteArray::number(xrefOffset));
        out.append("\n%%EOF\n");
        return out;
    }

private:
    QVector<QByteArray> m_objects;
};

// ---------------------------------------------------------------------------
// Image preparation
// ---------------------------------------------------------------------------

struct PreparedImage
{
    QByteArray data;
    int width = 0;
    int height = 0;
    QByteArray colorSpace;
};

Result<PreparedImage> prepareImage(const QImage &image, const SearchablePdfWriter::Options &options)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        return fail(ErrorCode::InvalidDocument, QStringLiteral("There is no page image to embed."));
    }
    if (image.width() > options.maxImageDimension || image.height() > options.maxImageDimension) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("The page image is too large."),
                    QStringLiteral("%1x%2 pixels exceeds the %3 pixel dimension limit.")
                        .arg(image.width())
                        .arg(image.height())
                        .arg(options.maxImageDimension));
    }
    if (static_cast<qint64>(image.width()) * image.height() > options.maxImagePixels) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("The page image is too large."),
                    QStringLiteral("%1x%2 pixels exceeds the %3 pixel budget.")
                        .arg(image.width())
                        .arg(image.height())
                        .arg(options.maxImagePixels));
    }

    QImage source = image;
    if (source.hasAlphaChannel()) {
        QImage flattened(source.size(), QImage::Format_RGB888);
        flattened.fill(Qt::white);
        QPainter painter(&flattened);
        painter.drawImage(0, 0, source);
        painter.end();
        source = flattened;
    }

    PreparedImage prepared;
    prepared.width = source.width();
    prepared.height = source.height();
    if (source.format() == QImage::Format_Grayscale8) {
        prepared.colorSpace = QByteArrayLiteral("/DeviceGray");
        prepared.data.reserve(prepared.width * prepared.height);
        for (int y = 0; y < prepared.height; ++y) {
            prepared.data.append(reinterpret_cast<const char *>(source.constScanLine(y)),
                                 prepared.width);
        }
    } else {
        source = source.convertToFormat(QImage::Format_RGB888);
        prepared.colorSpace = QByteArrayLiteral("/DeviceRGB");
        prepared.data.reserve(prepared.width * prepared.height * 3);
        for (int y = 0; y < prepared.height; ++y) {
            prepared.data.append(reinterpret_cast<const char *>(source.constScanLine(y)),
                                 prepared.width * 3);
        }
    }
    return prepared;
}

// ---------------------------------------------------------------------------
// Page geometry
// ---------------------------------------------------------------------------

struct PageSize
{
    double width = 612.0;
    double height = 792.0;
};

PageSize pageSizeFor(const QSize &pixels)
{
    constexpr double pointsPerPixel = 72.0 / 96.0;
    constexpr double maxPoints = 14400.0;
    double width = pixels.width() * pointsPerPixel;
    double height = pixels.height() * pointsPerPixel;
    const double scale = std::min(1.0, maxPoints / std::max(width, height));
    return {width * scale, height * scale};
}

QRectF clampBox(const QRectF &box)
{
    return box.normalized().intersected(QRectF(0.0, 0.0, 1.0, 1.0));
}

// ---------------------------------------------------------------------------
// WinAnsi (Base-14 Helvetica) encoding
// ---------------------------------------------------------------------------

int winAnsiCode(char32_t codePoint)
{
    if ((codePoint >= 0x20 && codePoint <= 0x7E) || (codePoint >= 0xA0 && codePoint <= 0xFF)) {
        return static_cast<int>(codePoint);
    }
    switch (codePoint) {
    case 0x20AC: return 0x80; // euro
    case 0x201A: return 0x82;
    case 0x0192: return 0x83;
    case 0x201E: return 0x84;
    case 0x2026: return 0x85;
    case 0x2020: return 0x86;
    case 0x2021: return 0x87;
    case 0x02C6: return 0x88;
    case 0x2030: return 0x89;
    case 0x0160: return 0x8A;
    case 0x2039: return 0x8B;
    case 0x0152: return 0x8C;
    case 0x017D: return 0x8E;
    case 0x2018: return 0x91;
    case 0x2019: return 0x92;
    case 0x201C: return 0x93;
    case 0x201D: return 0x94;
    case 0x2022: return 0x95;
    case 0x2013: return 0x96;
    case 0x2014: return 0x97;
    case 0x02DC: return 0x98;
    case 0x2122: return 0x99;
    case 0x0161: return 0x9A;
    case 0x203A: return 0x9B;
    case 0x0153: return 0x9C;
    case 0x017E: return 0x9E;
    case 0x0178: return 0x9F;
    default:
        return -1;
    }
}

bool encodeWinAnsi(const QString &text, QByteArray &out)
{
    out.clear();
    for (const uint codePoint : text.toUcs4()) {
        const int code = winAnsiCode(static_cast<char32_t>(codePoint));
        if (code < 0) {
            return false;
        }
        out.append(static_cast<char>(code));
    }
    return true;
}

// ---------------------------------------------------------------------------
// Optional Unicode font, read from the Qt installation
// ---------------------------------------------------------------------------

struct FontTable
{
    quint32 offset = 0;
    quint32 length = 0;
};

struct UnicodeFont
{
    QByteArray data;
    QString baseName;
    QHash<char32_t, quint16> cmap;
    QVector<quint16> advances;
    quint16 unitsPerEm = 1000;
    int ascent = 800;
    int descent = -200;
    int bounds[4] = {0, -200, 1000, 800};
    bool valid = false;

    [[nodiscard]] quint16 glyphFor(char32_t codePoint) const { return cmap.value(codePoint, 0); }
};

void parseCmapFormat4(const QByteArray &data, int base, UnicodeFont &font)
{
    const int segCount = readU16(data, base + 6) / 2;
    if (segCount <= 0) {
        return;
    }
    const int endCodes = base + 14;
    const int startCodes = endCodes + segCount * 2 + 2;
    const int deltas = startCodes + segCount * 2;
    const int rangeOffsets = deltas + segCount * 2;
    if (rangeOffsets + segCount * 2 > data.size()) {
        return;
    }
    for (int segment = 0; segment < segCount; ++segment) {
        const quint16 end = readU16(data, endCodes + segment * 2);
        const quint16 start = readU16(data, startCodes + segment * 2);
        const quint16 delta = readU16(data, deltas + segment * 2);
        const quint16 rangeOffset = readU16(data, rangeOffsets + segment * 2);
        if (start == 0xFFFF || start > end) {
            continue;
        }
        for (quint32 c = start; c <= end; ++c) {
            quint16 glyph = 0;
            if (rangeOffset == 0) {
                glyph = static_cast<quint16>(c + delta);
            } else {
                const int glyphOffset =
                    rangeOffsets + segment * 2 + rangeOffset + static_cast<int>(c - start) * 2;
                glyph = readU16(data, glyphOffset);
                if (glyph != 0) {
                    glyph = static_cast<quint16>(glyph + delta);
                }
            }
            if (glyph != 0) {
                font.cmap.insert(static_cast<char32_t>(c), glyph);
            }
        }
    }
}

void parseCmapFormat12(const QByteArray &data, int base, UnicodeFont &font)
{
    const quint32 groupCount = readU32(data, base + 12);
    for (quint32 group = 0; group < groupCount; ++group) {
        const int position = base + 16 + static_cast<int>(group) * 12;
        const quint32 start = readU32(data, position);
        const quint32 end = readU32(data, position + 4);
        const quint32 startGlyph = readU32(data, position + 8);
        if (end < start || end - start > 0xFFFF) {
            continue;
        }
        for (quint32 c = start; c <= end; ++c) {
            font.cmap.insert(static_cast<char32_t>(c),
                             static_cast<quint16>(startGlyph + (c - start)));
        }
    }
}

QString sanitizeFontName(const QString &name)
{
    QString out;
    for (const QChar ch : name) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_')) {
            out.append(ch);
        }
    }
    return out.isEmpty() ? QStringLiteral("AverunieUnicode") : out;
}

UnicodeFont loadUnicodeFont(const QString &path)
{
    UnicodeFont font;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return font;
    }
    font.data = file.readAll();
    if (font.data.size() < 12) {
        return font;
    }
    const quint32 version = readU32(font.data, 0);
    if (version != 0x00010000 && version != 0x74727565) {
        return font;
    }

    QHash<QByteArray, FontTable> tables;
    const int tableCount = readU16(font.data, 4);
    for (int i = 0; i < tableCount; ++i) {
        const int record = 12 + i * 16;
        if (record + 16 > font.data.size()) {
            break;
        }
        const QByteArray tag = font.data.mid(record, 4);
        FontTable table;
        table.offset = readU32(font.data, record + 8);
        table.length = readU32(font.data, record + 12);
        if (static_cast<qlonglong>(table.offset) + table.length > font.data.size()) {
            continue;
        }
        tables.insert(tag, table);
    }
    const auto tableFor = [&tables](const char *tag) {
        return tables.value(QByteArray(tag));
    };

    const FontTable head = tableFor("head");
    const FontTable hhea = tableFor("hhea");
    const FontTable maxp = tableFor("maxp");
    const FontTable hmtx = tableFor("hmtx");
    const FontTable cmap = tableFor("cmap");
    if (head.offset == 0 || hhea.offset == 0 || maxp.offset == 0 || cmap.offset == 0) {
        return font;
    }

    font.unitsPerEm = readU16(font.data, static_cast<int>(head.offset) + 18);
    if (font.unitsPerEm == 0) {
        return font;
    }
    font.bounds[0] = static_cast<qint16>(readU16(font.data, static_cast<int>(head.offset) + 36));
    font.bounds[1] = static_cast<qint16>(readU16(font.data, static_cast<int>(head.offset) + 38));
    font.bounds[2] = static_cast<qint16>(readU16(font.data, static_cast<int>(head.offset) + 40));
    font.bounds[3] = static_cast<qint16>(readU16(font.data, static_cast<int>(head.offset) + 42));
    font.ascent = static_cast<qint16>(readU16(font.data, static_cast<int>(hhea.offset) + 4));
    font.descent = static_cast<qint16>(readU16(font.data, static_cast<int>(hhea.offset) + 6));
    const int metricCount = readU16(font.data, static_cast<int>(hhea.offset) + 34);
    const int glyphCount = readU16(font.data, static_cast<int>(maxp.offset) + 4);
    font.advances.resize(glyphCount);
    quint16 lastAdvance = 0;
    for (int glyph = 0; glyph < glyphCount; ++glyph) {
        if (glyph < metricCount && hmtx.offset != 0) {
            lastAdvance = readU16(font.data, static_cast<int>(hmtx.offset) + glyph * 4);
        }
        font.advances[glyph] = lastAdvance;
    }

    const int subtableCount = readU16(font.data, static_cast<int>(cmap.offset) + 2);
    int bestOffset = 0;
    int bestScore = -1;
    for (int i = 0; i < subtableCount; ++i) {
        const int record = static_cast<int>(cmap.offset) + 4 + i * 8;
        const quint16 platform = readU16(font.data, record);
        const quint16 encoding = readU16(font.data, record + 2);
        const quint32 subtable = readU32(font.data, record + 4);
        if (subtable >= cmap.length) {
            continue;
        }
        const int base = static_cast<int>(cmap.offset + subtable);
        const int format = readU16(font.data, base);
        int score = -1;
        if (format == 12) {
            score = 4;
        } else if (format == 4) {
            score = 3;
        } else {
            continue;
        }
        if (platform == 3 && encoding == 10) {
            score += 2;
        } else if (platform == 3 && encoding == 1) {
            score += 1;
        } else if (platform != 0) {
            score -= 1;
        }
        if (score > bestScore) {
            bestScore = score;
            bestOffset = base;
        }
    }
    if (bestOffset == 0) {
        return font;
    }
    const int format = readU16(font.data, bestOffset);
    if (format == 12) {
        parseCmapFormat12(font.data, bestOffset, font);
    } else if (format == 4) {
        parseCmapFormat4(font.data, bestOffset, font);
    }
    if (font.cmap.isEmpty()) {
        return font;
    }

    font.baseName = sanitizeFontName(QFileInfo(path).completeBaseName());
    font.valid = true;
    return font;
}

/// Only fonts that Qt itself installed are considered. Icon fonts and system
/// fonts are deliberately excluded so glyphs are never invented.
QString findUnicodeFont()
{
    const QStringList directories = {
        QLibraryInfo::path(QLibraryInfo::DataPath) + QStringLiteral("/fonts"),
        QLibraryInfo::path(QLibraryInfo::LibrariesPath) + QStringLiteral("/fonts")
    };
    const QStringList candidates = {
        QStringLiteral("NotoSans-Regular.ttf"),
        QStringLiteral("NotoSansCJK-Regular.ttf"),
        QStringLiteral("DejaVuSans.ttf"),
        QStringLiteral("FreeSans.ttf")
    };
    for (const QString &directory : directories) {
        for (const QString &candidate : candidates) {
            const QString path = directory + QLatin1Char('/') + candidate;
            if (QFileInfo::exists(path)) {
                return path;
            }
        }
    }
    return {};
}

bool encodeIdentityH(const UnicodeFont &font,
                     const QString &text,
                     QByteArray &out,
                     QHash<quint16, char32_t> &usedGlyphs)
{
    out.clear();
    for (const uint codePoint : text.toUcs4()) {
        const quint16 glyph = font.glyphFor(static_cast<char32_t>(codePoint));
        if (glyph == 0) {
            return false;
        }
        out.append(QByteArray::number(glyph, 16).rightJustified(4, '0'));
        usedGlyphs.insert(glyph, static_cast<char32_t>(codePoint));
    }
    return true;
}

QByteArray buildToUnicodeCMap(const QHash<quint16, char32_t> &usedGlyphs)
{
    QByteArray out;
    out.append("/CIDInit /ProcSet findresource begin\n"
               "12 dict begin\n"
               "begincmap\n"
               "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
               "/CMapName /Adobe-Identity-UCS def\n"
               "/CMapType 2 def\n"
               "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n");

    QList<quint16> glyphs = usedGlyphs.keys();
    std::sort(glyphs.begin(), glyphs.end());
    for (int i = 0; i < glyphs.size(); i += 100) {
        const int end = std::min(i + 100, static_cast<int>(glyphs.size()));
        out.append(QByteArray::number(end - i));
        out.append(" beginbfchar\n");
        for (int j = i; j < end; ++j) {
            const quint16 glyph = glyphs.at(j);
            const char32_t codePoint = usedGlyphs.value(glyph);
            out.append('<');
            out.append(QByteArray::number(glyph, 16).rightJustified(4, '0'));
            out.append("> <");
            if (codePoint <= 0xFFFF) {
                out.append(QByteArray::number(static_cast<quint32>(codePoint), 16)
                               .rightJustified(4, '0'));
            } else {
                const quint32 value = static_cast<quint32>(codePoint) - 0x10000;
                const quint16 high = static_cast<quint16>(0xD800 + (value >> 10));
                const quint16 low = static_cast<quint16>(0xDC00 + (value & 0x3FF));
                out.append(QByteArray::number(high, 16).rightJustified(4, '0'));
                out.append(QByteArray::number(low, 16).rightJustified(4, '0'));
            }
            out.append(">\n");
        }
        out.append("endbfchar\n");
    }
    out.append("endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n");
    return out;
}

int addEmbeddedFont(PdfBuilder &pdf,
                    const UnicodeFont &font,
                    const QHash<quint16, char32_t> &usedGlyphs)
{
    const double scale = 1000.0 / font.unitsPerEm;
    const int xMin = static_cast<int>(font.bounds[0] * scale);
    const int yMin = static_cast<int>(font.bounds[1] * scale);
    const int xMax = static_cast<int>(font.bounds[2] * scale);
    const int yMax = static_cast<int>(font.bounds[3] * scale);
    const int ascent = static_cast<int>(font.ascent * scale);
    const int descent = static_cast<int>(font.descent * scale);
    const QByteArray name = font.baseName.toLatin1();

    const int fileObject =
        pdf.addStream("/Length1 " + QByteArray::number(static_cast<qlonglong>(font.data.size())),
                      font.data);
    const int descriptorObject = pdf.addObject(
        "<< /Type /FontDescriptor /FontName /" + name
        + " /Flags 32 /FontBBox [" + QByteArray::number(xMin) + ' ' + QByteArray::number(yMin)
        + ' ' + QByteArray::number(xMax) + ' ' + QByteArray::number(yMax)
        + "] /ItalicAngle 0 /Ascent " + QByteArray::number(ascent)
        + " /Descent " + QByteArray::number(descent)
        + " /CapHeight " + QByteArray::number(ascent)
        + " /StemV 80 /FontFile2 " + QByteArray::number(fileObject) + " 0 R >>");
    const int cidFontObject = pdf.addObject(
        "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /" + name
        + " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >>"
        + " /FontDescriptor " + QByteArray::number(descriptorObject) + " 0 R"
        + " /CIDToGIDMap /Identity /DW 1000 >>");
    const int toUnicodeObject = pdf.addStream(QByteArray(), buildToUnicodeCMap(usedGlyphs));
    return pdf.addObject(
        "<< /Type /Font /Subtype /Type0 /BaseFont /" + name
        + " /Encoding /Identity-H /DescendantFonts [" + QByteArray::number(cidFontObject)
        + " 0 R] /ToUnicode " + QByteArray::number(toUnicodeObject) + " 0 R >>");
}

// ---------------------------------------------------------------------------
// Invisible text layer
// ---------------------------------------------------------------------------

QByteArray buildTextLayer(const OcrPageResult &ocr,
                          const PageSize &page,
                          bool hasUnicodeFont,
                          const UnicodeFont &font,
                          double minimumFontSize,
                          int &placed,
                          int &unmapped,
                          QHash<quint16, char32_t> &usedGlyphs,
                          QStringList &samples,
                          QStringList &unmappedSamples)
{
    QByteArray content;
    content.append("q\n");
    content.append(pdfNumber(page.width));
    content.append(" 0 0 ");
    content.append(pdfNumber(page.height));
    content.append(" 0 0 cm\n/Im0 Do\nQ\n");

    for (const OcrWord &word : ocr.words) {
        const QString text = word.text.trimmed();
        if (text.isEmpty()) {
            continue;
        }
        const QRectF box = clampBox(word.boundingBox);
        if (box.width() <= 0.0 || box.height() <= 0.0) {
            continue;
        }
        const double x = box.left() * page.width;
        const double y = page.height - box.bottom() * page.height;
        const double fontSize =
            std::clamp(box.height() * page.height, minimumFontSize, 200.0);

        QByteArray encoded;
        QByteArray fontName;
        if (encodeWinAnsi(text, encoded)) {
            fontName = QByteArrayLiteral("/F1");
        } else if (hasUnicodeFont && encodeIdentityH(font, text, encoded, usedGlyphs)) {
            fontName = QByteArrayLiteral("/F2");
        } else {
            ++unmapped;
            if (unmappedSamples.size() < 5 && !unmappedSamples.contains(text)) {
                unmappedSamples.append(text);
            }
            continue;
        }

        ++placed;
        if (fontName == QByteArrayLiteral("/F1") && text.size() >= 3 && samples.size() < 5) {
            samples.append(text);
        }

        content.append("BT\n");
        content.append(fontName);
        content.append(' ');
        content.append(pdfNumber(fontSize));
        content.append(" Tf\n3 Tr\n1 0 0 1 ");
        content.append(pdfNumber(x));
        content.append(' ');
        content.append(pdfNumber(y));
        content.append(" Tm\n");
        if (fontName == QByteArrayLiteral("/F1")) {
            content.append(pdfLiteralString(encoded));
        } else {
            content.append('<');
            content.append(encoded);
            content.append('>');
        }
        content.append(" Tj\nET\n");
    }
    return content;
}

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

void validateOutput(SearchablePdfResult &result,
                    const QVector<QStringList> &pageSamples,
                    int expectedPageCount)
{
#ifdef AVERUNIE_HAVE_QT_PDF
    result.validation.performed = true;
    QPdfDocument document;
    if (document.load(result.path) != QPdfDocument::Error::None) {
        result.warnings.append({SearchablePdfWarningCode::ValidationFailed,
                                QStringLiteral("The generated PDF could not be reopened."),
                                QString()});
        return;
    }
    result.validation.opened = true;
    result.validation.actualPageCount = document.pageCount();
    result.validation.pageCountMatches = document.pageCount() == expectedPageCount;

    bool allFound = true;
    const int pagesToCheck = std::min(document.pageCount(), expectedPageCount);
    for (int page = 0; page < pagesToCheck; ++page) {
        const QString extracted = document.getAllText(page).text();
        for (const QString &sample : pageSamples.value(page)) {
            if (!extracted.contains(sample)) {
                allFound = false;
                result.validation.missingSamples.append(sample);
            }
        }
    }
    result.validation.textExtractionMatches = allFound;
#else
    Q_UNUSED(pageSamples);
    Q_UNUSED(expectedPageCount);
    result.warnings.append({SearchablePdfWarningCode::ValidationSkipped,
                            QStringLiteral("Qt PDF is not available, so the generated file was not reopened."),
                            QString()});
#endif
}

} // namespace

Result<SearchablePdfResult> SearchablePdfWriter::write(const QString &outputPath,
                                                       const QVector<PageInput> &pages,
                                                       const Options &options)
{
    if (outputPath.trimmed().isEmpty()) {
        return fail(ErrorCode::General, QStringLiteral("No output path was given for the searchable PDF."));
    }
    if (pages.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("There is no page to write."),
                    QStringLiteral("The searchable PDF export needs at least one page."));
    }
    if (pages.size() > options.maxPages) {
        return fail(ErrorCode::ResourceLimit,
                    QStringLiteral("The document has too many pages."),
                    QStringLiteral("%1 pages exceeds the %2 page limit.")
                        .arg(pages.size())
                        .arg(options.maxPages));
    }

    const QString fontPath = findUnicodeFont();
    const UnicodeFont unicodeFont = fontPath.isEmpty() ? UnicodeFont() : loadUnicodeFont(fontPath);
    const bool hasUnicodeFont = unicodeFont.valid;

    struct PreparedPage
    {
        PreparedImage image;
        PageSize page;
        QByteArray content;
        QStringList samples;
    };

    SearchablePdfResult result;
    result.path = outputPath;
    result.pageCount = pages.size();

    QVector<PreparedPage> preparedPages;
    preparedPages.reserve(pages.size());
    QHash<quint16, char32_t> usedGlyphs;
    QStringList unmappedSamples;
    qint64 totalPixels = 0;
    qint64 totalBytes = 0;

    for (const PageInput &input : pages) {
        const Result<PreparedImage> prepared = prepareImage(input.image, options);
        if (!prepared) {
            return std::unexpected(prepared.error());
        }
        const QSize pixelSize(prepared->width, prepared->height);
        totalPixels += static_cast<qint64>(pixelSize.width()) * pixelSize.height();
        if (totalPixels > options.maxTotalPixels) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("The document images are too large."),
                        QStringLiteral("The pages exceed the %1 total pixel budget.")
                            .arg(options.maxTotalPixels));
        }
        totalBytes += prepared->data.size();
        if (totalBytes > options.maxTotalBytes) {
            return fail(ErrorCode::ResourceLimit,
                        QStringLiteral("The document images are too large."),
                        QStringLiteral("The pages exceed the %1 total byte budget.")
                            .arg(options.maxTotalBytes));
        }

        PreparedPage page;
        page.image = std::move(*prepared);
        page.page = pageSizeFor(pixelSize);
        page.content = buildTextLayer(input.ocr, page.page, hasUnicodeFont, unicodeFont,
                                      options.minimumFontSize, result.placedWords,
                                      result.unmappedWords, usedGlyphs, page.samples,
                                      unmappedSamples);
        preparedPages.append(std::move(page));
    }

    if (result.unmappedWords > 0) {
        const QString example = unmappedSamples.join(QStringLiteral(", "));
        if (!hasUnicodeFont) {
            result.warnings.append(
                {SearchablePdfWarningCode::UnicodeFontUnavailable,
                 QStringLiteral("Some recognized text could not be placed because no Unicode font is available."),
                 QStringLiteral("%1 word(s) were skipped, for example: %2")
                     .arg(result.unmappedWords)
                     .arg(example)});
        } else {
            result.warnings.append(
                {SearchablePdfWarningCode::UnmappedText,
                 QStringLiteral("Some recognized text could not be placed because the embedded font has no glyph for it."),
                 QStringLiteral("%1 word(s) were skipped, for example: %2")
                     .arg(result.unmappedWords)
                     .arg(example)});
        }
    }

    PdfBuilder pdf;
    const int catalogObject = pdf.reserveObject();
    const int pagesObject = pdf.reserveObject();
    const int infoObject = pdf.reserveObject();
    const int helveticaObject = pdf.addObject(
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");

    // The Unicode font is shared by every page, so it is embedded once for the
    // whole document.
    int unicodeFontObject = 0;
    if (hasUnicodeFont && !usedGlyphs.isEmpty()) {
        unicodeFontObject = addEmbeddedFont(pdf, unicodeFont, usedGlyphs);
    }

    QVector<int> pageObjects;
    pageObjects.reserve(preparedPages.size());
    for (const PreparedPage &page : preparedPages) {
        const int imageObject = pdf.addStream(
            "/Type /XObject /Subtype /Image /Width " + QByteArray::number(page.image.width)
                + " /Height " + QByteArray::number(page.image.height) + " /ColorSpace "
                + page.image.colorSpace + " /BitsPerComponent 8",
            page.image.data);
        const int contentObject = pdf.addStream(QByteArray(), page.content);

        QByteArray resources = "<< /XObject << /Im0 " + QByteArray::number(imageObject)
            + " 0 R >> /Font << /F1 " + QByteArray::number(helveticaObject) + " 0 R";
        if (unicodeFontObject > 0) {
            resources.append(" /F2 ");
            resources.append(QByteArray::number(unicodeFontObject));
            resources.append(" 0 R");
        }
        resources.append(" >> >>");

        const int pageObject = pdf.addObject(
            "<< /Type /Page /Parent " + QByteArray::number(pagesObject)
                + " 0 R /MediaBox [0 0 " + pdfNumber(page.page.width) + ' '
                + pdfNumber(page.page.height) + "] /Resources " + resources + " /Contents "
                + QByteArray::number(contentObject) + " 0 R >>");
        pageObjects.append(pageObject);
    }

    QByteArray kids;
    for (int i = 0; i < pageObjects.size(); ++i) {
        if (i > 0) {
            kids.append(' ');
        }
        kids.append(QByteArray::number(pageObjects.at(i)));
        kids.append(" 0 R");
    }
    pdf.setObject(pagesObject,
                  "<< /Type /Pages /Kids [" + kids + "] /Count "
                      + QByteArray::number(pageObjects.size()) + " >>");
    pdf.setObject(catalogObject,
                  "<< /Type /Catalog /Pages " + QByteArray::number(pagesObject) + " 0 R >>");

    QByteArray info = "<< /Creator ";
    info.append(pdfTextString(options.creator));
    info.append(" /Producer ");
    info.append(pdfTextString(options.producer));
    if (!options.title.isEmpty()) {
        info.append(" /Title ");
        info.append(pdfTextString(options.title));
    }
    info.append(" >>");
    pdf.setObject(infoObject, info);

    const QByteArray bytes = pdf.finish(catalogObject, infoObject);
    QFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(ErrorCode::PermissionDenied,
                    QStringLiteral("The searchable PDF could not be written."),
                    file.errorString());
    }
    const qint64 written = file.write(bytes);
    file.close();
    if (written != bytes.size()) {
        return fail(ErrorCode::General,
                    QStringLiteral("The searchable PDF was only partially written."),
                    outputPath);
    }

    QVector<QStringList> pageSamples;
    pageSamples.reserve(preparedPages.size());
    for (const PreparedPage &page : preparedPages) {
        pageSamples.append(page.samples);
    }
    validateOutput(result, pageSamples, preparedPages.size());
    return result;
}

Result<SearchablePdfResult> SearchablePdfWriter::write(const QString &outputPath,
                                                       const QImage &pageImage,
                                                       const OcrPageResult &ocrPage,
                                                       const Options &options)
{
    return write(outputPath, QVector<PageInput>{PageInput{pageImage, ocrPage}}, options);
}

Result<SearchablePdfResult> SearchablePdfWriter::write(const QString &outputPath,
                                                       const QVector<PageInput> &pages)
{
    return write(outputPath, pages, Options{});
}

Result<SearchablePdfResult> SearchablePdfWriter::write(const QString &outputPath,
                                                       const QImage &pageImage,
                                                       const OcrPageResult &ocrPage)
{
    return write(outputPath, pageImage, ocrPage, Options{});
}

} // namespace averunie
