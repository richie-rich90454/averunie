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
#include <string>
#include <utility>
#include <vector>

#include "pdf/metadata/PdfMetadataEditor.h"
#include "pdf/operations/PdfOperationTypes.h"
#include "pdf/operations/PdfOperations.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace {

using averunie::MergeRequest;
using averunie::PdfInfoMetadata;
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
                         QStringLiteral("Averunie merge metadata fixture page %1").arg(page + 1));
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

struct AttachmentSpec
{
    QString name;
    QByteArray data;
};

/// The document-level structure injected into one merge input.
struct DocumentSpec
{
    QString language;
    QString title;
    QString author;
    QString subject;
    QString keywords;
    QString creationDate;
    QString modificationDate;
    bool xmp = false;
    QByteArray xmpData;
    std::vector<AttachmentSpec> attachments;
};

QString textOf(QPDFObjectHandle object)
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

QPDFObjectHandle makeAttachment(QPDF &pdf, const QString &name, const QByteArray &data)
{
    QPDFObjectHandle stream =
        pdf.newStream(std::string(data.constData(), static_cast<std::size_t>(data.size())));
    QPDFObjectHandle streamDictionary = stream.getDict();
    streamDictionary.replaceKey("/Type", QPDFObjectHandle::newName("/EmbeddedFile"));
    streamDictionary.replaceKey("/Subtype", QPDFObjectHandle::newName("/text#2Fplain"));

    QPDFObjectHandle fileSpec = QPDFObjectHandle::newDictionary();
    fileSpec.replaceKey("/Type", QPDFObjectHandle::newName("/Filespec"));
    fileSpec.replaceKey("/F", QPDFObjectHandle::newString(name.toStdString()));
    fileSpec.replaceKey("/UF", QPDFObjectHandle::newUnicodeString(name.toStdString()));
    QPDFObjectHandle embedded = QPDFObjectHandle::newDictionary();
    embedded.replaceKey("/F", stream);
    fileSpec.replaceKey("/EF", embedded);
    return pdf.makeIndirectObject(fileSpec);
}

/// Writes the spec into an existing PDF in place, so the fixture starts from a
/// real QPdfWriter document.
bool injectDocument(const QString &path, const DocumentSpec &spec)
{
    const QString temporary = path + QStringLiteral(".spec");
    try {
        QPDF pdf;
        pdf.processFile(path.toStdString().c_str());
        QPDFObjectHandle root = pdf.getRoot();

        if (spec.language.isEmpty()) {
            root.removeKey("/Lang");
        } else {
            root.replaceKey("/Lang",
                            QPDFObjectHandle::newUnicodeString(spec.language.toStdString()));
        }

        if (spec.xmp) {
            QPDFObjectHandle metadata = pdf.newStream(
                std::string(spec.xmpData.constData(), static_cast<std::size_t>(spec.xmpData.size())));
            QPDFObjectHandle metadataDictionary = metadata.getDict();
            metadataDictionary.replaceKey("/Type", QPDFObjectHandle::newName("/Metadata"));
            metadataDictionary.replaceKey("/Subtype", QPDFObjectHandle::newName("/XML"));
            root.replaceKey("/Metadata", metadata);
        } else {
            root.removeKey("/Metadata");
        }

        QPDFObjectHandle info = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
        const auto setText = [&info](const char *key, const QString &value) {
            if (!value.isEmpty()) {
                info.replaceKey(key, QPDFObjectHandle::newUnicodeString(value.toStdString()));
            }
        };
        setText("/Title", spec.title);
        setText("/Author", spec.author);
        setText("/Subject", spec.subject);
        setText("/Keywords", spec.keywords);
        if (!spec.creationDate.isEmpty()) {
            info.replaceKey("/CreationDate",
                            QPDFObjectHandle::newString(spec.creationDate.toStdString()));
        }
        if (!spec.modificationDate.isEmpty()) {
            info.replaceKey("/ModDate",
                            QPDFObjectHandle::newString(spec.modificationDate.toStdString()));
        }
        pdf.getTrailer().replaceKey("/Info", info);

        if (spec.attachments.empty()) {
            root.removeKey("/Names");
        } else {
            QPDFObjectHandle namesArray = QPDFObjectHandle::newArray();
            for (const AttachmentSpec &attachment : spec.attachments) {
                namesArray.appendItem(
                    QPDFObjectHandle::newUnicodeString(attachment.name.toStdString()));
                namesArray.appendItem(makeAttachment(pdf, attachment.name, attachment.data));
            }
            QPDFObjectHandle embedded = QPDFObjectHandle::newDictionary();
            embedded.replaceKey("/Names", namesArray);
            QPDFObjectHandle names = QPDFObjectHandle::newDictionary();
            names.replaceKey("/EmbeddedFiles", pdf.makeIndirectObject(embedded));
            root.replaceKey("/Names", pdf.makeIndirectObject(names));
        }

        QPDFWriter writer(pdf, temporary.toStdString().c_str());
        writer.write();
    } catch (...) {
        QFile::remove(temporary);
        return false;
    }
    QFile::remove(path);
    return QFile::rename(temporary, path);
}

