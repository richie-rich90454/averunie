#pragma once

#include <QString>

#include <atomic>
#include <optional>

#include "core/errors/Result.h"
#include "pdf/compression/CompressionSettings.h"
#include "pdf/validation/PdfValidator.h"

namespace averunie {

struct CompressionRequest
{
    QString inputPath;
    QString outputPath;
    CompressionSettings settings;
    /// Required when settings.backend() is Ghostscript.
    QString ghostscriptExecutable;

    [[nodiscard]] Status validate() const;
};

/// What actually happened to one PDF, including honest size accounting.
struct CompressionReport
{
    QString inputPath;
    QString outputPath;
    qint64 originalSize = 0;
    qint64 newSize = 0;
    /// newSize - originalSize. Negative means the file shrank.
    qint64 deltaBytes = 0;
    /// Signed percentage relative to the original size.
    double percentChange = 0.0;
    bool lossy = false;
    /// Unknown when the engine does not report it.
    std::optional<int> imagesOptimized;
    std::optional<int> imagesResampled;
    QString settingsSummary;
    PdfValidationResult validation;
    QString message;

    [[nodiscard]] bool succeeded() const { return validation.valid(); }
    [[nodiscard]] QString sizeSummary() const;
    [[nodiscard]] QString percentSummary() const;
    [[nodiscard]] QString imageSummary() const;
    [[nodiscard]] QString toPlainText() const;
};

/// Compresses PDFs with qpdf's writer or a user-installed Ghostscript.
///
/// qpdf handles lossless structural optimization only; it does not downsample
/// images. Ghostscript is launched with QProcess and a separate argument list,
/// never through a shell.
class PdfCompressor
{
public:
    PdfCompressor() = default;

    PdfCompressor(const PdfCompressor &) = delete;
    PdfCompressor &operator=(const PdfCompressor &) = delete;

    [[nodiscard]] static bool isQpdfAvailable();
    [[nodiscard]] static bool isGhostscriptAvailable(const QString &executable);
    [[nodiscard]] static QString findGhostscript();

    [[nodiscard]] Result<CompressionReport> compress(const CompressionRequest &request);

    /// Cooperative cancellation. A running Ghostscript process is terminated.
    void requestCancel() { m_cancelRequested.store(true); }
    void resetCancel() { m_cancelRequested.store(false); }
    [[nodiscard]] bool isCancelRequested() const { return m_cancelRequested.load(); }

private:
    [[nodiscard]] Result<CompressionReport> compressWithQpdf(
        const CompressionRequest &request, const PdfValidationExpectations &expectations);
    [[nodiscard]] Result<CompressionReport> compressWithGhostscript(
        const CompressionRequest &request, const PdfValidationExpectations &expectations);
    [[nodiscard]] CompressionReport makeReport(
        const CompressionRequest &request, const PdfValidationExpectations &expectations,
        bool lossy, std::optional<int> imagesOptimized,
        std::optional<int> imagesResampled) const;

    std::atomic<bool> m_cancelRequested{false};
};

} // namespace averunie
