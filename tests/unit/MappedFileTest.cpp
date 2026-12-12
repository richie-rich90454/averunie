#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QTemporaryDir>

#include <type_traits>
#include <utility>

#include "formats/text/MappedFile.h"

namespace averunie {
namespace {

QString writeFile(QTemporaryDir &directory, const QString &name, const QByteArray &data)
{
    const QString path = directory.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) {
        return {};
    }
    return path;
}

QByteArray largePayload()
{
    QByteArray data(5 * 1024 * 1024, '\0');
    for (qsizetype index = 0; index < data.size(); ++index) {
        data[index] = static_cast<char>(index % 251);
    }
    return data;
}

// The view is read-only by type: there is no writable accessor to call.
static_assert(std::is_same_v<decltype(std::declval<MappedFile &>().bytes()), QByteArrayView>,
              "MappedFile must expose a read-only byte view");

} // namespace

TEST(MappedFile, MapsLargeFileAndKeepsContents)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QByteArray payload = largePayload();
    const QString path = writeFile(directory, QStringLiteral("large.bin"), payload);
    ASSERT_FALSE(path.isEmpty());

    MappedFile file;
    ASSERT_TRUE(file.open(path)) << file.errorString().toStdString();
    EXPECT_TRUE(file.isOpen());
    EXPECT_TRUE(file.isMapped());
    EXPECT_EQ(file.mode(), MappedFile::Mode::MemoryMapped);
    EXPECT_EQ(file.size(), payload.size());
    EXPECT_EQ(file.bytes().size(), payload.size());
    EXPECT_TRUE(file.bytes() == QByteArrayView(payload));
    EXPECT_EQ(file.bytes()[payload.size() - 1], payload.back());

    file.close();
    EXPECT_FALSE(file.isOpen());
    EXPECT_EQ(file.size(), 0);
}

TEST(MappedFile, FallsBackForEmptyFile)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = writeFile(directory, QStringLiteral("empty.txt"), {});
    ASSERT_FALSE(path.isEmpty());

    MappedFile file;
    ASSERT_TRUE(file.open(path)) << file.errorString().toStdString();
    EXPECT_TRUE(file.isOpen());
    EXPECT_FALSE(file.isMapped());
    EXPECT_EQ(file.mode(), MappedFile::Mode::ReadIntoMemory);
    EXPECT_EQ(file.size(), 0);
    EXPECT_TRUE(file.bytes().isEmpty());
}

TEST(MappedFile, SmallFileUsesReadPathAndRespectsLimits)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QByteArray payload(1024, 'a');
    const QString path = writeFile(directory, QStringLiteral("small.txt"), payload);
    ASSERT_FALSE(path.isEmpty());

    MappedFile file;
    ASSERT_TRUE(file.open(path)) << file.errorString().toStdString();
    EXPECT_FALSE(file.isMapped());
    EXPECT_TRUE(file.bytes() == QByteArrayView(payload));

    MappedFileLimits limits;
    limits.minimumMappedBytes = 1;
    MappedFile mapped;
    ASSERT_TRUE(mapped.open(path, limits)) << mapped.errorString().toStdString();
    EXPECT_TRUE(mapped.isMapped());

    limits.maximumMappedBytes = 16;
    MappedFile tooLarge;
    const Status status = tooLarge.open(path, limits);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code, ErrorCode::ResourceLimit);
    EXPECT_FALSE(tooLarge.isOpen());
}

TEST(MappedFile, MissingFileReportsError)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    MappedFile file;
    const Status status = file.open(directory.filePath(QStringLiteral("missing.txt")));
    EXPECT_FALSE(status);
    EXPECT_FALSE(file.isOpen());
    EXPECT_FALSE(file.errorString().isEmpty());
}

TEST(MappedFile, MappingIsReadOnly)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QByteArray payload = largePayload();
    const QString path = writeFile(directory, QStringLiteral("readonly.bin"), payload);
    ASSERT_FALSE(path.isEmpty());

    MappedFile file;
    ASSERT_TRUE(file.open(path)) << file.errorString().toStdString();
    ASSERT_TRUE(file.isMapped());
    const QByteArrayView view = file.bytes();
    EXPECT_EQ(view[0], payload[0]);

    QFile source(path);
    ASSERT_TRUE(source.open(QIODevice::ReadOnly));
    EXPECT_EQ(source.size(), payload.size());
    EXPECT_TRUE(source.readAll() == payload);
}

} // namespace averunie
