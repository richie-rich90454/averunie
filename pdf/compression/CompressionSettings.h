#pragma once

#include <QString>

#include "core/errors/Result.h"

namespace averunie {

enum class CompressionPreset
{
    Lossless,
    Balanced,
    SmallFile,
    Maximum,
    Custom
};

enum class CompressionBackend
{
    /// qpdf writer: structural optimization only. It never resamples images.
    QpdfWriter,
    /// User-installed Ghostscript: can downsample and re-encode images.
    Ghostscript
};

enum class MetadataHandling
{
    Preserve,
    StripAll,
    RemoveXmp
};

[[nodiscard]] inline QString compressionPresetName(CompressionPreset preset)
{
    switch (preset) {
    case CompressionPreset::Lossless:
        return QStringLiteral("Lossless");
    case CompressionPreset::Balanced:
        return QStringLiteral("Balanced");
    case CompressionPreset::SmallFile:
        return QStringLiteral("Small file");
    case CompressionPreset::Maximum:
        return QStringLiteral("Maximum");
    case CompressionPreset::Custom:
        return QStringLiteral("Custom");
    }
    return QStringLiteral("Unknown");
}

[[nodiscard]] inline QString compressionBackendName(CompressionBackend backend)
{
    switch (backend) {
    case CompressionBackend::QpdfWriter:
        return QStringLiteral("qpdf");
    case CompressionBackend::Ghostscript:
        return QStringLiteral("Ghostscript");
    }
    return QStringLiteral("Unknown");
}

[[nodiscard]] inline QString metadataHandlingName(MetadataHandling handling)
{
    switch (handling) {
    case MetadataHandling::Preserve:
        return QStringLiteral("Preserve metadata");
    case MetadataHandling::StripAll:
        return QStringLiteral("Remove all metadata");
    case MetadataHandling::RemoveXmp:
        return QStringLiteral("Remove XMP metadata");
    }
    return QStringLiteral("Unknown");
}

/// Everything the compressor needs to know about how to optimize a PDF.
///
/// The image-quality fields are only applied by the Ghostscript backend.
/// qpdf's writer performs lossless structural work and never downsamples
/// images, so no preset claims a resolution reduction it cannot deliver.
struct CompressionSettings
{
    CompressionPreset preset = CompressionPreset::Lossless;

    int jpegQuality = 100;
    int colorImageDpi = 0;
    int grayImageDpi = 0;
    int monoImageDpi = 0;
    bool optimizeImages = false;

    int flateCompressionLevel = 9;
    bool generateObjectStreams = true;
    bool recompressStreams = true;
    bool linearize = false;
    MetadataHandling metadata = MetadataHandling::Preserve;

    [[nodiscard]] static CompressionSettings forPreset(CompressionPreset preset)
    {
        CompressionSettings settings;
        settings.preset = preset;
        switch (preset) {
        case CompressionPreset::Lossless:
            settings.jpegQuality = 100;
            settings.optimizeImages = false;
            settings.generateObjectStreams = true;
            settings.recompressStreams = true;
            break;
        case CompressionPreset::Balanced:
            settings.jpegQuality = 85;
            settings.colorImageDpi = 200;
            settings.grayImageDpi = 200;
            settings.monoImageDpi = 300;
            settings.optimizeImages = false;
            settings.generateObjectStreams = true;
            settings.recompressStreams = true;
            break;
        case CompressionPreset::SmallFile:
            settings.jpegQuality = 75;
            settings.colorImageDpi = 150;
            settings.grayImageDpi = 150;
            settings.monoImageDpi = 300;
            settings.optimizeImages = false;
            settings.generateObjectStreams = true;
            settings.recompressStreams = true;
            break;
        case CompressionPreset::Maximum:
            settings.jpegQuality = 70;
            settings.colorImageDpi = 150;
            settings.grayImageDpi = 150;
            settings.monoImageDpi = 300;
            settings.optimizeImages = true;
            settings.generateObjectStreams = true;
            settings.recompressStreams = true;
            break;
        case CompressionPreset::Custom:
            settings.jpegQuality = 85;
            settings.colorImageDpi = 150;
            settings.grayImageDpi = 150;
            settings.monoImageDpi = 300;
            settings.optimizeImages = false;
            settings.generateObjectStreams = true;
            settings.recompressStreams = true;
            break;
        }
        return settings;
    }

