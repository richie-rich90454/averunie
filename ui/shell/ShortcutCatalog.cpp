#include "ShortcutCatalog.h"

#include <QAction>
#include <QSet>
#include <QtGlobal>

#include <algorithm>
#include <utility>

namespace averunie {

ShortcutCatalog::ShortcutCatalog(QList<ShortcutEntry> entries)
    : m_entries(std::move(entries))
{
    QSet<QString> ids;
    for (const ShortcutEntry &entry : std::as_const(m_entries)) {
        Q_ASSERT_X(!ids.contains(entry.id), "ShortcutCatalog", "shortcut ids must be unique");
        ids.insert(entry.id);
    }
}

bool ShortcutCatalog::contains(const QString &id) const
{
    return std::any_of(m_entries.cbegin(), m_entries.cend(),
                       [&id](const ShortcutEntry &entry) { return entry.id == id; });
}

QKeySequence ShortcutCatalog::sequence(const QString &id) const
{
    const auto entry = std::find_if(m_entries.cbegin(), m_entries.cend(),
                                    [&id](const ShortcutEntry &candidate) {
                                        return candidate.id == id;
                                    });
    return entry == m_entries.cend() ? QKeySequence() : entry->sequence;
}

QString ShortcutCatalog::description(const QString &id) const
{
    const auto entry = std::find_if(m_entries.cbegin(), m_entries.cend(),
                                    [&id](const ShortcutEntry &candidate) {
                                        return candidate.id == id;
                                    });
    return entry == m_entries.cend() ? QString() : entry->description;
}

void ShortcutCatalog::registerAction(const QString &id, QAction *action) const
{
    if (action == nullptr) {
        return;
    }
    const auto entry = std::find_if(m_entries.cbegin(), m_entries.cend(),
                                    [&id](const ShortcutEntry &candidate) {
                                        return candidate.id == id;
                                    });
    if (entry == m_entries.cend()) {
        return;
    }
    action->setShortcut(entry->sequence);
    action->setStatusTip(entry->description);
}

QStringList ShortcutCatalog::conflicts() const
{
    QStringList result;
    for (auto outer = m_entries.cbegin(); outer != m_entries.cend(); ++outer) {
        for (auto inner = std::next(outer); inner != m_entries.cend(); ++inner) {
            if (outer->sequence.isEmpty() || inner->sequence.isEmpty()
                || outer->sequence != inner->sequence) {
                continue;
            }
            result.append(QStringLiteral("%1 and %2 both use %3")
                              .arg(outer->id, inner->id,
                                   outer->sequence.toString(QKeySequence::NativeText)));
        }
    }
    return result;
}

ShortcutCatalog ShortcutCatalog::defaultCatalog()
{
    using Key = QKeySequence;
    const ShortcutCatalog catalog({
        {QStringLiteral("open"), Key(QKeySequence::Open), QStringLiteral("Open a document")},
        {QStringLiteral("save"), Key(QKeySequence::Save), QStringLiteral("Save the current document")},
        {QStringLiteral("saveAs"), Key(QKeySequence::SaveAs), QStringLiteral("Save the current document under a new name")},
        {QStringLiteral("search"), Key(QKeySequence::Find), QStringLiteral("Search the current document")},
        {QStringLiteral("nextPage"), Key(QKeySequence::MoveToNextPage), QStringLiteral("Go to the next page")},
        {QStringLiteral("previousPage"), Key(QKeySequence::MoveToPreviousPage), QStringLiteral("Go to the previous page")},
        {QStringLiteral("zoomIn"), Key(QKeySequence::ZoomIn), QStringLiteral("Zoom in")},
        {QStringLiteral("zoomOut"), Key(QKeySequence::ZoomOut), QStringLiteral("Zoom out")},
        {QStringLiteral("fitPage"), Key(QStringLiteral("Ctrl+0")), QStringLiteral("Fit the page to the window")},
        {QStringLiteral("fitWidth"), Key(QStringLiteral("Ctrl+1")), QStringLiteral("Fit the page width to the window")},
        {QStringLiteral("startOcr"), Key(QStringLiteral("Ctrl+Alt+O")), QStringLiteral("Start text recognition")},
        {QStringLiteral("startBatch"), Key(QStringLiteral("Ctrl+Alt+B")), QStringLiteral("Start batch processing")},
        {QStringLiteral("cancelOperation"), Key(QKeySequence::Cancel), QStringLiteral("Cancel the running operation")},
        {QStringLiteral("settings"), Key(QKeySequence::Preferences), QStringLiteral("Open settings")},
    });
    Q_ASSERT_X(catalog.conflicts().isEmpty(), "ShortcutCatalog",
               "the default shortcuts must not conflict");
    return catalog;
}

} // namespace averunie
