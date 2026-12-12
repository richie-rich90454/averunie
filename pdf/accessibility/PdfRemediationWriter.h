#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"

namespace averunie {

/// One figure alternate-text remediation.
///
/// A figure is addressed the way the PDF structure tree addresses content:
/// by the page it is on and the marked-content identifier (MCID) it owns. The
/// writer never guesses which figure a description belongs to; if the pair
/// does not identify exactly one Figure element the proposal is skipped.
struct FigureAltTextRemediation
{
    /// Zero-based page index.
    int pageIndex = -1;
    /// Marked-content identifier inside that page.
    int mcid = -1;
    QString altText;
};

/// One heading-level correction.
///
/// The heading structure element is addressed by page and MCID, the same way a
/// figure is. The writer only rewrites an element whose /S is a heading and
/// that owns the MCID unambiguously; anything else is skipped.
struct HeadingLevelRemediation
{
    /// Zero-based page index.
    int pageIndex = -1;
    /// Marked-content identifier inside that page.
    int mcid = -1;
    /// The corrected heading level, 1 through 6.
    int level = 0;
};

/// One table-header identification.
///
/// The table is addressed by page and the MCID of content inside it. The
/// writer maps each column index to a cell of the table's first row; a column
/// with no matching data cell is skipped rather than guessed.
struct TableHeaderRemediation
{
    /// Zero-based page index.
    int pageIndex = -1;
    /// Marked-content identifier owned somewhere inside the table.
    int mcid = -1;
    /// Zero-based column indexes in the first row to mark as header cells.
    QVector<int> headerColumns;
};

/// One link-description correction.
///
/// The link structure element is addressed by page and MCID. The writer sets
/// /Alt only when exactly one Link element owns that content.
struct LinkDescriptionRemediation
{
    /// Zero-based page index.
    int pageIndex = -1;
    /// Marked-content identifier inside that page.
    int mcid = -1;
    /// The descriptive text written to /Alt.
    QString description;
};

/// One reading-order remediation for a page.
///
/// The requested order is expressed in block ids, the same ids the document
/// model uses. The structure tree addresses content by marked-content
/// identifier, so the caller also supplies the MCID each block owns (when it
/// knows one). The writer only reorders structure elements that already exist
/// and whose MCID mapping is unambiguous; everything else is skipped and
/// reported.
struct ReadingOrderRemediation
{
    /// Zero-based page index.
    int pageIndex = -1;
    /// Block ids in the requested reading order.
    QVector<quint64> blockOrder;
    /// The marked-content identifier owned by each block id, when known.
    QHash<quint64, int> blockMcids;
};

/// A request to apply a set of accessibility remediations to a PDF.
///
/// Every field is optional. An empty language or title leaves that entry
/// untouched, so a caller can apply only the changes the user selected.
struct PdfRemediationRequest
{
    QString inputPath;
    QString outputPath;
    /// Password for an encrypted input. It is never logged or stored.
    QString password;
    /// Written to the catalog /Lang entry, for example "en-US".
    QString language;
    /// Written to the information dictionary /Title and, when the document
    /// has an XMP packet with a title, to its dc:title.
    QString title;
    /// When set, writes ViewerPreferences /DisplayDocTitle true so readers
    /// show the document title instead of the file name.
    bool setDisplayDocTitle = false;
    /// Figure descriptions to apply, each keyed by page and MCID.
    QVector<FigureAltTextRemediation> figureAltTexts;
    /// Heading-level corrections, each keyed by page and MCID.
    QVector<HeadingLevelRemediation> headingLevels;
    /// Table-header markings, each keyed by page and an MCID inside the table.
    QVector<TableHeaderRemediation> tableHeaders;
    /// Link descriptions, each keyed by page and MCID.
    QVector<LinkDescriptionRemediation> linkDescriptions;
    /// Reading-order changes, one per page.
    QVector<ReadingOrderRemediation> readingOrders;
    /// A signed document is refused unless this is set explicitly.
    bool allowSignatureInvalidation = false;
    /// Reopen the output with qpdf and read every written value back.
    bool validateOutput = true;

    [[nodiscard]] Status validate() const;
};

/// One remediation the writer applied or skipped.
struct RemediationEntry
{
    /// Stable kind name: "language", "title", "display-doc-title", "xmp-title",
    /// "figure-alt-text", or "reading-order".
    QString kind;
    /// What was done, or why it was skipped.
    QString detail;
    /// The value found in the document before the change.
    QString before;
    /// The value that was written, or would have been written.
    QString after;
};

/// The outcome of a write.
struct PdfRemediationReport
{
    QString inputPath;
    QString outputPath;
    int pageCount = -1;
    /// Whether a signature was detected in the input.
    bool signaturePresent = false;
    /// Whether the caller allowed the write despite that signature.
    bool signatureInvalidated = false;
    /// The signature warning, when one applies.
    QString warning;
    QVector<RemediationEntry> applied;
    QVector<RemediationEntry> skipped;
    /// Whether the written file was reopened and its values read back.
    bool outputReopened = false;
    bool pageCountMatches = false;
    bool languageReadBack = false;
    bool titleReadBack = false;
    /// How many written figure descriptions were found again.
    int altTextsReadBack = 0;
    /// How many written heading levels were found again.
    int headingLevelsReadBack = 0;
    /// How many written table header cells were found again.
    int tableHeadersReadBack = 0;
    /// How many written link descriptions were found again.
    int linkDescriptionsReadBack = 0;
    /// How many written reading orders were found again.
    int readingOrdersReadBack = 0;
    QStringList notes;

