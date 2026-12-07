#include "SpeechService.h"

#include <QTimer>

#include <algorithm>
#include <cmath>
#include <string>

#ifdef Q_OS_WIN
#include <objbase.h>
#include <sapi.h>
#include <windows.h>
#endif

namespace averunie {
namespace {

#ifdef Q_OS_WIN

/// Minimal owning COM pointer: the only thing this module needs from a
/// smart-pointer library is deterministic Release().
template <typename T>
class ComPtr
{
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;

    T *get() const { return m_ptr; }
    T *operator->() const { return m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }

    T **put()
    {
        reset();
        return &m_ptr;
    }

    void reset()
    {
        if (m_ptr != nullptr) {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

private:
    T *m_ptr = nullptr;
};

long toSapiRate(double rate)
{
    const double clamped = std::clamp(rate, 0.5, 2.0);
    const long value = std::lround((clamped - 1.0) * 10.0);
    return std::clamp(value, -10L, 10L);
}

/// SAPI 5 voice running in a single-threaded apartment on the owning thread.
/// Utterances are queued with SPF_ASYNC, so no call here blocks the caller.
class SapiSpeechProvider final : public SpeechProvider
{
public:
    SapiSpeechProvider()
    {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        m_comInitialized = SUCCEEDED(init);
        if (!m_comInitialized) {
            return;
        }

        const HRESULT hr = CoCreateInstance(
            CLSID_SpVoice, nullptr, CLSCTX_INPROC_SERVER, IID_ISpVoice,
            reinterpret_cast<void **>(m_voice.put()));
        if (FAILED(hr)) {
            m_voice.reset();
        }
    }

    ~SapiSpeechProvider() override
    {
        if (m_voice) {
            m_voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        }
        m_voice.reset();
        if (m_comInitialized) {
            CoUninitialize();
        }
    }

    bool available() const override { return m_voice.get() != nullptr; }

    Status speak(const QString &text, double rate) override
    {
        if (!m_voice) {
            return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Text-to-speech is not available."),
                QStringLiteral("The Windows speech synthesizer could not be initialized."));
        }
        if (text.isEmpty()) {
            return {};
        }

        m_voice->SetRate(toSapiRate(rate));
        const std::wstring wide = text.toStdWString();
        const HRESULT hr = m_voice->Speak(
            wide.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
        if (FAILED(hr)) {
            return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("Text-to-speech failed."),
                QStringLiteral("The Windows speech synthesizer rejected the utterance."));
        }
        return {};
    }

    void stop() override
    {
        if (m_voice) {
            m_voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        }
    }

    bool isSpeaking() const override
    {
        if (!m_voice) {
            return false;
        }
        // A zero timeout only inspects the queue; it never waits.
        return m_voice->WaitUntilDone(0) == S_FALSE;
    }

private:
    ComPtr<ISpVoice> m_voice;
    bool m_comInitialized = false;
};

#else

class NullSpeechProvider final : public SpeechProvider
{
public:
    bool available() const override { return false; }

    Status speak(const QString &, double) override
    {
        return fail(ErrorCode::ExternalToolUnavailable,
            QStringLiteral("Text-to-speech is not available on this platform."));
    }

    void stop() override {}
    bool isSpeaking() const override { return false; }
};

#endif

} // namespace

std::unique_ptr<SpeechProvider> createPlatformSpeechProvider()
{
#ifdef Q_OS_WIN
    return std::make_unique<SapiSpeechProvider>();
#else
    return std::make_unique<NullSpeechProvider>();
#endif
}

SpeechService::SpeechService(std::unique_ptr<SpeechProvider> provider, QObject *parent)
    : QObject(parent)
    , m_provider(std::move(provider))
    , m_pollTimer(new QTimer(this))
{
    m_pollTimer->setInterval(50);
    connect(m_pollTimer, &QTimer::timeout, this, &SpeechService::poll);
}

SpeechService::~SpeechService()
{
    m_pollTimer->stop();
    if (m_provider) {
        m_provider->stop();
    }
}

bool SpeechService::available() const
{
    return m_provider && m_provider->available();
}

Status SpeechService::speak(const QString &text, double rate)
{
    if (!m_provider) {
        return fail(ErrorCode::ExternalToolUnavailable,
            QStringLiteral("Text-to-speech is not available."));
    }

    m_pollTimer->stop();
    m_utteranceActive = false;

    const Status status = m_provider->speak(text, rate);
    if (!status) {
        return status;
    }

    m_utteranceActive = true;
    m_pollTimer->start();
    return {};
}

void SpeechService::stop()
{
    m_pollTimer->stop();
    m_utteranceActive = false;
    if (m_provider) {
        m_provider->stop();
    }
}

bool SpeechService::isSpeaking() const
{
    return m_provider && m_provider->isSpeaking();
}

void SpeechService::poll()
{
    if (!m_utteranceActive) {
        m_pollTimer->stop();
        return;
    }
    if (m_provider && m_provider->isSpeaking()) {
        return;
    }

    m_utteranceActive = false;
    m_pollTimer->stop();
    emit finished();
}

} // namespace averunie
