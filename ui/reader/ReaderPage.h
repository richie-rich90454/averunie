#pragma once

#include <QTextCursor>
#include <QWidget>

#include <QSet>

#include "core/domain/DocumentModel.h"
#include "reader/search/ReaderSearch.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QResizeEvent;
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

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    QWidget *buildBookmarkSidebar();
    QWidget *buildSearchBar();
    void applyTypography();
    void loadSettings();
    void saveSettings();
    void updateSpeechButtons();
    void populateSpeechVoices();
    void stepSpeechChunk(bool forward);

    void toggleFocusMode();
    void setFocusMode(bool enabled);
    void setReadingRulerEnabled(bool enabled);
    void toggleFullScreen();
    void updateFullScreenAffordance();
    void updateTextColumn();
    void updateContrastLabel();
    void updateReadingRulerGeometry();

    void rebuildTableOfContents();
    void goToHeading(int index);
    void printDocument();

    void refreshBookmarks();
    void updateBookmarkActions();
    void addBookmark();
    void addReaderNote();
    void renameBookmark();
    void removeBookmark();
    void activateBookmark(QListWidgetItem *item);
    void copySelection();

    void showSearchBar();
    void closeSearch();
    void runSearch();
    void updateSearchResults();
    void gotoSearchMatch(int index);
    void nextSearchMatch();
    void previousSearchMatch();
    void applyReaderHighlights();
    void highlightSpeechChunk(int index, const QString &text);
    void clearSpeechHighlight();

    void scheduleReadingPositionSave();
    void flushReadingPosition();
    void restoreReadingPosition(int pageIndex, const QString &location);
    [[nodiscard]] int currentPageIndex() const;
    [[nodiscard]] QString currentLocation() const;

    SettingsService *m_settings = nullptr;
    BookmarkService *m_bookmarks = nullptr;
    Document m_document;
    QWidget *m_toolbar = nullptr;
    QWidget *m_textContainer = nullptr;
    QTextBrowser *m_textView = nullptr;
    QComboBox *m_fontCombo = nullptr;
    QSpinBox *m_fontSize = nullptr;
    QSlider *m_lineHeight = nullptr;
    QSlider *m_margin = nullptr;
    QSlider *m_textWidth = nullptr;
    QSlider *m_paragraphSpacing = nullptr;
    QComboBox *m_themeCombo = nullptr;
    QComboBox *m_tocCombo = nullptr;
    QLabel *m_contrastLabel = nullptr;
    QToolButton *m_focusButton = nullptr;
    QToolButton *m_rulerButton = nullptr;
    QToolButton *m_fullScreenButton = nullptr;
    QToolButton *m_printButton = nullptr;
    QToolButton *m_exitFullScreenButton = nullptr;
    QWidget *m_readingRuler = nullptr;
    bool m_focusMode = false;
    bool m_rulerEnabled = false;
    QLabel *m_positionLabel = nullptr;
    QProgressBar *m_progress = nullptr;
    SpeechController *m_speech = nullptr;
    QComboBox *m_voiceCombo = nullptr;
    QDoubleSpinBox *m_speechRate = nullptr;
    QToolButton *m_speakButton = nullptr;
    QToolButton *m_speechStopButton = nullptr;
    QToolButton *m_speechPreviousButton = nullptr;
    QToolButton *m_speechNextButton = nullptr;

    QWidget *m_searchBar = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QLabel *m_searchCountLabel = nullptr;
    QCheckBox *m_searchCaseCheck = nullptr;
    QCheckBox *m_searchWholeWordCheck = nullptr;
    QCheckBox *m_searchRegexCheck = nullptr;
    QToolButton *m_searchPreviousButton = nullptr;
    QToolButton *m_searchNextButton = nullptr;
    QToolButton *m_searchCloseButton = nullptr;
    QTimer *m_searchTimer = nullptr;
    ReaderSearch m_search;
    QTextCursor m_speechHighlight;
    int m_speechChunkIndex = -1;
    int m_speechChunkStart = 0;
    int m_speechSearchFrom = 0;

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
