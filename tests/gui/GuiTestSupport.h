#pragma once

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QAccessible>
#include <QAccessibleInterface>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QWidget>

#include <memory>

#include "core/services/BookmarkService.h"
#include "core/services/SettingsService.h"
#include "formats/DocumentAdapter.h"
#include "services/DocumentService.h"
#include "storage/database/Database.h"
#include "storage/filesystem/AppPaths.h"
#include "ui/theme/ThemeManager.h"

namespace averunie::test::gui {

/// Uses the offscreen platform unless the caller explicitly selects one.
///
/// GUI tests need a QApplication and an event loop, not a physical monitor.
/// The offscreen plugin keeps them deterministic on headless Windows agents,
/// and `QT_QPA_PLATFORM=windows` still runs them on a real desktop.
inline void prepareGuiTestEnvironment()
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    // QtTest's plain logger sends results to OutputDebugString instead of the
    // process output when Windows has no console, so redirected/CI runs look
    // silent even though the tests executed. Force console logging unless the
    // caller already chose a Qt logging destination.
    if (qEnvironmentVariableIsEmpty("QT_ASSUME_STDERR_HAS_CONSOLE")
        && qEnvironmentVariableIsEmpty("QT_FORCE_STDERR_LOGGING")
        && qEnvironmentVariableIsEmpty("QT_LOGGING_TO_CONSOLE")) {
        qputenv("QT_ASSUME_STDERR_HAS_CONSOLE", "1");
    }
}

inline void configureGuiTestApplication()
{
    QCoreApplication::setOrganizationName(QStringLiteral("AverunieTests"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("averunie.test"));
    QCoreApplication::setApplicationName(QStringLiteral("AverunieGuiTests"));
}

/// Owns an isolated database, settings store, format registry, document
/// service, and theme manager for one test.
///
/// The database lives in a QTemporaryDir, and AppPaths points at that same
/// directory, so a test can never read or write the real user profile.
class TestServices
{
public:
    TestServices()
    {
        if (!m_directory.isValid()) {
            qFatal("Could not create a temporary directory for the GUI test.");
        }

        AppPaths::initialize(m_directory.path());
        m_database = std::make_unique<Database>(m_directory.filePath(QStringLiteral("averunie.db")));
        const Status status = m_database->open();
        if (!status) {
            qFatal("Could not open the temporary test database: %s",
                   qPrintable(status.error().toString()));
        }

        m_settings = std::make_unique<SettingsService>(m_database.get());
        m_bookmarkService = std::make_unique<BookmarkService>(m_database.get());
        m_registry = createDefaultFormatRegistry();
        m_documentService = std::make_unique<DocumentService>(m_registry.get(), m_database.get());

        auto *application = qobject_cast<QApplication *>(QCoreApplication::instance());
        if (application == nullptr) {
            qFatal("A QApplication must exist before TestServices is constructed.");
        }
        m_themeManager = std::make_unique<ThemeManager>(application);
    }

    ~TestServices()
    {
        m_themeManager.reset();
        m_documentService.reset();
        m_registry.reset();
        m_bookmarkService.reset();
        m_settings.reset();
        if (m_database != nullptr) {
            m_database->close();
        }
        m_database.reset();
        AppPaths::shutdown();
    }

    TestServices(const TestServices &) = delete;
    TestServices &operator=(const TestServices &) = delete;

    [[nodiscard]] Database *database() const { return m_database.get(); }
    [[nodiscard]] SettingsService *settings() const { return m_settings.get(); }
    [[nodiscard]] BookmarkService *bookmarkService() const { return m_bookmarkService.get(); }
    [[nodiscard]] DocumentService *documentService() const { return m_documentService.get(); }
    [[nodiscard]] ThemeManager *themeManager() const { return m_themeManager.get(); }
    [[nodiscard]] FormatRegistry *formatRegistry() const { return m_registry.get(); }
    [[nodiscard]] QString directory() const { return m_directory.path(); }

    /// Writes a file into the test directory and returns its absolute path.
    [[nodiscard]] QString writeFile(const QString &name, const QByteArray &contents) const
    {
        const QString path = m_directory.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            qFatal("Could not write %s: %s", qPrintable(path), qPrintable(file.errorString()));
        }
        if (file.write(contents) != contents.size()) {
            qFatal("Could not fully write %s", qPrintable(path));
        }
        file.close();
        return path;
    }

private:
    QTemporaryDir m_directory;
    std::unique_ptr<Database> m_database;
    std::unique_ptr<SettingsService> m_settings;
    std::unique_ptr<BookmarkService> m_bookmarkService;
    std::unique_ptr<FormatRegistry> m_registry;
    std::unique_ptr<DocumentService> m_documentService;
    std::unique_ptr<ThemeManager> m_themeManager;
};

