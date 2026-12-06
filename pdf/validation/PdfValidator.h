#pragma once

#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"

namespace averunie {

struct PdfPageGeometry
{
    int index = 0;
    QSizeF sizePoints;
};

struct PdfValidationExpectations
{
    /// Expected number of pages, or -1 to skip the check.
    int pageCount = -1;
    /// Expected page sizes in points. Empty to skip the check.
    QVector<QSizeF> pageSizes;
    double sizeTolerancePoints = 1.0;
};

/// Structured outcome of validating a produced PDF.
///
/// `openChecked` distinguishes "could not check" from "checked and failed":
/// when Qt PDF is not part of the build only the existence check runs, and the
/// result says so instead of pretending the file was verified.
struct PdfValidationResult
{
    QString path;
    bool outputExists = false;
    bool openChecked = false;
    bool opened = false;
    bool pageCountChecked = false;
    bool pageCountMatches = false;
    bool pageSizesChecked = false;
    bool pageSizesMatch = false;
    int expectedPageCount = -1;
    int actualPageCount = -1;
    QStringList problems;
    QStringList notes;

    [[nodiscard]] bool valid() const;
    [[nodiscard]] QString summary() const;
};

class PdfValidator
{
public:
    [[nodiscard]] static bool isQtPdfAvailable();

    /// Page sizes through QPdfDocument. Fails when Qt PDF is unavailable.
    [[nodiscard]] static Result<QVector<PdfPageGeometry>> readPageGeometry(const QString &path);

    [[nodiscard]] static PdfValidationResult validate(
        const QString &path, const PdfValidationExpectations &expectations = {});
};

} // namespace averunie
