#pragma once

#include <QKeySequence>
#include <QList>
#include <QString>
#include <QStringList>

class QAction;

namespace averunie {

/// One documented application shortcut.
struct ShortcutEntry
{
    QString id;
    QKeySequence sequence;
    QString description;
};

/// The single source of truth for the application's keyboard shortcuts.
///
/// The catalog is intentionally UI-independent: MainWindow (or any other
/// owner) looks an entry up by id and applies it to its QAction, so the
/// documented table, the defaults and the conflict report never drift apart.
class ShortcutCatalog
{
public:
    ShortcutCatalog() = default;
    explicit ShortcutCatalog(QList<ShortcutEntry> entries);

    [[nodiscard]] const QList<ShortcutEntry> &entries() const { return m_entries; }
    [[nodiscard]] bool contains(const QString &id) const;
    [[nodiscard]] QKeySequence sequence(const QString &id) const;
    [[nodiscard]] QString description(const QString &id) const;

    /// Copies the shortcut and the status tip of `id` onto `action`.
    /// Does nothing when the id is unknown or the action is null.
    void registerAction(const QString &id, QAction *action) const;

    /// Returns one readable line per pair of entries that share a sequence.
    [[nodiscard]] QStringList conflicts() const;

    /// The documented defaults for Averunie.
    [[nodiscard]] static ShortcutCatalog defaultCatalog();

private:
    QList<ShortcutEntry> m_entries;
};

} // namespace averunie
