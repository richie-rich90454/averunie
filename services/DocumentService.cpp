#include "DocumentService.h"

#include <QDebug>
#include <QFileInfo>

namespace averunie {

DocumentService::DocumentService(FormatRegistry *registry, Database *database, QObject *parent)
    : QObject(parent), m_registry(registry), m_database(database)
{
}

Result<Document> DocumentService::open(const QString &path, const LoadOptions &options)
{
    if (m_registry == nullptr) {
        return fail(QStringLiteral("Document loading is unavailable"));
    }
    const QFileInfo fileInfo(path);
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        return fail(QStringLiteral("The document does not exist"),
                    QStringLiteral("%1 could not be found.").arg(path));
    }

    auto result = m_registry->load(fileInfo.absoluteFilePath(), options);
    if (!result) {
        return result;
    }

    m_document = std::move(*result);
    m_format = FormatDetector::detect(fileInfo.absoluteFilePath());

    if (m_database != nullptr && m_database->isOpen()) {
        if (auto status = m_database->addRecentDocument(fileInfo.absoluteFilePath(),
                                                        fileInfo.fileName(), m_format.id);
            !status) {
            qWarning() << "Could not remember the recent document:" << status.error().toString();
        }
        emit recentDocumentsChanged();
    }
    Document opened = *m_document;
    emit documentOpened(fileInfo.absoluteFilePath(), opened.pageCount());
    return opened;
}

void DocumentService::close()
{
    if (!m_document.has_value()) {
        return;
    }
    m_document.reset();
    m_format = {};
    emit documentClosed();
}

QString DocumentService::currentPath() const
{
    return m_document.has_value() ? m_document->sourcePath : QString();
}

QVector<RecentDocument> DocumentService::recentDocuments(int limit) const
{
    if (m_database == nullptr || !m_database->isOpen()) {
        return {};
    }
    return m_database->recentDocuments(limit);
}

void DocumentService::removeRecentDocument(const QString &path)
{
    if (m_database != nullptr && m_database->isOpen()) {
        if (auto status = m_database->removeRecentDocument(path); !status) {
            qWarning() << "Could not remove the recent document:" << status.error().toString();
        }
        emit recentDocumentsChanged();
    }
}

void DocumentService::clearRecentDocuments()
{
    if (m_database != nullptr && m_database->isOpen()) {
        if (auto status = m_database->clearRecentDocuments(); !status) {
            qWarning() << "Could not clear the recent documents:" << status.error().toString();
        }
        emit recentDocumentsChanged();
    }
}

} // namespace averunie
