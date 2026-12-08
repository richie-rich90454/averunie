#pragma once

#include <QString>
#include <QStringList>

namespace averunie {

/// Identifies the concrete family of a document independently of its file
/// extension. Detection combines the extension with magic-byte sniffing so a
/// renamed file is still handled correctly.
enum class DocumentFormat
{
    Unknown,
    Pdf,
    Png,
    Jpeg,
    Tiff,
    Bmp,
    Svg,
    Docx,
    Xlsx,
    Pptx,
    Odt,
    Ods,
    Odp,
    Epub,
    Html,
    Markdown,
    Text,
    Csv,
    Tsv,
    Xml,
    Json,
    Yaml,
    Rtf
};

struct FormatInfo
{
    DocumentFormat format = DocumentFormat::Unknown;
    QString id;
    QString displayName;
    QString mimeType;
    QStringList extensions;
};

class FormatDetector
{
public:
    /// Detect from a path, using both the extension and the file header.
    [[nodiscard]] static FormatInfo detect(const QString &path);

    /// Detect from an extension and a small header sample.
    [[nodiscard]] static FormatInfo detect(const QString &path, const QByteArray &header);

    [[nodiscard]] static FormatInfo infoFor(DocumentFormat format);
    /// Human-readable, sentence-case name for a stored format id.
    [[nodiscard]] static QString displayNameForId(const QString &id);
    [[nodiscard]] static DocumentFormat fromExtension(const QString &extension);
    [[nodiscard]] static QStringList supportedExtensions();
    [[nodiscard]] static QString fileDialogFilter();
};

} // namespace averunie
