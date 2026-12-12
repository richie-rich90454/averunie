#include "PdfAnnotationWriter.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <exception>
#include <string>

#include "pdf/annotations/PdfAnnotationInspector.h"
#include "pdf/security/SignatureInspector.h"
#include "pdf/validation/PdfValidator.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace averunie {
namespace {

constexpr double kRectangleEpsilon = 1e-6;
constexpr double kRectangleTolerancePoints = 0.5;

bool pathsReferToSameFile(const QString &first, const QString &second)
{
    if (first.trimmed().isEmpty() || second.trimmed().isEmpty()) {
        return false;
    }
    const QString left = QFileInfo(first).absoluteFilePath();
    const QString right = QFileInfo(second).absoluteFilePath();
#ifdef Q_OS_WIN
    return left.compare(right, Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

QString pdfDateText(const QDateTime &value)
{
    const QDateTime dateTime = value.isValid() ? value : QDateTime::currentDateTime();
    QString result = QStringLiteral("D:%1").arg(dateTime.toString(QStringLiteral("yyyyMMddHHmmss")));
    const int offset = dateTime.offsetFromUtc();
    if (offset == 0) {
        result += QLatin1Char('Z');
        return result;
    }
    const int magnitude = offset < 0 ? -offset : offset;
    result += offset < 0 ? QLatin1Char('-') : QLatin1Char('+');
    result += QStringLiteral("%1'%2'")
                  .arg(magnitude / 3600, 2, 10, QLatin1Char('0'))
                  .arg((magnitude % 3600) / 60, 2, 10, QLatin1Char('0'));
    return result;
}

#ifdef AVERUNIE_HAVE_QPDF

QString number(double value)
{
    return QString::number(value, 'f', 4);
}

QPDFObjectHandle real(double value)
{
    return QPDFObjectHandle::newReal(value, 4);
}

QPDFObjectHandle numberArray(std::initializer_list<double> values)
{
    QPDFObjectHandle array = QPDFObjectHandle::newArray();
    for (double value : values) {
        array.appendItem(real(value));
    }
    return array;
}

QPDFObjectHandle colorArray(const QColor &color)
{
    const QColor value = color.isValid() ? color : QColor(255, 221, 0);
    return numberArray({value.redF(), value.greenF(), value.blueF()});
}

QRectF rectangleFrom(QPDFObjectHandle array)
{
    if (!array.isArray() || array.getArrayNItems() < 4) {
        return {};
    }
    double values[4] = {0.0, 0.0, 0.0, 0.0};
    for (int index = 0; index < 4; ++index) {
        QPDFObjectHandle item = array.getArrayItem(index);
        if (!item.isNumber()) {
            return {};
        }
        values[index] = item.getNumericValue();
    }
    return QRectF(QPointF(values[0], values[1]), QPointF(values[2], values[3])).normalized();
}

QRectF pageBoxOf(QPDFObjectHandle page)
{
    QRectF box = rectangleFrom(page.getKey("/MediaBox"));
    if (!box.isValid() || box.width() <= 0.0 || box.height() <= 0.0) {
        box = rectangleFrom(page.getKey("/CropBox"));
    }
    return box;
}

/// Normalized top-left rectangle to PDF user space.
QRectF toPdfRectangle(const QRectF &normalized, const QRectF &pageBox)
{
    const double x1 = pageBox.left() + normalized.left() * pageBox.width();
    const double x2 = pageBox.left() + normalized.right() * pageBox.width();
    const double y1 = pageBox.bottom() - normalized.bottom() * pageBox.height();
    const double y2 = pageBox.bottom() - normalized.top() * pageBox.height();
    return QRectF(QPointF(x1, y1), QPointF(x2, y2)).normalized();
}

QString colorOperands(const QColor &color, bool stroke)
{
    const QColor value = color.isValid() ? color : QColor(255, 221, 0);
    return QStringLiteral("%1 %2 %3 %4")
        .arg(value.redF(), 0, 'f', 4)
        .arg(value.greenF(), 0, 'f', 4)
        .arg(value.blueF(), 0, 'f', 4)
        .arg(stroke ? QStringLiteral("RG") : QStringLiteral("rg"));
}

QString ellipsePath(double cx, double cy, double rx, double ry)
{
    constexpr double kappa = 0.5522847498;
    const double kx = rx * kappa;
    const double ky = ry * kappa;
    const auto point = [](double x, double y) {
        return QStringLiteral("%1 %2").arg(number(x), number(y));
    };
    QString path = point(cx + rx, cy) + QStringLiteral(" m ");
    path += point(cx + rx, cy + ky) + QLatin1Char(' ') + point(cx + kx, cy + ry)
        + QLatin1Char(' ') + point(cx, cy + ry) + QStringLiteral(" c ");
    path += point(cx - kx, cy + ry) + QLatin1Char(' ') + point(cx - rx, cy + ky)
        + QLatin1Char(' ') + point(cx - rx, cy) + QStringLiteral(" c ");
    path += point(cx - rx, cy - ky) + QLatin1Char(' ') + point(cx - kx, cy - ry)
        + QLatin1Char(' ') + point(cx, cy - ry) + QStringLiteral(" c ");
    path += point(cx + kx, cy - ry) + QLatin1Char(' ') + point(cx + rx, cy - ky)
        + QLatin1Char(' ') + point(cx + rx, cy) + QStringLiteral(" c h");
    return path;
}

QString escapePdfText(const QString &text)
{
    const QByteArray latin = text.toLatin1();
    QString escaped;
    escaped.reserve(latin.size());
    for (char character : latin) {
        const unsigned char byte = static_cast<unsigned char>(character);
        if (byte == '(' || byte == ')' || byte == '\\') {
            escaped += QLatin1Char('\\');
            escaped += QLatin1Char(character);
        } else if (byte < 32 || byte > 126) {
            escaped += QStringLiteral("\\%1").arg(byte, 3, 8, QLatin1Char('0'));
        } else {
            escaped += QLatin1Char(character);
        }
    }
    return escaped;
}

QString freeTextContent(const QString &text, double width, double height)
{
    constexpr double fontSize = 10.0;
    const double lineHeight = fontSize * 1.25;
    const int maxCharacters = std::max(1, static_cast<int>((width - 8.0) / (fontSize * 0.5)));

    QStringList lines;
    const QStringList paragraphs = text.split(QLatin1Char('\n'));
    for (const QString &paragraph : paragraphs) {
        if (paragraph.isEmpty()) {
            lines << QString();
            continue;
        }
        QString remaining = paragraph;
        while (!remaining.isEmpty()) {
            lines << remaining.left(maxCharacters);
            remaining.remove(0, maxCharacters);
        }
    }
    const int maxLines = std::max(1, static_cast<int>((height - 6.0) / lineHeight));
    if (lines.size() > maxLines) {
        lines = lines.mid(0, maxLines);
    }

    QString content = QStringLiteral("BT /Helv %1 Tf 0 g 4 %2 Td")
                          .arg(number(fontSize), number(height - fontSize - 4.0));
    bool first = true;
    for (const QString &line : lines) {
        if (!first) {
            content += QStringLiteral(" 0 -%1 Td").arg(number(lineHeight));
        }
        first = false;
        content += QStringLiteral(" (%1) Tj").arg(escapePdfText(line));
    }
    content += QStringLiteral(" ET");
    return content;
}

struct Appearance
{
    QString content;
    bool needsFont = false;
    bool needsAlpha = false;
};

Appearance buildAppearance(const AnnotationSpec &spec, double width, double height,
                           const QVector<QPointF> &inkLocal)
{
    Appearance appearance;
    const double w = std::max(width, 1.0);
    const double h = std::max(height, 1.0);
    const double lineWidth = std::clamp(spec.borderWidth, 0.25, 12.0);
    const QString fill = colorOperands(spec.color, false);
    const QString stroke = colorOperands(spec.color, true);

    switch (spec.type) {
    case AnnotationType::Highlight:
        appearance.needsAlpha = true;
        appearance.content = QStringLiteral("q /GS0 gs %1 0 0 %2 %3 re f Q")
                                  .arg(fill, number(w), number(h));
        break;
    case AnnotationType::Underline:
        appearance.content = QStringLiteral("q %1 %2 w 1 1.5 m %3 1.5 l S Q")
                                  .arg(stroke, number(lineWidth), number(std::max(w - 1.0, 1.0)));
        break;
    case AnnotationType::StrikeOut:
        appearance.content = QStringLiteral("q %1 %2 w 1 %3 m %4 %3 l S Q")
                                  .arg(stroke, number(lineWidth), number(h / 2.0),
                                       number(std::max(w - 1.0, 1.0)));
        break;
    case AnnotationType::Square: {
        const double inset = std::min({1.0, w / 4.0, h / 4.0});
        appearance.content = QStringLiteral("q %1 %2 w %3 %3 %4 %5 re S Q")
                                  .arg(stroke, number(lineWidth), number(inset),
                                       number(std::max(w - 2.0 * inset, 1.0)),
                                       number(std::max(h - 2.0 * inset, 1.0)));
        break;
    }
    case AnnotationType::Circle: {
        const double rx = std::max((w - lineWidth) / 2.0, 0.5);
        const double ry = std::max((h - lineWidth) / 2.0, 0.5);
        appearance.content = QStringLiteral("q %1 %2 w %3 S Q")
                                  .arg(stroke, number(lineWidth), ellipsePath(w / 2.0, h / 2.0, rx, ry));
        break;
    }
    case AnnotationType::TextNote: {
        const double cx = w / 2.0;
        appearance.content =
            QStringLiteral("q %1 0 0 %2 %3 re f 0 0 0 RG 0.8 w 0.4 0.4 %4 %5 re S Q")
                .arg(fill, number(w), number(h), number(std::max(w - 0.8, 1.0)),
                     number(std::max(h - 0.8, 1.0)));
        appearance.content +=
            QStringLiteral(" q 1 1 1 rg 1.6 w %1 %2 m %1 %3 l S %4 %5 2 2 re f Q")
                .arg(number(cx), number(h * 0.3), number(h * 0.7), number(cx - 1.0),
                     number(h * 0.14));
        break;
    }
    case AnnotationType::FreeText:
        appearance.needsFont = true;
        appearance.content =
            QStringLiteral("q 1 1 1 rg 0 0 %1 %2 re f 0.6 0.6 0.6 RG 0.6 w 0.3 0.3 %3 %4 re S Q")
                .arg(number(w), number(h), number(std::max(w - 0.6, 1.0)),
                     number(std::max(h - 0.6, 1.0)));
        appearance.content += QLatin1Char(' ');
        appearance.content += freeTextContent(spec.contents, w, h);
        break;
    case AnnotationType::Ink: {
        QString path = QStringLiteral("q %1 %2 w 1 J 1 j").arg(stroke, number(lineWidth));
        for (int index = 0; index < inkLocal.size(); ++index) {
            path += QStringLiteral(" %1 %2 %3")
                        .arg(number(inkLocal.at(index).x()), number(inkLocal.at(index).y()),
                             index == 0 ? QStringLiteral("m") : QStringLiteral("l"));
        }
        path += QStringLiteral(" S Q");
        appearance.content = path;
        break;
    }
    }
    return appearance;
}

QPDFObjectHandle makeAppearanceStream(QPDF &pdf, const AnnotationSpec &spec, double width,
                                      double height, const QVector<QPointF> &inkLocal)
{
    const Appearance appearance = buildAppearance(spec, width, height, inkLocal);
    QPDFObjectHandle stream = QPDFObjectHandle::newStream(&pdf, appearance.content.toStdString());
    QPDFObjectHandle dict = stream.getDict();
    dict.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
    dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Form"));
    dict.replaceKey("/FormType", QPDFObjectHandle::newInteger(1));
    dict.replaceKey("/BBox", numberArray({0.0, 0.0, std::max(width, 1.0), std::max(height, 1.0)}));

    QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();
    QPDFObjectHandle procSet = QPDFObjectHandle::newArray();
    procSet.appendItem(QPDFObjectHandle::newName("/PDF"));
    resources.replaceKey("/ProcSet", procSet);

    if (appearance.needsFont) {
        QPDFObjectHandle font = QPDFObjectHandle::newDictionary();
        font.replaceKey("/Type", QPDFObjectHandle::newName("/Font"));
        font.replaceKey("/Subtype", QPDFObjectHandle::newName("/Type1"));
        font.replaceKey("/BaseFont", QPDFObjectHandle::newName("/Helvetica"));
        font.replaceKey("/Encoding", QPDFObjectHandle::newName("/WinAnsiEncoding"));
        QPDFObjectHandle fonts = QPDFObjectHandle::newDictionary();
        fonts.replaceKey("/Helv", pdf.makeIndirectObject(font));
        resources.replaceKey("/Font", fonts);
    }
    if (appearance.needsAlpha) {
        QPDFObjectHandle state = QPDFObjectHandle::newDictionary();
        state.replaceKey("/Type", QPDFObjectHandle::newName("/ExtGState"));
        state.replaceKey("/ca", real(0.45));
        state.replaceKey("/BM", QPDFObjectHandle::newName("/Multiply"));
        QPDFObjectHandle states = QPDFObjectHandle::newDictionary();
        states.replaceKey("/GS0", pdf.makeIndirectObject(state));
        resources.replaceKey("/ExtGState", states);
    }
    dict.replaceKey("/Resources", resources);
    return stream;
}

QPDFObjectHandle makeAnnotation(QPDF &pdf, const AnnotationSpec &spec, QPDFObjectHandle page,
                                const QRectF &pageBox, int sequence)
{
    const QRectF pdfRect = toPdfRectangle(spec.rectangle, pageBox);
    const double width = std::max(pdfRect.width(), 1.0);
    const double height = std::max(pdfRect.height(), 1.0);

    QVector<QPointF> normalizedInk = spec.inkPath;
    if (normalizedInk.size() < 2) {
        normalizedInk = {spec.rectangle.topLeft(), spec.rectangle.bottomRight()};
    }
    QVector<QPointF> inkPdf;
    QVector<QPointF> inkLocal;
    inkPdf.reserve(normalizedInk.size());
    inkLocal.reserve(normalizedInk.size());
    for (const QPointF &point : normalizedInk) {
        const QPointF pdfPoint(pageBox.left() + point.x() * pageBox.width(),
                               pageBox.bottom() - point.y() * pageBox.height());
        inkPdf.append(pdfPoint);
        inkLocal.append(QPointF(pdfPoint.x() - pdfRect.left(), pdfPoint.y() - pdfRect.top()));
    }

    QPDFObjectHandle annotation = QPDFObjectHandle::newDictionary();
    annotation.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
    annotation.replaceKey("/Subtype", QPDFObjectHandle::newName(
        (QStringLiteral("/") + annotationTypeSubtype(spec.type)).toStdString()));
    annotation.replaceKey("/Rect", numberArray(
        {pdfRect.left(), pdfRect.top(), pdfRect.right(), pdfRect.bottom()}));
    annotation.replaceKey("/P", page);
    annotation.replaceKey("/F", QPDFObjectHandle::newInteger(kAnnotationFlagPrint));
    annotation.replaceKey("/C", colorArray(spec.color));
    annotation.replaceKey("/M", QPDFObjectHandle::newString(pdfDateText(spec.creationDate).toStdString()));
    annotation.replaceKey("/NM", QPDFObjectHandle::newString(
        QStringLiteral("averunie-%1-%2").arg(sequence).arg(
            QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdString()));
    if (!spec.author.isEmpty()) {
        annotation.replaceKey("/T", QPDFObjectHandle::newUnicodeString(spec.author.toStdString()));
    }
    if (!spec.contents.isEmpty()) {
        annotation.replaceKey("/Contents",
                              QPDFObjectHandle::newUnicodeString(spec.contents.toStdString()));
    }

    QPDFObjectHandle border = QPDFObjectHandle::newArray();
    border.appendItem(QPDFObjectHandle::newInteger(0));
    border.appendItem(QPDFObjectHandle::newInteger(0));
    border.appendItem(real(std::clamp(spec.borderWidth, 0.25, 12.0)));
    annotation.replaceKey("/Border", border);

    switch (spec.type) {
    case AnnotationType::Highlight:
    case AnnotationType::Underline:
    case AnnotationType::StrikeOut:
        annotation.replaceKey("/QuadPoints", numberArray(
            {pdfRect.left(), pdfRect.bottom(), pdfRect.right(), pdfRect.bottom(),
             pdfRect.left(), pdfRect.top(), pdfRect.right(), pdfRect.top()}));
        break;
    case AnnotationType::TextNote:
        annotation.replaceKey("/Name", QPDFObjectHandle::newName("/Comment"));
        annotation.replaceKey("/Open", QPDFObjectHandle::newBool(false));
        break;
    case AnnotationType::FreeText:
        annotation.replaceKey("/DA", QPDFObjectHandle::newString("/Helv 10 Tf 0 g"));
        break;
    case AnnotationType::Square:
    case AnnotationType::Circle: {
        QPDFObjectHandle borderStyle = QPDFObjectHandle::newDictionary();
        borderStyle.replaceKey("/W", real(std::clamp(spec.borderWidth, 0.25, 12.0)));
        borderStyle.replaceKey("/S", QPDFObjectHandle::newName("/S"));
        annotation.replaceKey("/BS", borderStyle);
        annotation.replaceKey("/IC", colorArray(spec.color));
        break;
    }
    case AnnotationType::Ink: {
        QPDFObjectHandle stroke = QPDFObjectHandle::newArray();
        for (const QPointF &point : inkPdf) {
            stroke.appendItem(real(point.x()));
            stroke.appendItem(real(point.y()));
        }
        QPDFObjectHandle inkList = QPDFObjectHandle::newArray();
        inkList.appendItem(stroke);
        annotation.replaceKey("/InkList", inkList);
        QPDFObjectHandle borderStyle = QPDFObjectHandle::newDictionary();
        borderStyle.replaceKey("/W", real(std::clamp(spec.borderWidth, 0.25, 12.0)));
        borderStyle.replaceKey("/S", QPDFObjectHandle::newName("/S"));
        annotation.replaceKey("/BS", borderStyle);
        break;
    }
    }

    QPDFObjectHandle appearance = makeAppearanceStream(pdf, spec, width, height, inkLocal);
    QPDFObjectHandle appearances = QPDFObjectHandle::newDictionary();
    appearances.replaceKey("/N", pdf.makeIndirectObject(appearance));
    annotation.replaceKey("/AP", appearances);

    return pdf.makeIndirectObject(annotation);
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
                    QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
    }
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may be damaged."));
}

Status writeOutput(QPDF &pdf, const QString &outputPath)
{
    const QFileInfo info(outputPath);
    if (!info.absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"), info.absolutePath());
    }

    const QString temporary = outputPath
        + QStringLiteral(".averunie-%1.tmp")
              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        const std::string filename = temporary.toStdString();
        QPDFWriter writer(pdf, filename.c_str());
        writer.setStreamDataMode(qpdf_s_compress);
        writer.setObjectStreamMode(qpdf_o_generate);
        writer.write();
    }

    if (QFileInfo::exists(outputPath) && !QFile::remove(outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not replace the existing output"), outputPath);
    }
    if (!QFile::rename(temporary, outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not move the output into place"), outputPath);
    }
    return {};
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

QString annotationTypeName(AnnotationType type)
{
    switch (type) {
    case AnnotationType::Highlight: return QStringLiteral("Highlight");
    case AnnotationType::Underline: return QStringLiteral("Underline");
    case AnnotationType::StrikeOut: return QStringLiteral("Strikeout");
    case AnnotationType::TextNote: return QStringLiteral("Text note");
    case AnnotationType::FreeText: return QStringLiteral("Free text");
    case AnnotationType::Square: return QStringLiteral("Rectangle");
    case AnnotationType::Circle: return QStringLiteral("Ellipse");
    case AnnotationType::Ink: return QStringLiteral("Ink");
    }
    return QStringLiteral("Unknown");
}

QString annotationTypeSubtype(AnnotationType type)
{
    switch (type) {
    case AnnotationType::Highlight: return QStringLiteral("Highlight");
    case AnnotationType::Underline: return QStringLiteral("Underline");
    case AnnotationType::StrikeOut: return QStringLiteral("StrikeOut");
    case AnnotationType::TextNote: return QStringLiteral("Text");
    case AnnotationType::FreeText: return QStringLiteral("FreeText");
    case AnnotationType::Square: return QStringLiteral("Square");
    case AnnotationType::Circle: return QStringLiteral("Circle");
    case AnnotationType::Ink: return QStringLiteral("Ink");
    }
    return QString();
}

bool isValidNormalizedRectangle(const QRectF &rectangle)
{
    const double x = rectangle.x();
    const double y = rectangle.y();
    const double width = rectangle.width();
    const double height = rectangle.height();
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height)) {
        return false;
    }
    if (width <= 0.0 || height <= 0.0) {
        return false;
    }
    return x >= -kRectangleEpsilon && y >= -kRectangleEpsilon
        && x + width <= 1.0 + kRectangleEpsilon
        && y + height <= 1.0 + kRectangleEpsilon;
}

Status AnnotationWriteRequest::validate() const
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to annotate."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the annotated PDF."));
    }
    if (pathsReferToSameFile(inputPath, outputPath)) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
    }
    if (annotations.isEmpty()) {
        return fail(QStringLiteral("No annotations"),
                    QStringLiteral("Add at least one annotation to write."));
    }
    for (const AnnotationSpec &spec : annotations) {
        if (spec.pageIndex < 0) {
            return fail(QStringLiteral("Invalid page"),
                        QStringLiteral("Annotation page indexes start at 0."));
        }
        if (!isValidNormalizedRectangle(spec.rectangle)) {
            return fail(QStringLiteral("Invalid annotation rectangle"),
                        QStringLiteral("Rectangles must be normalized to the page (0 to 1, top-left origin) with a positive width and height."));
        }
        for (const QPointF &point : spec.inkPath) {
            if (!std::isfinite(point.x()) || !std::isfinite(point.y())) {
                return fail(QStringLiteral("Invalid ink path"),
                            QStringLiteral("Ink points must be finite page coordinates."));
            }
        }
    }
    return {};
}

