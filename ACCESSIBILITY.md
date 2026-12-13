# Accessibility

Averunie serves people who depend on accessible documents, so accessibility
is a product requirement in two directions: the documents it processes and the
application itself.

## What Averunie does for documents

- Inspects structure, headings, language, title, image descriptions, table
  headers, link labels, and reading order, with findings that distinguish
  certain results from ones that need human review.
- Analyzes text contrast against WCAG 2.2 and proposes a corrected foreground
  color that meets the required ratio.
- Writes verified remediations into a new PDF: title, language, heading
  levels, table headers, link descriptions, figure alternative text, and
  structure reading order.
- Produces searchable PDFs from scanned pages through OCR, with a reviewable
  correction workspace before export.
- Never certifies PDF/UA or any other standard. Automated checks cannot prove
  conformance, and the application says so wherever it reports results.

## What Averunie does for its own interface

- Keyboard operation for every workspace, with documented shortcuts and a
  shortcut reference in Settings.
- Accessible names and descriptions on interactive controls, enforced by a GUI
  accessibility test that walks the widget tree.
- Light, dark, and high-contrast themes; the high-contrast accent reaches
  14.7:1 against black (WCAG AAA for normal text).
- Scalable interface text through the platform font size, sentence-case
  labels, and no color-only status indicators.
- Screen-reader support through Qt's native accessibility interfaces.

## Known limitations

- Rendering PDF pages inside the viewer depends on Qt PDF's accessibility
  support; the structural inspectors are the primary accessible route into a
  document.
- Text-to-speech uses the operating system voices and is currently
  implemented for Windows (SAPI). Other platforms report speech unavailable.
- Automated contrast analysis over images returns "needs review" when colors
  are ambiguous instead of guessing.

## Reporting an accessibility problem

Open a GitHub issue with the "bug" template and mention accessibility. If the
problem concerns a document you cannot share, describe the document type and
steps instead; a minimized synthetic example is welcome. Security-related
reports belong in [SECURITY.md](SECURITY.md).