struct ReadAttachment
{
    QString name;
    QByteArray data;
};

struct ReadDocument
{
    QString language;
    PdfInfoMetadata info;
    bool hasXmp = false;
    QString xmp;
    std::vector<ReadAttachment> attachments;
};

ReadDocument readDocument(const QString &path)
{
    ReadDocument result;
    QPDF pdf;
    pdf.processFile(path.toStdString().c_str());
    const QPDFObjectHandle root = pdf.getRoot();

    result.language = textOf(root.getKey("/Lang"));

    const QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
    result.info.title = textOf(info.getKey("/Title"));
    result.info.author = textOf(info.getKey("/Author"));
    result.info.subject = textOf(info.getKey("/Subject"));
    result.info.keywords = textOf(info.getKey("/Keywords"));
    result.info.creator = textOf(info.getKey("/Creator"));
    result.info.producer = textOf(info.getKey("/Producer"));
    result.info.creationDate = textOf(info.getKey("/CreationDate"));
    result.info.modificationDate = textOf(info.getKey("/ModDate"));

    QPDFObjectHandle metadata = root.getKey("/Metadata");
    result.hasXmp = metadata.isStream();
    if (result.hasXmp) {
        const auto data = metadata.getStreamData(qpdf_dl_all);
        if (data) {
            result.xmp = QString::fromUtf8(reinterpret_cast<const char *>(data->getBuffer()),
                                          static_cast<int>(data->getSize()));
        }
    }

    std::function<void(QPDFObjectHandle)> collect = [&](QPDFObjectHandle node) {
        if (!node.isDictionary()) {
            return;
        }
        const QPDFObjectHandle names = node.getKey("/Names");
        if (names.isArray()) {
            for (int index = 0; index + 1 < names.getArrayNItems(); index += 2) {
                const QPDFObjectHandle fileSpec = names.getArrayItem(index + 1);
                if (!fileSpec.isDictionary()) {
                    continue;
                }
                ReadAttachment attachment;
                attachment.name = textOf(names.getArrayItem(index));
                QPDFObjectHandle stream = fileSpec.getKey("/EF").getKey("/F");
                if (!stream.isStream()) {
                    stream = fileSpec.getKey("/EF").getKey("/UF");
                }
                if (stream.isStream()) {
                    const auto data = stream.getStreamData(qpdf_dl_all);
                    if (data) {
                        attachment.data = QByteArray(
                            reinterpret_cast<const char *>(data->getBuffer()),
                            static_cast<qsizetype>(data->getSize()));
                    }
                }
                result.attachments.push_back(std::move(attachment));
            }
        }
        const QPDFObjectHandle kids = node.getKey("/Kids");
        if (kids.isArray()) {
            for (int index = 0; index < kids.getArrayNItems(); ++index) {
                collect(kids.getArrayItem(index));
            }
        }
    };
    const QPDFObjectHandle names = root.getKey("/Names");
    if (names.isDictionary()) {
        collect(names.getKey("/EmbeddedFiles"));
    }
    return result;
}

const ReadAttachment *findAttachment(const ReadDocument &document, const QString &name)
{
    for (const ReadAttachment &attachment : document.attachments) {
        if (attachment.name == name) {
            return &attachment;
        }
    }
    return nullptr;
}

bool hasExpectedFinding(const averunie::OperationPreservation &report, const QString &item)
{
    for (const averunie::PreservationFinding &finding : report.diff.findings) {
        if (finding.item == item && finding.state == averunie::PreservationState::Expected) {
            return true;
        }
    }
    return false;
}

