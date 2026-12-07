// GUI test for PdfSpreadView: two-page navigation, zoom mirroring, shared
// search model and keyboard shortcuts on a PDF generated at runtime.

#include "GuiTestSupport.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFont>
#include <QPageSize>
#include <QPainter>
#include <QRect>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <memory>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfDocument>
#include <QPdfPageNavigator>
#include <QPdfSearchModel>
#include <QPdfView>
#include <QPdfWriter>

#include "ui/workspace/PdfSpreadView.h"
#endif

using namespace averunie::test::gui;

#ifdef AVERUNIE_HAVE_QT_PDF

using averunie::PdfSpreadView;

namespace {

// Odd on purpose: the last spread of the document holds a single page.
constexpr int kPageCount = 5;

void writeMultiPagePdf(const QString &path, int pages)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setTitle(QStringLiteral("Spread view test"));

    QPainter painter(&writer);
    QFont font = painter.font();
    font.setPointSize(18);
    painter.setFont(font);
    for (int page = 0; page < pages; ++page) {
        if (page > 0) {
            writer.newPage();
        }
        painter.drawText(QRect(40, 40, 460, 680), Qt::AlignLeft | Qt::TextWordWrap,
                         QStringLiteral("Page %1 of %2").arg(page + 1).arg(pages));
    }
    painter.end();
}

QPdfView *pageView(PdfSpreadView &spread, const QString &accessibleName)
{
    for (QPdfView *view : spread.findChildren<QPdfView *>()) {
        if (view->accessibleName() == accessibleName) {
            return view;
        }
    }
    return nullptr;
}

int pageOf(QPdfView *view)
{
    return view->pageNavigator()->currentPage();
}

} // namespace

class SpreadViewTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void initialSpreadShowsFirstTwoPages();
    void nextAndPreviousMoveBySpread();
    void lastOddPageHidesRightView();
    void pageChangeCallbackReportsLeftPage();
    void zoomModesApplyToBothViews();
    void searchModelIsShared();
    void keyboardNavigationWorks();

private:
    std::unique_ptr<PdfSpreadView> openSpread();

    QTemporaryDir m_directory;
    QString m_pdfPath;
    std::unique_ptr<QPdfDocument> m_document;
};

void SpreadViewTest::initTestCase()
{
    QVERIFY(m_directory.isValid());
    m_pdfPath = m_directory.filePath(QStringLiteral("spread.pdf"));
    writeMultiPagePdf(m_pdfPath, kPageCount);
    QVERIFY(QFileInfo::exists(m_pdfPath));

    m_document = std::make_unique<QPdfDocument>();
    QCOMPARE(m_document->load(m_pdfPath), QPdfDocument::Error::None);
    QVERIFY(QTest::qWaitFor([this] {
        return m_document->status() == QPdfDocument::Status::Ready;
    }, 5000));
    QCOMPARE(m_document->pageCount(), kPageCount);
}

std::unique_ptr<PdfSpreadView> SpreadViewTest::openSpread()
{
    auto spread = std::make_unique<PdfSpreadView>();
    spread->resize(900, 700);
    spread->setDocument(m_document.get());
    spread->show();
    QCoreApplication::processEvents();
    return spread;
}

void SpreadViewTest::initialSpreadShowsFirstTwoPages()
{
    auto spread = openSpread();
    QPdfView *left = pageView(*spread, QStringLiteral("Left page"));
    QPdfView *right = pageView(*spread, QStringLiteral("Right page"));
    QVERIFY(left != nullptr);
    QVERIFY(right != nullptr);

    QCOMPARE(spread->currentPage(), 0);
    QCOMPARE(pageOf(left), 0);
    QCOMPARE(pageOf(right), 1);
    QVERIFY(!right->isHidden());
}

void SpreadViewTest::nextAndPreviousMoveBySpread()
{
    auto spread = openSpread();
    QPdfView *left = pageView(*spread, QStringLiteral("Left page"));
    QPdfView *right = pageView(*spread, QStringLiteral("Right page"));
    QVERIFY(left != nullptr);
    QVERIFY(right != nullptr);

    spread->nextPage();
    QCOMPARE(spread->currentPage(), 2);
    QCOMPARE(pageOf(left), 2);
    QCOMPARE(pageOf(right), 3);

    spread->previousPage();
    QCOMPARE(spread->currentPage(), 0);
    QCOMPARE(pageOf(left), 0);
    QCOMPARE(pageOf(right), 1);
}

