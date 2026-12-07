#pragma once

#include <QString>

#include <vector>

#include "core/domain/DocumentModel.h"

namespace averunie {

/// The outline a document exposes, plus why it is missing when it is.
struct OutlineExtraction
{
    std::vector<OutlineItem> items;
    /// Empty when extraction ran; a user-facing explanation otherwise.
    QString unavailableReason;

    [[nodiscard]] bool isEmpty() const { return items.empty(); }
};

/// Reads the PDF outline (bookmarks) into the format-independent tree.
///
/// An entry whose destination cannot be resolved keeps pageIndex -1 instead
/// of guessing a page.
class DocumentOutline
{
public:
    [[nodiscard]] static OutlineExtraction extract(const QString &pdfPath,
                                                   const QString &password = {});
};

} // namespace averunie
