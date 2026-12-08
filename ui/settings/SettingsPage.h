#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTableWidget;

namespace averunie {

class LanguagePackPanel;
class SettingsService;
class ThemeManager;

/// Application preferences. Only settings with a working implementation are
/// shown here.
class SettingsPage : public QWidget
{
    Q_OBJECT

public:
    SettingsPage(SettingsService *settings, ThemeManager *themeManager, QWidget *parent = nullptr);

    /// Re-reads persisted values, for example after another part of the UI
    /// changed a setting.
    void reload();

signals:
    void readerPreferencesChanged();

private:
    void buildUi();
    void loadValues();
    void persistValues();
    void refreshOcrLanguages();
    void populateShortcuts();

    void backupSettings();
    void restoreSettings();
    void resetSettings();
    void applyLoadedState();

    SettingsService *m_settings = nullptr;
    ThemeManager *m_themeManager = nullptr;

    QComboBox *m_themeCombo = nullptr;
    QComboBox *m_readerFontCombo = nullptr;
    QSpinBox *m_readerFontSize = nullptr;
    QComboBox *m_readerThemeCombo = nullptr;
    QComboBox *m_ocrLanguageCombo = nullptr;
    LanguagePackPanel *m_languagePackPanel = nullptr;
    QComboBox *m_ocrEngineCombo = nullptr;
    QComboBox *m_ocrModeCombo = nullptr;
    QComboBox *m_compressionPresetCombo = nullptr;
    QSpinBox *m_batchConcurrency = nullptr;
    QSpinBox *m_cacheBudget = nullptr;
    QLineEdit *m_ghostscriptPath = nullptr;
    QLineEdit *m_libreOfficePath = nullptr;
    QLineEdit *m_shortcutFilter = nullptr;
    QLabel *m_shortcutConflicts = nullptr;
    QTableWidget *m_shortcutTable = nullptr;
};

} // namespace averunie
