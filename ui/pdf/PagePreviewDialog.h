#pragma once

#include <QDialog>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <thread>

class QLabel;
class QListWidget;
class QTextBrowser;

namespace averunie {

/// One input document a preview page can come from.
struct PreviewSource
{
    QString path;
    QString label;
};

/// One page of the resulting sequence.
struct PreviewPage
{
    /// Index into PagePreviewModel::sources, or -1 for a blank page.
    int source = -1;
    /// Zero-based page in the source document.
    int page = 0;
    QString label;
    /// Extra clockwise rotation applied to the thumbnail.
    int rotation = 0;
};

/// Everything the preview dialog needs to describe a pending operation.
struct PagePreviewModel
{
    QString title;
    QString summary;
    QVector<PreviewSource> sources;
    QVector<PreviewPage> pages;
    QStringList details;
    /// When set, the dialog reads this PDF and reports its structure instead of
    /// rendering thumbnails.
    QString structurePath;
    bool structureOnly = false;
};

/// Shows the resulting page sequence before a PDF operation runs.
///
/// Thumbnails are rendered through QPdfDocument in a worker thread at a small
/// fixed size, at most a bounded number of them, and the rendering stops when
/// the dialog is canceled. When Qt PDF cannot open a source the page list is
/// still shown and the reason is reported instead of inventing a thumbnail.
class PagePreviewDialog : public QDialog
{
public:
    explicit PagePreviewDialog(const PagePreviewModel &model, QWidget *parent = nullptr);
    ~PagePreviewDialog() override;

private:
    void buildUi();
    void startRendering();
    void setThumbnail(int index, const QImage &image);
    void appendNote(const QString &note);
    void finishRendering();

    PagePreviewModel m_model;
    QLabel *m_summaryLabel = nullptr;
    QLabel *m_noteLabel = nullptr;
    QListWidget *m_pageList = nullptr;
    QTextBrowser *m_detailsView = nullptr;

    std::thread m_worker;
    std::atomic<bool> m_cancel{false};
};

} // namespace averunie
