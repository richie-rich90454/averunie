#pragma once

#include <QVector>
#include <QWidget>

#include "processing/ocr/LanguagePacks.h"

class QLabel;
class QListWidget;
class QPushButton;

namespace averunie {

/// Lists and manages the offline Tesseract language data on this machine.
///
/// It only reports what is on disk and imports a file the user explicitly
/// picked: nothing is downloaded or installed behind their back.
class LanguagePackPanel : public QWidget
{
    Q_OBJECT

public:
    explicit LanguagePackPanel(QWidget *parent = nullptr);

    /// Re-scans the search directories and rebuilds the list.
    void refresh();

signals:
    /// Emitted after language data changed on disk, so dependent widgets can
    /// re-read the installed languages.
    void packsChanged();

private:
    void buildUi();
    void importPack();
    void openModelFolder();
    void updateStatus();
    [[nodiscard]] static QString modelDirectory();

    QLabel *m_statusLabel = nullptr;
    QLabel *m_directoryLabel = nullptr;
    QListWidget *m_list = nullptr;
    QPushButton *m_importButton = nullptr;
    QPushButton *m_showFolderButton = nullptr;
    QPushButton *m_refreshButton = nullptr;
    QVector<LanguagePack> m_packs;
};

} // namespace averunie