bool hasLostFinding(const averunie::OperationPreservation &report, const QString &item)
{
    for (const averunie::PreservationFinding &finding : report.diff.findings) {
        if (finding.item == item && finding.state == averunie::PreservationState::Lost) {
            return true;
        }
    }
    return false;
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

#ifdef AVERUNIE_HAVE_QPDF

TEST(MergeMetadata, MergesLanguageInfoXmpAndAttachments)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString first = writePlainPdf(directory, QStringLiteral("first.pdf"), 2);
    const QString second = writePlainPdf(directory, QStringLiteral("second.pdf"), 1);
    ASSERT_FALSE(first.isEmpty());
    ASSERT_FALSE(second.isEmpty());

    DocumentSpec firstSpec;
    firstSpec.language = QStringLiteral("en-US");
    firstSpec.title = QStringLiteral("Alpha");
    firstSpec.author = QStringLiteral("Alice");
    firstSpec.subject = QStringLiteral("First");
    firstSpec.keywords = QStringLiteral("one, two");
    firstSpec.creationDate = QStringLiteral("D:20200101000000Z");
    firstSpec.modificationDate = QStringLiteral("D:20230101000000Z");
    firstSpec.xmp = true;
    firstSpec.xmpData = QByteArray("<x:xmpmeta>first</x:xmpmeta>");
    firstSpec.attachments = {{QStringLiteral("shared.txt"), QByteArray("first shared")},
                             {QStringLiteral("first.bin"), QByteArray("first binary")}};
    ASSERT_TRUE(injectDocument(first, firstSpec));

    DocumentSpec secondSpec;
    secondSpec.language = QStringLiteral("de-DE");
    secondSpec.title = QStringLiteral("Beta");
    secondSpec.author = QStringLiteral("Bob, Alice");
    secondSpec.subject = QStringLiteral("Second");
    secondSpec.keywords = QStringLiteral("two; three");
    secondSpec.creationDate = QStringLiteral("D:20210101000000Z");
    secondSpec.modificationDate = QStringLiteral("D:20240101000000Z");
    secondSpec.attachments = {{QStringLiteral("shared.txt"), QByteArray("second shared")},
                              {QStringLiteral("second.bin"), QByteArray("second binary")}};
    ASSERT_TRUE(injectDocument(second, secondSpec));

    const QByteArray firstBytes = fileBytes(first);
    const QByteArray secondBytes = fileBytes(second);

    MergeRequest request;
    request.inputs = {first, second};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request)) << operations.lastPreservation().summaryText().toStdString();

    const ReadDocument merged = readDocument(request.outputPath);
    EXPECT_EQ(merged.language, QStringLiteral("en-US"));
    EXPECT_EQ(merged.info.title, QStringLiteral("Alpha (2 documents)"));
    EXPECT_EQ(merged.info.author, QStringLiteral("Alice, Bob"));
    EXPECT_EQ(merged.info.subject, QStringLiteral("First, Second"));
    EXPECT_EQ(merged.info.keywords, QStringLiteral("one, two, three"));
    EXPECT_EQ(merged.info.creator, QStringLiteral("Averunie"));
    EXPECT_EQ(merged.info.producer, QStringLiteral("Averunie"));
    // Dates follow the newest input by modification date.
    EXPECT_EQ(merged.info.creationDate, secondSpec.creationDate);
    EXPECT_EQ(merged.info.modificationDate, secondSpec.modificationDate);

    // Exactly one input carries XMP, so it is carried over.
    EXPECT_TRUE(merged.hasXmp);
    EXPECT_EQ(merged.xmp, QString::fromUtf8(firstSpec.xmpData));

    ASSERT_EQ(merged.attachments.size(), 4u);
    const ReadAttachment *shared = findAttachment(merged, QStringLiteral("shared.txt"));
    ASSERT_NE(shared, nullptr);
    EXPECT_EQ(shared->data, QByteArray("first shared"));
    const ReadAttachment *renamed = findAttachment(merged, QStringLiteral("shared (2).txt"));
    ASSERT_NE(renamed, nullptr);
    EXPECT_EQ(renamed->data, QByteArray("second shared"));
    const ReadAttachment *firstBinary = findAttachment(merged, QStringLiteral("first.bin"));
    ASSERT_NE(firstBinary, nullptr);
    EXPECT_EQ(firstBinary->data, QByteArray("first binary"));
    const ReadAttachment *secondBinary = findAttachment(merged, QStringLiteral("second.bin"));
    ASSERT_NE(secondBinary, nullptr);
    EXPECT_EQ(secondBinary->data, QByteArray("second binary"));

    // The report must not call the deliberate merge a loss.
    const averunie::OperationPreservation &report = operations.lastPreservation();
    EXPECT_TRUE(report.diff.checked) << report.summaryText().toStdString();
    EXPECT_FALSE(hasLostFinding(report, QStringLiteral("Attachments")))
        << report.summaryText().toStdString();
    EXPECT_TRUE(hasExpectedFinding(report, QStringLiteral("Document language choice")))
        << report.summaryText().toStdString();
    for (const averunie::PreservationFinding &finding : report.diff.findings) {
        if (finding.item.startsWith(QStringLiteral("Metadata: "))) {
            EXPECT_NE(finding.state, averunie::PreservationState::Lost)
                << report.summaryText().toStdString();
        }
    }

    // Merging never touches its inputs.
    EXPECT_EQ(fileBytes(first), firstBytes);
    EXPECT_EQ(fileBytes(second), secondBytes);
}

