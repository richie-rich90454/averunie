# Security policy

Averunie processes untrusted documents entirely locally. It has no network
code, no telemetry, and no cloud services, so a vulnerability has to be
exploited on the machine where the file is opened.

## Supported versions

The latest release and the current `main` branch receive fixes. Older builds
are not supported.

## Reporting a vulnerability

Please do not open a public issue for a security problem. Use GitHub's private
vulnerability reporting (Security → Report a vulnerability) for this
repository, or contact the maintainer through the repository owner profile.

Include the affected version or commit, the input that triggers the problem,
the expected and observed behavior, and whether a document is required. Do not
include third-party documents you are not allowed to share; a minimized
synthetic file is enough.

You can expect an acknowledgement within a week and a fix or a documented
mitigation as soon as the issue is understood.

## Scope

In scope: unsafe document parsing, ZIP/XML extraction escapes, path traversal,
memory-safety bugs in the processing engines, temporary-file leaks, and
anything that could execute embedded content or contact the network.

Out of scope: the absence of optional engines (for example OCR without language
data), limitations that are documented in the interface, and issues that
require a modified local build.