void SpreadViewTest::lastOddPageHidesRightView()
{
    auto spread = openSpread();
    QPdfView *left = pageView(*spread, QStringLiteral("Left page"));
    QPdfView *right = pageView(*spread, QStringLiteral("Right page"));
    QVERIFY(left != nullptr);
    QVERIFY(right != nullptr);

    spread->nextPage();
    spread->nextPage();
    QCOMPARE(spread->currentPage(), kPageCount - 1);
    QCOMPARE(pageOf(left), kPageCount - 1);
    QVERIFY(right->isHidden());

    spread->previousPage();
    QCOMPARE(spread->currentPage(), 2);
    QVERIFY(!right->isHidden());
}

void SpreadViewTest::pageChangeCallbackReportsLeftPage()
{
    auto spread = openSpread();
    QList<int> reported;
    spread->onCurrentPageChanged = [&reported](int page) { reported.append(page); };

    spread->nextPage();
    QCOMPARE(reported.size(), 1);
    QCOMPARE(reported.last(), 2);

    spread->nextPage();
    QCOMPARE(reported.size(), 2);
    QCOMPARE(reported.last(), 4);

    spread->previousPage();
    QCOMPARE(reported.last(), 2);
}

void SpreadViewTest::zoomModesApplyToBothViews()
{
    auto spread = openSpread();
    QPdfView *left = pageView(*spread, QStringLiteral("Left page"));
    QPdfView *right = pageView(*spread, QStringLiteral("Right page"));
    QVERIFY(left != nullptr);
    QVERIFY(right != nullptr);

    spread->fitPage();
    QCOMPARE(left->zoomMode(), QPdfView::ZoomMode::FitInView);
    QCOMPARE(right->zoomMode(), QPdfView::ZoomMode::FitInView);

    spread->fitWidth();
    QCOMPARE(left->zoomMode(), QPdfView::ZoomMode::FitToWidth);
    QCOMPARE(right->zoomMode(), QPdfView::ZoomMode::FitToWidth);
}

void SpreadViewTest::searchModelIsShared()
{
    // The model outlives the view so the views never reference a dead model.
    QPdfSearchModel model;
    model.setDocument(m_document.get());

    auto spread = openSpread();
    QPdfView *left = pageView(*spread, QStringLiteral("Left page"));
    QPdfView *right = pageView(*spread, QStringLiteral("Right page"));
    QVERIFY(left != nullptr);
    QVERIFY(right != nullptr);

    spread->setSearchModel(&model);
    QCOMPARE(spread->searchModel(), &model);
    QCOMPARE(left->searchModel(), &model);
    QCOMPARE(right->searchModel(), &model);
}

void SpreadViewTest::keyboardNavigationWorks()
{
    auto spread = openSpread();
    QPdfView *left = pageView(*spread, QStringLiteral("Left page"));
    QVERIFY(left != nullptr);
    spread->focusPage();

    QTest::keyClick(left, Qt::Key_PageDown);
    QCOMPARE(spread->currentPage(), 2);

    QTest::keyClick(left, Qt::Key_PageUp);
    QCOMPARE(spread->currentPage(), 0);

    QTest::keyClick(left, Qt::Key_End, Qt::ControlModifier);
    QCOMPARE(spread->currentPage(), kPageCount - 1);

    QTest::keyClick(left, Qt::Key_Home, Qt::ControlModifier);
    QCOMPARE(spread->currentPage(), 0);
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    SpreadViewTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "SpreadViewTest.moc"

#else // AVERUNIE_HAVE_QT_PDF

class SpreadViewTest : public QObject
{
    Q_OBJECT

private slots:
    void requiresQtPdf()
    {
        QSKIP("Qt PDF is not available in this build, so PdfSpreadView cannot be exercised.");
    }
};

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    SpreadViewTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "SpreadViewTest.moc"

#endif // AVERUNIE_HAVE_QT_PDF
