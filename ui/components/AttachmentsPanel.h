#pragma once

#include <QWidget>

#include "pdf/attachments/PdfAttachmentInspector.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace averunie {

/// Read-only list of a PDF's embedded files, with explicit extraction.
///
/// Extraction asks for a destination folder, warns about executable or script
/// attachments, and never opens or runs what it wrote. Nothing is opened
/// automatically; the panel only reports the path on disk.
class AttachmentsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit AttachmentsPanel(QWidget *parent = nullptr);

    /// Set the file to inspect. It is not inspected until the user asks.
    void setDocumentPath(const QString &path);

private:
    void buildUi();
    void browseForInput();
    void inspectDocument();
    void extractCurrent();
    void updateExtractionControls();
    void showInspection(const PdfAttachmentInspection &inspection);
    void showError(const Error &error);

    PdfAttachmentInspection m_inspection;
    QLineEdit *m_pathEdit = nullptr;
    QTableWidget *m_attachmentTable = nullptr;
    QPushButton *m_extractButton = nullptr;
    QLabel *m_warningLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
};

} // namespace averunie
