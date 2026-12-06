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
    if (name.compare(QStringLiteral("system"), Qt::CaseInsensitive) == 0) {
        return Theme::System;
    }
    return Theme::Light;
}

void ThemeManager::apply(Theme theme)
{
    m_requested = theme;
    bool dark = false;
    switch (theme) {
    case Theme::Light:
        dark = false;
        break;
    case Theme::Dark:
        dark = true;
        break;
    case Theme::System:
        dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        break;
    }
    m_dark = dark;

    QPalette palette;
    if (dark) {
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
    applyStylesheet(dark);
    emit themeChanged(dark);
}

void ThemeManager::applyStylesheet(bool dark)
{
    const QString path = dark ? QStringLiteral(":/themes/dark.qss") : QStringLiteral(":/themes/light.qss");
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_application->setStyleSheet(QString::fromUtf8(file.readAll()));
    }
}

} // namespace averunie
