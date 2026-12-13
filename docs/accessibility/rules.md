# Accessibility rules

Averunie runs three automated accessibility checks over different inputs:

- `AccessibilityEngine` evaluates the canonical document model (`Document`).
- `ContrastAnalyzer` measures text contrast (WCAG 2.2) and adds the
  `contrast.text` rule.
- `PdfStructureAnalyzer` (in `PdfStructureReport`) evaluates a tagged-PDF
  structure tree read through qpdf.

All three are deterministic: the same input always produces the same findings.

**Averunie does not certify PDF/UA, WCAG, or Section 508 conformance.** The
rules below are automated, advisory checks. They can point at likely problems,
but passing them is not proof of conformance and failing them is not a formal
conformance verdict. Human review is required. `PdfStructureReport` always
reports `claimsPdfUaCertification() == false`, and the UI never presents a
finding as a certification.

## Finding model

Each finding (`core/domain/AccessibilityFinding.h`) carries:

- `ruleId`, `title`, and `description`
- `severity`: Info, Minor, Moderate, Serious, or Critical
- `status`: Passed, Failed, Needs review, Not applicable, or Not checked
- `pageIndex` (0-based, or -1 for a document-level finding) and `blockId`
- `evidence`, `explanation`, and `remediation`
- `confidence` (numeric value plus a level)
- `reviewStatus`: `Automatic` for passed and not-applicable results,
  `Unreviewed` otherwise

A rule may produce one summary finding, one finding per problem, or both.

## Document-model rules (`AccessibilityEngine`)

The engine evaluates nine rules: `document/title`, `document/language`,
`headings/sequence`, `headings/empty`, `images/alt-text`, `tables/headers`,
`links/labels`, `pages/text`, and `reading-order/sequence`. The last one runs
only when structure-tree hints are supplied (the Document workspace's
Structure tab feeds them into the Accessibility workspace).

### `document/title` - Document title is present

- **Severity:** Serious
- **Checks:** whether `Metadata::title`, trimmed, is non-empty.
- **Outcomes:** Failed (no title) or Passed (title present).
- **Location:** document level.
- **Confidence:** certain.
- **Limit:** it verifies presence only, not that the title is descriptive or
  unique.

### `document/language` - Document language is set

- **Severity:** Serious
- **Checks:** whether `Metadata::language`, trimmed, is non-empty.
- **Outcomes:** Failed or Passed.
- **Location:** document level.
- **Confidence:** certain.
- **Limit:** it does not verify that the language tag is well formed or that it
  matches the actual text.

### `headings/sequence` - Heading levels are valid and sequential

- **Severity:** Serious
- **Checks:** every `Heading` block in reading order.
  - A level outside 1-6 fails.
  - If the first heading has level greater than 1, it produces a *Needs review*
    result (confidence 0.6), because the document may intentionally start lower.
  - A jump of more than one level below the previous heading fails.
- **Outcomes:** Failed per problem, Needs review for a first heading below level
  1, Not applicable when there are no headings, or Passed when no problem was
  found.
- **Limit:** it does not judge whether the chosen levels match the visual or
  logical hierarchy, and it only sees blocks already classified as headings by
  the adapter.

### `headings/empty` - Headings contain text

- **Severity:** Moderate
- **Checks:** `Heading` blocks whose trimmed text is empty.
- **Outcomes:** Failed per empty heading, Not applicable when there are no
  headings, or Passed when every heading has text.
- **Confidence:** certain.

### `images/alt-text` - Images have alternative text

- **Severity:** Serious
- **Checks:** `Image` blocks whose `ImageData::altText`, trimmed, is empty.
- **Outcomes:** Failed per image (confidence 0.9), Not applicable when there are
  no image blocks, or Passed when every image has alternative text.
- **Limit:** it cannot tell whether the alternative text is meaningful, too
  long, duplicated, or whether the image is decorative and should be excluded
  from the structure instead.

### `tables/headers` - Tables have header cells

- **Severity:** Serious
- **Checks:** `Table` blocks.
  - If the table has no rows, no columns, or no cells, it produces *Needs
    review* (confidence 0.4), because the geometry could not be read.
  - If no cell is marked as a header, it fails (confidence 0.8).