/// The control kinds the accessibility smoke test treats as interactive.
inline bool isInteractiveControl(QWidget *widget)
{
    return qobject_cast<QAbstractButton *>(widget) != nullptr
        || qobject_cast<QComboBox *>(widget) != nullptr
        || qobject_cast<QLineEdit *>(widget) != nullptr
        || qobject_cast<QListWidget *>(widget) != nullptr;
}

/// Filters out controls Qt creates internally for another widget.
///
/// A spin box's line edit, a combo box's editor, a line edit's clear button,
/// and the toolbar or menu bar overflow buttons are implementation details:
/// the surrounding widget is the control a user or screen reader interacts
/// with.
inline bool isUserFacingControl(QWidget *widget)
{
    if (!isInteractiveControl(widget)) {
        return false;
    }
    if (widget->objectName().startsWith(QStringLiteral("qt_"))) {
        return false;
    }
    QWidget *parent = widget->parentWidget();
    if (qobject_cast<QAbstractSpinBox *>(parent) != nullptr
        || qobject_cast<QComboBox *>(parent) != nullptr
        || qobject_cast<QLineEdit *>(parent) != nullptr) {
        return false;
    }
    return true;
}

/// Best available accessible label for a widget.
///
/// It prefers the explicit accessible name, then the text exposed through the
/// accessibility interface, then the visible text the widget already shows.
inline QString accessibleText(QWidget *widget)
{
    if (widget == nullptr) {
        return {};
    }
    if (!widget->accessibleName().trimmed().isEmpty()) {
        return widget->accessibleName().trimmed();
    }

    if (QAccessibleInterface *interface = QAccessible::queryAccessibleInterface(widget)) {
        for (const QAccessible::Text kind : {QAccessible::Name, QAccessible::Description,
                                             QAccessible::Value, QAccessible::Help}) {
            const QString text = interface->text(kind).trimmed();
            if (!text.isEmpty()) {
                return text;
            }
        }
    }

    if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
        if (!button->text().trimmed().isEmpty()) {
            return button->text().trimmed();
        }
    }
    if (auto *edit = qobject_cast<QLineEdit *>(widget)) {
        if (!edit->placeholderText().trimmed().isEmpty()) {
            return edit->placeholderText().trimmed();
        }
    }
    if (auto *combo = qobject_cast<QComboBox *>(widget)) {
        if (!combo->currentText().trimmed().isEmpty()) {
            return combo->currentText().trimmed();
        }
    }
    if (auto *list = qobject_cast<QListWidget *>(widget); list != nullptr && list->count() > 0) {
        return list->item(0)->text();
    }
    return {};
}

inline QString describeWidget(const QWidget *widget)
{
    return QStringLiteral("%1 (objectName=\"%2\", accessibleName=\"%3\")")
        .arg(QString::fromLatin1(widget->metaObject()->className()), widget->objectName(),
             widget->accessibleName());
}

/// True when the text contains a fully capitalized word longer than three
/// characters, which the project bans in interface copy.
inline bool hasFullyCapitalizedWord(const QString &text)
{
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}]+"));
    const QStringList words = text.split(separators, Qt::SkipEmptyParts);
    for (const QString &word : words) {
        if (word.size() <= 3) {
            continue;
        }
        bool hasLetter = false;
        bool allUpper = true;
        for (const QChar character : word) {
            if (!character.isLetter()) {
                continue;
            }
            hasLetter = true;
            if (!character.isUpper()) {
                allUpper = false;
                break;
            }
        }
        if (hasLetter && allUpper) {
            return true;
        }
    }
    return false;
}

} // namespace averunie::test::gui
