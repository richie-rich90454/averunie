#include <gtest/gtest.h>

#include <QCryptographicHash>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <string>
#include <vector>

#include "pdf/accessibility/PdfRemediationWriter.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace {

using averunie::FigureAltTextRemediation;
using averunie::PdfRemediationRequest;
using averunie::PdfRemediationWriter;
using averunie::ReadingOrderRemediation;
using averunie::Block;
using averunie::Document;
using averunie::Page;

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

bool writeTestPdf(const QString &path)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    painter.setFont(QFont(QStringLiteral("Arial"), 12));
    painter.drawText(QPointF(72, 100), QStringLiteral("Averunie remediation writer fixture"));
    painter.end();
    return true;
}

#ifndef AVERUNIE_HAVE_QPDF

TEST(PdfRemediationWriter, ReportsUnavailableWithoutQpdf)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    QFile file(input);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("%PDF-1.4\n");
    file.close();

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = directory.filePath(QStringLiteral("output.pdf"));
    request.language = QStringLiteral("en-US");

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, averunie::ErrorCode::ExternalToolUnavailable);
    EXPECT_FALSE(PdfRemediationWriter::isAvailable());
}

#else

QPDFObjectHandle arrayOf(std::initializer_list<QPDFObjectHandle> items)
{
    QPDFObjectHandle array = QPDFObjectHandle::newArray();
    for (const QPDFObjectHandle &item : items) {
        array.appendItem(item);
    }
    return array;
}

QString pdfString(QPDFObjectHandle object)
{
    if (!object.isString()) {
        return {};
    }
    try {
        return QString::fromStdString(object.getUTF8Value());
    } catch (const std::exception &) {
        return QString::fromStdString(object.getStringValue());
    }
}

void openFile(QPDF &pdf, const QString &path)
{
    pdf.processFile(path.toStdString().c_str());
}

QString catalogLanguage(const QString &path)
{
    QPDF pdf;
    openFile(pdf, path);
    return pdfString(pdf.getRoot().getKey("/Lang"));
}

QString infoTitle(const QString &path)
{
    QPDF pdf;
    openFile(pdf, path);
    return pdfString(pdf.getTrailer().getKey("/Info").getKey("/Title"));
}

QString xmpPacket(const QString &path)
{
    QPDF pdf;
    openFile(pdf, path);
    QPDFObjectHandle metadata = pdf.getRoot().getKey("/Metadata");
    if (!metadata.isStream()) {
        return {};
    }
    const auto data = metadata.getStreamData(qpdf_dl_all);
    if (!data) {
        return {};
    }
    return QString::fromUtf8(reinterpret_cast<const char *>(data->getBuffer()),
                            static_cast<int>(data->getSize()));
}

bool displayDocTitle(const QString &path)
{
    QPDF pdf;
    openFile(pdf, path);
    QPDFObjectHandle preferences = pdf.getRoot().getKey("/ViewerPreferences");
    if (!preferences.isDictionary()) {
        return false;
    }
    QPDFObjectHandle value = preferences.getKey("/DisplayDocTitle");
    return value.isBool() && value.getBoolValue();
}

void collectFigureAlts(QPDFObjectHandle node, int mcid, QStringList &alts)
{
    if (!node.isDictionary()) {
        return;
    }

    QVector<int> direct;
    std::vector<QPDFObjectHandle> children;
    QPDFObjectHandle kids = node.getKey("/K");
    auto handle = [&](QPDFObjectHandle kid) {
        if (kid.isInteger()) {
            direct.append(static_cast<int>(kid.getIntValue()));
        } else if (kid.isDictionary() && kid.getKey("/Type").isName()
                   && kid.getKey("/Type").getName() == "/MCR"
                   && kid.getKey("/MCID").isInteger()) {
            direct.append(static_cast<int>(kid.getKey("/MCID").getIntValue()));
        } else if (kid.isDictionary()) {
            children.push_back(kid);
        }
    };
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            handle(kids.getArrayItem(index));
        }
    } else if (kids.isInteger() || kids.isDictionary()) {
        handle(kids);
    }

    const bool isFigure = node.getKey("/S").isName()
        && node.getKey("/S").getName() == "/Figure";
    if (isFigure && direct.contains(mcid)) {
        alts << pdfString(node.getKey("/Alt"));
    }
    for (QPDFObjectHandle child : children) {
        collectFigureAlts(child, mcid, alts);
    }
}

QStringList figureAlts(const QString &path, int mcid)
{
    QPDF pdf;
    openFile(pdf, path);
    QStringList alts;
    QPDFObjectHandle structRoot = pdf.getRoot().getKey("/StructTreeRoot");
    QPDFObjectHandle kids = structRoot.getKey("/K");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectFigureAlts(kids.getArrayItem(index), mcid, alts);
        }
    } else {
        collectFigureAlts(kids, mcid, alts);
    }
    return alts;
}