TEST(MergeMetadata, OmitsXmpWhenSeveralInputsCarryIt)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString first = writePlainPdf(directory, QStringLiteral("first.pdf"), 1);
    const QString second = writePlainPdf(directory, QStringLiteral("second.pdf"), 1);
    ASSERT_FALSE(first.isEmpty());
    ASSERT_FALSE(second.isEmpty());

    DocumentSpec firstSpec;
    firstSpec.xmp = true;
    firstSpec.xmpData = QByteArray("<x:xmpmeta>first</x:xmpmeta>");
    ASSERT_TRUE(injectDocument(first, firstSpec));

    DocumentSpec secondSpec;
    secondSpec.xmp = true;
    secondSpec.xmpData = QByteArray("<x:xmpmeta>second</x:xmpmeta>");
    ASSERT_TRUE(injectDocument(second, secondSpec));

    MergeRequest request;
    request.inputs = {first, second};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request)) << operations.lastPreservation().summaryText().toStdString();

    const ReadDocument merged = readDocument(request.outputPath);
    EXPECT_FALSE(merged.hasXmp);
    EXPECT_FALSE(merged.info.title.isEmpty());
    EXPECT_TRUE(hasExpectedFinding(operations.lastPreservation(), QStringLiteral("XMP metadata")))
        << operations.lastPreservation().summaryText().toStdString();
}

TEST(MergeMetadata, SingleInputKeepsItsDocumentMetadata)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const QString input = writePlainPdf(directory, QStringLiteral("solo.pdf"), 2);
    ASSERT_FALSE(input.isEmpty());

    DocumentSpec spec;
    spec.language = QStringLiteral("fr-FR");
    spec.title = QStringLiteral("Solo");
    spec.author = QStringLiteral("Camille");
    spec.subject = QStringLiteral("Only one");
    spec.keywords = QStringLiteral("single");
    spec.creationDate = QStringLiteral("D:20220101000000Z");
    spec.modificationDate = QStringLiteral("D:20230501000000Z");
    spec.xmp = true;
    spec.xmpData = QByteArray("<x:xmpmeta>solo</x:xmpmeta>");
    spec.attachments = {{QStringLiteral("solo.txt"), QByteArray("solo data")}};
    ASSERT_TRUE(injectDocument(input, spec));

    const QByteArray inputBytes = fileBytes(input);

    MergeRequest request;
    request.inputs = {input};
    request.outputPath = directory.filePath(QStringLiteral("merged.pdf"));

    PdfOperations operations;
    ASSERT_TRUE(operations.merge(request)) << operations.lastPreservation().summaryText().toStdString();

    const ReadDocument merged = readDocument(request.outputPath);
    EXPECT_EQ(merged.language, QStringLiteral("fr-FR"));
    // A single input keeps its title verbatim, without a count.
    EXPECT_EQ(merged.info.title, QStringLiteral("Solo"));
    EXPECT_EQ(merged.info.author, QStringLiteral("Camille"));
    EXPECT_EQ(merged.info.subject, QStringLiteral("Only one"));
    EXPECT_EQ(merged.info.keywords, QStringLiteral("single"));
    EXPECT_EQ(merged.info.creationDate, spec.creationDate);
    EXPECT_EQ(merged.info.modificationDate, spec.modificationDate);
    EXPECT_TRUE(merged.hasXmp);
    EXPECT_EQ(merged.xmp, QString::fromUtf8(spec.xmpData));
    ASSERT_EQ(merged.attachments.size(), 1u);
    EXPECT_EQ(merged.attachments[0].name, QStringLiteral("solo.txt"));
    EXPECT_EQ(merged.attachments[0].data, QByteArray("solo data"));

    EXPECT_EQ(fileBytes(input), inputBytes);
}

#endif // AVERUNIE_HAVE_QPDF

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
