#include <gtest/gtest.h>

#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QTemporaryDir>

#include <functional>
#include <map>
#include <utility>
#include <vector>

#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/operations/PdfOperations.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFOutlineDocumentHelper.hh>
#include <qpdf/QPDFOutlineObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>

#include <string>

#include "pdf/preservation/DocumentPreservation.h"
#endif

namespace {

using averunie::MergeRequest;
using averunie::PdfOperations;

QString writePlainPdf(const QTemporaryDir &directory, const QString &name, int pageCount)
{
    const QString path = directory.filePath(name);
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return {};
    }
    painter.setFont(QFont(QStringLiteral("Arial"), 12));
    for (int page = 0; page < pageCount; ++page) {
        if (page > 0) {
            writer.newPage();
        }
        painter.drawText(QPointF(72, 100),
                         QStringLiteral("Averunie merge outline fixture page %1").arg(page + 1));
    }
    painter.end();
    return path;
}

QByteArray fileBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

#ifdef AVERUNIE_HAVE_QPDF

/// One bookmark to inject: a title, the 0-based source page it points at and
/// its nested entries.
struct OutlineSpec
{
    QString title;
    int pageIndex = 0;
    std::vector<OutlineSpec> children;
};

int countEntries(const std::vector<OutlineSpec> &items)
{
    int count = 0;
    for (const OutlineSpec &item : items) {
        count += 1 + countEntries(item.children);
    }
    return count;
}

std::pair<QPDFObjectHandle, QPDFObjectHandle>
writeItems(QPDF &pdf, const std::vector<OutlineSpec> &items, const QPDFObjectHandle &parent,
           const std::vector<QPDFObjectHandle> &pages)
{
    QPDFObjectHandle first;
    QPDFObjectHandle previous;
    QPDFObjectHandle last;
    for (const OutlineSpec &spec : items) {
        QPDFObjectHandle dictionary = QPDFObjectHandle::newDictionary();
        dictionary.replaceKey("/Title", QPDFObjectHandle::newUnicodeString(spec.title.toStdString()));
        dictionary.replaceKey("/Parent", parent);
        if (spec.pageIndex >= 0 && spec.pageIndex < static_cast<int>(pages.size())) {
            QPDFObjectHandle destination = QPDFObjectHandle::newArray();
            destination.appendItem(pages.at(static_cast<std::size_t>(spec.pageIndex)));
            destination.appendItem(QPDFObjectHandle::newName("/Fit"));
            dictionary.replaceKey("/Dest", destination);
        }
        QPDFObjectHandle item = pdf.makeIndirectObject(dictionary);
        const auto kids = writeItems(pdf, spec.children, item, pages);
        if (kids.first.isInitialized()) {
            item.replaceKey("/First", kids.first);
            item.replaceKey("/Last", kids.second);
            item.replaceKey("/Count", QPDFObjectHandle::newInteger(countEntries(spec.children)));
        }
        if (!previous.isInitialized()) {
            first = item;
        } else {
            previous.replaceKey("/Next", item);
            item.replaceKey("/Prev", previous);
        }
        previous = item;
        last = item;
    }
    return {first, last};
}

