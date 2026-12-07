#include <gtest/gtest.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>
#include <QtEndian>

#include "processing/ocr/LanguagePacks.h"
#include "storage/filesystem/AppPaths.h"

namespace averunie {
namespace {

void appendLe32(QByteArray &data, quint32 value)
{
    char buffer[4];
    qToLittleEndian(value, buffer);
    data.append(buffer, 4);
}

void appendLe64(QByteArray &data, qint64 value)
{
    char buffer[8];
    qToLittleEndian(value, buffer);
    data.append(buffer, 8);
}

/// A minimal but structurally valid traineddata container: an entry count,
/// an offset per entry, then the component payloads.
QByteArray makeTrainedData()
{
    const QByteArray first = QByteArrayLiteral("unicharset");
    const QByteArray second = QByteArrayLiteral("lstm");
    constexpr quint32 entries = 2;
    const qint64 header = 4 + entries * 8;

    QByteArray data;
    appendLe32(data, entries);
    appendLe64(data, header);
    appendLe64(data, header + first.size());
    data.append(first);
    data.append(second);
    return data;
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

LanguagePack makePack(const QString &code, bool present, qint64 size = 0)
{
    LanguagePack pack;
    pack.code = code;
    pack.displayName = LanguagePacks::displayName(code);
    pack.present = present;
    pack.fileSize = present ? size : 0;
    if (present) {
        pack.filePath = QStringLiteral("/models/tesseract/") + code
            + QStringLiteral(".traineddata");
    }
    return pack;
}

const LanguagePack *findPack(const QVector<LanguagePack> &packs, const QString &code)
{
    for (const LanguagePack &pack : packs) {
        if (pack.code == code) {
            return &pack;
        }
    }
    return nullptr;
}

} // namespace

TEST(LanguagePacksTest, DiscoversPacksWithNamesSizesAndPresence)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QByteArray data = makeTrainedData();
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("eng.traineddata")), data));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("chi_sim.traineddata")), data));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("deu.traineddata")), data));
    ASSERT_TRUE(writeFile(directory.filePath(QStringLiteral("klingon.traineddata")), data));

    const QVector<LanguagePack> packs = LanguagePacks::discover({directory.path()});

    const LanguagePack *english = findPack(packs, QStringLiteral("eng"));
    ASSERT_NE(english, nullptr);
    EXPECT_TRUE(english->present);
    EXPECT_EQ(english->displayName, QStringLiteral("English"));
    EXPECT_EQ(english->fileSize, data.size());
    EXPECT_FALSE(english->filePath.isEmpty());

    const LanguagePack *chinese = findPack(packs, QStringLiteral("chi_sim"));
    ASSERT_NE(chinese, nullptr);
    EXPECT_EQ(chinese->displayName, QStringLiteral("Simplified Chinese"));
    EXPECT_TRUE(chinese->present);

    const LanguagePack *german = findPack(packs, QStringLiteral("deu"));
    ASSERT_NE(german, nullptr);
    EXPECT_EQ(german->displayName, QStringLiteral("German"));

    const LanguagePack *japanese = findPack(packs, QStringLiteral("jpn"));
    ASSERT_NE(japanese, nullptr);
    EXPECT_FALSE(japanese->present);
    EXPECT_EQ(japanese->fileSize, 0);
    EXPECT_TRUE(japanese->filePath.isEmpty());

    EXPECT_NE(findPack(packs, QStringLiteral("klingon")), nullptr)
        << "non-priority packs must still be discovered";
    EXPECT_EQ(packs.first().code, QStringLiteral("eng"))
        << "priority languages come first, in PLAN order";
}

TEST(LanguagePacksTest, FirstDirectoryWinsForDuplicateCodes)
{
    QTemporaryDir first;
    QTemporaryDir second;
    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());
    ASSERT_TRUE(writeFile(first.filePath(QStringLiteral("eng.traineddata")), makeTrainedData()));
    ASSERT_TRUE(writeFile(second.filePath(QStringLiteral("eng.traineddata")), makeTrainedData()));

    const QVector<LanguagePack> packs =
        LanguagePacks::discover({first.path(), second.path()});
    const LanguagePack *english = findPack(packs, QStringLiteral("eng"));
    ASSERT_NE(english, nullptr);
    EXPECT_TRUE(english->filePath.startsWith(QDir(first.path()).absolutePath()));
}

TEST(LanguagePacksTest, AcceptsWellFormedTrainedData)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("spa.traineddata"));
    ASSERT_TRUE(writeFile(path, makeTrainedData()));

    const auto validation = LanguagePacks::validateFile(path);
    ASSERT_TRUE(validation) << validation.error().toString().toStdString();
    EXPECT_EQ(*validation, QStringLiteral("spa"));
}

