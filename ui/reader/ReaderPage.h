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

namespace averunie {

class SettingsService;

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

signals:
    void openDocumentRequested();

private:
    void buildUi();
    void applyTypography();
    void loadSettings();
    void saveSettings();

    SettingsService *m_settings = nullptr;
    Document m_document;
    QTextBrowser *m_textView = nullptr;
    QComboBox *m_fontCombo = nullptr;
    QSpinBox *m_fontSize = nullptr;
    QSlider *m_lineHeight = nullptr;
    QSlider *m_margin = nullptr;
    QComboBox *m_themeCombo = nullptr;
    QLabel *m_positionLabel = nullptr;
};

} // namespace averunie
