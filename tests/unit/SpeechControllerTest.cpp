#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QEventLoop>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>

#include "reader/speech/SpeechController.h"
#include "reader/speech/SpeechService.h"

using namespace averunie;

namespace {

class FakeSpeechProvider final : public SpeechProvider
{
public:
    bool available() const override { return availableFlag; }

    Status speak(const QString &text, double rate) override
    {
        if (!availableFlag) {
            return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Text-to-speech is not available."));
        }
        spoken.append(text);
        lastRate = rate;
        speaking = true;
        return {};
    }

    void stop() override
    {
        speaking = false;
        ++stopCount;
    }

    bool isSpeaking() const override { return speaking; }

    void finishUtterance() { speaking = false; }

    QStringList spoken;
    double lastRate = 1.0;
    bool speaking = false;
    bool availableFlag = true;
    int stopCount = 0;
};

struct Fake
{
    std::unique_ptr<FakeSpeechProvider> provider;
    FakeSpeechProvider *raw = nullptr;
};

Fake makeFake(bool available = true)
{
    auto provider = std::make_unique<FakeSpeechProvider>();
    provider->availableFlag = available;
    FakeSpeechProvider *raw = provider.get();
    return {std::move(provider), raw};
}

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 2000)
{
    if (condition()) {
        return true;
    }

    QEventLoop loop;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&condition, &loop]() {
        if (condition()) {
            loop.quit();
        }
    });
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);

    poll.start();
    deadline.start(timeoutMs);
    loop.exec();
    return condition();
}

void waitShortly(int milliseconds = 150)
{
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

} // namespace

TEST(SentenceSplitting, SplitsOnTerminators)
{
    const QStringList chunks = SpeechController::splitSentences(
        QStringLiteral("First sentence. Second sentence! Third question?"));

    ASSERT_EQ(chunks.size(), 3);
    EXPECT_EQ(chunks.at(0), QStringLiteral("First sentence."));
    EXPECT_EQ(chunks.at(1), QStringLiteral("Second sentence!"));
    EXPECT_EQ(chunks.at(2), QStringLiteral("Third question?"));
}

TEST(SentenceSplitting, KeepsAbbreviationsAndDecimals)
{
    const QStringList chunks = SpeechController::splitSentences(
        QStringLiteral("Dr. Smith paid 3.14 dollars at 5 p.m. He left."));

    ASSERT_EQ(chunks.size(), 2);
    EXPECT_EQ(chunks.at(0), QStringLiteral("Dr. Smith paid 3.14 dollars at 5 p.m."));
    EXPECT_EQ(chunks.at(1), QStringLiteral("He left."));
}

TEST(SentenceSplitting, KeepsInitials)
{
    const QStringList chunks =
        SpeechController::splitSentences(QStringLiteral("J. R. R. Tolkien wrote it. I read it."));

    ASSERT_EQ(chunks.size(), 2);
    EXPECT_EQ(chunks.at(0), QStringLiteral("J. R. R. Tolkien wrote it."));
    EXPECT_EQ(chunks.at(1), QStringLiteral("I read it."));
}

TEST(SentenceSplitting, SplitsCjkPunctuation)
{
    const QStringList chunks =
        SpeechController::splitSentences(QStringLiteral("你好。世界！真的吗？"));

    ASSERT_EQ(chunks.size(), 3);
    EXPECT_EQ(chunks.at(0), QStringLiteral("你好。"));
    EXPECT_EQ(chunks.at(1), QStringLiteral("世界！"));
    EXPECT_EQ(chunks.at(2), QStringLiteral("真的吗？"));
}

TEST(SentenceSplitting, CollapsesRepeatedTerminators)
{
    const QStringList chunks =
        SpeechController::splitSentences(QStringLiteral("What?! Really... Yes."));

    ASSERT_EQ(chunks.size(), 3);
    EXPECT_EQ(chunks.at(0), QStringLiteral("What?!"));
    EXPECT_EQ(chunks.at(1), QStringLiteral("Really..."));
    EXPECT_EQ(chunks.at(2), QStringLiteral("Yes."));
}

TEST(SentenceSplitting, KeepsClosingQuotesWithSentence)
{
    const QStringList chunks =
        SpeechController::splitSentences(QStringLiteral("She said \"hello.\" Then she left."));

    ASSERT_EQ(chunks.size(), 2);
    EXPECT_EQ(chunks.at(0), QStringLiteral("She said \"hello.\""));
    EXPECT_EQ(chunks.at(1), QStringLiteral("Then she left."));
}

