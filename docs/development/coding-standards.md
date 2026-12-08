# Coding standards

These standards describe the conventions the Averunie codebase already follows.
They are rules for consistency, not a style guide imported from elsewhere.

## Language and toolchain

- C++23 only for original application code. Do not introduce Rust, Go, Java, C#,
  Python, or JavaScript into the application build or runtime.
- One native compiler toolchain per platform: MSVC on Windows, GCC on Linux,
  Apple Clang on macOS. Never mix toolchains within a platform build.
- Use the standard library before adding a dependency. Never add a dependency for
  a few lines of code.

## Modern C++ usage

- RAII everywhere. Resources are owned by objects with deterministic lifetimes.
- Explicit ownership. Use `std::unique_ptr` for exclusive ownership and
  `std::shared_ptr` only when ownership is genuinely shared.
- No raw owning pointers. A raw pointer or reference is non-owning, and the
  surrounding code must make that clear.
- Prefer values and moves over copies. Use move semantics where it matters.
- Use `std::span` for non-owning contiguous data and `std::string_view` for
  non-owning text.
- Use `std::expected` for recoverable results. In Averunie this is wrapped as
  `Result<T>` and `Status` in `core/errors/Result.h`, with an `ErrorCode` that
  lets callers react without parsing messages.
- Use `std::filesystem` (or Qt's file classes where they are already in use) for
  filesystem work.
- Use `std::stop_token` for cancellable work, as in `BatchScheduler`.
- Avoid global mutable state. Services are created by `Application` and passed by
  pointer or reference.
- Avoid template complexity and unnecessary inheritance. A clear interface beats
  a clever one.

## Qt conventions

- Qt 6 Widgets only for the desktop UI. No QML, Qt Quick, WebEngine, or web
  frontend.
- Use `QStringLiteral` for string literals, and `tr()` in `QObject`-derived UI
  classes for user-visible text.
- Prefer model/view classes over creating one widget per row.
- Set `objectName` on widgets that are styled by a stylesheet, and
  `accessibleName`/`accessibleDescription` on interactive controls.
- Keyboard shortcuts come from `ShortcutCatalog`; register them on the action
  by id instead of hard-coding a `QKeySequence` in the widget.
- Keep processing logic out of widgets. Widgets call engines and services; they
  do not contain document parsing or recognition logic.
- Store large binary content on the filesystem, never in SQLite blobs or JSON
  frames.

## Naming

Observed and expected conventions:

| Kind | Convention | Example |
|---|---|---|
| Namespace | lowercase | `averunie` |
| Type, class, struct, enum | PascalCase | `DocumentService`, `BatchItem` |
| Enumerator | PascalCase | `BatchStatus::Running` |
| Function and method | camelCase | `openDocument`, `pageCount()` |
| Local variable and parameter | camelCase | `pageIndex`, `outputPath` |
| Member variable | `m_` prefix + camelCase | `m_document`, `m_scheduler` |
| Constant | `k` prefix + PascalCase | `kBlocksPerPage`, `kProtocolVersion` |
| File | Matches the primary type | `AccessibilityEngine.h`, `BatchQueue.cpp` |

Each header is `#pragma once` guarded and lives beside its implementation.

## Comments and documentation

- Default to no comment. Write one only when the *why* is not visible from the
  code, and keep it to one line.
- Do not narrate obvious code, and do not leave commented-out code behind.
- Public classes and non-obvious methods carry a short `///` description of their
  contract, as the existing headers do.
- Mark a deliberate shortcut with `shortcut: <the limit>, <when to upgrade>`.

## American English

All user-facing text, comments, identifiers, and documentation use American
English spelling: *color* (not colour), *behavior*, *recognize*, *normalize*,
*optimize*, *organize*, *center*, *license*, *serialize*, *canceled*/*canceling*
(one *l*), *modeling*, *catalog*.

## UI rules

- Sentence case everywhere. No full-capitalized interface text, no small caps, no
  decorative uppercase headings.
- Noto Sans is the interface font. Do not substitute another font.
- Restrained palette: white background with near-black text in the light theme,
  black with white text in the dark theme, and a restrained cobalt accent. No
  green, violet, or purple accent systems.
- No decorative dots, floating shapes, gratuitous gradients, fake progress
  indicators, unexplained icons, or inconsistent spacing.
- Every visible control must perform its advertised function. If a capability is
  unavailable, disable or hide the control and state why in plain text.
- Prefer a clear empty state and a short, honest status message over a fake result.
- Keyboard navigation, focus order, accessible names, and high contrast are
  requirements, not polish.
- Progress that cannot be measured is shown as indeterminate rather than
  invented.

## No-placeholder policy

- Never ship a control, menu item, or button that does nothing.
- Never claim full format support merely because a file can be opened.
- Never claim PDF/UA certification from automated checks.
- Never present machine-generated interpretation as established fact. Keep
  provenance and confidence attached to derived content.
- When a feature is partial, say so in the UI and in the documentation.
- Engines that are not compiled in or not configured must report
  `ExternalToolUnavailable` (or an equivalent explicit message), not silently
  return empty results.

## Error handling

- Fix root causes. Do not hide errors with empty catch blocks or silent fallbacks.
- Validate at trust boundaries: file input, archive extraction, XML parsing, and
  any user-supplied path or parameter.
- Preserve the original error context in `Error::message` and `Error::detail`.
- Treat every document as potentially malicious: never execute embedded scripts,
  never construct shell command strings from user input, and bound sizes and
  recursion.

## Tests

- New non-trivial logic (a branch, a loop, a parser, money, security, or a new
  module) gets a unit test.
- Unit tests live in `tests/unit` and use GoogleTest (vendored under
  `third_party/googletest`). Malformed-input cases go in `tests/regression`,
  engine integration tests in `tests/integration`, widget smoke tests in
  `tests/gui` (Qt Test), OCR accuracy evaluation in `tests/evaluation`, and
  optional fuzzing or benchmarks in `tests/fuzz` and `tests/performance`.
- Every accessibility rule needs positive, negative, and edge-case coverage.
- Prefer deterministic tests that do not depend on the developer's machine.
