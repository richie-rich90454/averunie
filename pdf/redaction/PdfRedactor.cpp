#include "PdfRedactor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/validation/PdfValidator.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
#include <qpdf/Pl_Buffer.hh>
#include <qpdf/Pl_Discard.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAcroFormDocumentHelper.hh>
#include <qpdf/QPDFAnnotationObjectHelper.hh>
#include <qpdf/QPDFFormFieldObjectHelper.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFOutlineDocumentHelper.hh>
#include <qpdf/QPDFOutlineObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFTokenizer.hh>
#include <qpdf/QPDFWriter.hh>
#endif

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfSelection>
#endif

namespace averunie {
namespace {

#ifdef AVERUNIE_HAVE_QPDF

// ---------------------------------------------------------------- geometry

struct Matrix
{
    double a = 1.0;
    double b = 0.0;
    double c = 0.0;
    double d = 1.0;
    double e = 0.0;
    double f = 0.0;
};

Matrix multiply(const Matrix &m, const Matrix &n)
{
    return Matrix{
        m.a * n.a + m.b * n.c,
        m.a * n.b + m.b * n.d,
        m.c * n.a + m.d * n.c,
        m.c * n.b + m.d * n.d,
        m.e * n.a + m.f * n.c + n.e,
        m.e * n.b + m.f * n.d + n.f};
}

QPointF transformPoint(const Matrix &m, const QPointF &point)
{
    return QPointF(m.a * point.x() + m.c * point.y() + m.e,
                   m.b * point.x() + m.d * point.y() + m.f);
}

QRectF transformRect(const Matrix &m, const QRectF &rect)
{
    const QPointF corners[4] = {
        transformPoint(m, rect.topLeft()),
        transformPoint(m, rect.topRight()),
        transformPoint(m, rect.bottomLeft()),
        transformPoint(m, rect.bottomRight())};
    double minX = corners[0].x();
    double maxX = corners[0].x();
    double minY = corners[0].y();
    double maxY = corners[0].y();
    for (int index = 1; index < 4; ++index) {
        minX = std::min(minX, corners[index].x());
        maxX = std::max(maxX, corners[index].x());
        minY = std::min(minY, corners[index].y());
        maxY = std::max(maxY, corners[index].y());
    }
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

Matrix translateMatrix(double x, double y)
{
    Matrix matrix;
    matrix.e = x;
    matrix.f = y;
    return matrix;
}

Matrix matrixFromArray(const QPDFObjectHandle &array)
{
    Matrix matrix;
    if (!array.isArray() || array.getArrayNItems() != 6) {
        return matrix;
    }
    matrix.a = array.getArrayItem(0).getNumericValue();
    matrix.b = array.getArrayItem(1).getNumericValue();
    matrix.c = array.getArrayItem(2).getNumericValue();
    matrix.d = array.getArrayItem(3).getNumericValue();
    matrix.e = array.getArrayItem(4).getNumericValue();
    matrix.f = array.getArrayItem(5).getNumericValue();
    return matrix;
}

QRectF rectangleFromArray(const QPDFObjectHandle &array)
{
    if (!array.isArray() || array.getArrayNItems() != 4) {
        return {};
    }
    for (int index = 0; index < 4; ++index) {
        if (!array.getArrayItem(index).isNumber()) {
            return {};
        }
    }
    const double x1 = array.getArrayItem(0).getNumericValue();
    const double y1 = array.getArrayItem(1).getNumericValue();
    const double x2 = array.getArrayItem(2).getNumericValue();
    const double y2 = array.getArrayItem(3).getNumericValue();
    return QRectF(QPointF(x1, y1), QPointF(x2, y2)).normalized();
}

QRectF pageCropBox(QPDFPageObjectHelper page)
{
    QPDFObjectHandle box = page.getCropBox();
    if (!box.isArray() || box.getArrayNItems() != 4) {
        box = page.getMediaBox();
    }
    return rectangleFromArray(box);
}

int pageRotation(QPDFPageObjectHelper page)
{
    const QPDFObjectHandle rotate = page.getObjectHandle().getKey("/Rotate");
    int degrees = rotate.isInteger() ? rotate.getIntValueAsInt() : 0;
    degrees = ((degrees % 360) + 360) % 360;
    // Round to the nearest quarter turn; anything else is treated as upright.
    return ((degrees + 45) / 90 * 90) % 360;
}

/// Convert a normalized, top-left rectangle on the displayed page into PDF
/// user space coordinates of the (unrotated) CropBox.
QRectF regionToUserSpace(const QRectF &normalized, const QRectF &crop, int rotate)
{
    const double width = crop.width();
    const double height = crop.height();
    const bool quarterTurn = rotate == 90 || rotate == 270;
    const double displayWidth = quarterTurn ? height : width;
    const double displayHeight = quarterTurn ? width : height;

    const QRectF rect = normalized.normalized();
    const double dx1 = rect.left() * displayWidth;
    const double dx2 = rect.right() * displayWidth;
    const double dy1 = rect.top() * displayHeight;
    const double dy2 = rect.bottom() * displayHeight;

    auto toUserOffset = [&](double dx, double dy) -> QPointF {
        switch (rotate) {
        case 90:
            return QPointF(dy, dx);
        case 180:
            return QPointF(width - dx, dy);
        case 270:
            return QPointF(width - dy, height - dx);
        case 0:
        default:
            return QPointF(dx, height - dy);
        }
    };

    const QPointF first = toUserOffset(dx1, dy1);
    const QPointF second = toUserOffset(dx2, dy2);
    return QRectF(first, second).normalized().translated(crop.left(), crop.top());
}

QVector<QRectF> regionsForPage(
    const QVector<RedactionRegion> &regions, int pageIndex, const QRectF &crop, int rotate)
{
    QVector<QRectF> result;
    for (const RedactionRegion &region : regions) {
        if (region.page == pageIndex) {
            result.append(regionToUserSpace(region.rect, crop, rotate));
        }
    }
    return result;
}

bool regionContainsPoint(const QVector<QRectF> &regions, const QPointF &point)
{
    for (const QRectF &region : regions) {
        if (region.contains(point)) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- text model

struct FontMetrics
{
    bool twoByte = false;
    bool type3 = false;
    int firstChar = 0;
    double defaultWidth = 500.0; // per mille
    QHash<int, double> widths;

    [[nodiscard]] double widthFor(int code) const
    {
        return widths.value(code, defaultWidth);
    }
};

FontMetrics loadFontMetrics(const QPDFObjectHandle &resources, const QString &name)
{
    FontMetrics metrics;
    if (!resources.isDictionary()) {
        return metrics;
    }
    const QPDFObjectHandle fonts = resources.getKey("/Font");
    if (!fonts.isDictionary()) {
        return metrics;
    }
    const QPDFObjectHandle font = fonts.getKey(name.toStdString());
    if (!font.isDictionary()) {
        return metrics;
    }

    const std::string subtype = font.getKey("/Subtype").getName();
    if (subtype == "/Type0") {
        metrics.twoByte = true;
        metrics.defaultWidth = 1000.0;
        const QPDFObjectHandle descendants = font.getKey("/DescendantFonts");
        QPDFObjectHandle descendant;
        if (descendants.isArray() && descendants.getArrayNItems() > 0) {
            descendant = descendants.getArrayItem(0);
        }
        if (descendant.isDictionary()) {
            const QPDFObjectHandle dw = descendant.getKey("/DW");
            if (dw.isNumber()) {
                metrics.defaultWidth = dw.getNumericValue();
            }
            const QPDFObjectHandle widths = descendant.getKey("/W");
            if (widths.isArray()) {
                const int count = widths.getArrayNItems();
                for (int index = 0; index < count;) {
                    const QPDFObjectHandle first = widths.getArrayItem(index);
                    if (!first.isInteger() || index + 1 >= count) {
                        break;
                    }
                    const int firstCode = first.getIntValueAsInt();
                    const QPDFObjectHandle second = widths.getArrayItem(index + 1);
                    if (second.isArray()) {
                        for (int offset = 0; offset < second.getArrayNItems(); ++offset) {
                            const QPDFObjectHandle value = second.getArrayItem(offset);
                            if (value.isNumber()) {
                                metrics.widths.insert(firstCode + offset, value.getNumericValue());
                            }
                        }
                        index += 2;
                    } else if (second.isInteger() && index + 2 < count) {
                        const QPDFObjectHandle value = widths.getArrayItem(index + 2);
                        if (!value.isNumber()) {
                            break;
                        }
                        const int lastCode = second.getIntValueAsInt();
                        for (int code = firstCode; code <= lastCode && code - firstCode < 65536; ++code) {
                            metrics.widths.insert(code, value.getNumericValue());
                        }
                        index += 3;
                    } else {
                        break;
                    }
                }
            }
        }
        return metrics;
    }

    metrics.type3 = subtype == "/Type3";
    const QPDFObjectHandle firstChar = font.getKey("/FirstChar");
    if (firstChar.isInteger()) {
        metrics.firstChar = firstChar.getIntValueAsInt();
    }
    const QPDFObjectHandle widths = font.getKey("/Widths");
    if (widths.isArray()) {
        for (int index = 0; index < widths.getArrayNItems(); ++index) {
            const QPDFObjectHandle value = widths.getArrayItem(index);
            if (value.isNumber()) {
                metrics.widths.insert(metrics.firstChar + index, value.getNumericValue());
            }
        }
    }
    const QPDFObjectHandle descriptor = font.getKey("/FontDescriptor");
    if (descriptor.isDictionary()) {
        const QPDFObjectHandle missing = descriptor.getKey("/MissingWidth");
        if (missing.isNumber()) {
            metrics.defaultWidth = missing.getNumericValue();
        } else if (widths.isArray()) {
            metrics.defaultWidth = 0.0;
        }
    }
    if (!widths.isArray()) {
        // No usable metrics: be deliberately wide rather than leaving a gap.
        metrics.defaultWidth = 1000.0;
    }
    return metrics;
}

// ---------------------------------------------------------------- contexts

struct FormInvocation
{
    QPDFObjectHandle form;
    QPDFObjectHandle resources;
    Matrix ctm;
    int depth = 0;
};

struct RedactionContext
{
    QPDF *pdf = nullptr;
    RedactionReport *report = nullptr;
    bool modify = true;
    QString collectedText;
    QStringList removedLines;
    bool foundRemaining = false;
    QSet<int> hitRegions;
    std::vector<FormInvocation> pendingForms;
};

// ---------------------------------------------------------------- filter

class ContentFilter: public QPDFObjectHandle::TokenFilter
{
public:
    ContentFilter(
        RedactionContext &context,
        QVector<QRectF> regions,
        QPDFObjectHandle resources,
        Matrix ctm,
        bool modify,
        int depth) :
        m_context(context),
        m_regions(std::move(regions)),
        m_resources(std::move(resources)),
        m_ctm(ctm),
        m_modify(modify),
        m_depth(depth)
    {
    }

    void handleToken(const QPDFTokenizer::Token &token) override
    {
        const auto type = token.getType();
        if (type == QPDFTokenizer::tt_space || type == QPDFTokenizer::tt_comment) {
            // Whitespace is re-inserted after every emitted token. Buffered
            // operations would otherwise lose their separators.
            return;
        }
        if (type == QPDFTokenizer::tt_inline_image) {
            handleInlineImage(token);
            return;
        }
        if (type == QPDFTokenizer::tt_word) {
            handleOperator(token);
            m_operands.clear();
            return;
        }
        m_operands.push_back(token);
    }

    void handleEOF() override
    {
        flushLine();
        emitRaw("\n");
    }

private:
    struct LineEntry
    {
        bool show = false;
        std::vector<QPDFTokenizer::Token> tokens;
        double advance = 0.0;
        bool intersects = false;
        QString text;
    };

    // --- output helpers

    void output(const QPDFTokenizer::Token &token)
    {
        if (m_modify) {
            writeToken(token);
            write(" ");
        }
    }

    void emitTokens(const std::vector<QPDFTokenizer::Token> &tokens)
    {
        for (const QPDFTokenizer::Token &token : tokens) {
            output(token);
        }
    }

    void emitRaw(const std::string &text)
    {
        if (m_modify) {
            write(text);
        }
    }

    void emitOperator(const char *value)
    {
        output(QPDFTokenizer::Token(QPDFTokenizer::tt_word, value));
    }

    void emitNumber(double value)
    {
        output(QPDFTokenizer::Token(
            QPDFTokenizer::tt_real, QString::number(value, 'g', 10).toStdString()));
    }

    void emitOperandsAndOperator(const QPDFTokenizer::Token &op)
    {
        emitTokens(m_operands);
        output(op);
    }

    // --- region bookkeeping

    bool intersects(const QRectF &box) const
    {
        for (const QRectF &region : m_regions) {
            if (region.intersects(box)) {
                return true;
            }
        }
        return false;
    }

    void markRegions(const QRectF &box)
    {
        for (int index = 0; index < m_regions.size(); ++index) {
            if (m_regions.at(index).intersects(box)) {
                m_context.hitRegions.insert(index);
            }
        }
    }

    // --- text state

    void resetTextState()
    {
        m_textMatrix = Matrix{};
        m_lineMatrix = Matrix{};
        m_fontName.clear();
        m_fontMetrics = FontMetrics{};
        m_fontSize = 0.0;
        m_charSpacing = 0.0;
        m_wordSpacing = 0.0;
        m_horizontalScale = 100.0;
        m_leading = 0.0;
        m_rise = 0.0;
    }

    void appendRawEntry(const QPDFTokenizer::Token &op)
    {
        LineEntry entry;
        entry.show = false;
        entry.tokens = m_operands;
        entry.tokens.push_back(op);
        m_line.push_back(std::move(entry));
    }

    void appendShowEntry(
        const QPDFTokenizer::Token &op, double advance, bool hit, const QString &text)
    {
        LineEntry entry;
        entry.show = true;
        entry.tokens = m_operands;
        entry.tokens.push_back(op);
        entry.advance = advance;
        entry.intersects = hit;
        entry.text = text;
        m_line.push_back(std::move(entry));
        if (hit) {
            m_context.foundRemaining = m_context.foundRemaining || !m_modify;
        }
    }

    void writeAdvance(double advance)
    {
        if (std::abs(advance) < 1e-6 || m_fontSize == 0.0 || m_horizontalScale == 0.0) {
            return;
        }
        const double scale = m_horizontalScale / 100.0;
        const double number = -advance * 1000.0 / (m_fontSize * scale);
        emitRaw(" [" + QString::number(number, 'g', 10).toStdString() + "] TJ ");
    }

    void flushLine()
    {
        bool drop = false;
        for (const LineEntry &entry : m_line) {
            if (entry.show && entry.intersects) {
                drop = true;
                break;
            }
        }
        for (const LineEntry &entry : m_line) {
            if (!entry.show || !drop) {
                emitTokens(entry.tokens);
                continue;
            }
            if (m_modify) {
                ++m_context.report->textOperatorsRemoved;
                m_context.report->textBytesRemoved += entry.text.size();
                m_context.removedLines.append(entry.text);
            }
            writeAdvance(entry.advance);
        }
        m_line.clear();
    }

    // --- widths and advances

    void addStringAdvance(
        const std::string &bytes, double &advance, QString &text) const
    {
        const double scale = m_horizontalScale / 100.0;
        if (m_fontMetrics.twoByte) {
            std::size_t index = 0;
            while (index < bytes.size()) {
                int code = 0;
                if (index + 1 < bytes.size()) {
                    code = (static_cast<unsigned char>(bytes[index]) << 8)
                        | static_cast<unsigned char>(bytes[index + 1]);
                    index += 2;
                } else {
                    code = static_cast<unsigned char>(bytes[index]);
                    index += 1;
                }
                const double width = m_fontMetrics.widthFor(code) / 1000.0;
                advance += (width * m_fontSize + m_charSpacing
                            + (code == 32 ? m_wordSpacing : 0.0))
                    * scale;
                if (code >= 32 && code <= 0xFFFF) {
                    text.append(QChar(static_cast<char16_t>(code)));
                }
            }
            return;
        }

        for (const char byte : bytes) {
            const int code = static_cast<unsigned char>(byte);
            const double width = m_fontMetrics.widthFor(code) / 1000.0;
            advance += (width * m_fontSize + m_charSpacing
                        + (code == 32 ? m_wordSpacing : 0.0))
                * scale;
            if (code >= 32 && code != 127) {
                text.append(QChar(static_cast<char16_t>(code)));
            }
        }
    }

    void addAdjustment(double number, double &advance) const
    {
        advance += (-number / 1000.0 * m_fontSize) * (m_horizontalScale / 100.0);
    }

    static double tokenNumber(const QPDFTokenizer::Token &token)
    {
        return std::strtod(token.getValue().c_str(), nullptr);
    }

    /// Advance and text for the operands of Tj/TJ (or the string operand of
    /// ' and "). Returns true when at least one non-empty string is shown.
    bool showMetrics(
        const std::vector<QPDFTokenizer::Token> &operands, bool array, double &advance,
        QString &text) const
    {
        advance = 0.0;
        text.clear();
        bool hasText = false;
        if (!array) {
            for (const QPDFTokenizer::Token &token : operands) {
                if (token.getType() == QPDFTokenizer::tt_string) {
                    hasText = hasText || !token.getValue().empty();
                    addStringAdvance(token.getValue(), advance, text);
                }
            }
            return hasText;
        }
        bool inArray = false;
        for (const QPDFTokenizer::Token &token : operands) {
            const auto type = token.getType();
            if (type == QPDFTokenizer::tt_array_open) {
                inArray = true;
            } else if (type == QPDFTokenizer::tt_array_close) {
                inArray = false;
            } else if (inArray && type == QPDFTokenizer::tt_string) {
                hasText = hasText || !token.getValue().empty();
                addStringAdvance(token.getValue(), advance, text);
            } else if (inArray
                       && (type == QPDFTokenizer::tt_integer
                           || type == QPDFTokenizer::tt_real)) {
                addAdjustment(tokenNumber(token), advance);
            }
        }
        return hasText;
    }

    QRectF textBox(double advance) const
    {
        const double left = std::min(0.0, advance);
        const double right = std::max(0.0, advance);
        const double descent = -0.25 * m_fontSize + m_rise;
        const double ascent = 1.0 * m_fontSize + m_rise;
        const QRectF textRect(left, descent, right - left, ascent - descent);
        return transformRect(multiply(m_textMatrix, m_ctm), textRect);
    }

    // --- operators

    void handleOperator(const QPDFTokenizer::Token &op)
    {
        const std::string value = op.getValue();

        if (value == "Tj" || value == "TJ") {
            handleShow(op, value == "TJ");
            return;
        }
        if (value == "'" || value == "\"") {
            handleQuote(op, value == "\"");
            return;
        }
        if (value == "Tf" || value == "Tc" || value == "Tw" || value == "Tz"
            || value == "TL" || value == "Ts" || value == "Tr") {
            applyTextState(value);
            appendRawEntry(op);
            return;
        }
        if (value == "BT") {
            flushLine();
            resetTextState();
            emitOperandsAndOperator(op);
            return;
        }
        if (value == "ET") {
            flushLine();
            emitOperandsAndOperator(op);
            return;
        }
        if (value == "Td" || value == "TD" || value == "T*" || value == "Tm") {
            flushLine();
            applyLineOperator(value);
            emitOperandsAndOperator(op);
            return;
        }

        flushLine();

        if (value == "q") {
            m_ctmStack.push_back(m_ctm);
            emitOperandsAndOperator(op);
            return;
        }
        if (value == "Q") {
            if (!m_ctmStack.empty()) {
                m_ctm = m_ctmStack.back();
                m_ctmStack.pop_back();
            }
            emitOperandsAndOperator(op);
            return;
        }
        if (value == "cm") {
            if (m_operands.size() >= 6) {
                const std::size_t base = m_operands.size() - 6;
                Matrix matrix;
                matrix.a = tokenNumber(m_operands[base]);
                matrix.b = tokenNumber(m_operands[base + 1]);
                matrix.c = tokenNumber(m_operands[base + 2]);
                matrix.d = tokenNumber(m_operands[base + 3]);
                matrix.e = tokenNumber(m_operands[base + 4]);
                matrix.f = tokenNumber(m_operands[base + 5]);
                m_ctm = multiply(matrix, m_ctm);
            }
            emitOperandsAndOperator(op);
            return;
        }
        if (value == "Do") {
            handleDo(op);
            return;
        }
        if (isPathConstruction(value)) {
            trackPath(value);
            emitOperandsAndOperator(op);
            return;
        }
        if (isPathPaint(value)) {
            handlePathPaint(op);
            return;
        }
        if (value == "n") {
            resetPath();
            emitOperandsAndOperator(op);
            return;
        }
        emitOperandsAndOperator(op);
    }

    void applyTextState(const std::string &op)
    {
        if (op == "Tf" && m_operands.size() >= 2) {
            const auto &nameToken = m_operands[m_operands.size() - 2];
            const auto &sizeToken = m_operands[m_operands.size() - 1];
            if (nameToken.getType() == QPDFTokenizer::tt_name) {
                m_fontName = QString::fromStdString(nameToken.getValue());
                m_fontMetrics = loadFontMetrics(m_resources, m_fontName);
            }
            m_fontSize = tokenNumber(sizeToken);
        } else if (op == "Tc" && !m_operands.empty()) {
            m_charSpacing = tokenNumber(m_operands.back());
        } else if (op == "Tw" && !m_operands.empty()) {
            m_wordSpacing = tokenNumber(m_operands.back());
        } else if (op == "Tz" && !m_operands.empty()) {
            m_horizontalScale = tokenNumber(m_operands.back());
        } else if (op == "TL" && !m_operands.empty()) {
            m_leading = tokenNumber(m_operands.back());
        } else if (op == "Ts" && !m_operands.empty()) {
            m_rise = tokenNumber(m_operands.back());
        }
    }

    void applyLineOperator(const std::string &op)
    {
        if (op == "Tm" && m_operands.size() >= 6) {
            const std::size_t base = m_operands.size() - 6;
            Matrix matrix;
            matrix.a = tokenNumber(m_operands[base]);
            matrix.b = tokenNumber(m_operands[base + 1]);
            matrix.c = tokenNumber(m_operands[base + 2]);
            matrix.d = tokenNumber(m_operands[base + 3]);
            matrix.e = tokenNumber(m_operands[base + 4]);
            matrix.f = tokenNumber(m_operands[base + 5]);
            m_textMatrix = matrix;
            m_lineMatrix = matrix;
            return;
        }
        if (op == "T*") {
            m_lineMatrix = multiply(translateMatrix(0.0, -m_leading), m_lineMatrix);
            m_textMatrix = m_lineMatrix;
            return;
        }
        if ((op == "Td" || op == "TD") && m_operands.size() >= 2) {
            const double tx = tokenNumber(m_operands[m_operands.size() - 2]);
            const double ty = tokenNumber(m_operands[m_operands.size() - 1]);
            if (op == "TD") {
                m_leading = -ty;
            }
            m_lineMatrix = multiply(translateMatrix(tx, ty), m_lineMatrix);
            m_textMatrix = m_lineMatrix;
        }
    }

    void handleShow(const QPDFTokenizer::Token &op, bool array)
    {
        double advance = 0.0;
        QString text;
        const bool hasText = showMetrics(m_operands, array, advance, text);
        if (!hasText) {
            // A pure positioning TJ (kerning adjustments) is not content.
            appendRawEntry(op);
            m_textMatrix = multiply(translateMatrix(advance, 0.0), m_textMatrix);
            return;
        }
        const QRectF box = textBox(advance);
        const bool hit = intersects(box);
        if (hit && m_modify) {
            markRegions(box);
        }
        appendShowEntry(op, advance, hit, text);
        m_context.collectedText.append(text);
        m_textMatrix = multiply(translateMatrix(advance, 0.0), m_textMatrix);
    }

    void handleQuote(const QPDFTokenizer::Token &op, bool isDouble)
    {
        flushLine();

        const std::size_t stringIndex = m_operands.empty() ? 0 : m_operands.size() - 1;
        if (isDouble && m_operands.size() >= 3) {
            m_wordSpacing = tokenNumber(m_operands[m_operands.size() - 3]);
            m_charSpacing = tokenNumber(m_operands[m_operands.size() - 2]);
        }
        m_lineMatrix = multiply(translateMatrix(0.0, -m_leading), m_lineMatrix);
        m_textMatrix = m_lineMatrix;

        double advance = 0.0;
        QString text;
        std::vector<QPDFTokenizer::Token> stringOperands;
        if (!m_operands.empty()) {
            stringOperands.push_back(m_operands[stringIndex]);
        }
        const bool hasText = showMetrics(stringOperands, false, advance, text);
        if (!hasText) {
            emitOperandsAndOperator(op);
            m_textMatrix = multiply(translateMatrix(advance, 0.0), m_textMatrix);
            return;
        }
        const QRectF box = textBox(advance);
        const bool hit = intersects(box);
        if (hit) {
            if (!m_modify) {
                m_context.foundRemaining = true;
            }
            if (m_modify) {
                markRegions(box);
                ++m_context.report->textOperatorsRemoved;
                m_context.report->textBytesRemoved += text.size();
                m_context.removedLines.append(text);
                if (isDouble && m_operands.size() >= 3) {
                    output(m_operands[m_operands.size() - 3]);
                    emitOperator("Tw");
                    output(m_operands[m_operands.size() - 2]);
                    emitOperator("Tc");
                }
                emitRaw(" T* ");
                writeAdvance(advance);
            }
        } else {
            emitOperandsAndOperator(op);
        }
        m_context.collectedText.append(text);
        m_textMatrix = multiply(translateMatrix(advance, 0.0), m_textMatrix);
    }

    // --- images and forms

    void handleInlineImage(const QPDFTokenizer::Token &token)
    {
        const QRectF box = transformRect(m_ctm, QRectF(0.0, 0.0, 1.0, 1.0));
        if (intersects(box)) {
            if (m_modify) {
                markRegions(box);
                ++m_context.report->imagesRemoved;
            } else {
                m_context.foundRemaining = true;
            }
            return;
        }
        output(token);
    }

    void handleDo(const QPDFTokenizer::Token &op)
    {
        if (m_operands.empty()
            || m_operands.back().getType() != QPDFTokenizer::tt_name) {
            emitOperandsAndOperator(op);
            return;
        }
        const std::string name = m_operands.back().getValue();
        QPDFObjectHandle xobject = QPDFObjectHandle::newNull();
        if (m_resources.isDictionary()) {
            const QPDFObjectHandle xobjects = m_resources.getKey("/XObject");
            if (xobjects.isDictionary()) {
                xobject = xobjects.getKey(name);
            }
        }
        if (xobject.isStream()) {
            const QPDFObjectHandle subtype = xobject.getKey("/Subtype");
            if (subtype.isNameAndEquals("/Image")) {
                const QRectF box = transformRect(m_ctm, QRectF(0.0, 0.0, 1.0, 1.0));
                if (intersects(box)) {
                    if (m_modify) {
                        markRegions(box);
                        ++m_context.report->imagesRemoved;
                    } else {
                        m_context.foundRemaining = true;
                    }
                    return;
                }
            } else if (subtype.isNameAndEquals("/Form")) {
                QPDFObjectHandle formResources = xobject.getKey("/Resources");
                if (!formResources.isDictionary()) {
                    formResources = m_resources;
                }
                m_context.pendingForms.push_back(
                    FormInvocation{xobject, formResources,
                                    multiply(matrixFromArray(xobject.getKey("/Matrix")), m_ctm),
                                    m_depth + 1});
            }
        }
        emitOperandsAndOperator(op);
    }

    // --- vector paths

    static bool isPathConstruction(const std::string &op)
    {
        return op == "m" || op == "l" || op == "c" || op == "v" || op == "y"
            || op == "h" || op == "re";
    }

    static bool isPathPaint(const std::string &op)
    {
        return op == "S" || op == "s" || op == "f" || op == "F" || op == "f*"
            || op == "B" || op == "B*" || op == "b" || op == "b*";
    }

    void addPathPoint(double x, double y)
    {
        const QPointF point = transformPoint(m_ctm, QPointF(x, y));
        if (!m_hasPath) {
            m_pathBox = QRectF(point, point);
            m_hasPath = true;
            return;
        }
        m_pathBox.setCoords(std::min(m_pathBox.left(), point.x()),
                            std::min(m_pathBox.top(), point.y()),
                            std::max(m_pathBox.right(), point.x()),
                            std::max(m_pathBox.bottom(), point.y()));
    }

    void trackPath(const std::string &op)
    {
        if (op == "re" && m_operands.size() >= 4) {
            const std::size_t base = m_operands.size() - 4;
            const double x = tokenNumber(m_operands[base]);
            const double y = tokenNumber(m_operands[base + 1]);
            const double width = tokenNumber(m_operands[base + 2]);
            const double height = tokenNumber(m_operands[base + 3]);
            const QRectF rect = transformRect(m_ctm, QRectF(x, y, width, height).normalized());
            if (!m_hasPath) {
                m_pathBox = rect;
                m_hasPath = true;
            } else {
                m_pathBox.setCoords(std::min(m_pathBox.left(), rect.left()),
                                    std::min(m_pathBox.top(), rect.top()),
                                    std::max(m_pathBox.right(), rect.right()),
                                    std::max(m_pathBox.bottom(), rect.bottom()));
            }
            return;
        }
        for (std::size_t index = 0; index + 1 < m_operands.size(); index += 2) {
            addPathPoint(tokenNumber(m_operands[index]), tokenNumber(m_operands[index + 1]));
        }
    }

    void resetPath()
    {
        m_hasPath = false;
        m_pathBox = QRectF();
    }

    void handlePathPaint(const QPDFTokenizer::Token &op)
    {
        if (m_hasPath) {
            bool inside = false;
            for (const QRectF &region : m_regions) {
                if (region.contains(m_pathBox)) {
                    inside = true;
                    break;
                }
            }
            if (inside) {
                if (m_modify) {
                    ++m_context.report->vectorPathsRemoved;
                } else {
                    m_context.foundRemaining = true;
                }
                resetPath();
                return;
            }
        }
        resetPath();
        emitOperandsAndOperator(op);
    }

    // --- members

    RedactionContext &m_context;
    QVector<QRectF> m_regions;
    QPDFObjectHandle m_resources;
    Matrix m_ctm;
    bool m_modify = true;
    int m_depth = 0;

    std::vector<QPDFTokenizer::Token> m_operands;
    std::vector<Matrix> m_ctmStack;
    std::vector<LineEntry> m_line;

    Matrix m_textMatrix;
    Matrix m_lineMatrix;
    QString m_fontName;
    FontMetrics m_fontMetrics;
    double m_fontSize = 0.0;
    double m_charSpacing = 0.0;
    double m_wordSpacing = 0.0;
    double m_horizontalScale = 100.0;
    double m_leading = 0.0;
    double m_rise = 0.0;

    bool m_hasPath = false;
    QRectF m_pathBox;
};

void processContent(
    QPDFObjectHandle target,
    QPDFObjectHandle resources,
    Matrix ctm,
    const QVector<QRectF> &regions,
    RedactionContext &context,
    bool modify,
    int depth)
{
    if (depth > 32) {
        context.report->warnings.append(
            QStringLiteral("Nested form depth limit reached; deeper content was not processed."));
        return;
    }

    if (!target.isStream()) {
        // Producers may split page contents in the middle of a token. Joining
        // them first keeps the token stream well formed.
        QPDFPageObjectHelper(target).coalesceContentStreams();
    }

    ContentFilter filter(context, regions, std::move(resources), ctm, modify, depth);
    if (modify) {
        Pl_Buffer buffer("redaction");
        QPDFPageObjectHelper(target).filterContents(&filter, &buffer);
        const std::shared_ptr<Buffer> data = buffer.getBufferSharedPointer();
        const std::string bytes(
            reinterpret_cast<const char *>(data->getBuffer()), data->getSize());
        if (target.isStream()) {
            target.replaceStreamData(
                bytes, QPDFObjectHandle::newNull(), QPDFObjectHandle::newNull());
        } else {
            target.replaceKey(
                "/Contents", QPDFObjectHandle::newStream(context.pdf, bytes));
        }
    } else {
        Pl_Discard discard;
        QPDFPageObjectHelper(target).filterContents(&filter, &discard);
    }

    std::vector<FormInvocation> forms;
    forms.swap(context.pendingForms);
    for (const FormInvocation &form : forms) {
        processContent(
            form.form, form.resources, form.ctm, regions, context, modify, form.depth);
    }
}

// ---------------------------------------------------------------- helpers

QString compactText(const QString &text)
{
    QString result;
    result.reserve(text.size());
    for (const QChar character : text) {
        if (!character.isSpace()) {
            result.append(character);
        }
    }
    return result;
}

int countOccurrences(const QString &haystack, const QString &needle)
{
    if (needle.isEmpty()) {
        return 0;
    }
    int count = 0;
    qsizetype index = 0;
    while ((index = haystack.indexOf(needle, index)) >= 0) {
        ++count;
        index += needle.size();
    }
    return count;
}

QString describePage(int pageIndex)
{
    return QStringLiteral("page %1").arg(pageIndex + 1);
}

#endif // AVERUNIE_HAVE_QPDF

[[maybe_unused]] std::unexpected<Error> qpdfUnavailable()
{
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF redaction is not available"),
                QStringLiteral("This build was compiled without qpdf."));
}

} // namespace

bool PdfRedactor::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfRedactor::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral(
        "This build was compiled without qpdf. Install qpdf and rebuild to enable PDF redaction.");
#endif
}

Result<RedactionReport> PdfRedactor::redact(const RedactionRequest &request)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request);
    return qpdfUnavailable();
#else
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound,
                    QStringLiteral("Input file not found"), request.inputPath);
    }
    const QFileInfo outputInfo(request.outputPath);
    if (!outputInfo.absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"),
                    outputInfo.absolutePath());
    }

    QPDF pdf;
    try {
        const std::string filename = request.inputPath.toStdString();
        const std::string password = request.password.toStdString();
        pdf.processFile(filename.c_str(), password.c_str());
    } catch (const std::exception &exception) {
        if (request.password.isEmpty()) {
            return fail(ErrorCode::PasswordRequired,
                        QStringLiteral("The PDF could not be opened"),
                        QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
        }
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF could not be opened"),
                    QString::fromUtf8(exception.what()));
    }

    try {
        QPDFPageDocumentHelper pageHelper(pdf);
        pageHelper.pushInheritedAttributesToPage();
        std::vector<QPDFPageObjectHelper> pages = pageHelper.getAllPages();
        if (pages.empty()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The PDF has no pages"), request.inputPath);
        }

        const int pageCount = static_cast<int>(pages.size());
        for (const RedactionRegion &region : request.regions) {
            if (region.page >= pageCount) {
                return fail(QStringLiteral("Redaction page is out of bounds"),
                            QStringLiteral("The PDF has %1 pages.").arg(pageCount));
            }
        }

        RedactionReport report;
        report.regionsRequested = static_cast<int>(request.regions.size());

        PdfValidationExpectations expectations;
        if (const auto geometry = PdfValidator::readPageGeometry(request.inputPath)) {
            expectations.pageCount = static_cast<int>(geometry->size());
            for (const PdfPageGeometry &page : *geometry) {
                expectations.pageSizes.append(page.sizePoints);
            }
        } else {
            expectations.pageCount = pageCount;
        }

        QVector<QRectF> crops;
        QVector<int> rotations;
        crops.reserve(pageCount);
        rotations.reserve(pageCount);
        for (const QPDFPageObjectHelper &page : pages) {
            crops.append(pageCropBox(page));
            rotations.append(pageRotation(page));
        }

        // Collect the text of the untouched input so verification can compare
        // occurrences before and after.
        QVector<QString> inputText(pageCount);
        for (int index = 0; index < pageCount; ++index) {
            RedactionContext context;
            context.pdf = &pdf;
            context.report = &report;
            context.modify = false;
            const QPDFObjectHandle resources =
                pages[static_cast<std::size_t>(index)].getAttribute("/Resources", false);
            processContent(
                pages[static_cast<std::size_t>(index)].getObjectHandle(),
                resources,
                Matrix{},
                {},
                context,
                false,
                0);
            inputText[index] = context.collectedText;
        }

        QVector<QStringList> removedByPage(pageCount);
        for (int index = 0; index < pageCount; ++index) {
            const QVector<QRectF> regions =
                regionsForPage(request.regions, index, crops.at(index), rotations.at(index));
            if (regions.isEmpty()) {
                continue;
            }
            QPDFPageObjectHelper page = pages.at(static_cast<std::size_t>(index));

            RedactionContext context;
            context.pdf = &pdf;
            context.report = &report;
            context.modify = true;
            const QPDFObjectHandle resources = page.getAttribute("/Resources", true);
            processContent(page.getObjectHandle(), resources, Matrix{}, regions, context, true, 0);
            page.removeUnreferencedResources();

            removedByPage[index] = context.removedLines;
            report.regionsApplied += context.hitRegions.size();
            if (context.hitRegions.isEmpty()) {
                report.warnings.append(
                    QStringLiteral("The region on %1 removed no content.").arg(describePage(index)));
            }
        }

        // Annotations and widget/form fields whose rectangles intersect.
        for (int index = 0; index < pageCount; ++index) {
            const QVector<QRectF> regions =
                regionsForPage(request.regions, index, crops.at(index), rotations.at(index));
            if (regions.isEmpty()) {
                continue;
            }
            QPDFPageObjectHelper page = pages.at(static_cast<std::size_t>(index));
            QPDFObjectHandle annotations = page.getObjectHandle().getKey("/Annots");
            if (!annotations.isArray()) {
                continue;
            }
            for (int item = annotations.getArrayNItems() - 1; item >= 0; --item) {
                const QPDFObjectHandle annotation = annotations.getArrayItem(item);
                if (!annotation.isDictionary()) {
                    continue;
                }
                const QRectF rect = rectangleFromArray(annotation.getKey("/Rect"));
                if (rect.isNull()) {
                    continue;
                }
                bool hit = false;
                for (const QRectF &region : regions) {
                    if (region.intersects(rect)) {
                        hit = true;
                        break;
                    }
                }
                if (hit) {
                    annotations.eraseItem(item);
                    ++report.annotationsRemoved;
                }
            }
        }

        {
            QPDFAcroFormDocumentHelper forms(pdf);
            std::set<QPDFObjGen> fieldsToRemove;
            for (const QPDFFormFieldObjectHelper &field : forms.getFormFields()) {
                for (QPDFAnnotationObjectHelper annotation :
                 forms.getAnnotationsForField(field)) {
                    const QPDFObjectHandle::Rectangle rect = annotation.getRect();
                    const QRectF rectangle(
                        QPointF(rect.llx, rect.lly), QPointF(rect.urx, rect.ury));
                    for (int index = 0; index < pageCount; ++index) {
                        const QVector<QRectF> regions = regionsForPage(
                            request.regions, index, crops.at(index), rotations.at(index));
                        bool hit = false;
                        for (const QRectF &region : regions) {
                            if (region.intersects(rectangle.normalized())) {
                                hit = true;
                                break;
                            }
                        }
                        if (hit) {
                            fieldsToRemove.insert(field.getObjectHandle().getObjGen());
                            break;
                        }
                    }
                }
            }
            if (!fieldsToRemove.empty()) {
                report.formFieldsRemoved += static_cast<int>(fieldsToRemove.size());
                forms.removeFormFields(fieldsToRemove);
            }
        }

        // Outline entries whose explicit destination lies in a region.
        {
            std::map<QPDFObjGen, int> pageIndexes;
            for (int index = 0; index < pageCount; ++index) {
                pageIndexes[pages[static_cast<std::size_t>(index)].getObjectHandle().getObjGen()] = index;
            }

            QPDFOutlineDocumentHelper outlines(pdf);
            std::vector<QPDFObjectHandle> toUnlink;
            std::function<void(QPDFOutlineObjectHelper &)> walk =
                [&](QPDFOutlineObjectHelper &item) {
                    const QPDFObjectHandle page = item.getDestPage();
                    if (page.isIndirect()) {
                        const auto found = pageIndexes.find(page.getObjGen());
                        if (found != pageIndexes.end()) {
                            const int index = found->second;
                            const QVector<QRectF> regions = regionsForPage(
                                request.regions, index, crops.at(index), rotations.at(index));
                            const QPDFObjectHandle destination = item.getDest();
                            bool hit = false;
                            if (destination.isArray() && destination.getArrayNItems() >= 2) {
                                const QPDFObjectHandle type = destination.getArrayItem(1);
                                if (type.isNameAndEquals("/XYZ")
                                    && destination.getArrayNItems() >= 4) {
                                    const QPDFObjectHandle x = destination.getArrayItem(2);
                                    const QPDFObjectHandle y = destination.getArrayItem(3);
                                    if (x.isNumber() && y.isNumber()) {
                                        hit = regionContainsPoint(
                                            regions, QPointF(x.getNumericValue(), y.getNumericValue()));
                                    }
                                } else if (type.isNameAndEquals("/FitR")
                                           && destination.getArrayNItems() >= 6) {
                                    QPDFObjectHandle rect = QPDFObjectHandle::newArray();
                                    for (int offset = 2; offset < 6; ++offset) {
                                        rect.appendItem(destination.getArrayItem(offset));
                                    }
                                    const QRectF rectangle = rectangleFromArray(rect);
                                    for (const QRectF &region : regions) {
                                        if (region.intersects(rectangle)) {
                                            hit = true;
                                            break;
                                        }
                                    }
                                }
                            }
                            if (hit) {
                                toUnlink.push_back(item.getObjectHandle());
                            }
                        }
                    }
                    for (QPDFOutlineObjectHelper &kid : item.getKids()) {
                        walk(kid);
                    }
                };
            for (QPDFOutlineObjectHelper &top : outlines.getTopLevelOutlines()) {
                walk(top);
            }

            for (const QPDFObjectHandle &item : toUnlink) {
                QPDFObjectHandle parent = item.getKey("/Parent");
                QPDFObjectHandle previous = item.getKey("/Prev");
                QPDFObjectHandle next = item.getKey("/Next");
                if (previous.isDictionary()) {
                    previous.replaceKey("/Next", next);
                } else if (parent.isDictionary()) {
                    parent.replaceKey("/First", next);
                }
                if (next.isDictionary()) {
                    next.replaceKey("/Prev", previous);
                } else if (parent.isDictionary()) {
                    parent.replaceKey("/Last", previous);
                }
                int removed = 1;
                const QPDFObjectHandle count = item.getKey("/Count");
                if (count.isInteger()) {
                    removed += static_cast<int>(std::llabs(count.getIntValue()));
                }
                QPDFObjectHandle ancestor = parent;
                int guard = 0;
                while (ancestor.isDictionary() && guard++ < 64) {
                    const QPDFObjectHandle ancestorCount = ancestor.getKey("/Count");
                    if (ancestorCount.isInteger()) {
                        const long long value = ancestorCount.getIntValue();
                        const long long sign = value < 0 ? -1 : 1;
                        const long long updated =
                            std::max<long long>(0, std::llabs(value) - removed);
                        ancestor.replaceKey(
                            "/Count", QPDFObjectHandle::newInteger(updated * sign));
                    }
                    if (!ancestor.hasKey("/Parent")) {
                        break;
                    }
                    ancestor = ancestor.getKey("/Parent");
                }
                ++report.outlineItemsRemoved;
            }
        }

        if (request.removeMetadata) {
            pdf.getTrailer().removeKey("/Info");
            pdf.getRoot().removeKey("/Metadata");
            for (QPDFPageObjectHelper page : pages) {
                page.getObjectHandle().removeKey("/Metadata");
            }
            report.metadataRemoved = true;
        }

        {
            QStringList embedded;
            const QPDFObjectHandle names = pdf.getRoot().getKey("/Names");
            if (names.isDictionary()) {
                const QPDFObjectHandle files = names.getKey("/EmbeddedFiles");
                if (files.isDictionary()) {
                    const QPDFObjectHandle array = files.getKey("/Names");
                    if (array.isArray()) {
                        for (int index = 0; index + 1 < array.getArrayNItems(); index += 2) {
                            const QPDFObjectHandle key = array.getArrayItem(index);
                            if (key.isString()) {
                                embedded.append(QString::fromStdString(key.getUTF8Value()));
                            }
                        }
                    }
                }
            }
            if (!embedded.isEmpty()) {
                report.warnings.append(
                    QStringLiteral(
                        "The document has %1 embedded file(s). Region redaction does not inspect or remove embedded files.")
                        .arg(embedded.size()));
            }
        }

        // Write to a temporary file next to the destination so a failed
        // verification never leaves a partial output behind.
        const QString tempPath = outputInfo.absolutePath() + QLatin1Char('/') + QLatin1Char('.')
            + outputInfo.fileName() + QLatin1Char('.')
            + QUuid::createUuid().toString(QUuid::WithoutBraces)
            + QStringLiteral(".redaction.tmp");
        struct TempGuard
        {
            QString path;
            bool keep = false;
            ~TempGuard()
            {
                if (!keep) {
                    QFile::remove(path);
                }
            }
        } tempGuard{tempPath};

        {
            QPDFWriter writer(pdf, tempPath.toStdString().c_str());
            writer.setStreamDataMode(qpdf_s_compress);
            writer.write();
        }

        QStringList problems;

        // Reopen the output and make sure nothing that intersects a region is
        // still present.
        QVector<QString> outputText(pageCount);
        {
            QPDF check;
            check.processFile(tempPath.toStdString().c_str());
            QPDFPageDocumentHelper checkPages(check);
            checkPages.pushInheritedAttributesToPage();
            std::vector<QPDFPageObjectHelper> checkedPages = checkPages.getAllPages();
            if (static_cast<int>(checkedPages.size()) != pageCount) {
                problems.append(QStringLiteral("The output page count changed."));
            } else {
                for (int index = 0; index < pageCount; ++index) {
                    const QVector<QRectF> regions = regionsForPage(
                        request.regions, index, crops.at(index), rotations.at(index));
                    if (regions.isEmpty()) {
                        continue;
                    }
                    RedactionContext context;
                    context.pdf = &check;
                    context.report = &report;
                    context.modify = false;
                    const QPDFObjectHandle resources =
                        checkedPages[static_cast<std::size_t>(index)].getAttribute(
                            "/Resources", false);
                    processContent(
                        checkedPages[static_cast<std::size_t>(index)].getObjectHandle(),
                        resources,
                        Matrix{},
                        regions,
                        context,
                        false,
                        0);
                    outputText[index] = context.collectedText;
                    if (context.foundRemaining) {
                        problems.append(
                            QStringLiteral("Content still intersects a region on %1.")
                                .arg(describePage(index)));
                    }
                }
            }
        }

        for (int index = 0; index < pageCount; ++index) {
            const QString before = compactText(inputText.at(index));
            const QString after = compactText(outputText.at(index));
            const QString removedAll = compactText(removedByPage.at(index).join(QLatin1Char(' ')));
            QSet<QString> needles;
            for (const QString &line : removedByPage.at(index)) {
                const QString needle = compactText(line);
                if (!needle.isEmpty()) {
                    needles.insert(needle);
                }
            }
            for (const QString &needle : needles) {
                const int removed = std::max(1, countOccurrences(removedAll, needle));
                const int beforeCount = countOccurrences(before, needle);
                const int afterCount = countOccurrences(after, needle);
                if (beforeCount < removed) {
                    problems.append(
                        QStringLiteral("Could not verify removed text on %1.")
                            .arg(describePage(index)));
                } else if (afterCount > beforeCount - removed) {
                    problems.append(
                        QStringLiteral("Removed text is still present on %1.")
                            .arg(describePage(index)));
                }
            }
            for (const QString &sentinel : request.mustBeAbsentText) {
                const QString needle = compactText(sentinel);
                if (!needle.isEmpty() && after.contains(needle)) {
                    problems.append(
                        QStringLiteral("Required absent text \"%1\" is still present on %2.")
                            .arg(sentinel, describePage(index)));
                }
            }
        }

#ifdef AVERUNIE_HAVE_QT_PDF
        {
            QPdfDocument before;
            if (!request.password.isEmpty()) {
                before.setPassword(request.password);
            }
            QVector<QString> beforeText;
            if (before.load(request.inputPath) == QPdfDocument::Error::None) {
                for (int index = 0; index < before.pageCount(); ++index) {
                    beforeText.append(before.getAllText(index).text());
                }
            }
            QPdfDocument after;
            if (after.load(tempPath) != QPdfDocument::Error::None) {
                problems.append(QStringLiteral("Qt PDF could not open the output."));
            } else {
                for (int index = 0; index < pageCount; ++index) {
                    if (index >= after.pageCount()) {
                        break;
                    }
                    const QString afterPage = compactText(after.getAllText(index).text());
                    const QString beforePage =
                        index < beforeText.size() ? compactText(beforeText.at(index)) : QString();
                    for (const QString &line : removedByPage.at(index)) {
                        const QString needle = compactText(line);
                        if (needle.size() < 3) {
                            continue;
                        }
                        const int removed = std::max(1, countOccurrences(compactText(removedByPage.at(index).join(QLatin1Char(' '))), needle));
                        if (beforePage.isEmpty()) {
                            if (afterPage.contains(needle)) {
                                problems.append(
                                    QStringLiteral("Qt PDF still finds removed text on %1.")
                                        .arg(describePage(index)));
                            }
                        } else {
                            const int beforeCount = countOccurrences(beforePage, needle);
                            const int afterCount = countOccurrences(afterPage, needle);
                            if (beforeCount >= removed && afterCount > beforeCount - removed) {
                                problems.append(
                                    QStringLiteral("Qt PDF still finds removed text on %1.")
                                        .arg(describePage(index)));
                            }
                        }
                    }
                    for (const QString &sentinel : request.mustBeAbsentText) {
                        const QString needle = compactText(sentinel);
                        if (!needle.isEmpty() && afterPage.contains(needle)) {
                            problems.append(
                                QStringLiteral("Qt PDF still finds \"%1\" on %2.")
                                    .arg(sentinel, describePage(index)));
                        }
                    }
                }
            }
        }
#endif

        if (!problems.isEmpty()) {
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The redaction could not be verified"),
                        problems.join(QLatin1Char('\n')));
        }

        if (QFileInfo::exists(request.outputPath) && !QFile::remove(request.outputPath)) {
            return fail(QStringLiteral("Could not replace the output file"),
                        request.outputPath);
        }
        if (!QFile::rename(tempPath, request.outputPath)) {
            return fail(QStringLiteral("Could not move the output into place"),
                        request.outputPath);
        }
        tempGuard.keep = true;

        report.validation = PdfValidator::validate(request.outputPath, expectations);
        if (!report.validation.valid()) {
            QFile::remove(request.outputPath);
            return fail(ErrorCode::InvalidDocument,
                        QStringLiteral("The redacted output did not validate"),
                        report.validation.summary());
        }
        report.verified = true;
        return report;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF redaction failed"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