/// Adds a catalog language, a structure tree with figures and an XMP packet to
/// a PDF produced by QPdfWriter, so the writer has real targets to match.
bool tagFixture(const QString &input, const QString &output)
{
    QPDF pdf;
    openFile(pdf, input);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return false;
    }
    QPDFObjectHandle page = pages.front().getObjectHandle();
    QPDFObjectHandle root = pdf.getRoot();

    root.replaceKey("/Lang", QPDFObjectHandle::newString("fr-FR"));
    QPDFObjectHandle markInfo = QPDFObjectHandle::newDictionary();
    markInfo.replaceKey("/Marked", QPDFObjectHandle::newBool(true));
    root.replaceKey("/MarkInfo", markInfo);

    auto figure = [&](int mcid) {
        QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
        dict.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
        dict.replaceKey("/S", QPDFObjectHandle::newName("/Figure"));
        dict.replaceKey("/K", QPDFObjectHandle::newInteger(mcid));
        return pdf.makeIndirectObject(dict);
    };

    QPDFObjectHandle figure5 = figure(5);
    QPDFObjectHandle figure7 = figure(7);
    QPDFObjectHandle duplicateA = figure(9);
    QPDFObjectHandle duplicateB = figure(9);

    QPDFObjectHandle mcr = QPDFObjectHandle::newDictionary();
    mcr.replaceKey("/Type", QPDFObjectHandle::newName("/MCR"));
    mcr.replaceKey("/MCID", QPDFObjectHandle::newInteger(11));
    mcr.replaceKey("/Pg", page);
    QPDFObjectHandle figure11 = QPDFObjectHandle::newDictionary();
    figure11.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    figure11.replaceKey("/S", QPDFObjectHandle::newName("/Figure"));
    figure11.replaceKey("/K", mcr);
    figure11 = pdf.makeIndirectObject(figure11);

    QPDFObjectHandle document = QPDFObjectHandle::newDictionary();
    document.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    document.replaceKey("/S", QPDFObjectHandle::newName("/Document"));
    document.replaceKey("/Pg", page);
    document.replaceKey("/K", arrayOf({figure5, figure7, duplicateA, duplicateB, figure11}));

    QPDFObjectHandle structRoot = QPDFObjectHandle::newDictionary();
    structRoot.replaceKey("/Type", QPDFObjectHandle::newName("/StructTreeRoot"));
    structRoot.replaceKey("/K", document);
    root.replaceKey("/StructTreeRoot", pdf.makeIndirectObject(structRoot));

    const QString xmp = QStringLiteral(
        "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">\n"
        " <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
        "  <rdf:Description rdf:about=\"\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
        "   <dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Old title</rdf:li></rdf:Alt></dc:title>\n"
        "  </rdf:Description>\n"
        " </rdf:RDF>\n"
        "</x:xmpmeta>\n"
        "<?xpacket end=\"w\"?>");
    QPDFObjectHandle stream = QPDFObjectHandle::newStream(&pdf, xmp.toStdString());
    stream.replaceKey("/Type", QPDFObjectHandle::newName("/Metadata"));
    stream.replaceKey("/Subtype", QPDFObjectHandle::newName("/XML"));
    root.replaceKey("/Metadata", pdf.makeIndirectObject(stream));

    QPDFWriter writer(pdf, output.toStdString().c_str());
    writer.write();
    return true;
}

/// Adds a synthetic signature widget and AcroForm field so the refusal can be
/// exercised without a genuinely signed document.
bool addSyntheticSignature(const QString &input, const QString &output)
{
    QPDF pdf;
    openFile(pdf, input);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return false;
    }
    QPDFObjectHandle page = pages.front().getObjectHandle();

    QPDFObjectHandle annotations = page.getKey("/Annots");
    if (!annotations.isArray()) {
        annotations = pdf.makeIndirectObject(QPDFObjectHandle::newArray());
        page.replaceKey("/Annots", annotations);
    }

    QPDFObjectHandle widget = QPDFObjectHandle::newDictionary();
    widget.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
    widget.replaceKey("/Subtype", QPDFObjectHandle::newName("/Widget"));
    widget.replaceKey("/FT", QPDFObjectHandle::newName("/Sig"));
    widget.replaceKey("/T", QPDFObjectHandle::newString("Signature1"));
    widget.replaceKey("/Rect", arrayOf({QPDFObjectHandle::newInteger(10),
                                        QPDFObjectHandle::newInteger(10),
                                        QPDFObjectHandle::newInteger(110),
                                        QPDFObjectHandle::newInteger(50)}));

    QPDFObjectHandle value = QPDFObjectHandle::newDictionary();
    value.replaceKey("/Type", QPDFObjectHandle::newName("/Sig"));
    value.replaceKey("/Filter", QPDFObjectHandle::newName("/Adobe.PPKLite"));
    value.replaceKey("/SubFilter", QPDFObjectHandle::newName("/adbe.pkcs7.detached"));
    value.replaceKey("/ByteRange", arrayOf({QPDFObjectHandle::newInteger(0),
                                            QPDFObjectHandle::newInteger(1),
                                            QPDFObjectHandle::newInteger(2),
                                            QPDFObjectHandle::newInteger(3)}));
    value.replaceKey("/Contents", QPDFObjectHandle::newString(std::string(16, '0')));
    widget.replaceKey("/V", value);
    widget = pdf.makeIndirectObject(widget);
    annotations.appendItem(widget);

    QPDFObjectHandle acroForm = pdf.getRoot().getKey("/AcroForm");
    if (!acroForm.isDictionary()) {
        acroForm = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
        pdf.getRoot().replaceKey("/AcroForm", acroForm);
    }
    QPDFObjectHandle fields = acroForm.getKey("/Fields");
    if (!fields.isArray()) {
        fields = pdf.makeIndirectObject(QPDFObjectHandle::newArray());
        acroForm.replaceKey("/Fields", fields);
    }
    fields.appendItem(widget);

    QPDFWriter writer(pdf, output.toStdString().c_str());
    writer.write();
    return true;
}

