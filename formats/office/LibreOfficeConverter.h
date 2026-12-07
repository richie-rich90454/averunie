#pragma once

#include <QString>
#include <QStringList>

#include <atomic>

#include "core/errors/Result.h"

namespace averunie {

class SettingsService;

/// Limits and cancellation for an optional LibreOffice conversion.
struct LibreOfficeConversionOptions
{
    static constexpr int kDefaultTimeoutMs = 120'000;
    static constexpr int kMinimumTimeoutMs = 1'000;
    static constexpr int kMaximumTimeoutMs = 30 * 60'000;

    /// Hard wall-clock limit for the external process.
    int timeoutMs = kDefaultTimeoutMs;
    /// Optional cooperative cancellation, polled while the process runs.
    const std::atomic_bool *cancelRequested = nullptr;
};

/// Converts Office documents to PDF with a user-installed LibreOffice.
///
/// LibreOffice is never bundled; the executable path always comes from the
/// user's configuration. The process is started with QProcess and an explicit
/// argument list (never a shell command string), uses a private temporary
/// profile so the user's LibreOffice profile is untouched, is bounded by a
/// timeout, can be canceled, and has its output validated. When the tool is not
/// configured or missing, every conversion fails with
/// ErrorCode::ExternalToolUnavailable.
class LibreOfficeConverter
{
public:
    LibreOfficeConverter() = default;
    explicit LibreOfficeConverter(QString executablePath);
    explicit LibreOfficeConverter(const SettingsService &settings);

    [[nodiscard]] QString executablePath() const { return m_executablePath; }
    void setExecutablePath(QString executablePath);
    void loadFromSettings(const SettingsService &settings);

    [[nodiscard]] bool isAvailable() const;

    /// Converts `inputPath` to a PDF written at `outputPath` and returns that
    /// path. The source document is never modified.
    [[nodiscard]] Result<QString> convertToPdf(
        const QString &inputPath, const QString &outputPath,
        const LibreOfficeConversionOptions &options = {}) const;

    /// The exact argument list passed to LibreOffice. Public so callers and
    /// tests can verify that no shell string is ever constructed.
    [[nodiscard]] static QStringList conversionArguments(const QString &inputPath,
                                                         const QString &outputDirectory,
                                                         const QString &profileDirectory);

    /// Checks that a conversion really produced a non-empty PDF.
    [[nodiscard]] static Status validatePdfOutput(const QString &pdfPath);

    /// Clamps a requested timeout into the supported range.
    [[nodiscard]] static int normalizedTimeoutMs(int requested);

private:
    QString m_executablePath;
};

} // namespace averunie
