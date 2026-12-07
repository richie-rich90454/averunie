#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>

#include <atomic>
#include <limits>

#include "core/errors/Result.h"
#include "formats/office/LibreOfficeConverter.h"

namespace averunie {
namespace {

TEST(LibreOfficeConverter, BuildsSeparateHeadlessArguments)
{
    const QString input = QStringLiteral("C:/documents/report.docx");
    const QString outputDirectory = QStringLiteral("C:/temp/output");
    const QString profileDirectory = QStringLiteral("C:/temp/profile");

    const QStringList arguments =
        LibreOfficeConverter::conversionArguments(input, outputDirectory, profileDirectory);

    EXPECT_TRUE(arguments.contains(QStringLiteral("--headless")));
    EXPECT_TRUE(arguments.contains(QStringLiteral("--invisible")));
    EXPECT_TRUE(arguments.contains(QStringLiteral("--nodefault")));
    EXPECT_TRUE(arguments.contains(QStringLiteral("--nolockcheck")));
    EXPECT_TRUE(arguments.contains(QStringLiteral("--nologo")));
    EXPECT_TRUE(arguments.contains(QStringLiteral("--norestore")));

    const qsizetype convert = arguments.indexOf(QStringLiteral("--convert-to"));
    ASSERT_GE(convert, 0);
    ASSERT_LT(convert + 1, arguments.size());
    EXPECT_EQ(arguments.at(convert + 1), QStringLiteral("pdf"));

    const qsizetype outdir = arguments.indexOf(QStringLiteral("--outdir"));
    ASSERT_GE(outdir, 0);
    ASSERT_LT(outdir + 1, arguments.size());
    EXPECT_EQ(arguments.at(outdir + 1), outputDirectory);

    // The document path is exactly one argument, never spliced into a shell string.
    EXPECT_EQ(arguments.back(), input);
    for (const QString &argument : arguments) {
        EXPECT_FALSE(argument.contains(QStringLiteral("&&")));
        EXPECT_FALSE(argument.startsWith(QStringLiteral("cmd ")));
    }
}

TEST(LibreOfficeConverter, IsolatesTheLibreOfficeProfile)
{
    const QString profileDirectory = QDir::temp().filePath(QStringLiteral("averunie-lo-profile"));

    const QStringList arguments = LibreOfficeConverter::conversionArguments(
        QStringLiteral("input.odt"), QStringLiteral("output"), profileDirectory);

    const QString expectedProfileArgument =
        QStringLiteral("-env:UserInstallation=%1")
            .arg(QUrl::fromLocalFile(profileDirectory).toString());
    EXPECT_TRUE(arguments.contains(expectedProfileArgument));

    int profileArguments = 0;
    for (const QString &argument : arguments) {
        if (argument.startsWith(QStringLiteral("-env:UserInstallation="))) {
            ++profileArguments;
            EXPECT_EQ(argument, expectedProfileArgument);
        }
    }
    EXPECT_EQ(profileArguments, 1);
}

TEST(LibreOfficeConverter, RejectsMissingPdfOutput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());

    const Status result =
        LibreOfficeConverter::validatePdfOutput(directory.filePath(QStringLiteral("missing.pdf")));

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::FileNotFound);
}

TEST(LibreOfficeConverter, RejectsEmptyPdfOutput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("empty.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.close();

    const Status result = LibreOfficeConverter::validatePdfOutput(path);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::InvalidDocument);
}

TEST(LibreOfficeConverter, AcceptsNonEmptyPdfOutput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    ASSERT_EQ(file.write("%PDF-1.7\n"), 9);
    file.close();

    EXPECT_TRUE(LibreOfficeConverter::validatePdfOutput(path).has_value());
}

TEST(LibreOfficeConverter, NormalizesTimeoutConfiguration)
{
    using Options = LibreOfficeConversionOptions;

    EXPECT_EQ(LibreOfficeConverter::normalizedTimeoutMs(0), Options::kDefaultTimeoutMs);
    EXPECT_EQ(LibreOfficeConverter::normalizedTimeoutMs(-1), Options::kDefaultTimeoutMs);
    EXPECT_EQ(LibreOfficeConverter::normalizedTimeoutMs(5'000), 5'000);
    EXPECT_EQ(LibreOfficeConverter::normalizedTimeoutMs(1), Options::kMinimumTimeoutMs);
    EXPECT_EQ(LibreOfficeConverter::normalizedTimeoutMs(std::numeric_limits<int>::max()),
              Options::kMaximumTimeoutMs);

    const Options defaults;
    EXPECT_EQ(defaults.timeoutMs, Options::kDefaultTimeoutMs);
    EXPECT_EQ(defaults.cancelRequested, nullptr);
}

TEST(LibreOfficeConverter, ReportsUnavailableWhenNotConfigured)
{
    const LibreOfficeConverter converter;
    EXPECT_FALSE(converter.isAvailable());

    const Result<QString> result = converter.convertToPdf(QStringLiteral("input.docx"),
                                                          QStringLiteral("output.pdf"));

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::ExternalToolUnavailable);
}

TEST(LibreOfficeConverter, HonorsCancellationBeforeStarting)
{
    const LibreOfficeConverter converter(QStringLiteral("C:/tools/soffice.exe"));
    std::atomic_bool cancelRequested{true};
    LibreOfficeConversionOptions options;
    options.cancelRequested = &cancelRequested;

    const Result<QString> result = converter.convertToPdf(QStringLiteral("input.docx"),
                                                          QStringLiteral("output.pdf"), options);

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().message.contains(QStringLiteral("canceled"), Qt::CaseInsensitive));
}

} // namespace
} // namespace averunie