TEST(PdfRemediationWriter, AppliesLanguageTitleAndDisplayDocTitle)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagFixture(plain, input));

    const QByteArray inputHash = fileHash(input);
    ASSERT_FALSE(inputHash.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    request.language = QStringLiteral("en-US");
    request.title = QStringLiteral("Remediated title");
    request.setDisplayDocTitle = true;
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_TRUE(result->outputReopened);
    EXPECT_TRUE(result->pageCountMatches);
    EXPECT_TRUE(result->languageReadBack);
    EXPECT_TRUE(result->titleReadBack);
    EXPECT_FALSE(result->signaturePresent);
    EXPECT_GE(result->appliedCount(), 4);

    // The input is never modified.
    EXPECT_EQ(fileHash(input), inputHash);

    // Independent read-back from the written file.
    EXPECT_EQ(catalogLanguage(output), QStringLiteral("en-US"));
    EXPECT_EQ(infoTitle(output), QStringLiteral("Remediated title"));
    EXPECT_TRUE(displayDocTitle(output));
    const QString xmp = xmpPacket(output);
    EXPECT_TRUE(xmp.contains(QStringLiteral("Remediated title")));
    EXPECT_FALSE(xmp.contains(QStringLiteral("Old title")));
}

TEST(PdfRemediationWriter, AppliesUnambiguousAltTextAndSkipsAmbiguousTargets)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagFixture(plain, input));
    const QByteArray inputHash = fileHash(input);
    ASSERT_FALSE(inputHash.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;

    FigureAltTextRemediation unique;
    unique.pageIndex = 0;
    unique.mcid = 5;
    unique.altText = QStringLiteral("A bar chart of sales");
    request.figureAltTexts.append(unique);

    FigureAltTextRemediation viaReference;
    viaReference.pageIndex = 0;
    viaReference.mcid = 11;
    viaReference.altText = QStringLiteral("A photo of the team");
    request.figureAltTexts.append(viaReference);

    FigureAltTextRemediation ambiguous;
    ambiguous.pageIndex = 0;
    ambiguous.mcid = 9;
    ambiguous.altText = QStringLiteral("Ambiguous target");
    request.figureAltTexts.append(ambiguous);

    FigureAltTextRemediation missing;
    missing.pageIndex = 0;
    missing.mcid = 42;
    missing.altText = QStringLiteral("Missing target");
    request.figureAltTexts.append(missing);

    ASSERT_TRUE(request.validate());
    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());

    EXPECT_EQ(result->altTextsReadBack, 2);
    ASSERT_EQ(result->skippedCount(), 2);
    bool sawAmbiguous = false;
    bool sawMissing = false;
    for (const averunie::RemediationEntry &entry : result->skipped) {
        sawAmbiguous = sawAmbiguous || entry.detail.contains(QStringLiteral("ambiguous"));
        sawMissing = sawMissing || entry.detail.contains(QStringLiteral("No Figure"));
    }
    EXPECT_TRUE(sawAmbiguous);
    EXPECT_TRUE(sawMissing);

    const QStringList mcid5 = figureAlts(output, 5);
    ASSERT_EQ(mcid5.size(), 1);
    EXPECT_EQ(mcid5.front(), QStringLiteral("A bar chart of sales"));

    const QStringList mcid11 = figureAlts(output, 11);
    ASSERT_EQ(mcid11.size(), 1);
    EXPECT_EQ(mcid11.front(), QStringLiteral("A photo of the team"));

    // Both ambiguous candidates keep their empty alternate text.
    const QStringList mcid9 = figureAlts(output, 9);
    ASSERT_EQ(mcid9.size(), 2);
    for (const QString &alt : mcid9) {
        EXPECT_TRUE(alt.isEmpty());
    }

    // The input is never modified.
    EXPECT_EQ(fileHash(input), inputHash);
}

TEST(PdfRemediationWriter, RejectsInvalidOutputPaths)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    ASSERT_TRUE(writeTestPdf(input));
    const QByteArray inputHash = fileHash(input);

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = input;
    request.language = QStringLiteral("en-US");
    EXPECT_FALSE(request.validate());

    request.outputPath = directory.filePath(QStringLiteral("missing/sub/output.pdf"));
    ASSERT_TRUE(request.validate());
    const auto result = PdfRemediationWriter::write(request);
    ASSERT_FALSE(result);
    EXPECT_FALSE(QFile::exists(request.outputPath));
    EXPECT_EQ(fileHash(input), inputHash);
}

TEST(PdfRemediationWriter, RefusesSignedDocumentUnlessAllowed)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString signedInput = directory.filePath(QStringLiteral("signed.pdf"));
    const QString refusedOutput = directory.filePath(QStringLiteral("refused.pdf"));
    const QString allowedOutput = directory.filePath(QStringLiteral("allowed.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(addSyntheticSignature(plain, signedInput));

    PdfRemediationRequest request;
    request.inputPath = signedInput;
    request.outputPath = refusedOutput;
    request.language = QStringLiteral("en-US");

    const auto refused = PdfRemediationWriter::write(request);
    ASSERT_FALSE(refused);
    EXPECT_TRUE(refused.error().message.contains(QStringLiteral("signed"))
                || refused.error().message.contains(QStringLiteral("signature"), Qt::CaseInsensitive));
    EXPECT_TRUE(refused.error().detail.contains(QStringLiteral("signature"), Qt::CaseInsensitive));
    EXPECT_FALSE(QFile::exists(refusedOutput));

    request.outputPath = allowedOutput;
    request.allowSignatureInvalidation = true;
    request.validateOutput = false;
    const auto allowed = PdfRemediationWriter::write(request);
    ASSERT_TRUE(allowed) << (allowed ? "" : allowed.error().toString().toStdString());
    EXPECT_TRUE(allowed->signaturePresent);
    EXPECT_TRUE(allowed->signatureInvalidated);
    EXPECT_FALSE(allowed->warning.isEmpty());
    EXPECT_TRUE(QFile::exists(allowedOutput));
}

/// Adds a structure tree with three ordered paragraphs and a duplicated MCID
/// to a PDF produced by QPdfWriter, so the writer has an order to change.
bool tagReadingOrderFixture(const QString &input, const QString &output)
{
    QPDF pdf;
    openFile(pdf, input);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return false;
    }
    QPDFObjectHandle page = pages.front().getObjectHandle();
    QPDFObjectHandle root = pdf.getRoot();

    QPDFObjectHandle markInfo = QPDFObjectHandle::newDictionary();
    markInfo.replaceKey("/Marked", QPDFObjectHandle::newBool(true));
    root.replaceKey("/MarkInfo", markInfo);

    auto paragraph = [&](int mcid) {
        QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
        dict.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
        dict.replaceKey("/S", QPDFObjectHandle::newName("/P"));
        dict.replaceKey("/Pg", page);
        dict.replaceKey("/K", QPDFObjectHandle::newInteger(mcid));
        return pdf.makeIndirectObject(dict);
    };

    QPDFObjectHandle first = paragraph(1);
    QPDFObjectHandle second = paragraph(2);
    QPDFObjectHandle third = paragraph(3);
    QPDFObjectHandle duplicateA = paragraph(9);
    QPDFObjectHandle duplicateB = paragraph(9);

    QPDFObjectHandle document = QPDFObjectHandle::newDictionary();
    document.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    document.replaceKey("/S", QPDFObjectHandle::newName("/Document"));
    document.replaceKey("/Pg", page);
    document.replaceKey("/K", arrayOf({first, second, third, duplicateA, duplicateB}));

    QPDFObjectHandle structRoot = QPDFObjectHandle::newDictionary();
    structRoot.replaceKey("/Type", QPDFObjectHandle::newName("/StructTreeRoot"));
    structRoot.replaceKey("/K", pdf.makeIndirectObject(document));
    root.replaceKey("/StructTreeRoot", pdf.makeIndirectObject(structRoot));

    QPDFWriter writer(pdf, output.toStdString().c_str());
    writer.write();
    return true;
}

/// The page's MCIDs in structure-tree order.
void collectStructureMcids(QPDFObjectHandle node, QVector<int> &mcids)
{
    if (!node.isDictionary()) {
        return;
    }
    QPDFObjectHandle kids = node.getKey("/K");
    auto handle = [&](QPDFObjectHandle kid) {
        if (kid.isInteger()) {
            mcids.append(static_cast<int>(kid.getIntValue()));
        } else if (kid.isDictionary() && kid.getKey("/Type").isName()
                   && kid.getKey("/Type").getName() == "/MCR"
                   && kid.getKey("/MCID").isInteger()) {
            mcids.append(static_cast<int>(kid.getKey("/MCID").getIntValue()));
        } else if (kid.isDictionary()) {
            collectStructureMcids(kid, mcids);
        }
    };
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            handle(kids.getArrayItem(index));
        }
    } else {
        handle(kids);
    }
}

QVector<int> structureMcidOrder(const QString &path)
{
    QPDF pdf;
    openFile(pdf, path);
    QVector<int> mcids;
    QPDFObjectHandle structRoot = pdf.getRoot().getKey("/StructTreeRoot");
    if (!structRoot.isDictionary()) {
        return mcids;
    }
    QPDFObjectHandle kids = structRoot.getKey("/K");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectStructureMcids(kids.getArrayItem(index), mcids);
        }
    } else {
        collectStructureMcids(kids, mcids);
    }
    return mcids;
}

QByteArray pageContent(const QString &path)
{
    QPDF pdf;
    openFile(pdf, path);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return {};
    }
    QPDFObjectHandle contents = pages.front().getObjectHandle().getKey("/Contents");
    const auto data = contents.getStreamData(qpdf_dl_all);
    if (!data) {
        return {};
    }
    return QByteArray(reinterpret_cast<const char *>(data->getBuffer()),
                      static_cast<int>(data->getSize()));
}