/// Adds /Info /Title and an outline to an existing PDF, in place.
bool injectOutline(const QString &path, const QString &title, const std::vector<OutlineSpec> &items)
{
    const QString temporary = path + QStringLiteral(".outline");
    bool written = false;
    try {
        QPDF pdf;
        pdf.processFile(path.toStdString().c_str());

        QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
        if (!info.isDictionary()) {
            info = QPDFObjectHandle::newDictionary();
            pdf.getTrailer().replaceKey("/Info", pdf.makeIndirectObject(info));
        }
        info.replaceKey("/Title", QPDFObjectHandle::newUnicodeString(title.toStdString()));

        QPDFPageDocumentHelper pages(pdf);
        std::vector<QPDFObjectHandle> pageObjects;
        for (const auto &page : pages.getAllPages()) {
            pageObjects.push_back(page.getObjectHandle());
        }

        QPDFObjectHandle dictionary = QPDFObjectHandle::newDictionary();
        dictionary.replaceKey("/Type", QPDFObjectHandle::newName("/Outlines"));
        QPDFObjectHandle root = pdf.makeIndirectObject(dictionary);
        const auto top = writeItems(pdf, items, root, pageObjects);
        if (top.first.isInitialized()) {
            root.replaceKey("/First", top.first);
            root.replaceKey("/Last", top.second);
            root.replaceKey("/Count", QPDFObjectHandle::newInteger(countEntries(items)));
        }
        pdf.getRoot().replaceKey("/Outlines", root);

        QPDFWriter writer(pdf, temporary.toStdString().c_str());
        writer.write();
        written = true;
    } catch (...) {
        written = false;
    }
    if (!written) {
        QFile::remove(temporary);
        return false;
    }
    QFile::remove(path);
    return QFile::rename(temporary, path);
}

/// The outline read back from a written PDF.
struct ReadOutline
{
    QString title;
    int pageIndex = -1;
    std::vector<ReadOutline> children;
};

std::vector<ReadOutline> readOutline(const QString &path)
{
    std::vector<ReadOutline> result;
    QPDF pdf;
    pdf.processFile(path.toStdString().c_str());

    QPDFPageDocumentHelper pages(pdf);
    std::map<QPDFObjGen, int> pageIndex;
    const auto allPages = pages.getAllPages();
    for (int index = 0; index < static_cast<int>(allPages.size()); ++index) {
        const QPDFObjectHandle object = allPages.at(static_cast<std::size_t>(index)).getObjectHandle();
        if (object.isIndirect()) {
            pageIndex.emplace(object.getObjGen(), index);
        }
    }

    std::function<std::vector<ReadOutline>(std::vector<QPDFOutlineObjectHelper>)> read =
        [&](std::vector<QPDFOutlineObjectHelper> items) {
            std::vector<ReadOutline> entries;
            for (QPDFOutlineObjectHelper item : items) {
                ReadOutline entry;
                entry.title = QString::fromStdString(item.getTitle());
                const QPDFObjectHandle page = item.getDestPage();
                if (page.isInitialized() && page.isIndirect()) {
                    const auto found = pageIndex.find(page.getObjGen());
                    if (found != pageIndex.end()) {
                        entry.pageIndex = found->second;
                    }
                }
                entry.children = read(item.getKids());
                entries.push_back(std::move(entry));
            }
            return entries;
        };

    QPDFOutlineDocumentHelper helper(pdf);
    if (helper.hasOutlines()) {
        result = read(helper.getTopLevelOutlines());
    }
    return result;
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

#ifdef AVERUNIE_HAVE_QPDF

TEST(MergeOutline, RebuildsNestedOutlinesWithRemappedDestinations)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString first = writePlainPdf(directory, QStringLiteral("first.pdf"), 3);
    const QString second = writePlainPdf(directory, QStringLiteral("second.pdf"), 2);
    ASSERT_FALSE(first.isEmpty());
    ASSERT_FALSE(second.isEmpty());

    const std::vector<OutlineSpec> firstOutline{
        {QStringLiteral("A1"), 0,
         {{QStringLiteral("A1.1"), 1, {}}}},
        {QStringLiteral("A2"), 2, {}}};
    const std::vector<OutlineSpec> secondOutline{
        {QStringLiteral("B1"), 0,
         {{QStringLiteral("B1.1"), 1, {}}}}};
    ASSERT_TRUE(injectOutline(first, QStringLiteral("Alpha"), firstOutline));
    ASSERT_TRUE(injectOutline(second, QStringLiteral("Beta"), secondOutline));

    const QByteArray firstBytes = fileBytes(first);
    const QByteArray secondBytes = fileBytes(second);

    MergeRequest request;
    request.inputs = {first, second};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request));

    const std::vector<ReadOutline> outline = readOutline(request.outputPath);
    ASSERT_EQ(outline.size(), 2u);
    EXPECT_EQ(outline[0].title, QStringLiteral("Alpha"));
    EXPECT_EQ(outline[0].pageIndex, 0);
    ASSERT_EQ(outline[0].children.size(), 2u);
    EXPECT_EQ(outline[0].children[0].title, QStringLiteral("A1"));
    EXPECT_EQ(outline[0].children[0].pageIndex, 0);
    ASSERT_EQ(outline[0].children[0].children.size(), 1u);
    EXPECT_EQ(outline[0].children[0].children[0].title, QStringLiteral("A1.1"));
    EXPECT_EQ(outline[0].children[0].children[0].pageIndex, 1);
    EXPECT_EQ(outline[0].children[1].title, QStringLiteral("A2"));
    EXPECT_EQ(outline[0].children[1].pageIndex, 2);

    EXPECT_EQ(outline[1].title, QStringLiteral("Beta"));
    EXPECT_EQ(outline[1].pageIndex, 3);
    ASSERT_EQ(outline[1].children.size(), 1u);
    EXPECT_EQ(outline[1].children[0].title, QStringLiteral("B1"));
    EXPECT_EQ(outline[1].children[0].pageIndex, 3);
    ASSERT_EQ(outline[1].children[0].children.size(), 1u);
    EXPECT_EQ(outline[1].children[0].children[0].title, QStringLiteral("B1.1"));
    EXPECT_EQ(outline[1].children[0].children[0].pageIndex, 4);

    const auto pageCount = PdfOperations::pageCount(request.outputPath);
    ASSERT_TRUE(pageCount);
    EXPECT_EQ(*pageCount, 5);

    // The outline growth is the merge's own doing, never an unexplained loss.
    const averunie::OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    bool outlineFinding = false;
    for (const averunie::PreservationFinding &finding : report.diff.findings) {
        if (finding.item == QStringLiteral("Outline entries")) {
            outlineFinding = true;
            EXPECT_NE(finding.state, averunie::PreservationState::Lost)
                << report.summaryText().toStdString();
        }
    }
    EXPECT_TRUE(outlineFinding);

    // Merging never touches its inputs.
    EXPECT_EQ(fileBytes(first), firstBytes);
    EXPECT_EQ(fileBytes(second), secondBytes);
}

