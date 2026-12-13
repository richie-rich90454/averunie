# Governance

Averunie is a small open-source project. This document describes how it makes
decisions so contributors know what to expect.

## Roles

- **Contributors** submit issues, documentation, tests, and code.
- **Reviewers** are contributors with a record of careful reviews. Any
  maintainer may ask a reviewer for an opinion.
- **Maintainers** merge changes, cut releases, and administer the repository.
  The current maintainer is the repository owner.

Anyone can become a maintainer through sustained, high-quality contributions
and by being trusted with the review of other people's work.

## Decision making

- Day-to-day decisions use lazy consensus: a proposal in an issue or pull
  request proceeds unless someone raises a substantive objection.
- Architectural changes are discussed in an issue first and recorded in
  `docs/architecture/decisions.md`.
- When consensus fails, maintainers decide, and the reasoning is written in the
  issue or decision record.
- Changes must respect the project's non-negotiables: offline operation,
  document privacy, honest capability reporting, no network code, and
  GPL-compatible licensing.

## Review and merging

Every change is reviewed for correctness, tests, accessibility, licensing, and
cross-platform impact. A change is merged when it builds without new warnings,
its tests pass, and at least one maintainer approves it.

## Releases

Releases follow Semantic Versioning. A release requires a full test pass on
Windows, Linux, and macOS, an updated changelog and dependency inventory, and
a signed-off package for each platform. The release checklist lives in the
documentation tree.

## Code of conduct

Participation is governed by [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md). Issues
about conduct are handled privately by maintainers.