TEST(PdfRemediationWriter, ReordersStructureTreeToRequestedBlockOrder)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagReadingOrderFixture(plain, input));
    ASSERT_EQ(structureMcidOrder(input), (QVector<int>{1, 2, 3, 9, 9}));

    const QByteArray inputHash = fileHash(input);
    const QByteArray inputContent = pageContent(input);
    ASSERT_FALSE(inputHash.isEmpty());
    ASSERT_FALSE(inputContent.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    ReadingOrderRemediation order;
    order.pageIndex = 0;
    order.blockOrder = {103, 102, 101};
    order.blockMcids.insert(101, 1);
    order.blockMcids.insert(102, 2);
    order.blockMcids.insert(103, 3);
    request.readingOrders.append(order);
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_TRUE(result->outputReopened);
    EXPECT_TRUE(result->pageCountMatches);
    EXPECT_EQ(result->readingOrdersReadBack, 1);
    EXPECT_EQ(result->skippedCount(), 0);

    // The order was reversed and read back; the duplicated MCID is untouched.
    EXPECT_EQ(structureMcidOrder(output), (QVector<int>{3, 2, 1, 9, 9}));

    // The input is never modified and the page content is unchanged.
    EXPECT_EQ(fileHash(input), inputHash);
    EXPECT_EQ(pageContent(output), inputContent);
}

TEST(PdfRemediationWriter, SkipsAmbiguousMcidsInReadingOrder)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagReadingOrderFixture(plain, input));

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    ReadingOrderRemediation order;
    order.pageIndex = 0;
    order.blockOrder = {103, 102, 101};
    order.blockMcids.insert(101, 1);
    order.blockMcids.insert(102, 9);
    order.blockMcids.insert(103, 3);
    request.readingOrders.append(order);
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_EQ(result->readingOrdersReadBack, 1);
    ASSERT_GE(result->skippedCount(), 1);
    bool sawAmbiguous = false;
    for (const averunie::RemediationEntry &entry : result->skipped) {
        sawAmbiguous = sawAmbiguous || entry.detail.contains(QStringLiteral("ambiguous"));
    }
    EXPECT_TRUE(sawAmbiguous);

    // Only MCIDs 1 and 3 swapped; the ambiguous MCID 9 kept its place.
    EXPECT_EQ(structureMcidOrder(output), (QVector<int>{3, 2, 1, 9, 9}));
}

TEST(PdfRemediationWriter, RefusesSignedReadingOrderUnlessAllowed)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString signedInput = directory.filePath(QStringLiteral("signed.pdf"));
    const QString refusedOutput = directory.filePath(QStringLiteral("refused.pdf"));
    const QString allowedOutput = directory.filePath(QStringLiteral("allowed.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(addSyntheticSignature(plain, signedInput));

    PdfRemediationRequest request;
    request.inputPath = signedInput;
    request.outputPath = refusedOutput;
    ReadingOrderRemediation order;
    order.pageIndex = 0;
    order.blockOrder = {2, 1};
    order.blockMcids.insert(1, 1);
    order.blockMcids.insert(2, 2);
    request.readingOrders.append(order);
    ASSERT_TRUE(request.validate());

    const auto refused = PdfRemediationWriter::write(request);
    ASSERT_FALSE(refused);
    EXPECT_FALSE(QFile::exists(refusedOutput));

    request.outputPath = allowedOutput;
    request.allowSignatureInvalidation = true;
    request.validateOutput = false;
    const auto allowed = PdfRemediationWriter::write(request);
    ASSERT_TRUE(allowed) << (allowed ? "" : allowed.error().toString().toStdString());
    EXPECT_TRUE(allowed->signaturePresent);
    EXPECT_TRUE(allowed->signatureInvalidated);
    EXPECT_TRUE(QFile::exists(allowedOutput));
}

/// A structure tree with one heading, one figure, one two-cell table, one link,
/// and duplicated heading/link elements, so each remediation kind has both an
/// unambiguous and an ambiguous target.
bool tagSemanticFixture(const QString &input, const QString &output)
{
    QPDF pdf;
    openFile(pdf, input);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return false;
    }
    QPDFObjectHandle page = pages.front().getObjectHandle();
    QPDFObjectHandle root = pdf.getRoot();

    QPDFObjectHandle markInfo = QPDFObjectHandle::newDictionary();
    markInfo.replaceKey("/Marked", QPDFObjectHandle::newBool(true));
    root.replaceKey("/MarkInfo", markInfo);

    auto element = [&](const char *role, int mcid) {
        QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
        dict.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
        dict.replaceKey("/S", QPDFObjectHandle::newName(role));
        dict.replaceKey("/Pg", page);
        dict.replaceKey("/K", QPDFObjectHandle::newInteger(mcid));
        return dict;
    };

    QPDFObjectHandle heading = element("/H2", 1);
    QPDFObjectHandle figure = element("/Figure", 6);
    QPDFObjectHandle link = element("/Link", 4);
    QPDFObjectHandle duplicateLinkA = element("/Link", 7);
    QPDFObjectHandle duplicateLinkB = element("/Link", 7);
    QPDFObjectHandle ambiguousHeadingA = element("/H1", 5);
    QPDFObjectHandle ambiguousHeadingB = element("/H1", 5);

    QPDFObjectHandle cellA = element("/TD", 2);
    QPDFObjectHandle cellB = element("/TD", 3);
    QPDFObjectHandle row = QPDFObjectHandle::newDictionary();
    row.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    row.replaceKey("/S", QPDFObjectHandle::newName("/TR"));
    row.replaceKey("/K", arrayOf({cellA, cellB}));
    QPDFObjectHandle table = QPDFObjectHandle::newDictionary();
    table.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    table.replaceKey("/S", QPDFObjectHandle::newName("/Table"));
    table.replaceKey("/K", arrayOf({row}));

    QPDFObjectHandle document = QPDFObjectHandle::newDictionary();
    document.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    document.replaceKey("/S", QPDFObjectHandle::newName("/Document"));
    document.replaceKey("/Pg", page);
    document.replaceKey("/K", arrayOf({heading, figure, table, link,
                                       duplicateLinkA, duplicateLinkB,
                                       ambiguousHeadingA, ambiguousHeadingB}));

    QPDFObjectHandle structRoot = QPDFObjectHandle::newDictionary();
    structRoot.replaceKey("/Type", QPDFObjectHandle::newName("/StructTreeRoot"));
    structRoot.replaceKey("/K", pdf.makeIndirectObject(document));
    root.replaceKey("/StructTreeRoot", pdf.makeIndirectObject(structRoot));

    QPDFWriter writer(pdf, output.toStdString().c_str());
    writer.write();
    return true;
}

