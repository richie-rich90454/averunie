#pragma once

#include <QDialog>
#include <QImage>
#include <QString>
#include <QStringList>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

class QComboBox;
class QLabel;
class QPushButton;
class QResizeEvent;
class QSpinBox;

namespace averunie {

/// What a before/after comparison should show.
struct PdfComparisonRequest
{
    QString inputPath;
    QString outputPath;
    QString inputLabel = QStringLiteral("Before");
    QString outputLabel = QStringLiteral("After");
    /// For example "Preset: Balanced". Empty means no preset line.
    QString presetLabel;
    QStringList details;
};

/// Side-by-side before/after view of the same page in two PDFs.
///
/// Only the page currently on screen is rendered, by one background worker,
/// and a newer request supersedes an older one. The dialog never renders the
/// whole document, caps navigation at a bounded page count, and explains
/// missing, encrypted or unreadable documents instead of showing an empty page.
class PdfComparisonDialog : public QDialog
{
public:
    explicit PdfComparisonDialog(const PdfComparisonRequest &request, QWidget *parent = nullptr);
    ~PdfComparisonDialog() override;

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void buildUi();
    void startWorker();
    void requestRender();
    void applyDocumentInfo(int inputPages, int outputPages, const QString &inputError,
                           const QString &outputError);
    void applyRender(int generation, int page, const QImage &input, const QImage &output);
    void updateNavigation();
    void appendNote(const QString &note);
    [[nodiscard]] int renderWidth() const;

    PdfComparisonRequest m_request;
    QLabel *m_summary = nullptr;
    QLabel *m_mismatch = nullptr;
    QLabel *m_note = nullptr;
    QLabel *m_inputCaption = nullptr;
    QLabel *m_outputCaption = nullptr;
    QLabel *m_inputImage = nullptr;
    QLabel *m_outputImage = nullptr;
    QSpinBox *m_pageSpin = nullptr;
    QComboBox *m_zoomCombo = nullptr;
    QPushButton *m_previous = nullptr;
    QPushButton *m_next = nullptr;
    QPushButton *m_close = nullptr;

    std::thread m_worker;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    int m_pendingPage = -1;
    int m_pendingWidth = 0;
    int m_pendingGeneration = 0;
    int m_generation = 0;
    bool m_stop = false;
    std::atomic<bool> m_cancel{false};
    int m_inputPages = -1;
    int m_outputPages = -1;
    int m_currentPage = 0;
};

} // namespace averunie