- **Outcomes:** Failed per table without header cells, Needs review per
  unreadable table, Not applicable when there are no tables, or Passed when every
  table has header cells.
- **Limit:** it only checks that at least one cell is marked as a header. It does
  not verify that the header cells are correct, complete, or associated with the
  right data cells, and it does not evaluate complex or nested tables.

### `links/labels` - Links have labels

- **Severity:** Moderate
- **Checks:** `Link` blocks whose link label and block text, trimmed, are both
  empty.
- **Outcomes:** Failed per unlabeled link (confidence 0.9), Not applicable when
  there are no links, or Passed when every link has text.
- **Limit:** it does not judge whether the label describes the destination, and
  it does not flag generic labels such as "click here".

### `pages/text` - Pages contain extractable text

- **Severity:** Serious
- **Checks:** whether each page has machine-readable text, from page plain text
  or from block text, text spans, table cells, or list items.
  - A page with no text and no blocks produces *Needs review* (confidence 0.5),
    because it may be intentionally blank.
  - A page with content but no extractable text fails (confidence 0.85),
    because it may be a scanned image.
- **Outcomes:** Failed or Needs review per page, Not applicable when the
  document has no pages, or Passed when every page has text.
- **Limit:** it cannot tell whether the text is accurate, whether it belongs to
  the right visual location, or whether a page is blank on purpose. Text produced
  by a poor OCR pass still counts as text.

### `reading-order/sequence` - Reading order follows the visual order

- **Severity:** Serious
- **Requires:** structure-tree hints from the Document workspace's Structure
  tab, mapping page content (MCIDs) to document blocks.
- **Checks:** for each hinted page, compares the block order in the PDF
  structure tree with the geometric reading order derived from the block
  rectangles (top-to-bottom, left-to-right with a 2% overlap tolerance).
  - Structure order that matches the geometric order passes (confidence 0.6
    when overlapping blocks make the visual order ambiguous, certain
    otherwise).
  - A mismatch is reported for review (confidence 0.6, or 0.4 when the
    geometry is ambiguous), not failed outright.
  - A page whose hinted blocks are missing from the model or lack usable
    geometry is reported for review (confidence 0.3).
  - A page with fewer than two ordered blocks passes trivially.
- **Outcomes:** Passed, Needs review, or Not applicable per page.
- **Limit:** it only compares an existing tagged order against a geometric
  heuristic. It does not prove that either order is semantically correct, and
  it cannot evaluate pages without structure hints.

## Contrast rule (`ContrastAnalyzer`)

`ContrastAnalyzer` implements WCAG 2.2 relative luminance, source-over
compositing of transparent text onto its background, the contrast ratio,
large-text detection (at least 18 pt, or 14 pt when bold), and the required
ratios (3:1 for large text, 4.5:1 otherwise). It reports the AAA target of 7:1
without requiring it.

### `contrast.text` - Text contrast is sufficient

- **Checks:** every text span that declares a color, measured against an
  **assumed white page background**, because the document model does not carry a
  background color.
- **Outcomes:** Failed when the ratio is below the required minimum, Passed when
  it meets it, Not applicable when no span declares a color.
- **Needs review:** a span that would fail against white is reported for review
  rather than failed outright when the real background could differ; unknown
  text sizes also need review.
- **Limit:** the white-background assumption can both miss real failures (dark
  background) and over-report (light text on a dark background).

### Image contrast estimation

`ContrastAnalyzer::analyzeImage` estimates the two most common quantized colors
of an image and returns a `ContrastResult`. The verdict is **Needs review**
when the image has more than two dominant colors, when those colors cover too
little of the image, when the colors are spread across many values, or when the
two dominant colors are too close to be a reliable text/background pair.

## PDF structure rules (`PdfStructureAnalyzer`)

These rules read the tagged-PDF structure tree through qpdf and evaluate ten
checks. They are exercised by tests and the `PdfStructureReport` library, and
the Document workspace's Structure inspector tab shows the report. The
Accessibility workspace shows the document-model and contrast findings.

