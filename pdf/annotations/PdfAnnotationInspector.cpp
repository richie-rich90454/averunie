#include "PdfAnnotationInspector.h"

#include <QDate>
#include <QFileInfo>
#include <QPointF>
#include <QTime>
#include <QTimeZone>

#include <exception>
#include <string>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#endif

namespace averunie {
namespace {

constexpr int kMaxAnnotations = 100000;

#ifdef AVERUNIE_HAVE_QPDF

// qpdf's accessors are non-const, so handles are always taken and kept by
// value. A handle is a cheap reference to the underlying object.

QString objectText(QPDFObjectHandle object)
{
    if (object.isString()) {
        try {
            return QString::fromStdString(object.getUTF8Value()).trimmed();
        } catch (const std::exception &) {
            return QString::fromStdString(object.getStringValue()).trimmed();
        }
    }
    if (object.isName()) {
        QString name = QString::fromStdString(object.getName());
        if (name.startsWith(QLatin1Char('/'))) {
            name.remove(0, 1);
        }
        return name;
    }
    return {};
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

bool hasNormalAppearance(QPDFObjectHandle annotation)
{
    QPDFObjectHandle normal = annotation.getKey("/AP").getKey("/N");
    // A single appearance is a stream; one per state is a dictionary.
    return normal.isStream() || normal.isDictionary();
}

int integerValue(QPDFObjectHandle object)
{
    return object.isInteger() ? static_cast<int>(object.getIntValue()) : 0;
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

#endif // AVERUNIE_HAVE_QPDF

} // namespace

AnnotationSubtype classifyAnnotationSubtype(const QString &subtype)
{
    QString name = subtype.trimmed();
    if (name.startsWith(QLatin1Char('/'))) {
        name.remove(0, 1);
    }
    if (name == QStringLiteral("Text")) return AnnotationSubtype::Text;
    if (name == QStringLiteral("Link")) return AnnotationSubtype::Link;
    if (name == QStringLiteral("FreeText")) return AnnotationSubtype::FreeText;
    if (name == QStringLiteral("Line")) return AnnotationSubtype::Line;
    if (name == QStringLiteral("Square")) return AnnotationSubtype::Square;
    if (name == QStringLiteral("Circle")) return AnnotationSubtype::Circle;
    if (name == QStringLiteral("Polygon")) return AnnotationSubtype::Polygon;
    if (name == QStringLiteral("PolyLine")) return AnnotationSubtype::PolyLine;
    if (name == QStringLiteral("Highlight")) return AnnotationSubtype::Highlight;
    if (name == QStringLiteral("Underline")) return AnnotationSubtype::Underline;
    if (name == QStringLiteral("Squiggly")) return AnnotationSubtype::Squiggly;
    if (name == QStringLiteral("StrikeOut")) return AnnotationSubtype::StrikeOut;
    if (name == QStringLiteral("Stamp")) return AnnotationSubtype::Stamp;
    if (name == QStringLiteral("Caret")) return AnnotationSubtype::Caret;
    if (name == QStringLiteral("Ink")) return AnnotationSubtype::Ink;
    if (name == QStringLiteral("Popup")) return AnnotationSubtype::Popup;
    if (name == QStringLiteral("FileAttachment")) return AnnotationSubtype::FileAttachment;
    if (name == QStringLiteral("Sound")) return AnnotationSubtype::Sound;
    if (name == QStringLiteral("Movie")) return AnnotationSubtype::Movie;
    if (name == QStringLiteral("Widget")) return AnnotationSubtype::Widget;
    if (name == QStringLiteral("Screen")) return AnnotationSubtype::Screen;
    if (name == QStringLiteral("PrinterMark")) return AnnotationSubtype::PrinterMark;
    if (name == QStringLiteral("TrapNet")) return AnnotationSubtype::TrapNet;
    if (name == QStringLiteral("Watermark")) return AnnotationSubtype::Watermark;
    if (name == QStringLiteral("3D")) return AnnotationSubtype::Model3D;
    if (name == QStringLiteral("Redact")) return AnnotationSubtype::Redact;
    return AnnotationSubtype::Unknown;
}

QString annotationSubtypeName(AnnotationSubtype subtype)
{
    switch (subtype) {
    case AnnotationSubtype::Text: return QStringLiteral("Text note");
    case AnnotationSubtype::Link: return QStringLiteral("Link");
    case AnnotationSubtype::FreeText: return QStringLiteral("Free text");
    case AnnotationSubtype::Line: return QStringLiteral("Line");
    case AnnotationSubtype::Square: return QStringLiteral("Rectangle");
    case AnnotationSubtype::Circle: return QStringLiteral("Ellipse");
    case AnnotationSubtype::Polygon: return QStringLiteral("Polygon");
    case AnnotationSubtype::PolyLine: return QStringLiteral("Polyline");
    case AnnotationSubtype::Highlight: return QStringLiteral("Highlight");
    case AnnotationSubtype::Underline: return QStringLiteral("Underline");
    case AnnotationSubtype::Squiggly: return QStringLiteral("Squiggly underline");
    case AnnotationSubtype::StrikeOut: return QStringLiteral("Strikeout");
    case AnnotationSubtype::Stamp: return QStringLiteral("Stamp");
    case AnnotationSubtype::Caret: return QStringLiteral("Caret");
    case AnnotationSubtype::Ink: return QStringLiteral("Ink");
    case AnnotationSubtype::Popup: return QStringLiteral("Popup");
    case AnnotationSubtype::FileAttachment: return QStringLiteral("File attachment");
    case AnnotationSubtype::Sound: return QStringLiteral("Sound");
    case AnnotationSubtype::Movie: return QStringLiteral("Movie");
    case AnnotationSubtype::Widget: return QStringLiteral("Form widget");
    case AnnotationSubtype::Screen: return QStringLiteral("Screen");
    case AnnotationSubtype::PrinterMark: return QStringLiteral("Printer mark");
    case AnnotationSubtype::TrapNet: return QStringLiteral("Trap network");
    case AnnotationSubtype::Watermark: return QStringLiteral("Watermark");
    case AnnotationSubtype::Model3D: return QStringLiteral("3D");
    case AnnotationSubtype::Redact: return QStringLiteral("Redaction");
    case AnnotationSubtype::Unknown: break;
    }
    return QStringLiteral("Unknown");
}

QString annotationFlagsDescription(int flags)
{
    QStringList parts;
    if ((flags & kAnnotationFlagInvisible) != 0) parts << QStringLiteral("Invisible");
    if ((flags & kAnnotationFlagHidden) != 0) parts << QStringLiteral("Hidden");
    if ((flags & kAnnotationFlagPrint) != 0) parts << QStringLiteral("Print");
    if ((flags & kAnnotationFlagNoZoom) != 0) parts << QStringLiteral("No zoom");
    if ((flags & kAnnotationFlagNoRotate) != 0) parts << QStringLiteral("No rotate");
    if ((flags & kAnnotationFlagNoView) != 0) parts << QStringLiteral("No view");
    if ((flags & kAnnotationFlagReadOnly) != 0) parts << QStringLiteral("Read-only");
    if ((flags & kAnnotationFlagLocked) != 0) parts << QStringLiteral("Locked");
    if ((flags & kAnnotationFlagToggleNoView) != 0) parts << QStringLiteral("Toggle no view");
    if ((flags & kAnnotationFlagLockedContents) != 0) parts << QStringLiteral("Locked contents");
    return parts.isEmpty() ? QStringLiteral("None") : parts.join(QStringLiteral(", "));
}

QDateTime parseAnnotationDate(const QString &value)
{
    QString text = value.trimmed();
    if (text.startsWith(QLatin1String("D:"))) {
        text.remove(0, 2);
    }
    int digits = 0;
    while (digits < text.size() && text.at(digits).isDigit()) {
        ++digits;
    }
    if (digits < 4) {
        return {};
    }

    const QString numbers = text.left(digits);
    const int year = numbers.left(4).toInt();
    const int month = digits >= 6 ? numbers.mid(4, 2).toInt() : 1;
    const int day = digits >= 8 ? numbers.mid(6, 2).toInt() : 1;
    const int hour = digits >= 10 ? numbers.mid(8, 2).toInt() : 0;
    const int minute = digits >= 12 ? numbers.mid(10, 2).toInt() : 0;
    const int second = digits >= 14 ? numbers.mid(12, 2).toInt() : 0;

    const QDate date(year, month, day);
    const QTime time(hour, minute, second);
    if (!date.isValid() || !time.isValid()) {
        return {};
    }

    QDateTime result(date, time, QTimeZone(QTimeZone::UTC));
    const QString zone = text.mid(digits);
    if (!zone.isEmpty() && (zone.at(0) == QLatin1Char('+') || zone.at(0) == QLatin1Char('-'))) {
        QString offset = zone.mid(1);
        offset.remove(QLatin1Char('\''));
        const int offsetHours = offset.left(2).toInt();
        const int offsetMinutes = offset.size() >= 4 ? offset.mid(2, 2).toInt() : 0;
        int seconds = offsetHours * 3600 + offsetMinutes * 60;
        // A positive offset means the stored time is ahead of UTC.
        if (zone.at(0) == QLatin1Char('+')) {
            seconds = -seconds;
        }
        result = result.addSecs(seconds);
    }
    return result;
}

bool PdfAnnotationInfo::isHidden() const
{
    return (flags & (kAnnotationFlagInvisible | kAnnotationFlagHidden | kAnnotationFlagNoView)) != 0;
}

bool PdfAnnotationInfo::isPrinted() const
{
    return (flags & kAnnotationFlagPrint) != 0;
}

QRectF PdfAnnotationInfo::normalizedRectangle() const
{
    if (!pageBox.isValid() || pageBox.width() <= 0.0 || pageBox.height() <= 0.0
        || !rectangle.isValid()) {
        return {};
    }
    const qreal x = (rectangle.left() - pageBox.left()) / pageBox.width();
    const qreal width = rectangle.width() / pageBox.width();
    // PDF space has a bottom-left origin; the document model uses top-left.
    const qreal y = (pageBox.bottom() - rectangle.bottom()) / pageBox.height();
    const qreal height = rectangle.height() / pageBox.height();
    return QRectF(x, y, width, height);
}

Annotation PdfAnnotationInfo::toDocumentAnnotation(ObjectId id) const
{
    Annotation annotation;
    annotation.id = id;
    annotation.subtype = subtype;
    annotation.contents = contents;
    annotation.author = author;
    annotation.pageIndex = pageIndex;
    annotation.bounds.source = rectangle;
    annotation.bounds.normalized = normalizedRectangle();
    annotation.bounds.valid = rectangle.isValid();
    return annotation;
}

QString PdfAnnotationInfo::summaryLine() const
{
    QStringList parts;
    parts << (subtype.isEmpty() ? QStringLiteral("Annotation") : subtype);
    if (pageIndex >= 0) {
        parts << QStringLiteral("page %1").arg(pageIndex + 1);
    }
    if (!author.isEmpty()) {
        parts << author;
    }
    if (!contents.isEmpty()) {
        parts << contents;
    }
    return parts.join(QStringLiteral(", "));
}

int PdfAnnotationInspection::atRiskCount() const
{
    int count = 0;
    for (const PdfAnnotationInfo &annotation : annotations) {
        if (!annotation.hasAppearance) {
            ++count;
        }
    }
    return count;
}

AnnotationPreservation PdfAnnotationInspection::preservation() const
{
    if (!checked) {
        return AnnotationPreservation::NotInspected;
    }
    if (annotations.isEmpty()) {
        return AnnotationPreservation::NoAnnotations;
    }
    if (!inspectedWithQpdf) {
        return AnnotationPreservation::AtRisk;
    }
    return atRiskCount() > 0 ? AnnotationPreservation::AtRisk
                            : AnnotationPreservation::Preserved;
}

QString PdfAnnotationInspection::preservationWarning() const
{
    switch (preservation()) {
    case AnnotationPreservation::NotInspected:
        return QStringLiteral("Annotations were not inspected.");
    case AnnotationPreservation::NoAnnotations:
        return {};
    case AnnotationPreservation::AtRisk:
        return QStringLiteral(
            "Annotations are present. Some have no appearance stream, so they may not display after a rewrite. "
            "Deleting or cropping pages can drop the annotations on those pages, and modifying a signed document invalidates its signature.");
    case AnnotationPreservation::Preserved:
        break;
    }
    return QStringLiteral(
        "Annotations are present. A structural rewrite through qpdf keeps them, but deleting or cropping pages can drop "
        "the annotations on those pages, and modifying a signed document invalidates its signature.");
}

QString PdfAnnotationInspection::summary() const
{
    QStringList lines;
    lines << QStringLiteral("File: %1").arg(path);
    lines << (opened ? QStringLiteral("Opened: yes.") : QStringLiteral("Opened: no."));
    if (!checked) {
        lines << QStringLiteral("Annotations: not inspected.");
    } else if (annotations.isEmpty()) {
        lines << QStringLiteral("Annotations: none.");
    } else {
        lines << QStringLiteral("Annotations: %1 (%2 without appearance stream).")
                     .arg(count())
                     .arg(atRiskCount());
        for (const PdfAnnotationInfo &annotation : annotations) {
            lines << QStringLiteral("- %1").arg(annotation.summaryLine());
        }
    }
    const QString warning = preservationWarning();
    if (!warning.isEmpty()) {
        lines << warning;
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PdfAnnotationInspectionRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    return {};
}

bool PdfAnnotationInspector::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfAnnotationInspector::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral(
        "This build was compiled without qpdf. Qt PDF can display annotations but exposes no API to list them, "
        "so install qpdf and rebuild to inspect annotations.");
#endif
}

Result<PdfAnnotationInspection> PdfAnnotationInspector::inspect(
    const PdfAnnotationInspectionRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

    PdfAnnotationInspection result;
    result.path = QFileInfo(request.path).absoluteFilePath();

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF annotation inspection is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.path, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        result.opened = true;
        result.inspectedWithQpdf = true;
        result.checked = true;

        QPDFPageDocumentHelper helper(pdf);
        auto pages = helper.getAllPages();
        int pageIndex = 0;
        int widgetCount = 0;
        int hiddenCount = 0;
        bool truncated = false;
        for (auto &page : pages) {
            QPDFObjectHandle pageHandle = page.getObjectHandle();
            QRectF pageBox = rectangleFrom(pageHandle.getKey("/MediaBox"));
            if (!pageBox.isValid()) {
                pageBox = rectangleFrom(pageHandle.getKey("/CropBox"));
            }
            QPDFObjectHandle annotations = pageHandle.getKey("/Annots");
            if (annotations.isArray()) {
                for (int index = 0; index < annotations.getArrayNItems(); ++index) {
                    if (result.annotations.size() >= kMaxAnnotations) {
                        truncated = true;
                        break;
                    }
                    QPDFObjectHandle object = annotations.getArrayItem(index);
                    if (!object.isDictionary()) {
                        continue;
                    }
                    PdfAnnotationInfo info;
                    info.pageIndex = pageIndex;
                    info.subtype = objectText(object.getKey("/Subtype"));
                    info.kind = classifyAnnotationSubtype(info.subtype);
                    info.contents = objectText(object.getKey("/Contents"));
                    info.author = objectText(object.getKey("/T"));
                    info.modifiedRaw = objectText(object.getKey("/M"));
                    info.modified = parseAnnotationDate(info.modifiedRaw);
                    info.flags = integerValue(object.getKey("/F"));
                    info.rectangle = rectangleFrom(object.getKey("/Rect"));
                    info.pageBox = pageBox;
                    info.hasAppearance = hasNormalAppearance(object);
                    if (info.kind == AnnotationSubtype::Widget) {
                        ++widgetCount;
                    }
                    if (info.isHidden()) {
                        ++hiddenCount;
                    }
                    result.annotations.push_back(info);
                }
            }
            if (truncated) {
                break;
            }
            ++pageIndex;
        }

        if (result.annotations.isEmpty()) {
            result.notes << QStringLiteral("No annotations were found on any page.");
        }
        if (widgetCount > 0) {
            result.notes << QStringLiteral(
                "%1 annotation(s) are form widgets; the Forms panel lists their fields.").arg(widgetCount);
        }
        if (hiddenCount > 0) {
            result.notes << QStringLiteral(
                "%1 annotation(s) are marked hidden or not viewable.").arg(hiddenCount);
        }
        if (truncated) {
            result.notes << QStringLiteral(
                "Only the first %1 annotations were listed.").arg(kMaxAnnotations);
        }
        result.notes << QStringLiteral(
            "Averunie cannot create or edit annotations yet; this is a read-only list.");
        return result;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF annotations could not be inspected"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie

