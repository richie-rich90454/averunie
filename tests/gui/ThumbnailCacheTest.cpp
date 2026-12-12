// GUI test for the bounded thumbnail pipeline in DocumentWorkspace: lazy icon
// loading, the 32 MB LRU budget, scroll retention, the document generation
// guard, and teardown.

#include "GuiTestSupport.h"

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPageSize>
#include <QPixmap>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QtTest/QTest>

#ifdef AVERUNIE_HAVE_QT_PDF
#include <QPdfWriter>

#include "ui/shell/MainWindow.h"
#include "ui/workspace/DocumentWorkspace.h"
#endif

using namespace averunie::test::gui;

#ifdef AVERUNIE_HAVE_QT_PDF

using averunie::DocumentWorkspace;
using averunie::MainWindow;

namespace {

constexpr int kPageCount = 80;
constexpr int kSecondPageCount = 60;
constexpr int kThumbnailTimeoutMs = 60000;
/// Generous upper bound for the icons attached at once: the visible range plus
/// prefetch and retention margin is far smaller, and the whole document must be
/// nowhere near fully loaded.
constexpr int kBoundedIconWindow = 24;
constexpr int kThumbnailWidth = 136;
constexpr int kThumbnailHeight = 180;

QString cacheStatusAccessibleName()
{
    return QStringLiteral("Thumbnail cache statistics: hits, misses, evictions");
}

void writeColorPdf(const QString &path, int pages, const QColor &fill)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setTitle(QStringLiteral("Thumbnail cache test"));

    QPainter painter(&writer);
    const QRect page = painter.viewport();
    QFont font = painter.font();
    font.setPointSize(20);
    painter.setFont(font);
    for (int index = 0; index < pages; ++index) {
        if (index > 0) {
            writer.newPage();
        }
        painter.fillRect(page, fill);
        painter.setPen(Qt::black);
        painter.drawText(48, 80, QStringLiteral("Page %1 of %2").arg(index + 1).arg(pages));
    }
    painter.end();
}

QLabel *cacheStatusLabel(DocumentWorkspace *workspace)
{
    const QList<QLabel *> labels = workspace->findChildren<QLabel *>();
    for (QLabel *label : labels) {
        if (label->accessibleName() == cacheStatusAccessibleName()) {
            return label;
        }
    }
    return nullptr;
}

struct CacheUsage
{
    double usedMb = -1.0;
    int budgetMb = -1;
};

CacheUsage cacheUsage(QLabel *label)
{
    static const QRegularExpression pattern(
        QStringLiteral("([0-9]+(?:\\.[0-9]+)?)/([0-9]+) MB"));
    const QRegularExpressionMatch match = pattern.match(label->text());
    if (!match.hasMatch()) {
        return {};
    }
    return {match.captured(1).toDouble(), match.captured(2).toInt()};
}

int iconCount(QListWidget *list)
{
    int count = 0;
    for (int row = 0; row < list->count(); ++row) {
        if (!list->item(row)->icon().isNull()) {
            ++count;
        }
    }
    return count;
}

QColor iconCornerColor(const QListWidgetItem *item)
{
    if (item == nullptr || item->icon().isNull()) {
        return {};
    }
    const QImage image = item->icon().pixmap(QSize(kThumbnailWidth, kThumbnailHeight)).toImage();
    if (image.isNull()) {
        return {};
    }
    return image.pixelColor(qMin(3, image.width() - 1), qMin(3, image.height() - 1));
}

bool isReddish(const QColor &color)
{
    return color.isValid() && color.red() > color.blue() + 40;
}

bool isBluish(const QColor &color)
{
    return color.isValid() && color.blue() > color.red() + 40;
}

bool allIconsAreBluish(QListWidget *list)
{
    bool any = false;
    for (int row = 0; row < list->count(); ++row) {
        const QListWidgetItem *item = list->item(row);
        if (item->icon().isNull()) {
            continue;
        }
        any = true;
        if (!isBluish(iconCornerColor(item))) {
            return false;
        }
    }
    return any;
}

} // namespace

class ThumbnailCacheTest : public QObject
{
    Q_OBJECT

private slots:
    void initialThumbnailWindowIsBounded();
    void scrollingLoadsVisiblePagesAndReleasesOldOnes();
    void openingSecondDocumentDiscardsStaleThumbnails();
    void closingDocumentClearsThumbnailCache();
};

void ThumbnailCacheTest::initialThumbnailWindowIsBounded()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("eighty-pages.pdf"));
    writeColorPdf(path, kPageCount, Qt::red);

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(path);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    QVERIFY(workspace->hasDocument());
    QVERIFY(workspace->isPdf());
    QCOMPARE(workspace->pageCount(), kPageCount);

    auto *thumbnails = workspace->findChild<QListWidget *>(QStringLiteral("thumbnailList"));
    QVERIFY(thumbnails != nullptr);
    QCOMPARE(thumbnails->count(), kPageCount);

    auto *cacheStatus = cacheStatusLabel(workspace);
    QVERIFY(cacheStatus != nullptr);

    QTRY_VERIFY_WITH_TIMEOUT(iconCount(thumbnails) > 0, kThumbnailTimeoutMs);
    QVERIFY(iconCount(thumbnails) <= kBoundedIconWindow);
    QVERIFY(iconCount(thumbnails) < thumbnails->count());

    const CacheUsage usage = cacheUsage(cacheStatus);
    QCOMPARE(usage.budgetMb, 32);
    QVERIFY(usage.usedMb >= 0.0);
    QVERIFY(usage.usedMb <= 32.0);
}

