#pragma once

#include <QObject>
#include <QString>
#include <QVector>

#include <optional>

#include "core/domain/DocumentModel.h"
#include "core/errors/Result.h"
#include "document/detection/FormatDetector.h"
#include "formats/DocumentAdapter.h"
#include "storage/database/Database.h"

namespace averunie {

/// Coordinates opening documents and keeps the current document session.
///
/// It is deliberately widget-free so that the GUI, the CLI, and the worker all
/// share exactly the same loading behavior.
class DocumentService : public QObject
{
    Q_OBJECT

public:
    DocumentService(FormatRegistry *registry, Database *database, QObject *parent = nullptr);

    Result<Document> open(const QString &path, const LoadOptions &options = {});
    void close();

    [[nodiscard]] bool hasDocument() const { return m_document.has_value(); }
    [[nodiscard]] const std::optional<Document> &currentDocument() const { return m_document; }
    [[nodiscard]] const FormatInfo &currentFormat() const { return m_format; }
    [[nodiscard]] QString currentPath() const;

    [[nodiscard]] QVector<RecentDocument> recentDocuments(int limit = 20) const;
    void removeRecentDocument(const QString &path);
    void clearRecentDocuments();

signals:
    void documentOpened(const QString &path, int pageCount);
    void documentClosed();
    void recentDocumentsChanged();

private:
    FormatRegistry *m_registry = nullptr;
    Database *m_database = nullptr;
    std::optional<Document> m_document;
    FormatInfo m_format;
};

} // namespace averunie
