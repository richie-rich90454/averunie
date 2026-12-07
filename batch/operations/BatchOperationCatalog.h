#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace averunie {

/// What a batch operation expects as input.
enum class BatchInputKind
{
    Document, ///< Any format an adapter can load.
    Pdf       ///< A PDF file.
};

[[nodiscard]] QString batchInputKindName(BatchInputKind kind);

/// One concrete batch operation and the engines it needs.
///
/// The capabilities are declarative: availability is always decided by asking
/// the compiled-in engines, never by trusting this metadata alone.
struct BatchOperation
{
    QString id;
    QString displayName;
    QString description;
    BatchInputKind inputKind = BatchInputKind::Document;
    /// Output file extension, without the leading dot.
    QString outputExtension;
    bool requiresQpdf = false;
    /// Any compiled-in OCR provider satisfies this; Tesseract is the primary one.
    bool requiresOcr = false;
    bool requiresGhostscript = false;
    /// The input pages must be rendered through Qt PDF.
    bool requiresPdfRendering = false;
};

/// The operations the batch workspace really supports in this build.
class BatchOperationCatalog
{
public:
    [[nodiscard]] static QVector<BatchOperation> operations();
    [[nodiscard]] static std::optional<BatchOperation> find(const QString &id);

    /// Whether the compiled-in engines can run the operation. When they
    /// cannot, `reason` receives a user-facing explanation.
    [[nodiscard]] static bool isAvailable(const BatchOperation &operation,
                                         QString *reason = nullptr);
    [[nodiscard]] static QStringList availableIds();
};

} // namespace averunie
