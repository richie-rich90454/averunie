#pragma once

#include <QWidget>

#include "pdf/annotations/PdfAnnotationInspector.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace averunie {

/// Read-only list of the annotations already in a PDF.
///
/// Authoring annotations is not implemented. The panel says so plainly and
/// never pretends to create or edit anything; it only lists what the file
/// contains and lets the user jump to an annotation's page.
class AnnotationsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit AnnotationsPanel(QWidget *parent = nullptr);

    /// Set the file to inspect. It is not inspected until the user asks.
    void setDocumentPath(const QString &path);

signals:
    /// Emitted when the user asks to show an annotation's page in the viewer.
    /// The index is zero-based; it is never negative.
    void pageActivated(int pageIndex);

private:
    void buildUi();
    void browseForInput();
    void inspectDocument();
    void activateCurrentRow();
    void updateNavigation();
    void showInspection(const PdfAnnotationInspection &inspection);
    void showError(const Error &error);

    PdfAnnotationInspection m_inspection;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_authoringWarning = nullptr;
    QLabel *m_preservationLabel = nullptr;
    QTableWidget *m_annotationTable = nullptr;
    QPushButton *m_goToPageButton = nullptr;
    QLabel *m_statusLabel = nullptr;
};

} // namespace averunie
