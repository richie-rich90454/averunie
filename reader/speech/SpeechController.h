#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

#include "core/errors/Result.h"
#include "reader/speech/SpeechService.h"

namespace averunie {

/// Turns text into sentence chunks and speaks them one at a time.
///
/// Pause stops the current utterance; resume restarts that same sentence from
/// its beginning, which is the granularity the chunk model can restore
/// without depending on engine-specific position APIs.
class SpeechController : public QObject
{
    Q_OBJECT

public:
    enum class State
    {
        Idle,
        Speaking,
        Paused
    };
    Q_ENUM(State)

    explicit SpeechController(
        std::unique_ptr<SpeechProvider> provider = createPlatformSpeechProvider(),
        QObject *parent = nullptr);
    ~SpeechController() override;

    SpeechController(const SpeechController &) = delete;
    SpeechController &operator=(const SpeechController &) = delete;

    /// Replaces the text and stops any utterance in progress.
    void setText(const QString &text);

    QStringList chunks() const;
    int currentChunk() const;
    State state() const;
    bool available() const;

    void setRate(double rate);
    double rate() const;

    /// Locally installed voices, the current voice, and voice selection.
    QList<SpeechVoice> voices() const;
    QString voice() const;
    void setVoice(const QString &id);

    /// Splits text at sentence boundaries while keeping abbreviations,
    /// decimals, CJK punctuation, and repeated terminators intact.
    static QStringList splitSentences(const QString &text);

public slots:
    void speak();
    void pause();
    void resume();
    void stop();
    void next();
    void previous();

signals:
    /// Emitted when a chunk starts playing, so the UI can highlight it.
    void chunkStarted(int index, const QString &text);
    void chunkFinished(int index);
    void stateChanged(State state);
    void finished();
    void speechUnavailable(const QString &message);

private:
    void speakCurrent();
    void setState(State state);
    void handleSpeechFinished();

    std::unique_ptr<SpeechService> m_service;
    QStringList m_chunks;
    int m_current = -1;
    State m_state = State::Idle;
    double m_rate = 1.0;
};

} // namespace averunie
