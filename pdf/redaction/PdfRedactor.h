#pragma once

#include "pdf/redaction/RedactionTypes.h"

namespace averunie {

/// True redaction for PDF documents, backed by qpdf.
///
/// The input is never modified: the redactor always writes a separate output.
/// Content is removed from the page content streams rather than covered with a
/// black rectangle, and the result is verified before it is accepted.
///
/// Supported scope (conservative):
/// - Text shown with Tj, TJ, ' and " in page content streams and Form XObjects.
///   When any text on a text line intersects a region, every text-showing
///   operator on that line is removed, so text split across operators cannot
///   leave a fragment behind. Advances are preserved with TJ adjustments so
///   unrelated text keeps its position.
/// - Images (Do and inline images) whose placement intersects a region are
///   removed entirely, even when only part of the image overlaps.
/// - Vector paths whose painting operator (S, s, f, F, f*, B, B*, b, b*) draws a
///   path wholly inside a region are removed. Clipping paths and paths that
///   only partly overlap are left in place.
/// - Annotations whose /Rect intersects a region, widget annotations and form
///   fields whose widget rectangle intersects, and outline entries whose
///   explicit destination point intersects are removed.
/// - Unused fonts, images and other resources are pruned afterwards.
/// - With `removeMetadata`, /Info, the document XMP packet and page-level
///   /Metadata streams are removed.
///
/// Verification:
/// - The output is reopened with qpdf and re-analysed. If any text, image or
///   fully covered vector paint still intersects a region, the operation fails.
/// - Removed text is counted before and after; a removed run that is still
///   present fails the operation.
/// - When Qt PDF is available, each page is opened with QPdfDocument, its text
///   is extracted, and the same sentinel check is repeated.
/// - PdfValidator checks that the output opens, that the page count is
///   unchanged and that page sizes match the input.
/// - Any failed or inconclusive verification deletes the output and returns an
///   error. Success is never reported without verification.
///
/// Known limitations:
/// - Glyph positions are estimated from the font widths in the PDF (and a
///   conservative fallback when widths are missing). Text inside Type3 fonts,
///   vertical writing modes, and fonts without usable metrics may therefore be
///   redacted more broadly than necessary, never less.
/// - Form XObjects are modified in place. A form shared by several pages is
///   redacted for every page that uses it, which can over-redact unrelated
///   pages. The same applies to shared resource dictionaries.
/// - Pattern and shading content streams, XFA form data, JavaScript, embedded
///   files, document-level structure trees, and text drawn as vector outlines
///   are not inspected by region. Embedded files are reported as a warning
///   because they are not tied to a page region.
/// - Bookmarks with destinations that carry no explicit point (for example
///   /Fit) are kept.
/// - Removed text is decoded from the content stream without consulting
///   /ToUnicode CMaps. The structural re-analysis is still authoritative, but
///   `mustBeAbsentText` can only match text that this decoding (or Qt PDF)
///   recovers. Very short or very common removed runs may fail verification
///   conservatively rather than be reported as redacted.
/// - Annotation and outline removal is driven by their rectangles and
///   destinations. Appearance streams and outline titles that do not intersect
///   a region are not scanned for text.
/// - Page content streams are coalesced before processing, so a producer that
///   splits a token across streams is handled, but the output content stream
///   layout differs from the input.
/// - This is a best-effort content removal, not a certification for a specific
///   redaction standard.
class PdfRedactor
{
public:
    PdfRedactor() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<RedactionReport> redact(const RedactionRequest &request);
};

} // namespace averunie
