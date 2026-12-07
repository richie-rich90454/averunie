#include <gtest/gtest.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>

#include "document/detection/FormatDetector.h"
#include "formats/archive/ZipArchive.h"
#include "formats/office/OfficePackage.h"
#include "formats/pdf/PdfAdapter.h"
#include "formats/text/TextAdapter.h"

namespace averunie {
namespace {

QString corpusDirectory(const QString &target)
{
    return QDir(QStringLiteral(AVERUNIE_CORPUS_DIR)).filePath(target);
}

QStringList corpusFiles(const QString &target)
{
    const QDir directory(corpusDirectory(target));
    QStringList files;
    for (const QFileInfo &info : directory.entryInfoList(QDir::Files, QDir::Name)) {
        files.append(info.absoluteFilePath());
    }
    return files;
}

QByteArray readBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QString copyTo(const QString &source, const QString &directory, const QString &name)
{
    const QString target = QDir(directory).filePath(name);
    QFile::remove(target);
    if (!QFile::copy(source, target)) {
        return {};
    }
    return target;
}

} // namespace

TEST(MalformedDocuments, ZipCorpusIsRejectedOrBounded)
{
    const QStringList files = corpusFiles(QStringLiteral("zip"));
    ASSERT_FALSE(files.isEmpty());

    int accepted = 0;
    int rejected = 0;
    for (const QString &file : files) {
        QTemporaryDir workspace;
        ASSERT_TRUE(workspace.isValid());
        const QString input = copyTo(file, workspace.path(), QStringLiteral("input.zip"));
        ASSERT_FALSE(input.isEmpty()) << file.toStdString();

        const QString escaped = workspace.filePath(QStringLiteral("../averunie_escape.txt"));
        QFile::remove(escaped);

        ZipLimits limits;
        limits.maximumEntries = 256;
        limits.maximumEntryUncompressed = 64 * 1024;
        limits.maximumTotalUncompressed = 256 * 1024;

        ZipArchive archive;
        const Status status = archive.open(input, limits);
        if (!status) {
            EXPECT_FALSE(status.error().message.isEmpty());
            ++rejected;
        } else {
            ++accepted;
            for (const QString &name : archive.entryNames()) {
                EXPECT_TRUE(ZipArchive::isSafeEntryPath(name)) << name.toStdString();
                const Result<QByteArray> data = archive.read(name);
                if (data) {
                    EXPECT_LE(data->size(), limits.maximumEntryUncompressed);
                } else {
                    EXPECT_FALSE(data.error().message.isEmpty());
                }
            }
        }
        EXPECT_FALSE(QFile::exists(escaped)) << "extraction escaped the temporary directory";
    }
    EXPECT_GT(accepted, 0);
    EXPECT_GT(rejected, 0);
}

TEST(MalformedDocuments, ZipUnsafePathsAreRejectedDirectly)
{
    QString reason;
    EXPECT_FALSE(ZipArchive::isSafeEntryPath(QStringLiteral("../escape.txt"), &reason));
    EXPECT_FALSE(reason.isEmpty());
    EXPECT_TRUE(ZipArchive::isSafeEntryPath(QStringLiteral("word/document.xml")));
    EXPECT_TRUE(ZipArchive::isSafeEntryPath(QStringLiteral("word/")));
}

TEST(MalformedDocuments, XmlCorpusIsRejectedAndBounded)
{
    const QStringList files = corpusFiles(QStringLiteral("xml"));
    ASSERT_FALSE(files.isEmpty());

    for (const QString &file : files) {
        const QByteArray data = readBytes(file);
        ASSERT_FALSE(data.isEmpty()) << file.toStdString();

        XmlLimits limits;
        limits.maximumBytes = 64 * 1024;
        limits.maximumDepth = 32;

        SecureXmlReader reader(data, limits);
        qint64 textCharacters = 0;
        while (reader.readNext()) {
            textCharacters += reader.stream().text().size();
            if (textCharacters > limits.maximumBytes * 4) {
                break;
            }
        }
        EXPECT_TRUE(reader.hasError()) << file.toStdString();
        EXPECT_FALSE(reader.errorString().isEmpty());
        EXPECT_LE(textCharacters, limits.maximumBytes * 4);
    }
}

TEST(MalformedDocuments, XmlNeverResolvesExternalEntities)
{
    QTemporaryDir workspace;
    ASSERT_TRUE(workspace.isValid());
    const QString sentinel = workspace.filePath(QStringLiteral("sentinel.txt"));
    {
        QFile file(sentinel);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write("AVERUNIE_SECRET_MARKER");
    }

    QByteArray data = readBytes(QDir(corpusDirectory(QStringLiteral("xml")))
                                    .filePath(QStringLiteral("external_entity.xml")));
    ASSERT_FALSE(data.isEmpty());
    data.replace("file:///SENTINEL", QUrl::fromLocalFile(sentinel).toString().toUtf8());

    XmlLimits limits;
    limits.maximumBytes = 64 * 1024;
    limits.maximumDepth = 32;
    SecureXmlReader reader(data, limits);

    QString collected;
    while (reader.readNext()) {
        collected += reader.stream().text();
        for (const QXmlStreamAttribute &attribute : reader.stream().attributes()) {
            collected += attribute.value().toString();
        }
    }
    EXPECT_TRUE(reader.hasError());
    EXPECT_FALSE(collected.contains(QStringLiteral("AVERUNIE_SECRET_MARKER")));

    QFile sentinelFile(sentinel);
    ASSERT_TRUE(sentinelFile.open(QIODevice::ReadOnly));
    EXPECT_EQ(sentinelFile.readAll(), QByteArray("AVERUNIE_SECRET_MARKER"));
}

TEST(MalformedDocuments, XmlByteLimitIsEnforced)
{
    const QByteArray data = readBytes(QDir(corpusDirectory(QStringLiteral("xml")))
                                          .filePath(QStringLiteral("deep_nesting.xml")));
    ASSERT_FALSE(data.isEmpty());

    XmlLimits limits;
    limits.maximumBytes = 16;
    limits.maximumDepth = 4096;
    SecureXmlReader reader(data, limits);
    EXPECT_FALSE(reader.readNext());
    EXPECT_TRUE(reader.hasError());
}

TEST(MalformedDocuments, FormatDetectionCorpusIsStable)
{
    const QStringList files = corpusFiles(QStringLiteral("detect"));
    ASSERT_FALSE(files.isEmpty());

    for (const QString &file : files) {
        const QByteArray data = readBytes(file);
        ASSERT_FALSE(data.isEmpty()) << file.toStdString();

        const FormatInfo fromHeader = FormatDetector::detect(file, data.left(1024));
        const FormatInfo fromFile = FormatDetector::detect(file);
        EXPECT_FALSE(fromHeader.id.isEmpty()) << file.toStdString();
        EXPECT_EQ(fromHeader.id, fromFile.id) << file.toStdString();
    }

    const FormatInfo pdf = FormatDetector::detect(
        QDir(corpusDirectory(QStringLiteral("detect"))).filePath(QStringLiteral("truncated.pdf")));
    EXPECT_EQ(pdf.format, DocumentFormat::Pdf);
}

TEST(MalformedDocuments, TextCorpusProducesBoundedOutput)
{
    const QStringList files = corpusFiles(QStringLiteral("text"));
    ASSERT_FALSE(files.isEmpty());

    for (const QString &file : files) {
        const QByteArray data = readBytes(file);
        ASSERT_FALSE(data.isEmpty()) << file.toStdString();

        QTemporaryDir workspace;
        ASSERT_TRUE(workspace.isValid());
        const QString input = copyTo(file, workspace.path(), QStringLiteral("input.txt"));
        ASSERT_FALSE(input.isEmpty());

        TextAdapter adapter;
        const Result<Document> document = adapter.load(input, {});
        ASSERT_TRUE(document) << file.toStdString() << ": "
                              << document.error().toString().toStdString();

        const QString plain = document->plainText();
        const qint64 bound = 8LL * data.size() + 4096;
        EXPECT_LE(plain.size(), bound) << file.toStdString();
    }
}

TEST(MalformedDocuments, PdfCorpusIsRejectedOrBounded)
{
    const QString source = QDir(corpusDirectory(QStringLiteral("detect")))
                               .filePath(QStringLiteral("truncated.pdf"));
    QTemporaryDir workspace;
    ASSERT_TRUE(workspace.isValid());
    const QString input = copyTo(source, workspace.path(), QStringLiteral("input.pdf"));
    ASSERT_FALSE(input.isEmpty());

    PdfAdapter adapter;
    const Result<Document> document = adapter.load(input, {});
    if (!document) {
        EXPECT_FALSE(document.error().message.isEmpty());
    } else {
        EXPECT_LE(document->pageCount(), 100);
    }
}

} // namespace averunie