QString pdfName(QPDFObjectHandle object)
{
    if (!object.isName()) {
        return {};
    }
    QString name = QString::fromStdString(object.getName());
    if (name.startsWith(QLatin1Char('/'))) {
        name.remove(0, 1);
    }
    return name;
}

struct ElementView
{
    QString role;
    QString alt;
    QString scope;
};

void collectElementViews(QPDFObjectHandle node, int mcid, std::vector<ElementView> &views)
{
    if (!node.isDictionary()) {
        return;
    }

    QVector<int> direct;
    std::vector<QPDFObjectHandle> children;
    QPDFObjectHandle kids = node.getKey("/K");
    auto handle = [&](QPDFObjectHandle kid) {
        if (kid.isInteger()) {
            direct.append(static_cast<int>(kid.getIntValue()));
        } else if (kid.isDictionary() && kid.getKey("/Type").isName()
                   && kid.getKey("/Type").getName() == "/MCR"
                   && kid.getKey("/MCID").isInteger()) {
            direct.append(static_cast<int>(kid.getKey("/MCID").getIntValue()));
        } else if (kid.isDictionary()) {
            children.push_back(kid);
        }
    };
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            handle(kids.getArrayItem(index));
        }
    } else if (kids.isInteger() || kids.isDictionary()) {
        handle(kids);
    }

    if (direct.contains(mcid)) {
        views.push_back(ElementView{pdfName(node.getKey("/S")), pdfString(node.getKey("/Alt")),
                                    pdfName(node.getKey("/Scope"))});
    }
    for (QPDFObjectHandle child : children) {
        collectElementViews(child, mcid, views);
    }
}

std::vector<ElementView> elementViews(const QString &path, int mcid)
{
    QPDF pdf;
    openFile(pdf, path);
    std::vector<ElementView> views;
    QPDFObjectHandle structRoot = pdf.getRoot().getKey("/StructTreeRoot");
    if (!structRoot.isDictionary()) {
        return views;
    }
    QPDFObjectHandle kids = structRoot.getKey("/K");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectElementViews(kids.getArrayItem(index), mcid, views);
        }
    } else {
        collectElementViews(kids, mcid, views);
    }
    return views;
}