TEST(LanguagePacksTest, RejectsMalformedTrainedData)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    QByteArray truncatedHeader;
    appendLe32(truncatedHeader, 2);
    appendLe64(truncatedHeader, 20);

    QByteArray offsetBeyondEnd;
    appendLe32(offsetBeyondEnd, 1);
    appendLe64(offsetBeyondEnd, 1000);

    QByteArray unsortedOffsets;
    appendLe32(unsortedOffsets, 2);
    appendLe64(unsortedOffsets, 24);
    appendLe64(unsortedOffsets, 20);
    unsortedOffsets.append(QByteArray(16, 'x'));

    const struct
    {
        const char *name;
        QByteArray bytes;
    } cases[] = {
        {"empty", QByteArray()},
        {"garbage header", QByteArray(64, 'x')},
        {"truncated header", truncatedHeader},
        {"offset beyond end", offsetBeyondEnd},
        {"unsorted offsets", unsortedOffsets},
    };

    for (const auto &testCase : cases) {
        SCOPED_TRACE(testCase.name);
        const QString path = directory.filePath(QStringLiteral("eng.traineddata"));
        ASSERT_TRUE(writeFile(path, testCase.bytes));
        EXPECT_FALSE(LanguagePacks::validateFile(path));
    }

    const QString wrongSuffix = directory.filePath(QStringLiteral("eng.words"));
    ASSERT_TRUE(writeFile(wrongSuffix, makeTrainedData()));
    EXPECT_FALSE(LanguagePacks::validateFile(wrongSuffix));
    EXPECT_FALSE(LanguagePacks::validateFile(directory.filePath(QStringLiteral("missing.traineddata"))));
}

TEST(LanguagePacksTest, ImportsValidatedFileIntoModelDirectory)
{
    QTemporaryDir root;
    ASSERT_TRUE(root.isValid());
    AppPaths::initialize(root.path());

    const QString sourceDirectory = root.filePath(QStringLiteral("downloads"));
    ASSERT_TRUE(QDir().mkpath(sourceDirectory));
    const QString source = QDir(sourceDirectory).filePath(QStringLiteral("chi_sim.traineddata"));
    ASSERT_TRUE(writeFile(source, makeTrainedData()));

    const auto imported = LanguagePacks::importFile(source);
    ASSERT_TRUE(imported) << imported.error().toString().toStdString();

    const QString expected = QDir(QDir(AppPaths::modelDirectory()).filePath(QStringLiteral("tesseract")))
                                 .filePath(QStringLiteral("chi_sim.traineddata"));
    EXPECT_EQ(QFileInfo(*imported).absoluteFilePath(), QFileInfo(expected).absoluteFilePath());
    EXPECT_TRUE(QFileInfo::exists(expected));

    const QVector<LanguagePack> installed = LanguagePacks::discoverInstalled();
    const LanguagePack *chinese = findPack(installed, QStringLiteral("chi_sim"));
    ASSERT_NE(chinese, nullptr);
    EXPECT_TRUE(chinese->present);

    EXPECT_FALSE(LanguagePacks::importFile(source))
        << "an installed language must not be replaced silently";
    EXPECT_TRUE(LanguagePacks::importFile(source, true));

    AppPaths::shutdown();
}

TEST(LanguagePacksTest, ImportRejectsInvalidFile)
{
    QTemporaryDir root;
    ASSERT_TRUE(root.isValid());
    AppPaths::initialize(root.path());

    const QString source = root.filePath(QStringLiteral("broken.traineddata"));
    ASSERT_TRUE(writeFile(source, QByteArrayLiteral("not a traineddata file")));

    EXPECT_FALSE(LanguagePacks::importFile(source));
    const QString target = QDir(QDir(AppPaths::modelDirectory()).filePath(QStringLiteral("tesseract")))
                               .filePath(QStringLiteral("broken.traineddata"));
    EXPECT_FALSE(QFileInfo::exists(target));

    AppPaths::shutdown();
}

TEST(LanguagePacksTest, UsableLanguagesIntersectPacksWithCompiledInEngine)
{
    const QVector<LanguagePack> packs = {
        makePack(QStringLiteral("eng"), true, 10),
        makePack(QStringLiteral("chi_sim"), true, 20),
        makePack(QStringLiteral("jpn"), false),
    };

    EXPECT_EQ(LanguagePacks::usableLanguages(packs, true),
              (QStringList{QStringLiteral("eng"), QStringLiteral("chi_sim")}));
    EXPECT_TRUE(LanguagePacks::usableLanguages(packs, false).isEmpty())
        << "no language is usable when the engine was not compiled in";

    EXPECT_TRUE(LanguagePacks::unavailableReason(packs, true).isEmpty());
    EXPECT_FALSE(LanguagePacks::unavailableReason(packs, false).isEmpty());

    const QVector<LanguagePack> none;
    EXPECT_TRUE(LanguagePacks::usableLanguages(none, true).isEmpty());
    EXPECT_FALSE(LanguagePacks::unavailableReason(none, true).isEmpty());
}

} // namespace averunie
