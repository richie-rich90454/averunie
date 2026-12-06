#include "PdfValidator.h"

#include <QFileInfo>
#include <QtMath>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#endif

namespace averunie {
namespace {

#ifdef AVERUNIE_HAVE_QT_PDF
QString formatSize(const QSizeF &size)
{
    return QStringLiteral("%1 x %2 pt").arg(size.width(), 0, 'g', 6).arg(size.height(), 0, 'g', 6);
}
#endif

} // namespace

bool PdfValidationResult::valid() const
{
    return outputExists && problems.isEmpty()
        && (!openChecked || opened)
        && (!pageCountChecked || pageCountMatches)
        && (!pageSizesChecked || pageSizesMatch);
}

QString PdfValidationResult::summary() const
{
    QStringList parts;
    parts << (outputExists ? QStringLiteral("Output exists.") : QStringLiteral("Output is missing."));
    if (openChecked) {
        parts << (opened ? QStringLiteral("Opened with Qt PDF.") : QStringLiteral("Qt PDF could not open it."));
    }
    if (pageCountChecked) {
        parts << QStringLiteral("Pages: %1 (expected %2)%3")
                     .arg(actualPageCount)
                     .arg(expectedPageCount)
                     .arg(pageCountMatches ? QString() : QStringLiteral(" - mismatch"));
    } else if (actualPageCount >= 0) {
        parts << QStringLiteral("Pages: %1.").arg(actualPageCount);
    }
    if (pageSizesChecked) {
        parts << (pageSizesMatch ? QStringLiteral("Page sizes match.")
                                 : QStringLiteral("Page sizes differ from the source."));
    }
    for (const QString &note : notes) {
        parts << note;
    }
    for (const QString &problem : problems) {
        parts << QStringLiteral("Problem: %1").arg(problem);
    }
    return parts.join(QLatin1Char(' '));
}

bool PdfValidator::isQtPdfAvailable()
{
#ifdef AVERUNIE_HAVE_QT_PDF
    return true;
#else
    return false;
#endif
}

Result<QVector<PdfPageGeometry>> PdfValidator::readPageGeometry(const QString &path)
{
#ifndef AVERUNIE_HAVE_QT_PDF
    Q_UNUSED(path);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Qt PDF is not available"),
                QStringLiteral("This build cannot inspect PDF page geometry."));
#else
    if (!QFileInfo(path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), path);
    }
    QPdfDocument document;
    if (document.load(path) != QPdfDocument::Error::None) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Could not open the PDF"),
                    QStringLiteral("The file may be damaged, encrypted, or unsupported."));
    }

    QVector<PdfPageGeometry> pages;
    const int count = document.pageCount();
    pages.reserve(count);
    for (int index = 0; index < count; ++index) {
        pages.append(PdfPageGeometry{index, document.pagePointSize(index)});
    }
    return pages;
#endif
}

PdfValidationResult PdfValidator::validate(const QString &path,
                                           const PdfValidationExpectations &expectations)
{
    PdfValidationResult result;
    result.path = QFileInfo(path).absoluteFilePath();
    result.expectedPageCount = expectations.pageCount;

    const QFileInfo info(path);
    result.outputExists = info.isFile();
    if (!result.outputExists) {
        result.problems << QStringLiteral("The output file does not exist.");
        return result;
    }

    if (!isQtPdfAvailable()) {
        result.notes << QStringLiteral("Qt PDF is not available, so the file was not opened and its pages were not checked.");
        return result;
    }

#ifdef AVERUNIE_HAVE_QT_PDF
    QPdfDocument document;
    result.openChecked = true;
    const QPdfDocument::Error error = document.load(path);
    if (error != QPdfDocument::Error::None) {
        result.opened = false;
        result.problems << QStringLiteral("Qt PDF could not open the file (error %1).")
                               .arg(static_cast<int>(error));
        return result;
    }
    result.opened = true;
    result.actualPageCount = document.pageCount();

    if (expectations.pageCount >= 0) {
        result.pageCountChecked = true;
        result.pageCountMatches = result.actualPageCount == expectations.pageCount;
        if (!result.pageCountMatches) {
            result.problems << QStringLiteral("Expected %1 pages but found %2.")
                                   .arg(expectations.pageCount)
                                   .arg(result.actualPageCount);
        }
    }

    if (!expectations.pageSizes.isEmpty()) {
        result.pageSizesChecked = true;
        result.pageSizesMatch = true;
        if (expectations.pageSizes.size() != result.actualPageCount) {
            result.pageSizesMatch = false;
            result.problems << QStringLiteral("The page count changed, so page sizes cannot correspond.");
        } else {
            for (int index = 0; index < result.actualPageCount; ++index) {
                const QSizeF actual = document.pagePointSize(index);
                const QSizeF expected = expectations.pageSizes.at(index);
                if (qAbs(actual.width() - expected.width()) > expectations.sizeTolerancePoints
                    || qAbs(actual.height() - expected.height()) > expectations.sizeTolerancePoints) {
                    result.pageSizesMatch = false;
                    result.problems << QStringLiteral("Page %1 is %2 but was expected to be %3.")
                                           .arg(index + 1)
                                           .arg(formatSize(actual), formatSize(expected));
                    break;
                }
            }
        }
    }
#endif

    return result;
}

} // namespace averunie
