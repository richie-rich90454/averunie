# Accessibility rules

Averunie's accessibility engine is implemented in
`processing/accessibility/AccessibilityEngine.cpp` and evaluated over the
canonical document model (`Document`), not over a PDF tag tree. It is
deterministic: the same document always produces the same findings.

**Averunie does not certify PDF/UA compliance.** The rules below are automated,
advisory checks. They can point at likely problems, but passing them is not proof
of conformance to PDF/UA, WCAG, Section 508, or any other standard, and failing
them is not a formal conformance verdict. Human review is required.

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

## Implemented rules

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
- **Outcomes:** Failed or Needs review per page, Not applicable when the document
  has no pages, or Passed when every page has text.
- **Limit:** it cannot tell whether the text is accurate, whether it belongs to
  the right visual location, or whether a page is blank on purpose. Text
  produced by a poor OCR pass still counts as text.

## What cannot be decided automatically

The engine evaluates only what the canonical model exposes. It does not inspect
the PDF structure tree or tag tree, and it cannot establish:

- Whether reading order is correct (block reading order is stored but not
  checked).
- Whether the document is tagged, or whether tags are correct.
- Whether text contrast, color dependence, font size, or layout complexity are
  acceptable.
- Whether the title, alt text, link text, or language tag are meaningful or
  correct, only that they are present.
- Whether a table's headers are semantically correct, or whether a table is
  properly associated with its caption.
- Whether form fields have accessible labels, or whether annotations are
  accessible.
- Whether blank pages are intentional, or whether extracted text is accurate.
- Whether the document meets any clause of PDF/UA, WCAG, or Section 508.

These require human judgment or capabilities the engine does not have yet.

## Remediation

Findings include a suggested remediation string, but the current UI does not
apply changes to the document. The Accessibility workspace shows the finding,
its evidence, its explanation, and the suggested remediation text, and can
navigate to the affected page in the document workspace. No automated
remediation, preview, or undo exists yet.