TEST(MergeOutline, KeepsADocumentWithoutAnOutline)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString plain = writePlainPdf(directory, QStringLiteral("plain.pdf"), 1);
    const QString outlined = writePlainPdf(directory, QStringLiteral("outlined.pdf"), 2);
    ASSERT_FALSE(plain.isEmpty());
    ASSERT_FALSE(outlined.isEmpty());
    ASSERT_TRUE(injectOutline(outlined, QStringLiteral("Outlined"),
                              std::vector<OutlineSpec>{{QStringLiteral("Only"), 1, {}}}));

    const QByteArray plainBytes = fileBytes(plain);

    MergeRequest request;
    request.inputs = {plain, outlined};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request));

    const std::vector<ReadOutline> outline = readOutline(request.outputPath);
    ASSERT_EQ(outline.size(), 2u);
    // No /Title in the plain document: the file name is the fallback.
    EXPECT_EQ(outline[0].title, QStringLiteral("plain.pdf"));
    EXPECT_TRUE(outline[0].children.empty());
    EXPECT_EQ(outline[1].title, QStringLiteral("Outlined"));
    ASSERT_EQ(outline[1].children.size(), 1u);
    EXPECT_EQ(outline[1].children[0].title, QStringLiteral("Only"));
    EXPECT_EQ(outline[1].children[0].pageIndex, 2);

    EXPECT_EQ(fileBytes(plain), plainBytes);
}

#endif // AVERUNIE_HAVE_QPDF

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
