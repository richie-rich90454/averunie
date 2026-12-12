#pragma once

#include <QString>

#include "ExportTypes.h"
#include "core/domain/DocumentModel.h"

namespace averunie {

/// Converts a canonical Document into portable output files.
///
/// Every export is validated after it is written and reports exactly what it
/// preserved, what it could not represent, and any warnings. The exporter never
/// modifies the source document.
class DocumentExporter
{
public:
    DocumentExporter() = default;

    [[nodiscard]] ExportResult exportDocument(const Document &document,
                                              ExportFormat format,
                                              const QString &outputPath,
                                              const ExportOptions &options = ExportOptions{}) const;

    /// File extension, without the leading dot, used for a format.
    [[nodiscard]] static QString defaultExtension(ExportFormat format);

    /// Human-readable format name for menus and file dialogs.
    [[nodiscard]] static QString formatName(ExportFormat format);

    /// True when the export writes several files into a directory instead of
    /// one file at the given path.
    [[nodiscard]] static bool isMultiFile(ExportFormat format);
};

} // namespace averunie