void ThumbnailCacheTest::scrollingLoadsVisiblePagesAndReleasesOldOnes()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("eighty-pages-scroll.pdf"));
    writeColorPdf(path, kPageCount, Qt::red);

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(path);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    auto *thumbnails = workspace->findChild<QListWidget *>(QStringLiteral("thumbnailList"));
    QVERIFY(thumbnails != nullptr);
    auto *cacheStatus = cacheStatusLabel(workspace);
    QVERIFY(cacheStatus != nullptr);

    QTRY_VERIFY_WITH_TIMEOUT(!thumbnails->item(0)->icon().isNull(), kThumbnailTimeoutMs);

    QScrollBar *scrollBar = thumbnails->verticalScrollBar();
    QVERIFY(scrollBar->maximum() > 0);
    scrollBar->setValue(scrollBar->maximum() / 2);
    QCoreApplication::processEvents();

    const QModelIndex top = thumbnails->indexAt(QPoint(4, 2));
    QVERIFY(top.isValid());
    const int middlePage = top.row();
    QVERIFY(middlePage > 10);

    QTRY_VERIFY_WITH_TIMEOUT(!thumbnails->item(middlePage)->icon().isNull(),
                            kThumbnailTimeoutMs);
    // The first page is far outside the retention margin now, so its icon must
    // have been released instead of accumulating.
    QTRY_VERIFY_WITH_TIMEOUT(thumbnails->item(0)->icon().isNull(), kThumbnailTimeoutMs);
    QVERIFY(iconCount(thumbnails) <= kBoundedIconWindow);

    const CacheUsage usage = cacheUsage(cacheStatus);
    QCOMPARE(usage.budgetMb, 32);
    QVERIFY(usage.usedMb <= 32.0);
}

void ThumbnailCacheTest::openingSecondDocumentDiscardsStaleThumbnails()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString firstPath = directory.filePath(QStringLiteral("first-red.pdf"));
    const QString secondPath = directory.filePath(QStringLiteral("second-blue.pdf"));
    writeColorPdf(firstPath, kPageCount, Qt::red);
    writeColorPdf(secondPath, kSecondPageCount, Qt::blue);

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(firstPath);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    auto *thumbnails = workspace->findChild<QListWidget *>(QStringLiteral("thumbnailList"));
    QVERIFY(thumbnails != nullptr);
    auto *cacheStatus = cacheStatusLabel(workspace);
    QVERIFY(cacheStatus != nullptr);

    QTRY_VERIFY_WITH_TIMEOUT(!thumbnails->item(0)->icon().isNull(), kThumbnailTimeoutMs);
    QVERIFY(isReddish(iconCornerColor(thumbnails->item(0))));

    // Switch while the first document's render queue is still draining. The
    // generation guard must drop anything still pending for the old document.
    window.openDocument(secondPath);

    QTRY_COMPARE_WITH_TIMEOUT(thumbnails->count(), kSecondPageCount, kThumbnailTimeoutMs);
    QCOMPARE(workspace->pageCount(), kSecondPageCount);

    QTRY_VERIFY_WITH_TIMEOUT(allIconsAreBluish(thumbnails), kThumbnailTimeoutMs);
    for (int row = 0; row < thumbnails->count(); ++row) {
        const QListWidgetItem *item = thumbnails->item(row);
        if (item->icon().isNull()) {
            continue;
        }
        QVERIFY2(!isReddish(iconCornerColor(item)),
                 qPrintable(QStringLiteral("stale thumbnail from the first document at row %1")
                                .arg(row)));
    }

    const CacheUsage usage = cacheUsage(cacheStatus);
    QCOMPARE(usage.budgetMb, 32);
    QVERIFY(usage.usedMb <= 32.0);
}

void ThumbnailCacheTest::closingDocumentClearsThumbnailCache()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("eighty-pages-close.pdf"));
    writeColorPdf(path, kPageCount, Qt::red);

    TestServices services;
    MainWindow window(services.documentService(), services.settings(),
                      services.themeManager(), services.bookmarkService());
    window.show();
    window.openDocument(path);

    auto *workspace = window.findChild<DocumentWorkspace *>();
    QVERIFY(workspace != nullptr);
    auto *thumbnails = workspace->findChild<QListWidget *>(QStringLiteral("thumbnailList"));
    QVERIFY(thumbnails != nullptr);
    auto *cacheStatus = cacheStatusLabel(workspace);
    QVERIFY(cacheStatus != nullptr);

    QTRY_VERIFY_WITH_TIMEOUT(!thumbnails->item(0)->icon().isNull(), kThumbnailTimeoutMs);
    QVERIFY(cacheUsage(cacheStatus).usedMb > 0.0);

    window.closeCurrentDocumentTab();

    QVERIFY(!workspace->hasDocument());
    QCOMPARE(thumbnails->count(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(cacheStatus->text().isEmpty(), kThumbnailTimeoutMs);
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    ThumbnailCacheTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "ThumbnailCacheTest.moc"

#else // AVERUNIE_HAVE_QT_PDF

class ThumbnailCacheTest : public QObject
{
    Q_OBJECT

private slots:
    void requiresQtPdf()
    {
        QSKIP("Qt PDF is not available in this build, so thumbnails cannot be exercised.");
    }
};

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    ThumbnailCacheTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "ThumbnailCacheTest.moc"

#endif // AVERUNIE_HAVE_QT_PDF