/// Replaces the first page's content with marked-content text and adds a
/// structure tree plus a /ParentTree. MCID 8 exists only so that a block whose
/// reading order is 9 would target it under a `readingOrder - 1` convention.
bool tagMcidFixture(const QString &input, const QString &output)
{
    QPDF pdf;
    openFile(pdf, input);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    if (pages.empty()) {
        return false;
    }
    QPDFObjectHandle page = pages.front().getObjectHandle();
    QPDFObjectHandle root = pdf.getRoot();

    QPDFObjectHandle markInfo = QPDFObjectHandle::newDictionary();
    markInfo.replaceKey("/Marked", QPDFObjectHandle::newBool(true));
    root.replaceKey("/MarkInfo", markInfo);

    const std::string content =
        "BT 72 700 Td /P <</MCID 0>> BDC (Alpha heading) Tj EMC ET\n"
        "BT 72 680 Td /P <</MCID 1>> BDC (Beta heading) Tj EMC ET\n"
        "BT 72 660 Td /P <</MCID 2>> BDC (Gamma figure) Tj EMC ET\n"
        "BT 72 640 Td /P <</MCID 3>> BDC (Gamma link) Tj EMC ET\n"
        "BT 72 620 Td /P <</MCID 4>> BDC (Duplicate text) Tj EMC ET\n"
        "BT 72 600 Td /P <</MCID 5>> BDC (Duplicate text) Tj EMC ET\n"
        "BT 72 580 Td /P <</MCID 8>> BDC (Wrong target) Tj EMC ET\n";
    page.replaceKey("/Contents", QPDFObjectHandle::newStream(&pdf, content));

    auto element = [&](const char *role, int mcid) {
        QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
        dict.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
        dict.replaceKey("/S", QPDFObjectHandle::newName(role));
        dict.replaceKey("/Pg", page);
        dict.replaceKey("/K", QPDFObjectHandle::newInteger(mcid));
        return pdf.makeIndirectObject(dict);
    };

    QPDFObjectHandle headingA = element("/H2", 0);
    QPDFObjectHandle headingB = element("/H2", 1);
    QPDFObjectHandle figure = element("/Figure", 2);
    QPDFObjectHandle link = element("/Link", 3);
    QPDFObjectHandle duplicateA = element("/H1", 4);
    QPDFObjectHandle duplicateB = element("/H1", 5);
    QPDFObjectHandle wrongTarget = element("/H2", 8);

    QPDFObjectHandle document = QPDFObjectHandle::newDictionary();
    document.replaceKey("/Type", QPDFObjectHandle::newName("/StructElem"));
    document.replaceKey("/S", QPDFObjectHandle::newName("/Document"));
    document.replaceKey("/Pg", page);
    document.replaceKey("/K", arrayOf({headingA, headingB, figure, link,
                                       duplicateA, duplicateB, wrongTarget}));

    QPDFObjectHandle parentArray = QPDFObjectHandle::newArray();
    for (int index = 0; index <= 8; ++index) {
        parentArray.appendItem(QPDFObjectHandle::newNull());
    }
    parentArray.setArrayItem(0, headingA);
    parentArray.setArrayItem(1, headingB);
    parentArray.setArrayItem(2, figure);
    parentArray.setArrayItem(3, link);
    parentArray.setArrayItem(4, duplicateA);
    parentArray.setArrayItem(5, duplicateB);
    parentArray.setArrayItem(8, wrongTarget);

    QPDFObjectHandle structRoot = QPDFObjectHandle::newDictionary();
    structRoot.replaceKey("/Type", QPDFObjectHandle::newName("/StructTreeRoot"));
    structRoot.replaceKey("/K", pdf.makeIndirectObject(document));
    structRoot.replaceKey("/ParentTree", pdf.makeIndirectObject(arrayOf({parentArray})));
    root.replaceKey("/StructTreeRoot", pdf.makeIndirectObject(structRoot));
    page.replaceKey("/StructParents", QPDFObjectHandle::newInteger(0));

    QPDFWriter writer(pdf, output.toStdString().c_str());
    writer.write();
    return true;
}

Document onePageBlockDocument(const Block &block)
{
    Document document;
    document.sourcePath = QStringLiteral("fixture.pdf");
    Page page;
    page.index = 0;
    page.blocks.append(block);
    document.pages.append(page);
    return document;
}

TEST(PdfRemediationWriter, MapsBlockByTextWhenReadingOrderIsNotMcidPlusOne)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagMcidFixture(plain, input));

    Block block;
    block.id = 101;
    block.text = QStringLiteral("Beta heading");
    // The old convention would target MCID 8 ("Wrong target").
    block.readingOrder = 9;
    const Document document = onePageBlockDocument(block);

    const auto content = averunie::readPageMcidContent(input);
    ASSERT_TRUE(content) << (content ? "" : content.error().toString().toStdString());
    const averunie::BlockMcidMapping mapping =
        averunie::mapBlocksToMcids(document, *content);
    ASSERT_EQ(mapping.mcidFor(101), 1);
    EXPECT_TRUE(mapping.unmapped.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    averunie::HeadingLevelRemediation heading;
    heading.pageIndex = 0;
    heading.mcid = mapping.mcidFor(101);
    heading.level = 3;
    request.headingLevels.append(heading);
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_EQ(result->headingLevelsReadBack, 1);

    const std::vector<ElementView> corrected = elementViews(output, 1);
    ASSERT_EQ(corrected.size(), 1u);
    EXPECT_EQ(corrected.front().role, QStringLiteral("H3"));

    const std::vector<ElementView> untouched = elementViews(output, 8);
    ASSERT_EQ(untouched.size(), 1u);
    EXPECT_EQ(untouched.front().role, QStringLiteral("H2"));
}

TEST(PdfRemediationWriter, SkipsAmbiguousTextMatchAndPrefersSourceReference)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagMcidFixture(plain, input));

    Document document;
    document.sourcePath = QStringLiteral("fixture.pdf");
    Page page;
    page.index = 0;

    Block ambiguous;
    ambiguous.id = 201;
    ambiguous.text = QStringLiteral("Duplicate text");
    ambiguous.readingOrder = 1;
    page.blocks.append(ambiguous);

    Block referenced;
    referenced.id = 202;
    referenced.text = QStringLiteral("Duplicate text");
    referenced.readingOrder = 2;
    referenced.sourceReference = QStringLiteral("mcid:5");
    page.blocks.append(referenced);

    Block unmatched;
    unmatched.id = 203;
    unmatched.text = QStringLiteral("Text that is not marked");
    unmatched.readingOrder = 3;
    page.blocks.append(unmatched);
    document.pages.append(page);

    const auto content = averunie::readPageMcidContent(input);
    ASSERT_TRUE(content) << (content ? "" : content.error().toString().toStdString());
    const averunie::BlockMcidMapping mapping =
        averunie::mapBlocksToMcids(document, *content);

    // Two MCIDs share the text, so the block stays unmapped and is reported.
    EXPECT_EQ(mapping.mcidFor(201), -1);
    bool sawAmbiguous = false;
    for (const averunie::UnmappedBlock &entry : mapping.unmapped) {
        sawAmbiguous = sawAmbiguous
            || (entry.blockId == 201 && entry.reason.contains(QStringLiteral("ambiguous")));
    }
    EXPECT_TRUE(sawAmbiguous);

    // An explicit source reference wins over an ambiguous text match.
    EXPECT_EQ(mapping.mcidFor(202), 5);

    // Text with no marked-content match is reported too.
    EXPECT_EQ(mapping.mcidFor(203), -1);
    bool sawNoMatch = false;
    for (const averunie::UnmappedBlock &entry : mapping.unmapped) {
        sawNoMatch = sawNoMatch
            || (entry.blockId == 203 && entry.reason.contains(QStringLiteral("No marked-content")));
    }
    EXPECT_TRUE(sawNoMatch);
}

