#include "GuiTestSupport.h"

#include "core/services/SessionService.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QListWidget>
#include <QMimeData>
#include <QPointF>
#include <QResource>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QUrl>
#include <QtTest/QTest>

#include "ui/accessibility/AccessibilityPage.h"
#include "ui/batch/BatchPage.h"
#include "ui/home/HomePage.h"
#include "ui/ocr/OcrPage.h"
#include "ui/pdf/PdfToolsPage.h"
#include "ui/reader/ReaderPage.h"
#include "ui/settings/SettingsPage.h"
#include "ui/shell/MainWindow.h"
#include "ui/workspace/DocumentWorkspace.h"

using namespace averunie;
using namespace averunie::test::gui;

namespace {

QStackedWidget *mainPageStack(MainWindow &window)
{
    // The shell stack is the only one with a page per navigation entry.
    for (QStackedWidget *stack : window.findChildren<QStackedWidget *>()) {
        if (stack->count() == 8) {
            return stack;
        }
    }
    return nullptr;
}

QWidget *expectedPage(MainWindow &window, MainWindow::Section section)
{
    switch (section) {
    case MainWindow::Section::Home:
        return window.findChild<HomePage *>();
    case MainWindow::Section::Document:
        return window.findChild<DocumentWorkspace *>();
    case MainWindow::Section::Reader:
        return window.findChild<ReaderPage *>();
    case MainWindow::Section::Accessibility:
        return window.findChild<AccessibilityPage *>();
    case MainWindow::Section::Ocr:
        return window.findChild<OcrPage *>();
    case MainWindow::Section::PdfTools:
        return window.findChild<PdfToolsPage *>();
    case MainWindow::Section::Batch:
        return window.findChild<BatchPage *>();
    case MainWindow::Section::Settings:
        return window.findChild<SettingsPage *>();
    }
    return nullptr;
}

} // namespace

class MainWindowTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void navigationSwitchesEverySection();
    void openingTextDocumentPopulatesWorkspaceAndReader();
    void dragAndDropIsAccepted();
    void windowStatePersistsAcrossReopen();
};

void MainWindowTest::navigationSwitchesEverySection()
{
    TestServices services;
    MainWindow window(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
    window.show();
    QCoreApplication::processEvents();

    auto *navigation = window.findChild<QListWidget *>(QStringLiteral("navigationRail"));
    QVERIFY(navigation != nullptr);
    QStackedWidget *pages = mainPageStack(window);
    QVERIFY(pages != nullptr);
    QCOMPARE(pages->count(), 8);

    const QList<MainWindow::Section> sections = {
        MainWindow::Section::Home,       MainWindow::Section::Document,
        MainWindow::Section::Reader,     MainWindow::Section::Accessibility,
        MainWindow::Section::Ocr,        MainWindow::Section::PdfTools,
        MainWindow::Section::Batch,      MainWindow::Section::Settings,
    };

    for (MainWindow::Section section : sections) {
        window.showSection(section);
        const int index = static_cast<int>(section);
        QCOMPARE(navigation->currentRow(), index);
        QCOMPARE(pages->currentIndex(), index);

        QWidget *page = expectedPage(window, section);
        QVERIFY(page != nullptr);
        QVERIFY(pages->currentWidget() == page);
    }
}

void MainWindowTest::openingTextDocumentPopulatesWorkspaceAndReader()
{
    TestServices services;
    const QString path = services.writeFile(
        QStringLiteral("sample.txt"),
        QByteArrayLiteral("First paragraph.\n\nSecond paragraph with more words.\n"));

    MainWindow window(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
    window.openDocument(path);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());
    // Tabs store a normalized (canonical when the file exists) path, which on
    // macOS resolves the /var symlink to /private/var.
    QCOMPARE(workspace->document().sourcePath, SessionService::normalizedPath(path));
    QVERIFY(workspace->document().plainText().contains(QStringLiteral("First paragraph")));

    auto *reader = window.findChild<QTextBrowser *>(QStringLiteral("readerView"));
    QVERIFY(reader != nullptr);
    QVERIFY(reader->toPlainText().contains(QStringLiteral("First paragraph")));

    QStackedWidget *pages = mainPageStack(window);
    QVERIFY(pages != nullptr);
    QCOMPARE(pages->currentIndex(), static_cast<int>(MainWindow::Section::Document));
}

void MainWindowTest::dragAndDropIsAccepted()
{
    TestServices services;
    const QString path = services.writeFile(QStringLiteral("dropped.txt"),
                                            QByteArrayLiteral("Dropped document.\n"));

    MainWindow window(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
    window.show();
    QCoreApplication::processEvents();

    QMimeData mimeData;
    mimeData.setUrls({QUrl::fromLocalFile(path)});

    QDragEnterEvent enterEvent(QPointF(20, 20), Qt::CopyAction, &mimeData, Qt::LeftButton,
                               Qt::NoModifier);
    QApplication::sendEvent(&window, &enterEvent);
    QVERIFY(enterEvent.isAccepted());

    QDropEvent dropEvent(QPointF(20, 20), Qt::CopyAction, &mimeData, Qt::LeftButton,
                         Qt::NoModifier);
    QApplication::sendEvent(&window, &dropEvent);
    QVERIFY(dropEvent.isAccepted());

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());
}

void MainWindowTest::windowStatePersistsAcrossReopen()
{
    TestServices services;
    const QSize targetSize(1000, 700);

    {
        MainWindow window(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
        window.show();
        QCoreApplication::processEvents();
        window.resize(targetSize);
        QCoreApplication::processEvents();
        QCOMPARE(window.size(), targetSize);
        window.close();
        QCoreApplication::processEvents();
    }

    QVERIFY(!services.settings()->stringValue(QStringLiteral("window/geometry")).isEmpty());
    QVERIFY(!services.settings()->stringValue(QStringLiteral("window/state")).isEmpty());

    MainWindow reopened(services.documentService(), services.settings(), services.themeManager(), services.bookmarkService());
    QVERIFY(reopened.size() != QSize(1280, 820));
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();
    Q_INIT_RESOURCE(averunie_resources);

    MainWindowTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "MainWindowTest.moc"
