#pragma once

#include <QWidget>

#include <QSet>

#include "core/domain/DocumentModel.h"

class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QSlider;
class QSpinBox;
class QTextBrowser;
class QTimer;
class QToolButton;

namespace averunie {

class BookmarkService;
class SettingsService;
class SpeechController;

/// Reflowable reading environment with adjustable typography, margins, and
/// reading themes. Original-layout reading remains available in the document
/// workspace.
class ReaderPage : public QWidget
{
    Q_OBJECT

public:
    /// The bookmark service is optional so existing callers keep working; when
    /// it is provided, reading positions, bookmarks, and reader notes persist
    /// across sessions.
    explicit ReaderPage(SettingsService *settings, QWidget *parent = nullptr,
                        BookmarkService *bookmarks = nullptr);
    ~ReaderPage() override;

    void setDocument(const Document &document);
    void clearDocument();

    /// Re-applies persisted reading preferences, for example after the
    /// settings workspace changed them.
    void reloadPreferences();

signals:
    void openDocumentRequested();

private:
    void buildUi();
    QWidget *buildBookmarkSidebar();
    void applyTypography();
    void loadSettings();
    void saveSettings();
    void updateSpeechButtons();

    void refreshBookmarks();
    void updateBookmarkActions();
    void addBookmark();
    void addReaderNote();
    void renameBookmark();
    void removeBookmark();
    void activateBookmark(QListWidgetItem *item);
    void copySelection();

    void scheduleReadingPositionSave();
    void flushReadingPosition();
    void restoreReadingPosition(int pageIndex, const QString &location);
    [[nodiscard]] int currentPageIndex() const;
    [[nodiscard]] QString currentLocation() const;

    SettingsService *m_settings = nullptr;
    BookmarkService *m_bookmarks = nullptr;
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

    QWidget *m_bookmarkPanel = nullptr;
    QListWidget *m_bookmarkList = nullptr;
    QLabel *m_bookmarkHint = nullptr;
    QToolButton *m_addBookmarkButton = nullptr;
    QToolButton *m_renameBookmarkButton = nullptr;
    QToolButton *m_removeBookmarkButton = nullptr;
    QToolButton *m_noteButton = nullptr;
    QToolButton *m_copyButton = nullptr;
    QTimer *m_positionTimer = nullptr;
    int m_pendingRestoreScroll = -1;
};

} // namespace averunie
