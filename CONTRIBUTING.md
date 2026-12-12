# Contributing

Thanks for helping Averunie. The project is a C++23/Qt 6 Widgets desktop
application, and every contribution must keep it fully offline: no network
code, no telemetry, and no remote resources.

## Before you start

- Read [PLAN.md](PLAN.md) for the product vision and
  [docs/architecture/overview.md](docs/architecture/overview.md) for the
  current structure.
- Follow [docs/development/coding-standards.md](docs/development/coding-standards.md).
- Open an issue for a large change so the design can be discussed first.

## Building and testing

The build instructions are in [docs/development/building.md](docs/development/building.md).
On Windows:

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

A change is ready when the project builds without new warnings and the test
suite passes. Add tests for new behavior; a feature without a test is treated
as unverified.

## What we look for

- Correct, readable code over clever code.
- Honest behavior: never claim a feature works when it is unavailable, and
  always report what an operation preserved, changed, or lost.
- Validation at trust boundaries (documents are untrusted input).
- Accessibility for the application itself: keyboard operation, accessible
  names, light/dark/high-contrast themes, and sentence-case interface text.
- No new dependency without a license review and a recorded version.

## Commits

Use conventional commits with American English, for example:

```text
feat(pdf): add page-label writing with read-back verification
fix(ocr): run recognition before reading the iterator
test(gui): cover signature verification reporting
```

Keep each commit focused and the working tree buildable.

## Reporting

Use GitHub issues for bugs and feature requests. For security problems, follow
[SECURITY.md](SECURITY.md) instead of opening a public issue.