TEST(SentenceSplitting, ReturnsEmptyForBlankText)
{
    EXPECT_TRUE(SpeechController::splitSentences(QString()).isEmpty());
    EXPECT_TRUE(SpeechController::splitSentences(QStringLiteral("   \n\t ")).isEmpty());
}

TEST(SpeechControllerTest, NavigatesChunks)
{
    Fake fake = makeFake();
    SpeechController controller(std::move(fake.provider));
    controller.setText(QStringLiteral("One. Two. Three."));

    ASSERT_EQ(controller.chunks().size(), 3);
    EXPECT_EQ(controller.currentChunk(), 0);

    controller.next();
    EXPECT_EQ(controller.currentChunk(), 1);
    controller.next();
    controller.next();
    EXPECT_EQ(controller.currentChunk(), 2);

    controller.previous();
    EXPECT_EQ(controller.currentChunk(), 1);
    controller.previous();
    controller.previous();
    EXPECT_EQ(controller.currentChunk(), 0);
}

TEST(SpeechControllerTest, SpeaksChunksInOrder)
{
    Fake fake = makeFake();
    FakeSpeechProvider *provider = fake.raw;
    SpeechController controller(std::move(fake.provider));

    QStringList highlighted;
    QObject::connect(&controller, &SpeechController::chunkStarted,
        [&highlighted](int, const QString &text) { highlighted.append(text); });

    controller.setText(QStringLiteral("One. Two. Three."));
    controller.speak();

    ASSERT_EQ(provider->spoken.size(), 1);
    EXPECT_EQ(provider->spoken.at(0), QStringLiteral("One."));
    EXPECT_EQ(controller.state(), SpeechController::State::Speaking);

    provider->finishUtterance();
    ASSERT_TRUE(waitFor([provider]() { return provider->spoken.size() == 2; }));
    EXPECT_EQ(provider->spoken.at(1), QStringLiteral("Two."));

    provider->finishUtterance();
    ASSERT_TRUE(waitFor([provider]() { return provider->spoken.size() == 3; }));
    EXPECT_EQ(provider->spoken.at(2), QStringLiteral("Three."));

    provider->finishUtterance();
    ASSERT_TRUE(waitFor([&controller]() {
        return controller.state() == SpeechController::State::Idle;
    }));
    EXPECT_EQ(highlighted.size(), 3);
}

TEST(SpeechControllerTest, PauseStopsAndResumeRestartsCurrentChunk)
{
    Fake fake = makeFake();
    FakeSpeechProvider *provider = fake.raw;
    SpeechController controller(std::move(fake.provider));
    controller.setText(QStringLiteral("One. Two."));

    controller.speak();
    ASSERT_EQ(provider->spoken.size(), 1);

    controller.pause();
    EXPECT_EQ(controller.state(), SpeechController::State::Paused);

    provider->finishUtterance();
    waitShortly();
    EXPECT_EQ(provider->spoken.size(), 1);
    EXPECT_EQ(controller.currentChunk(), 0);

    controller.resume();
    ASSERT_EQ(provider->spoken.size(), 2);
    EXPECT_EQ(provider->spoken.at(1), QStringLiteral("One."));
}

TEST(SpeechControllerTest, StopHaltsAdvancement)
{
    Fake fake = makeFake();
    FakeSpeechProvider *provider = fake.raw;
    SpeechController controller(std::move(fake.provider));
    controller.setText(QStringLiteral("One. Two. Three."));

    controller.speak();
    ASSERT_EQ(provider->spoken.size(), 1);

    controller.stop();
    EXPECT_EQ(controller.state(), SpeechController::State::Idle);

    waitShortly();
    EXPECT_EQ(provider->spoken.size(), 1);
    EXPECT_EQ(controller.currentChunk(), 0);
}

TEST(SpeechControllerTest, ReportsUnavailableProvider)
{
    Fake fake = makeFake(false);
    SpeechController controller(std::move(fake.provider));

    QString message;
    QObject::connect(&controller, &SpeechController::speechUnavailable,
        [&message](const QString &text) { message = text; });

    controller.setText(QStringLiteral("Hello."));
    controller.speak();

    EXPECT_FALSE(message.isEmpty());
    EXPECT_EQ(controller.state(), SpeechController::State::Idle);
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
