#include "ThemeManager.h"

#include <QApplication>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleHints>

namespace averunie {

ThemeManager::ThemeManager(QApplication *application, QObject *parent)
    : QObject(parent), m_application(application)
{
    loadInterfaceFont();
    QFont interfaceFont(QStringLiteral("Noto Sans"));
    interfaceFont.setPointSize(10);
    m_application->setFont(interfaceFont);
    m_application->setStyle(QStringLiteral("Fusion"));
}

bool ThemeManager::loadInterfaceFont()
{
    static bool loaded = false;
    if (loaded) {
        return true;
    }
    const QStringList fonts = {
        QStringLiteral(":/fonts/NotoSans-Regular.ttf"),
        QStringLiteral(":/fonts/NotoSans-Medium.ttf"),
        QStringLiteral(":/fonts/NotoSans-SemiBold.ttf"),
        QStringLiteral(":/fonts/NotoSans-Bold.ttf"),
    };
    bool any = false;
    for (const QString &font : fonts) {
        if (QFile::exists(font) && QFontDatabase::addApplicationFont(font) >= 0) {
            any = true;
        }
    }
    loaded = any;
    return any;
}

QString ThemeManager::themeName(Theme theme)
{
    switch (theme) {
    case Theme::Light:
        return QStringLiteral("light");
    case Theme::Dark:
        return QStringLiteral("dark");
    case Theme::HighContrast:
        return QStringLiteral("contrast");
    case Theme::System:
        return QStringLiteral("system");
    }
    return QStringLiteral("light");
}

Theme ThemeManager::themeFromName(const QString &name)
{
    if (name.compare(QStringLiteral("dark"), Qt::CaseInsensitive) == 0) {
        return Theme::Dark;
    }
    if (name.compare(QStringLiteral("contrast"), Qt::CaseInsensitive) == 0) {
        return Theme::HighContrast;
    }
    if (name.compare(QStringLiteral("system"), Qt::CaseInsensitive) == 0) {
        return Theme::System;
    }
    return Theme::Light;
}

void ThemeManager::apply(Theme theme)
{
    m_requested = theme;

    Theme resolved = theme;
    if (theme == Theme::System) {
        resolved = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark
            ? Theme::Dark
            : Theme::Light;
    }
    m_dark = resolved == Theme::Dark || resolved == Theme::HighContrast;

    QPalette palette;
    if (resolved == Theme::HighContrast) {
        // Pure black and white with a single bright accent. #FFD400 on black
        // has a contrast ratio of 14.7:1, which satisfies WCAG AAA for text
        // and leaves generous headroom for the 3:1 focus-indicator minimum.
        palette.setColor(QPalette::Window, Qt::black);
        palette.setColor(QPalette::WindowText, Qt::white);
        palette.setColor(QPalette::Base, Qt::black);
        palette.setColor(QPalette::AlternateBase, Qt::black);
        palette.setColor(QPalette::Text, Qt::white);
        palette.setColor(QPalette::Button, Qt::black);
        palette.setColor(QPalette::ButtonText, Qt::white);
        palette.setColor(QPalette::Highlight, QColor(0xFF, 0xD4, 0x00));
        palette.setColor(QPalette::HighlightedText, Qt::black);
        palette.setColor(QPalette::ToolTipBase, Qt::black);
        palette.setColor(QPalette::ToolTipText, Qt::white);
        palette.setColor(QPalette::PlaceholderText, Qt::white);
        palette.setColor(QPalette::Disabled, QPalette::Text, Qt::white);
        palette.setColor(QPalette::Disabled, QPalette::ButtonText, Qt::white);
    } else if (resolved == Theme::Dark) {
        palette.setColor(QPalette::Window, QColor(0x00, 0x00, 0x00));
        palette.setColor(QPalette::WindowText, QColor(0xFF, 0xFF, 0xFF));
        palette.setColor(QPalette::Base, QColor(0x0B, 0x0B, 0x0D));
        palette.setColor(QPalette::AlternateBase, QColor(0x14, 0x14, 0x17));
        palette.setColor(QPalette::Text, QColor(0xFF, 0xFF, 0xFF));
        palette.setColor(QPalette::Button, QColor(0x14, 0x14, 0x17));
        palette.setColor(QPalette::ButtonText, QColor(0xFF, 0xFF, 0xFF));
        palette.setColor(QPalette::Highlight, QColor(0x2C, 0x4F, 0xB8));
        palette.setColor(QPalette::HighlightedText, Qt::white);
        palette.setColor(QPalette::ToolTipBase, QColor(0x1A, 0x1A, 0x1D));
        palette.setColor(QPalette::ToolTipText, Qt::white);
        palette.setColor(QPalette::PlaceholderText, QColor(0x8A, 0x8A, 0x92));
        palette.setColor(QPalette::Disabled, QPalette::Text, QColor(0x6A, 0x6A, 0x70));
        palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x6A, 0x6A, 0x70));
    } else {
        palette.setColor(QPalette::Window, QColor(0xFF, 0xFF, 0xFF));
        palette.setColor(QPalette::WindowText, QColor(0x11, 0x11, 0x11));
        palette.setColor(QPalette::Base, QColor(0xFF, 0xFF, 0xFF));
        palette.setColor(QPalette::AlternateBase, QColor(0xF6, 0xF6, 0xF7));
        palette.setColor(QPalette::Text, QColor(0x11, 0x11, 0x11));
        palette.setColor(QPalette::Button, QColor(0xF6, 0xF6, 0xF7));
        palette.setColor(QPalette::ButtonText, QColor(0x11, 0x11, 0x11));
        palette.setColor(QPalette::Highlight, QColor(0x1F, 0x4F, 0xD8));
        palette.setColor(QPalette::HighlightedText, Qt::white);
        palette.setColor(QPalette::ToolTipBase, QColor(0xFF, 0xFF, 0xFF));
        palette.setColor(QPalette::ToolTipText, QColor(0x11, 0x11, 0x11));
        palette.setColor(QPalette::PlaceholderText, QColor(0x76, 0x76, 0x7C));
        palette.setColor(QPalette::Disabled, QPalette::Text, QColor(0x9A, 0x9A, 0xA0));
        palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x9A, 0x9A, 0xA0));
    }
    m_application->setPalette(palette);
    applyStylesheet(resolved);
    emit themeChanged(m_dark);
}

void ThemeManager::applyStylesheet(Theme theme)
{
    QString path;
    switch (theme) {
    case Theme::Light:
        path = QStringLiteral(":/themes/light.qss");
        break;
    case Theme::Dark:
        path = QStringLiteral(":/themes/dark.qss");
        break;
    case Theme::HighContrast:
        path = QStringLiteral(":/themes/highcontrast.qss");
        break;
    case Theme::System:
        path = QStringLiteral(":/themes/light.qss");
        break;
    }
    QString stylesheet;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        stylesheet = QString::fromUtf8(file.readAll());
    }
    // Clear instead of keeping the previous theme's sheet when a theme file is
    // missing from the resource bundle.
    m_application->setStyleSheet(stylesheet);
}

} // namespace averunie
