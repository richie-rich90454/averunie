#include "GuiTestSupport.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QResource>
#include <QSignalSpy>
#include <QtTest/QTest>

#include "ui/theme/ThemeManager.h"

using namespace averunie;
using namespace averunie::test::gui;

class ThemeManagerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void lightThemeUsesWhiteBackground();
    void darkThemeUsesBlackBackground();
    void systemThemeResolvesAndNotifies();
};

void ThemeManagerTest::lightThemeUsesWhiteBackground()
{
    ThemeManager manager(qobject_cast<QApplication *>(QCoreApplication::instance()));
    QSignalSpy spy(&manager, &ThemeManager::themeChanged);

    manager.apply(Theme::Light);

    QCOMPARE(manager.requestedTheme(), Theme::Light);
    QVERIFY(!manager.isDark());
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toBool(), false);
    QVERIFY(!qApp->styleSheet().trimmed().isEmpty());
    QCOMPARE(QApplication::palette().color(QPalette::Window), QColor(Qt::white));
}

void ThemeManagerTest::darkThemeUsesBlackBackground()
{
    ThemeManager manager(qobject_cast<QApplication *>(QCoreApplication::instance()));
    QSignalSpy spy(&manager, &ThemeManager::themeChanged);

    manager.apply(Theme::Dark);

    QCOMPARE(manager.requestedTheme(), Theme::Dark);
    QVERIFY(manager.isDark());
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toBool(), true);
    QVERIFY(!qApp->styleSheet().trimmed().isEmpty());
    QCOMPARE(QApplication::palette().color(QPalette::Window), QColor(Qt::black));
}

void ThemeManagerTest::systemThemeResolvesAndNotifies()
{
    ThemeManager manager(qobject_cast<QApplication *>(QCoreApplication::instance()));
    QSignalSpy spy(&manager, &ThemeManager::themeChanged);

    manager.apply(Theme::System);

    QCOMPARE(manager.requestedTheme(), Theme::System);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toBool(), manager.isDark());
    QVERIFY(!qApp->styleSheet().trimmed().isEmpty());
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();
    Q_INIT_RESOURCE(averunie_resources);

    ThemeManagerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "ThemeManagerTest.moc"