    [[nodiscard]] int appliedCount() const { return static_cast<int>(applied.size()); }
    [[nodiscard]] int skippedCount() const { return static_cast<int>(skipped.size()); }
    [[nodiscard]] QString summary() const;
};

/// One marked-content item recorded for a page.
struct McidContentItem
{
    /// Marked-content identifier inside the page.
    int mcid = -1;
    /// Role of the single structure element that owns the MCID, when known.
    QString ownerRole;
    /// The text drawn inside the marked content, whitespace-normalized.
    QString text;
    /// True when the MCID was found in the page's content stream, false when
    /// only the structure tree references it.
    bool presentInContent = false;
};

/// The marked-content items of one page, in content order.
///
/// The list is built from the page's /StructParents content items, the /K
/// entries of the structure tree and the marked-content operators in the page
/// content stream. Content-stream order comes first; structure-tree MCIDs that
/// the stream never marks are appended in structure order.
struct PageMcidContent
{
    QVector<McidContentItem> items;

    /// The recorded item for `mcid`, or null when the page has none.
    [[nodiscard]] const McidContentItem *find(int mcid) const;
    [[nodiscard]] bool contains(int mcid) const { return find(mcid) != nullptr; }
};

/// One canonical block that could not be mapped to an MCID, and why.
struct UnmappedBlock
{
    quint64 blockId = 0;
    int pageIndex = -1;
    QString reason;
};

/// The verified block-to-MCID mapping for a document.
///
/// ## Mapping rule
///
/// A canonical Block is mapped to an MCID only when the mapping can be
/// verified against the page's recorded marked content:
/// - Its `sourceReference` names an MCID, and that MCID exists on the block's
///   page. Accepted forms are `mcid:<n>`, `mcid=<n>`, an optional
///   `page:<p>` qualifier, or a bare integer.
/// - Otherwise its whitespace-normalized text equals the extracted text span of
///   exactly one marked-content item on the block's page.
///
/// A block with no sourceReference and no unique text match is left unmapped
/// and reported in `unmapped`. The 1-based `Block::readingOrder` is never used
/// as an MCID: it describes the block's position in the canonical model, not
/// the marked-content identifier a structure element owns.
struct BlockMcidMapping
{
    QHash<quint64, int> blockMcids;
    QVector<UnmappedBlock> unmapped;

    /// The verified MCID for `blockId`, or -1 when the block was not mapped.
    [[nodiscard]] int mcidFor(quint64 blockId) const;
};

/// Reads each page's marked-content items in content order, with their owner
/// role and extracted text.
///
/// Without qpdf this fails with ExternalToolUnavailable.
[[nodiscard]] Result<QHash<int, PageMcidContent>> readPageMcidContent(
    const QString &pdfPath, const QString &password = {});

/// Maps the blocks of `document` to MCIDs using the rule documented on
/// BlockMcidMapping. `pages` is the marked content read from the same PDF.
[[nodiscard]] BlockMcidMapping mapBlocksToMcids(
    const Document &document, const QHash<int, PageMcidContent> &pages);

/// Applies a limited, verifiable set of accessibility remediations to a PDF.
///
/// What it can do safely:
/// - Set the document language in the catalog /Lang entry.
/// - Write the document title into the information dictionary and into an
///   existing XMP dc:title (the XMP packet is updated only when it already has
///   a title element or an rdf:Description to insert one into).
/// - Set ViewerPreferences /DisplayDocTitle.
/// - Add /Alt text to a Figure structure element that is identified
///   unambiguously by page and MCID.
/// - Rewrite a heading structure element's /S from H&lt;n&gt; to a validated level.
/// - Mark first-row table cells as /TH with /Scope when the table's /TD cells
///   map to the requested columns.
/// - Set /Alt on a Link structure element identified by page and MCID.
/// - Reorder an existing structure tree's /K arrays so a page's structure
///   order matches a requested block order. Only elements whose MCID mapping
///   is unambiguous and that share one /K array are reordered; the page
///   content itself is never changed.
///
/// What it deliberately cannot do:
/// - It does not create a structure tree, tag content, or invent MCIDs.
/// - It checks every targeted MCID against the page's recorded marked content
///   (/StructParents content items, /K entries and the content stream); an
///   MCID that the page does not record is skipped rather than guessed.
/// - It does not restructure the document, insert missing headings or table
///   cells, or change contrast. It only corrects values that already exist.
/// - It does not claim PDF/UA conformance.
///
/// Every write goes to a separate output path; the input is never modified.
/// Signed documents are refused unless the caller explicitly allows it.
/// Without qpdf every call fails with ExternalToolUnavailable.
class PdfRemediationWriter
{
public:
    PdfRemediationWriter() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<PdfRemediationReport> write(
        const PdfRemediationRequest &request);
};

} // namespace averunie
