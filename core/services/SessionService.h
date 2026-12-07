#pragma once

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/services/SettingsService.h"

namespace averunie {

/// One document of a saved session: its path and the reading position reached
/// in it. Positions are stored as a page index plus the same opaque location
/// string that BookmarkService keeps, so they stay compatible.
struct SessionDocument
{
    QString path;
    int pageIndex = 0;
    QString location;
};

/// A saved session plus the paths that could not be restored.
struct SessionState
{
    QVector<SessionDocument> documents;
    QString activePath;
    /// Filled by SessionService::load() with documents whose file is gone.
    QStringList missingPaths;
};

/// Persists the ordered set of open documents, the active document, and each
/// document's reading position as one JSON value in the settings store.
///
/// The whole session is written with a single settings update, so SQLite makes
/// the write atomic: a crash either keeps the previous session or stores the
/// new one, never a half-written list. Duplicate paths are collapsed and
/// unreadable or corrupted JSON restores an empty session instead of throwing.
///
/// The implementation is inline in this header because the build lists sources
/// explicitly and this service must be usable without a CMakeLists change;
/// SessionService.cpp keeps the conventional translation-unit pairing.
class SessionService
{
public:
    static constexpr const char *kSessionKey = "session/openDocuments";

    explicit SessionService(SettingsService *settings) : m_settings(settings) {}

    void save(const SessionState &state);
    [[nodiscard]] SessionState load() const;
    void clear();

    /// Absolute, cleaned path. Existing files use their canonical path so
    /// different spellings of the same document compare equal.
    [[nodiscard]] static QString normalizedPath(const QString &path);
    [[nodiscard]] static bool samePath(const QString &left, const QString &right);

private:
    [[nodiscard]] static QString pathKey(const QString &path);
    [[nodiscard]] static QString encode(const SessionState &state);
    [[nodiscard]] static SessionState decode(const QString &json);

    SettingsService *m_settings = nullptr;
};

inline QString SessionService::normalizedPath(const QString &path)
{
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo info(path);
    const QString absolute =
        info.exists() ? info.canonicalFilePath() : info.absoluteFilePath();
    return QDir::cleanPath(absolute);
}

inline QString SessionService::pathKey(const QString &path)
{
    const QString normalized = normalizedPath(path);
#ifdef Q_OS_WIN
    // Windows paths are case-insensitive, so duplicates must be too.
    return normalized.toLower();
#else
    return normalized;
#endif
}

inline bool SessionService::samePath(const QString &left, const QString &right)
{
    if (left.isEmpty() || right.isEmpty()) {
        return false;
    }
    return pathKey(left) == pathKey(right);
}

inline QString SessionService::encode(const SessionState &state)
{
    QJsonArray documents;
    QStringList seen;
    for (const SessionDocument &document : state.documents) {
        const QString path = normalizedPath(document.path);
        if (path.isEmpty()) {
            continue;
        }
        const QString key = pathKey(path);
        if (seen.contains(key)) {
            continue;
        }
        seen.append(key);

        QJsonObject entry;
        entry.insert(QStringLiteral("path"), path);
        entry.insert(QStringLiteral("page"), qMax(0, document.pageIndex));
        if (!document.location.isEmpty()) {
            entry.insert(QStringLiteral("location"), document.location);
        }
        documents.append(entry);
    }

    QString activePath;
    for (const QJsonValue value : documents) {
        const QString path = value.toObject().value(QStringLiteral("path")).toString();
        if (samePath(path, state.activePath)) {
            activePath = path;
            break;
        }
    }
    if (activePath.isEmpty() && !documents.isEmpty()) {
        activePath = documents.first().toObject().value(QStringLiteral("path")).toString();
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("active"), activePath);
    root.insert(QStringLiteral("documents"), documents);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

inline SessionState SessionService::decode(const QString &json)
{
    SessionState state;
    QJsonParseError error;
    const QJsonDocument parsed = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !parsed.isObject()) {
        return state;
    }

    const QJsonObject root = parsed.object();
    const QJsonValue documentsValue = root.value(QStringLiteral("documents"));
    if (documentsValue.isArray()) {
        QStringList seen;
        for (const QJsonValue value : documentsValue.toArray()) {
            if (!value.isObject()) {
                continue;
            }
            const QJsonObject entry = value.toObject();
            const QJsonValue pathValue = entry.value(QStringLiteral("path"));
            if (!pathValue.isString()) {
                continue;
            }
            const QString path = normalizedPath(pathValue.toString());
            if (path.isEmpty()) {
                continue;
            }
            const QString key = pathKey(path);
            if (seen.contains(key)) {
                continue;
            }
            seen.append(key);

            SessionDocument document;
            document.path = path;
            document.pageIndex = qMax(0, entry.value(QStringLiteral("page")).toInt(0));
            document.location = entry.value(QStringLiteral("location")).toString();
            state.documents.append(document);
        }
    }
    state.activePath = root.value(QStringLiteral("active")).toString();
    return state;
}

inline void SessionService::save(const SessionState &state)
{
    if (m_settings == nullptr) {
        return;
    }
    m_settings->setValue(QString::fromLatin1(kSessionKey), encode(state));
}

inline SessionState SessionService::load() const
{
    SessionState state;
    if (m_settings == nullptr) {
        return state;
    }
    const QString json = m_settings->stringValue(QString::fromLatin1(kSessionKey));
    if (json.isEmpty()) {
        return state;
    }

    state = decode(json);

    QVector<SessionDocument> available;
    for (const SessionDocument &document : state.documents) {
        const QFileInfo info(document.path);
        if (info.exists() && info.isFile()) {
            available.append(document);
        } else {
            state.missingPaths.append(document.path);
        }
    }
    state.documents = available;

    if (state.documents.isEmpty()) {
        state.activePath.clear();
        return state;
    }
    bool activeFound = false;
    for (const SessionDocument &document : state.documents) {
        if (samePath(document.path, state.activePath)) {
            activeFound = true;
            break;
        }
    }
    if (!activeFound) {
        state.activePath = state.documents.first().path;
    }
    return state;
}

inline void SessionService::clear()
{
    if (m_settings != nullptr) {
        m_settings->remove(QString::fromLatin1(kSessionKey));
    }
}

} // namespace averunie