QString AnnotationWriteReport::summary() const
{
    QStringList lines;
    lines << QStringLiteral("Input: %1").arg(inputPath);
    lines << QStringLiteral("Output: %1").arg(outputPath);
    lines << QStringLiteral("Annotations written: %1").arg(annotationCount);
    if (pageCount >= 0) {
        lines << QStringLiteral("Pages: %1").arg(pageCount);
    }
    if (outputValidated) {
        lines << (outputOpened ? QStringLiteral("Output opened with Qt PDF.")
                               : QStringLiteral("Qt PDF could not open the output."));
    }
    if (reinspectionChecked) {
        lines << (reinspectionMatches
                      ? QStringLiteral("The written annotations were found again.")
                      : QStringLiteral("The written annotations could not be matched."));
    }
    if (!warning.isEmpty()) {
        lines << warning;
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

bool PdfAnnotationWriter::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfAnnotationWriter::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral(
        "This build was compiled without qpdf, so PDF annotations cannot be written. "
        "Install qpdf and rebuild to create annotations.");
#endif
}

Result<AnnotationWriteReport> PdfAnnotationWriter::write(const AnnotationWriteRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.inputPath);
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF annotation writing is not available"),
                unavailableReason());
#else
    // Detect signatures before touching anything: a signature would be
    // invalidated by any rewrite of the document.
    bool signaturePresent = false;
    int signatureCount = 0;
    QString signatureWarning;
    if (const auto inspection = SignatureInspector::inspect({request.inputPath, request.password})) {
        signaturePresent = inspection->isSigned();
        signatureCount = inspection->signedFieldCount();
        signatureWarning = inspection->modificationWarning();
    }
    if (signaturePresent && !request.allowSignatureInvalidation) {
        return fail(ErrorCode::General,
                    QStringLiteral("The document is signed"),
                    (signatureWarning.isEmpty()
                         ? signedPdfModificationWarning(signatureCount)
                         : signatureWarning)
                        + QStringLiteral(" Set allowSignatureInvalidation to write annotations anyway."));
    }

    QPDF pdf;
    try {
        openPdf(pdf, request.inputPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    AnnotationWriteReport report;
    report.inputPath = QFileInfo(request.inputPath).absoluteFilePath();
    report.outputPath = QFileInfo(request.outputPath).absoluteFilePath();
    report.annotationCount = static_cast<int>(request.annotations.size());
    report.signaturePresent = signaturePresent;
    report.signatureInvalidated = signaturePresent && request.allowSignatureInvalidation;
    report.warning = report.signatureInvalidated ? signatureWarning : QString();

    const SnapshotOptions snapshotOptions{/*includePageContent=*/true};
    const auto beforeSnapshot =
        DocumentPreservation::snapshot(request.inputPath, request.password, snapshotOptions);

    QVector<QRectF> expectedRectangles;
    try {
        QPDFPageDocumentHelper helper(pdf);
        auto pages = helper.getAllPages();
        report.pageCount = static_cast<int>(pages.size());

        for (const AnnotationSpec &spec : request.annotations) {
            if (spec.pageIndex >= report.pageCount) {
                return fail(QStringLiteral("Invalid page"),
                            QStringLiteral("Page %1 does not exist; the document has %2 page(s).")
                                .arg(spec.pageIndex + 1)
                                .arg(report.pageCount));
            }
        }

        int sequence = 0;
        for (const AnnotationSpec &spec : request.annotations) {
            QPDFObjectHandle page = pages[static_cast<std::size_t>(spec.pageIndex)].getObjectHandle();
            const QRectF pageBox = pageBoxOf(page);
            if (!pageBox.isValid() || pageBox.width() <= 0.0 || pageBox.height() <= 0.0) {
                return fail(ErrorCode::InvalidDocument,
                            QStringLiteral("The page has no usable page box"),
                            QStringLiteral("Page %1 has no valid MediaBox or CropBox.").arg(spec.pageIndex + 1));
            }
            expectedRectangles.append(toPdfRectangle(spec.rectangle, pageBox));

            QPDFObjectHandle annotation = makeAnnotation(pdf, spec, page, pageBox, sequence++);
            QPDFObjectHandle annotations = page.getKey("/Annots");
            if (!annotations.isArray()) {
                annotations = pdf.makeIndirectObject(QPDFObjectHandle::newArray());
                page.replaceKey("/Annots", annotations);
            }
            annotations.appendItem(annotation);
        }

        if (const Status status = writeOutput(pdf, request.outputPath); !status) {
            return std::unexpected(status.error());
        }
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The annotations could not be written"),
                    QString::fromUtf8(exception.what()));
    }

    // Prove that the write only added annotations: page count, page content,
    // metadata, outline, forms, attachments and language must be intact.
    const auto afterSnapshot =
        DocumentPreservation::snapshot(request.outputPath, request.password, snapshotOptions);
    if (beforeSnapshot && afterSnapshot) {
        PreservationExpectation expectation;
        expectation.operation = QStringLiteral("Add annotations");
        expectation.expectedPageCount = report.pageCount;
        expectation.expectAnnotationAdditions = true;
        expectation.checkPageContent = true;
        report.preservation = DocumentPreservation::compare(*beforeSnapshot, *afterSnapshot,
                                                            expectation);
        report.preservationWarnings = report.preservation.warnings();
        report.notes += report.preservationWarnings;
    } else {
        const QString reason = !beforeSnapshot
            ? beforeSnapshot.error().toString()
            : afterSnapshot.error().toString();
        report.preservationWarnings
            << QStringLiteral("Preservation could not be compared: %1").arg(reason);
        report.notes += report.preservationWarnings;
    }

    if (!request.validateOutput) {
        return report;
    }

    const PdfValidationResult validation =
        PdfValidator::validate(request.outputPath, {report.pageCount, {}, 1.0});
    report.outputValidated = validation.openChecked;
    report.outputOpened = validation.opened;
    report.notes += validation.notes;
    if (!validation.valid()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The written PDF could not be validated"),
                    validation.summary());
    }

    const auto inspection = PdfAnnotationInspector::inspect({request.outputPath, request.password});
    if (!inspection) {
        return fail(inspection.error().code,
                    QStringLiteral("The written annotations could not be re-inspected"),
                    inspection.error().detail.isEmpty() ? inspection.error().message
                                                        : inspection.error().detail);
    }

    report.reinspectionChecked = true;
    QVector<bool> used(inspection->annotations.size(), false);
    QStringList mismatches;
    for (int index = 0; index < request.annotations.size(); ++index) {
        const AnnotationSpec &spec = request.annotations.at(index);
        const QString expectedSubtype = annotationTypeSubtype(spec.type);
        const QString expectedContents = spec.contents.trimmed();
        const QRectF expectedRectangle = expectedRectangles.at(index);
        bool matched = false;
        for (int candidate = 0; candidate < inspection->annotations.size(); ++candidate) {
            if (used.at(candidate)) {
                continue;
            }
            const PdfAnnotationInfo &info = inspection->annotations.at(candidate);
            if (info.subtype != expectedSubtype || info.pageIndex != spec.pageIndex
                || info.contents != expectedContents) {
                continue;
            }
            if (std::abs(info.rectangle.left() - expectedRectangle.left()) > kRectangleTolerancePoints
                || std::abs(info.rectangle.top() - expectedRectangle.top()) > kRectangleTolerancePoints
                || std::abs(info.rectangle.width() - expectedRectangle.width()) > kRectangleTolerancePoints
                || std::abs(info.rectangle.height() - expectedRectangle.height()) > kRectangleTolerancePoints) {
                continue;
            }
            used[candidate] = true;
            matched = true;
            break;
        }
        if (!matched) {
            mismatches << QStringLiteral("%1 on page %2 (%3)")
                              .arg(annotationTypeName(spec.type))
                              .arg(spec.pageIndex + 1)
                              .arg(spec.contents.isEmpty() ? QStringLiteral("no contents")
                                                          : spec.contents);
        }
    }
    report.reinspectionMatches = mismatches.isEmpty();
    if (!report.reinspectionMatches) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The written annotations could not be verified"),
                    mismatches.join(QStringLiteral("; ")));
    }
    return report;
#endif
}

} // namespace averunie
