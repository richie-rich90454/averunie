#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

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
    /// or "figure-alt-text".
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
    QStringList notes;

    [[nodiscard]] int appliedCount() const { return static_cast<int>(applied.size()); }
    [[nodiscard]] int skippedCount() const { return static_cast<int>(skipped.size()); }
    [[nodiscard]] QString summary() const;
};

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
///
/// What it deliberately cannot do:
/// - It does not create a structure tree, tag content, or invent MCIDs.
/// - It does not verify that an MCID is really present in the page content
///   stream; it matches the structure tree only.
/// - It does not correct heading order, table headers, link descriptions,
///   reading order, or contrast. Those need human judgment and are not
///   written here.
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
