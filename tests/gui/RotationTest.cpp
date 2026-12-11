// GUI test for in-viewer rotation: the angle is cumulative from the original
// PDF, the current page survives each turn, reset restores the plain view, and
// the temporary rotated copy is deleted without ever touching the source file.

#include "GuiTestSupport.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QtTest/QTest>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>

#include "pdf/operations/PdfOperations.h"
#include "ui/shell/MainWindow.h"
#include "ui/workspace/DocumentWorkspace.h"
#endif

using namespace averunie::test::gui;

#ifdef AVERUNIE_HAVE_QT_PDF

using averunie::DocumentWorkspace;
using averunie::MainWindow;
using averunie::PdfOperations;

namespace {

QString corpusPdfPath()
{
    return QDir(QStringLiteral(AVERUNIE_CORPUS_DIR))
        .filePath(QStringLiteral("pdf/multipage-text.pdf"));
}

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

} // namespace

class RotationTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void rotationAccumulatesFromTheOriginal();
    void resetRestoresTheUnrotatedView();
    void closingTheDocumentRemovesTheTempFile();

private:
    QString m_pdfPath;
};

void RotationTest::initTestCase()
{
    m_pdfPath = corpusPdfPath();
    QVERIFY2(QFileInfo::exists(m_pdfPath), qPrintable(m_pdfPath));
}

void RotationTest::rotationAccumulatesFromTheOriginal()
{
    if (!PdfOperations::isAvailable()) {
        QSKIP(qPrintable(PdfOperations::unavailableReason()));
    }

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());
    QVERIFY(workspace->isPdf());
    QCOMPARE(workspace->viewRotationDegrees(), 0);

    auto *pdfDocument = workspace->findChild<QPdfDocument *>();
    QVERIFY(pdfDocument != nullptr);
    QTRY_COMPARE(pdfDocument->status(), QPdfDocument::Status::Ready);

    workspace->goToPage(1);
    QTRY_COMPARE(workspace->currentPage(), 1);

    const QByteArray sourceHash = fileHash(m_pdfPath);
    QVERIFY(!sourceHash.isEmpty());

    workspace->rotateViewRight();
    QCOMPARE(workspace->viewRotationDegrees(), 90);
    workspace->rotateViewRight();
    QCOMPARE(workspace->viewRotationDegrees(), 180);
    workspace->rotateViewLeft();
    QCOMPARE(workspace->viewRotationDegrees(), 90);

    QTRY_COMPARE(workspace->currentPage(), 1);

    const QString tempPath = workspace->viewRotationTempPath();
    QVERIFY(!tempPath.isEmpty());
    QVERIFY(QFileInfo::exists(tempPath));
    QCOMPARE(fileHash(m_pdfPath), sourceHash);
}

void RotationTest::resetRestoresTheUnrotatedView()
{
    if (!PdfOperations::isAvailable()) {
        QSKIP(qPrintable(PdfOperations::unavailableReason()));
    }

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    auto *pdfDocument = workspace->findChild<QPdfDocument *>();
    QVERIFY(pdfDocument != nullptr);
    QTRY_COMPARE(pdfDocument->status(), QPdfDocument::Status::Ready);

    workspace->rotateViewRight();
    const QString tempPath = workspace->viewRotationTempPath();
    QVERIFY(!tempPath.isEmpty());
    QVERIFY(QFileInfo::exists(tempPath));

    workspace->resetViewRotation();
    QCOMPARE(workspace->viewRotationDegrees(), 0);
    QVERIFY(workspace->viewRotationTempPath().isEmpty());
    QVERIFY(!QFileInfo::exists(tempPath));
}

void RotationTest::closingTheDocumentRemovesTheTempFile()
{
    if (!PdfOperations::isAvailable()) {
        QSKIP(qPrintable(PdfOperations::unavailableReason()));
    }

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(m_pdfPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    auto *pdfDocument = workspace->findChild<QPdfDocument *>();
    QVERIFY(pdfDocument != nullptr);
    QTRY_COMPARE(pdfDocument->status(), QPdfDocument::Status::Ready);

    workspace->rotateViewRight();
    const QString tempPath = workspace->viewRotationTempPath();
    QVERIFY(!tempPath.isEmpty());
    QVERIFY(QFileInfo::exists(tempPath));

    window.closeCurrentDocumentTab();

    QVERIFY(!workspace->hasDocument());
    QCOMPARE(workspace->viewRotationDegrees(), 0);
    QTRY_VERIFY(!QFileInfo::exists(tempPath));
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    RotationTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "RotationTest.moc"

#else // AVERUNIE_HAVE_QT_PDF

class RotationTest : public QObject
{
    Q_OBJECT

private slots:
    void requiresQtPdf()
    {
        QSKIP("Qt PDF is not available in this build, so view rotation cannot be exercised.");
    }
};

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    RotationTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "RotationTest.moc"

#endif // AVERUNIE_HAVE_QT_PDF