TEST(PdfRemediationWriter, CorrectsUnambiguousHeadingAndSkipsAmbiguousOne)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagSemanticFixture(plain, input));

    const QByteArray inputHash = fileHash(input);
    ASSERT_FALSE(inputHash.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    averunie::HeadingLevelRemediation heading;
    heading.pageIndex = 0;
    heading.mcid = 1;
    heading.level = 3;
    request.headingLevels.append(heading);
    averunie::HeadingLevelRemediation ambiguous;
    ambiguous.pageIndex = 0;
    ambiguous.mcid = 5;
    ambiguous.level = 2;
    request.headingLevels.append(ambiguous);
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_EQ(result->headingLevelsReadBack, 1);
    ASSERT_EQ(result->skippedCount(), 1);
    EXPECT_TRUE(result->skipped.front().detail.contains(QStringLiteral("ambiguous")));

    const std::vector<ElementView> corrected = elementViews(output, 1);
    ASSERT_EQ(corrected.size(), 1u);
    EXPECT_EQ(corrected.front().role, QStringLiteral("H3"));

    const std::vector<ElementView> untouched = elementViews(output, 5);
    ASSERT_EQ(untouched.size(), 2u);
    for (const ElementView &view : untouched) {
        EXPECT_EQ(view.role, QStringLiteral("H1"));
    }

    EXPECT_EQ(fileHash(input), inputHash);
}

TEST(PdfRemediationWriter, MarksMappedTableHeadersAndSkipsUnmappedColumns)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagSemanticFixture(plain, input));

    const QByteArray inputHash = fileHash(input);
    ASSERT_FALSE(inputHash.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    averunie::TableHeaderRemediation header;
    header.pageIndex = 0;
    header.mcid = 2;
    header.headerColumns = {0, 1, 9};
    request.tableHeaders.append(header);
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_EQ(result->tableHeadersReadBack, 1);
    ASSERT_EQ(result->skippedCount(), 1);
    EXPECT_TRUE(result->skipped.front().detail.contains(QStringLiteral("Column 9")));

    const std::vector<ElementView> first = elementViews(output, 2);
    ASSERT_EQ(first.size(), 1u);
    EXPECT_EQ(first.front().role, QStringLiteral("TH"));
    EXPECT_EQ(first.front().scope, QStringLiteral("Column"));

    const std::vector<ElementView> second = elementViews(output, 3);
    ASSERT_EQ(second.size(), 1u);
    EXPECT_EQ(second.front().role, QStringLiteral("TH"));
    EXPECT_EQ(second.front().scope, QStringLiteral("Column"));

    EXPECT_EQ(fileHash(input), inputHash);
}

TEST(PdfRemediationWriter, SetsUnambiguousLinkDescriptionAndSkipsAmbiguousOne)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString plain = directory.filePath(QStringLiteral("plain.pdf"));
    const QString input = directory.filePath(QStringLiteral("input.pdf"));
    const QString output = directory.filePath(QStringLiteral("output.pdf"));
    ASSERT_TRUE(writeTestPdf(plain));
    ASSERT_TRUE(tagSemanticFixture(plain, input));

    const QByteArray inputHash = fileHash(input);
    ASSERT_FALSE(inputHash.isEmpty());

    PdfRemediationRequest request;
    request.inputPath = input;
    request.outputPath = output;
    averunie::LinkDescriptionRemediation link;
    link.pageIndex = 0;
    link.mcid = 4;
    link.description = QStringLiteral("Open the annual report");
    request.linkDescriptions.append(link);
    averunie::LinkDescriptionRemediation ambiguous;
    ambiguous.pageIndex = 0;
    ambiguous.mcid = 7;
    ambiguous.description = QStringLiteral("Ambiguous target");
    request.linkDescriptions.append(ambiguous);
    ASSERT_TRUE(request.validate());

    const auto result = PdfRemediationWriter::write(request);
    ASSERT_TRUE(result) << (result ? "" : result.error().toString().toStdString());
    EXPECT_EQ(result->linkDescriptionsReadBack, 1);
    ASSERT_EQ(result->skippedCount(), 1);
    EXPECT_TRUE(result->skipped.front().detail.contains(QStringLiteral("ambiguous")));

    const std::vector<ElementView> described = elementViews(output, 4);
    ASSERT_EQ(described.size(), 1u);
    EXPECT_EQ(described.front().alt, QStringLiteral("Open the annual report"));

    const std::vector<ElementView> untouched = elementViews(output, 7);
    ASSERT_EQ(untouched.size(), 2u);
    for (const ElementView &view : untouched) {
        EXPECT_TRUE(view.alt.isEmpty());
    }

    EXPECT_EQ(fileHash(input), inputHash);
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
