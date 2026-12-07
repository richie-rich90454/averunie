#pragma once

#include <QWidget>

#include <QSet>

#include "core/domain/DocumentModel.h"

class QComboBox;
class QLabel;
class QListWidget;
class QSlider;
class QSpinBox;
class QTextBrowser;
class QToolButton;

namespace averunie {

class SettingsService;
class SpeechController;

/// Reflowable reading environment with adjustable typography, margins, and
/// reading themes. Original-layout reading remains available in the document
/// workspace.
class ReaderPage : public QWidget
{
    Q_OBJECT

public:
    explicit ReaderPage(SettingsService *settings, QWidget *parent = nullptr);

    void setDocument(const Document &document);
    void clearDocument();

    /// Re-applies persisted reading preferences, for example after the
    /// settings workspace changed them.
    void reloadPreferences();

signals:
    void openDocumentRequested();

private:
    void buildUi();
    void applyTypography();
    void loadSettings();
    void saveSettings();
    void updateSpeechButtons();

    SettingsService *m_settings = nullptr;
    Document m_document;
    QTextBrowser *m_textView = nullptr;
    QComboBox *m_fontCombo = nullptr;
    QSpinBox *m_fontSize = nullptr;
    QSlider *m_lineHeight = nullptr;
    QSlider *m_margin = nullptr;
    QComboBox *m_themeCombo = nullptr;
    QLabel *m_positionLabel = nullptr;
    SpeechController *m_speech = nullptr;
    QToolButton *m_speakButton = nullptr;
    QToolButton *m_speechStopButton = nullptr;
};

} // namespace averunie
