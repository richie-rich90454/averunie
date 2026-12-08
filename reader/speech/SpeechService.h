#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <memory>

#include "core/errors/Result.h"

class QTimer;

namespace averunie {

/// One locally installed voice. `id` is the provider's stable identifier,
/// `name` is the human-readable voice name, and `language` describes the
/// locale the voice speaks.
struct SpeechVoice
{
    QString id;
    QString name;
    QString language;
};

/// Platform-independent interface to a local speech synthesizer.
///
/// Implementations speak asynchronously: speak() returns once the utterance
/// has been queued, and isSpeaking() reports whether it is still playing.
class SpeechProvider
{
public:
    virtual ~SpeechProvider() = default;

    /// True when a usable local voice is present. No voice is ever downloaded.
    virtual bool available() const = 0;

    /// Voices installed on this machine. Providers without a voice list keep
    /// the empty default. Nothing here is ever fetched from the network.
    virtual QList<SpeechVoice> voices() const { return {}; }

    /// Identifier of the voice used for the next utterance, if the provider
    /// exposes one.
    virtual QString voice() const { return {}; }

    /// Selects an installed voice by identifier. Ignored when the provider has
    /// no selectable voices.
    virtual void setVoice(const QString &) {}

    /// Queues an utterance. `rate` is a speed multiplier where 1.0 is normal.
    virtual Status speak(const QString &text, double rate) = 0;

    /// Stops the current utterance immediately.
    virtual void stop() = 0;

    /// True while an utterance is playing.
    virtual bool isSpeaking() const = 0;
};

/// Creates the provider for the current platform. On Windows this is the
/// local SAPI 5 voice; everywhere else it is a provider that reports that
/// text-to-speech is unavailable. It never contacts a network service.
std::unique_ptr<SpeechProvider> createPlatformSpeechProvider();

/// Owns a provider and emits finished() when an utterance completes.
///
/// Like any COM-backed object, it must be used from the thread that created
/// it. Speech itself runs asynchronously, so the owning thread is never
/// blocked while a sentence is spoken.
class SpeechService : public QObject
{
    Q_OBJECT

public:
    explicit SpeechService(std::unique_ptr<SpeechProvider> provider, QObject *parent = nullptr);
    ~SpeechService() override;

    SpeechService(const SpeechService &) = delete;
    SpeechService &operator=(const SpeechService &) = delete;

    bool available() const;
    QList<SpeechVoice> voices() const;
    QString voice() const;
    void setVoice(const QString &id);
    Status speak(const QString &text, double rate = 1.0);
    void stop();
    bool isSpeaking() const;

signals:
    /// Emitted once after a queued utterance ends on its own.
    void finished();

private:
    void poll();

    std::unique_ptr<SpeechProvider> m_provider;
    QTimer *m_pollTimer = nullptr;
    bool m_utteranceActive = false;
};

} // namespace averunie