| Rule id | Check | Severity |
|---|---|---|
| `pdf-structure/title` | The PDF provides a document title | Serious |
| `pdf-structure/language` | The PDF declares its primary language | Serious |
| `pdf-structure/marked` | The catalog sets `/MarkInfo /Marked` to true | Serious |
| `pdf-structure/tagged` | A `/StructTreeRoot` with readable elements exists | Critical |
| `pdf-structure/headings` | Headings use H1..H6 without skipping a level | Serious |
| `pdf-structure/figure-alt` | Every Figure has `/Alt` or is decorative | Serious |
| `pdf-structure/table-headers` | Every Table contains at least one TH cell | Serious |
| `pdf-structure/link-description` | Every Link has `/Alt` or tagged content | Moderate |
| `pdf-structure/reading-order` | Content elements reference MCIDs and no MCID is used twice | Serious |
| `pdf-structure/form-labels` | Every form field has a `/TU` tooltip | Moderate |

The structure reader is bounded: it caps depth (64) and element count (20,000),
drops cyclic and duplicate references, and records truncation in notes. Without
qpdf, reading fails with `ExternalToolUnavailable` and the report says so rather
than inventing results.

## What is Needs review

A result is Needs review when an automated rule cannot decide it safely:

- `headings/sequence`: the first heading is below H1.
- `tables/headers`: the table geometry could not be read.
- `pages/text`: a page is empty and may be intentionally blank.
- `reading-order/sequence`: the structure order differs from the geometric
  order, the geometry is ambiguous, or the hinted blocks are missing or lack
  geometry.
- `contrast.text`: the real background may differ from the assumed white, or
  the text size is unknown.
- Image contrast: the dominant colors are ambiguous.
- `pdf-structure/headings`: a bare `H` role states no level, or the first
  heading is below H1.
- `pdf-structure/reading-order`: an element references MCIDs but its page could
  not be resolved.

Needs review means a person must look at the evidence and decide; it is never
silently treated as a pass.

## What cannot be decided automatically

The engines evaluate only what their inputs expose. They cannot establish:

- Whether reading order is semantically correct. `reading-order/sequence`
  compares the structure-tree order with a geometric heuristic, and only when
  hints are supplied; agreement does not prove the logical order is right.
- Whether the title, alt text, link text, or language tag are meaningful or
  correct, only that they are present.
- Whether a table's headers are semantically correct or properly associated with
  its caption.
- Whether extracted text is accurate, or whether a blank page is intentional.
- Whether a document meets any clause of PDF/UA, WCAG, or Section 508.

These require human judgment or capabilities the engines do not have yet.

## Remediation

`RemediationEngine` turns findings into reviewable proposals and applies only
the ones a user selects. It supports setting a document title, setting a
document language, adding image alternative text, fixing heading levels, marking
table headers, improving link descriptions, adjusting contrast, reordering
blocks to the geometric reading order, and setting document metadata.

- A proposal carries the `before` and `after` values, so a person can compare
  them before anything changes.
- Everything happens on an in-memory copy of the `Document`. The opened file is
  never written, and no remediated document is saved back over the source.
- Each applied change is logged with its exact previous value, and
  `RemediationEngine::undo` restores them newest-first.
- Automated remediation does not certify PDF/UA conformance.

The Accessibility workspace shows findings with their evidence, explanation, and
suggested remediation, can navigate to the affected page, and opens the
remediation dialog for the current document.

A separate PDF-level writer (`pdf/accessibility/PdfRemediationWriter`) can set
the catalog language, write the document title and `DisplayDocTitle`, apply
unambiguous figure alternative text, correct heading levels, mark table header
cells, set link descriptions, and persist reading-order changes to a new PDF,
then reopen it and read the values back. It refuses signed documents unless
invalidation is explicitly allowed. The Accessibility workspace builds a write
plan from applied proposals when the Structure tab supplied page hints. It
requires existing tagged structure and an unambiguous owning element; it does
not create tags, headings, table cells, or links, and contrast changes are
proposal-only.
