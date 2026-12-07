#include "FuzzTargets.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>

#include <cstdio>

namespace {

struct Target
{
    const char *name;
    int (*run)(const std::uint8_t *, std::size_t);
};

} // namespace

/// Deterministic stand-in for libFuzzer on compilers without -fsanitize=fuzzer.
/// Every file of the corpus directory is fed to its target once.
int main(int argc, char **argv)
{
    const QString root = argc > 1 ? QString::fromLocal8Bit(argv[1])
                                 : QStringLiteral(AVERUNIE_FUZZ_CORPUS_DIR);
    const Target targets[] = {
        {"zip", &averunie::fuzz::zip},
        {"xml", &averunie::fuzz::xml},
        {"detect", &averunie::fuzz::detect},
        {"text", &averunie::fuzz::text},
    };

    int failures = 0;
    int executed = 0;
    for (const Target &target : targets) {
        const QString directory = QDir(root).filePath(QString::fromLatin1(target.name));
        QDirIterator entries(directory, QDir::Files, QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            QFile file(entries.next());
            if (!file.open(QIODevice::ReadOnly)) {
                ++failures;
                continue;
            }
            const QByteArray data = file.readAll();
            target.run(reinterpret_cast<const std::uint8_t *>(data.constData()),
                       static_cast<std::size_t>(data.size()));
            ++executed;
        }
    }

    std::printf("fuzz driver: %d inputs executed, %d read failures\n", executed, failures);
    return failures == 0 ? 0 : 1;
}
