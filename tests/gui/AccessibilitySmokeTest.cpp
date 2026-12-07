#include "GuiTestSupport.h"

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QResource>
#include <QStringList>
#include <QtTest/QTest>

#include "ui/shell/MainWindow.h"

using namespace averunie;
using namespace averunie::test::gui;

namespace {

QStringList interactiveControlViolations(MainWindow &window)
{
    QStringList violations;
    for (QWidget *widget : window.findChildren<QWidget *>()) {
        if (!isUserFacingControl(widget)) {
            continue;
        }
        if (accessibleText(widget).isEmpty()) {
            violations.append(describeWidget(widget));
        }
    }
    return violations;
}

QStringList uppercaseLabelViolations(MainWindow &window)
{
    QStringList violations;
    for (QLabel *label : window.findChildren<QLabel *>()) {
        if (!label->isVisibleTo(&window)) {
            continue;
        }
        if (hasFullyCapitalizedWord(label->text())) {
            violations.append(
                QStringLiteral("%1 text=\"%2\"").arg(describeWidget(label), label->text()));
        }
    }
    for (QAbstractButton *button : window.findChildren<QAbstractButton *>()) {
        if (!button->isVisibleTo(&window)) {
            continue;
        }
        if (hasFullyCapitalizedWord(button->text())) {
            violations.append(
                QStringLiteral("%1 text=\"%2\"").arg(describeWidget(button), button->text()));
        }
    }
    return violations;
}

QByteArray failureMessage(const QString &heading, const QStringList &violations)
{
    return QStringLiteral("%1\n%2").arg(heading, violations.join(QLatin1Char('\n'))).toUtf8();
}

} // namespace

class AccessibilitySmokeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void interactiveControlsHaveAccessibleNames();
    void visibleLabelsAvoidFullyCapitalizedWords();
};

void AccessibilitySmokeTest::interactiveControlsHaveAccessibleNames()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
    window.show();
    QCoreApplication::processEvents();

    const QStringList violations = interactiveControlViolations(window);
    const QByteArray message = failureMessage(
        QStringLiteral("Interactive controls without an accessible name or text:"), violations);
    QVERIFY2(violations.isEmpty(), message.constData());
}

void AccessibilitySmokeTest::visibleLabelsAvoidFullyCapitalizedWords()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
    window.show();
    QCoreApplication::processEvents();

    const QStringList violations = uppercaseLabelViolations(window);
    const QByteArray message = failureMessage(
        QStringLiteral("Visible labels with fully capitalized words longer than three characters:"),
        violations);
    QVERIFY2(violations.isEmpty(), message.constData());
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();
    Q_INIT_RESOURCE(averunie_resources);

    AccessibilitySmokeTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "AccessibilitySmokeTest.moc"
