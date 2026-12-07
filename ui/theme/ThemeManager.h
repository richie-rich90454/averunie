#pragma once

#include <QObject>
#include <QString>

class QApplication;

namespace averunie {

enum class Theme
{
    Light,
    Dark,
    HighContrast,
    System
};

/// Owns the application's visual identity: the Noto Sans interface font, the
/// light, dark and high-contrast palettes, and the stylesheet applied to every
/// widget.
class ThemeManager : public QObject
{
    Q_OBJECT

public:
    explicit ThemeManager(QApplication *application, QObject *parent = nullptr);

    void apply(Theme theme);
    [[nodiscard]] Theme requestedTheme() const { return m_requested; }
    [[nodiscard]] bool isDark() const { return m_dark; }

    [[nodiscard]] static QString themeName(Theme theme);
    [[nodiscard]] static Theme themeFromName(const QString &name);

signals:
    void themeChanged(bool dark);

private:
    static bool loadInterfaceFont();
    void applyStylesheet(Theme theme);

    QApplication *m_application = nullptr;
    Theme m_requested = Theme::Light;
    bool m_dark = false;
};

} // namespace averunie
