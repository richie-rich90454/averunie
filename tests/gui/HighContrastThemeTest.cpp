// Qt Test for the high-contrast theme.
//
// The theme's stylesheet is a Qt resource, so the test application must
// initialize the same resource bundle as the real application.

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QtTest/QTest>

#include <algorithm>
#include <cmath>

#include "ui/theme/ThemeManager.h"

using namespace averunie;

namespace {

// WCAG 2.2 relative luminance and contrast ratio.
double linearChannel(int value)
{
    const double channel = value / 255.0;
    return channel <= 0.04045 ? channel / 12.92
                              : std::pow((channel + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor &color)
{
    return 0.2126 * linearChannel(color.red())
        + 0.7152 * linearChannel(color.green())
        + 0.0722 * linearChannel(color.blue());
}

double contrastRatio(const QColor &foreground, const QColor &background)
{
    const double first = relativeLuminance(foreground);
    const double second = relativeLuminance(background);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

} // namespace

class HighContrastThemeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void appliesBlackCanvasAndWhiteText();
    void accentMeetsWcagAaForLargeText();
};

void HighContrastThemeTest::appliesBlackCanvasAndWhiteText()
{
    ThemeManager manager(qobject_cast<QApplication *>(QCoreApplication::instance()));

    manager.apply(Theme::HighContrast);

    QCOMPARE(manager.requestedTheme(), Theme::HighContrast);
    QVERIFY(manager.isDark());
    QVERIFY2(!qApp->styleSheet().trimmed().isEmpty(),
             "highcontrast.qss must be registered in the Qt resource bundle");
    const QPalette palette = QApplication::palette();
    QCOMPARE(palette.color(QPalette::Window), QColor(Qt::black));
    QCOMPARE(palette.color(QPalette::Base), QColor(Qt::black));
    QCOMPARE(palette.color(QPalette::WindowText), QColor(Qt::white));
    QCOMPARE(palette.color(QPalette::Text), QColor(Qt::white));
}

void HighContrastThemeTest::accentMeetsWcagAaForLargeText()
{
    ThemeManager manager(qobject_cast<QApplication *>(QCoreApplication::instance()));

    manager.apply(Theme::HighContrast);

    const QColor accent = QApplication::palette().color(QPalette::Highlight);
    const double ratio = contrastRatio(accent, QColor(Qt::black));
    // WCAG 2.2 AA for large text and non-text UI is 3:1; the chosen accent is
    // documented at 14.7:1, so this also guards against a later dimming.
    QVERIFY2(ratio >= 3.0,
             qPrintable(QStringLiteral("accent %1 on black is only %2:1")
                            .arg(accent.name(), QString::number(ratio, 'f', 2))));
}

int main(int argc, char *argv[])
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("AverunieTests"));
    QCoreApplication::setApplicationName(QStringLiteral("AverunieHighContrastTest"));
    Q_INIT_RESOURCE(averunie_resources);

    HighContrastThemeTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "HighContrastThemeTest.moc"
