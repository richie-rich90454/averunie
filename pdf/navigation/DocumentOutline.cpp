#include "DocumentOutline.h"

#include <QFileInfo>
#include <QModelIndex>
#include <QVariant>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfBookmarkModel>
#include <QPdfDocument>
#endif

namespace averunie {
namespace {

#ifdef AVERUNIE_HAVE_QT_PDF
OutlineItem buildItem(const QPdfBookmarkModel &model, const QModelIndex &index, int pageCount)
{
    OutlineItem item;
    item.title = index.data(static_cast<int>(QPdfBookmarkModel::Role::Title)).toString();

    const QVariant page = index.data(static_cast<int>(QPdfBookmarkModel::Role::Page));
    bool resolved = false;
    const int pageIndex = page.toInt(&resolved);
    // A destination outside the document is as unusable as a missing one.
    item.pageIndex = resolved && pageIndex >= 0 && pageIndex < pageCount ? pageIndex : -1;

    const int childCount = model.rowCount(index);
    item.children.reserve(static_cast<std::size_t>(childCount));
    for (int row = 0; row < childCount; ++row) {
        item.children.push_back(buildItem(model, model.index(row, 0, index), pageCount));
    }
    return item;
}
#endif

} // namespace

OutlineExtraction DocumentOutline::extract(const QString &pdfPath, const QString &password)
{
    OutlineExtraction result;
    if (pdfPath.isEmpty() || !QFileInfo::exists(pdfPath)) {
        result.unavailableReason = QStringLiteral("The PDF file does not exist.");
        return result;
    }

#ifndef AVERUNIE_HAVE_QT_PDF
    Q_UNUSED(password);
    result.unavailableReason =
        QStringLiteral("This build was compiled without Qt PDF, so the outline cannot be read.");
    return result;
#else
    QPdfDocument pdf;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (!password.isEmpty()) {
        pdf.setPassword(password);
    }
#else
    Q_UNUSED(password);
#endif

    const QPdfDocument::Error error = pdf.load(pdfPath);
    switch (error) {
    case QPdfDocument::Error::None:
        break;
    case QPdfDocument::Error::IncorrectPassword:
    case QPdfDocument::Error::UnsupportedSecurityScheme:
        result.unavailableReason = QStringLiteral("This PDF is password protected.");
        return result;
    default:
        result.unavailableReason = QStringLiteral("The PDF could not be opened.");
        return result;
    }

    QPdfBookmarkModel model;
    model.setDocument(&pdf);

    const int topLevelCount = model.rowCount();
    result.items.reserve(static_cast<std::size_t>(topLevelCount));
    for (int row = 0; row < topLevelCount; ++row) {
        result.items.push_back(buildItem(model, model.index(row, 0), pdf.pageCount()));
    }
    if (result.items.empty()) {
        result.unavailableReason = QStringLiteral("This PDF has no outline.");
    }
    return result;
#endif
}

} // namespace averunie