    /// The loader decides which engine performs this configuration. Image
    /// options require Ghostscript, because qpdf cannot resample images.
    [[nodiscard]] CompressionBackend backend() const
    {
        switch (preset) {
        case CompressionPreset::Maximum:
            return CompressionBackend::Ghostscript;
        case CompressionPreset::Custom:
            return optimizeImages ? CompressionBackend::Ghostscript : CompressionBackend::QpdfWriter;
        case CompressionPreset::Lossless:
        case CompressionPreset::Balanced:
        case CompressionPreset::SmallFile:
            return CompressionBackend::QpdfWriter;
        }
        return CompressionBackend::QpdfWriter;
    }

    [[nodiscard]] bool appliesImageOptions() const
    {
        return backend() == CompressionBackend::Ghostscript && optimizeImages;
    }

    /// Whether the configured operation can change image quality.
    [[nodiscard]] bool isLossy() const
    {
        if (backend() != CompressionBackend::Ghostscript) {
            return false;
        }
        return optimizeImages || jpegQuality < 100;
    }

    [[nodiscard]] QString summary() const
    {
        const CompressionBackend engine = backend();
        QString text = QStringLiteral("%1 compression. Engine: %2. Lossy: %3.")
                           .arg(compressionPresetName(preset), compressionBackendName(engine),
                                isLossy() ? QStringLiteral("yes") : QStringLiteral("no"));

        if (engine == CompressionBackend::QpdfWriter) {
            text += QStringLiteral(" qpdf recompresses streams and can generate object streams, but it never downsamples images, so image quality is unchanged.");
            if (preset != CompressionPreset::Lossless && (colorImageDpi > 0 || grayImageDpi > 0
                                                          || monoImageDpi > 0 || jpegQuality < 100)) {
                text += QStringLiteral(" The suggested image settings (JPEG quality %1; color %2 DPI, gray %3 DPI, mono %4 DPI) are not applied by qpdf; use Maximum or a custom Ghostscript configuration to enable image optimization.")
                            .arg(jpegQuality)
                            .arg(colorImageDpi)
                            .arg(grayImageDpi)
                            .arg(monoImageDpi);
            }
        } else {
            text += QStringLiteral(" Ghostscript may downsample and re-encode images.");
            if (optimizeImages) {
                text += QStringLiteral(" JPEG quality %1; color %2 DPI, gray %3 DPI, mono %4 DPI (0 DPI leaves a channel unchanged).")
                            .arg(jpegQuality)
                            .arg(colorImageDpi)
                            .arg(grayImageDpi)
                            .arg(monoImageDpi);
            } else {
                text += QStringLiteral(" Image downsampling is disabled.");
            }
        }

        if (engine == CompressionBackend::QpdfWriter) {
            text += QStringLiteral(" Object streams: %1. Flate recompression: %2. Linearization: %3.")
                        .arg(generateObjectStreams ? QStringLiteral("on") : QStringLiteral("off"),
                             recompressStreams ? QStringLiteral("on") : QStringLiteral("off"),
                             linearize ? QStringLiteral("on") : QStringLiteral("off"));
        } else {
            text += QStringLiteral(" Linearization: %1. Object stream and Flate recompression options apply only to the qpdf engine.")
                        .arg(linearize ? QStringLiteral("on") : QStringLiteral("off"));
        }
        text += QStringLiteral(" Metadata: %1.").arg(metadataHandlingName(metadata).toLower());
        return text;
    }

    [[nodiscard]] Status validate() const
    {
        if (jpegQuality < 1 || jpegQuality > 100) {
            return fail(QStringLiteral("Invalid JPEG quality"),
                        QStringLiteral("Use a value between 1 and 100."));
        }
        if (colorImageDpi < 0 || colorImageDpi > 2400 || grayImageDpi < 0 || grayImageDpi > 2400
            || monoImageDpi < 0 || monoImageDpi > 2400) {
            return fail(QStringLiteral("Invalid image resolution"),
                        QStringLiteral("Use 0 (unchanged) or a DPI value up to 2400."));
        }
        if (flateCompressionLevel < 0 || flateCompressionLevel > 9) {
            return fail(QStringLiteral("Invalid compression level"),
                        QStringLiteral("Use a Flate level between 0 and 9."));
        }
        return {};
    }

    [[nodiscard]] bool operator==(const CompressionSettings &) const = default;
};

} // namespace averunie
