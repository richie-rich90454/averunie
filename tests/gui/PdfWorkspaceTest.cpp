// GUI test for the document workspace: opens a real multi-page PDF from the
// regression corpus through MainWindow and exercises page navigation, search,
// the inspector tabs, and closing the document.

#include "GuiTestSupport.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QtTest/QTest>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>

#include "ui/shell/MainWindow.h"
#include "ui/workspace/DocumentWorkspace.h"
#endif

using namespace averunie::test::gui;

#ifdef AVERUNIE_HAVE_QT_PDF

using averunie::DocumentWorkspace;
using averunie::MainWindow;

namespace {

constexpr int kPageCount = 3;

QString corpusPdfPath()
{
    return QDir(QStringLiteral(AVERUNIE_CORPUS_DIR))
        .filePath(QStringLiteral("pdf/multipage-text.pdf"));
}

} // namespace

class PdfWorkspaceTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void openingPdfPopulatesViewerAndInspector();
    void pageNavigationFollowsTheDocument();
    void searchReportsMatchesAcrossPages();
    void closingTheDocumentTabClearsTheWorkspace();

private:
    QString m_pdfPath;
};

void PdfWorkspaceTest::initTestCase()
{
    m_pdfPath = corpusPdfPath();
    QVERIFY2(QFileInfo::exists(m_pdfPath), qPrintable(m_pdfPath));
}

void PdfWorkspaceTest::openingPdfPopulatesViewerAndInspector()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());
    QVERIFY(workspace->isPdf());
    QCOMPARE(workspace->pageCount(), kPageCount);
    QVERIFY(workspace->document().plainText().contains(QStringLiteral("Averunie corpus PDF")));

    auto *pageSpin = workspace->findChild<QSpinBox *>(QStringLiteral("documentPageSpin"));
    QVERIFY(pageSpin != nullptr);
    QCOMPARE(pageSpin->maximum(), kPageCount);
    QCOMPARE(pageSpin->value(), 1);

    auto *thumbnails = workspace->findChild<QListWidget *>(QStringLiteral("thumbnailList"));
    QVERIFY(thumbnails != nullptr);
    QCOMPARE(thumbnails->count(), kPageCount);

    auto *inspector = workspace->findChild<QTabWidget *>(QStringLiteral("documentInspector"));
    QVERIFY(inspector != nullptr);
    const QStringList expectedTabs = {
        QStringLiteral("Details"), QStringLiteral("Text"),     QStringLiteral("Outline"),
        QStringLiteral("Structure"), QStringLiteral("Forms"),  QStringLiteral("Signatures"),
        QStringLiteral("Annotations"), QStringLiteral("Attachments"),
    };
    for (const QString &label : expectedTabs) {
        int index = -1;
        for (int tab = 0; tab < inspector->count(); ++tab) {
            if (inspector->tabText(tab) == label) {
                index = tab;
                break;
            }
        }
        QVERIFY2(index >= 0, qPrintable(label));
        inspector->setCurrentIndex(index);
        QCOMPARE(inspector->currentIndex(), index);
    }
}

void PdfWorkspaceTest::pageNavigationFollowsTheDocument()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());

    auto *pageSpin = workspace->findChild<QSpinBox *>(QStringLiteral("documentPageSpin"));
    QVERIFY(pageSpin != nullptr);

    workspace->goToPage(2);
    QTRY_COMPARE(workspace->currentPage(), 2);
    QCOMPARE(pageSpin->value(), 3);

    workspace->previousPage();
    QTRY_COMPARE(workspace->currentPage(), 1);
    QCOMPARE(pageSpin->value(), 2);

    workspace->nextPage();
    QTRY_COMPARE(workspace->currentPage(), 2);

    workspace->goToPage(99);
    QTRY_COMPARE(workspace->currentPage(), kPageCount - 1);
    QCOMPARE(pageSpin->value(), kPageCount);
}

void PdfWorkspaceTest::searchReportsMatchesAcrossPages()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    auto *searchField = workspace->findChild<QLineEdit *>(QStringLiteral("documentSearchField"));
    auto *searchStatus = workspace->findChild<QLabel *>(QStringLiteral("documentSearchStatus"));
    QVERIFY(searchField != nullptr);
    QVERIFY(searchStatus != nullptr);

    // The viewer loads the PDF asynchronously; searching before it is ready
    // yields zero matches and never retries.
    auto *pdfDocument = workspace->findChild<QPdfDocument *>();
    QVERIFY(pdfDocument != nullptr);
    QTRY_COMPARE(pdfDocument->status(), QPdfDocument::Status::Ready);

    searchField->setText(QStringLiteral("Third page"));
    QTRY_VERIFY(searchStatus->text().contains(QStringLiteral("1 match")));

    workspace->findNext();
    workspace->findPrevious();

    searchField->clear();
    QTRY_VERIFY(searchStatus->text().isEmpty());
}

void PdfWorkspaceTest::closingTheDocumentTabClearsTheWorkspace()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());

    auto *documentTabs = window.findChild<QTabBar *>(QStringLiteral("documentTabs"));
    QVERIFY(documentTabs != nullptr);
    QCOMPARE(documentTabs->count(), 1);

    window.closeCurrentDocumentTab();

    QVERIFY(!workspace->hasDocument());
    QCOMPARE(documentTabs->count(), 0);
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    PdfWorkspaceTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "PdfWorkspaceTest.moc"

#else // AVERUNIE_HAVE_QT_PDF

class PdfWorkspaceTest : public QObject
{
    Q_OBJECT

private slots:
    void requiresQtPdf()
    {
        QSKIP("Qt PDF is not available in this build, so the PDF workspace cannot be exercised.");
    }
};

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    PdfWorkspaceTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "PdfWorkspaceTest.moc"

#endif // AVERUNIE_HAVE_QT_PDF
