#include "SpeechController.h"

#include <QSet>

#include <algorithm>

namespace averunie {
namespace {

bool isAsciiTerminator(QChar character)
{
    const char16_t value = character.unicode();
    return value == u'.' || value == u'!' || value == u'?';
}

bool isCjkTerminator(QChar character)
{
    const char16_t value = character.unicode();
    return value == u'\u3002' // 。
        || value == u'\uFF01' // ！
        || value == u'\uFF1F' // ？
        || value == u'\uFF1B'; // ；
}

bool isSentenceTerminator(QChar character)
{
    return isAsciiTerminator(character) || isCjkTerminator(character);
}

bool isClosingPunctuation(QChar character)
{
    const char16_t value = character.unicode();
    return value == u'"' || value == u'\''
        || value == u')' || value == u']' || value == u'}'
        || value == u'\u201D' // ”
        || value == u'\u2019' // ’
        || value == u'\u300D' // 」
        || value == u'\u300F' // 』
        || value == u'\u300B' // 》
        || value == u'\u3009' // 〉
        || value == u'\uFF09' // ）
        || value == u'\u3011'; // 】
}

QString tokenBefore(const QString &text, int periodIndex)
{
    int start = periodIndex - 1;
    while (start >= 0) {
        const QChar character = text.at(start);
        if (!character.isLetterOrNumber()
            && character.unicode() != u'.'
            && character.unicode() != u'\''
            && character.unicode() != u'-') {
            break;
        }
        --start;
    }
    return text.mid(start + 1, periodIndex - start - 1);
}

bool isAbbreviation(const QString &token)
{
    if (token.isEmpty()) {
        return false;
    }

    static const QSet<QString> known{
        QStringLiteral("approx"), QStringLiteral("co"), QStringLiteral("corp"),
        QStringLiteral("dept"), QStringLiteral("dr"), QStringLiteral("eds"),
        QStringLiteral("est"), QStringLiteral("etc"), QStringLiteral("fig"),
        QStringLiteral("figs"), QStringLiteral("inc"), QStringLiteral("jr"),
        QStringLiteral("ltd"), QStringLiteral("max"), QStringLiteral("min"),
        QStringLiteral("mr"), QStringLiteral("mrs"), QStringLiteral("ms"),
        QStringLiteral("no"), QStringLiteral("nos"), QStringLiteral("p"),
        QStringLiteral("pp"), QStringLiteral("prof"), QStringLiteral("sec"),
        QStringLiteral("sr"), QStringLiteral("st"), QStringLiteral("vol"),
        QStringLiteral("vols"), QStringLiteral("vs"),
    };

    const QString lowered = token.toLower();
    if (known.contains(lowered)) {
        return true;
    }

    // Initials such as "J. R. R." or "U.S" are written as single letters.
    bool sawLetter = false;
    const QStringList parts = token.split(u'.', Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (part.size() != 1 || !part.at(0).isLetter()) {
            return false;
        }
        sawLetter = true;
    }
    return sawLetter;
}

bool isHonorific(const QString &loweredToken)
{
    static const QSet<QString> honorifics{
        QStringLiteral("capt"), QStringLiteral("col"), QStringLiteral("dr"),
        QStringLiteral("gen"), QStringLiteral("jr"), QStringLiteral("lt"),
        QStringLiteral("mr"), QStringLiteral("mrs"), QStringLiteral("ms"),
        QStringLiteral("prof"), QStringLiteral("rev"), QStringLiteral("sgt"),
        QStringLiteral("sr"), QStringLiteral("st"),
    };
    return honorifics.contains(loweredToken);
}

bool isUppercaseInitials(const QString &token)
{
    const QStringList parts = token.split(u'.', Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return false;
    }
    for (const QString &part : parts) {
        if (part.size() != 1 || !part.at(0).isUpper()) {
            return false;
        }
    }
    return true;
}

QChar nextNonSpace(const QString &text, int from)
{
    for (int index = from; index < text.size(); ++index) {
        if (!text.at(index).isSpace()) {
            return text.at(index);
        }
    }
    return {};
}

/// Decides whether an abbreviation period is also the end of a sentence.
/// Titles and uppercase initials stay attached to the following word; other
/// abbreviations only stay attached when the next word is lowercase.
bool suppressesSplitAfterAbbreviation(const QString &token, QChar next)
{
    if (!next.isLetter()) {
        return true;
    }
    if (isHonorific(token.toLower())) {
        return true;
    }
    if (isUppercaseInitials(token)) {
        return true;
    }
    return next.isLower();
}

} // namespace

SpeechController::SpeechController(std::unique_ptr<SpeechProvider> provider, QObject *parent)
    : QObject(parent)
    , m_service(std::make_unique<SpeechService>(std::move(provider)))
{
    connect(m_service.get(), &SpeechService::finished,
        this, &SpeechController::handleSpeechFinished);
}

SpeechController::~SpeechController()
{
    m_service->stop();
}

void SpeechController::setText(const QString &text)
{
    stop();
    m_chunks = splitSentences(text);
    m_current = m_chunks.isEmpty() ? -1 : 0;
}

QStringList SpeechController::chunks() const
{
    return m_chunks;
}

int SpeechController::currentChunk() const
{
    return m_current;
}

SpeechController::State SpeechController::state() const
{
    return m_state;
}

bool SpeechController::available() const
{
    return m_service->available();
}

void SpeechController::setRate(double rate)
{
    m_rate = rate;
}

double SpeechController::rate() const
{
    return m_rate;
}

QList<SpeechVoice> SpeechController::voices() const
{
    return m_service->voices();
}

QString SpeechController::voice() const
{
    return m_service->voice();
}

void SpeechController::setVoice(const QString &id)
{
    m_service->setVoice(id);
}

QStringList SpeechController::splitSentences(const QString &text)
{
    QStringList chunks;
    const int length = text.size();
    int start = 0;
    int index = 0;

    while (index < length) {
        const QChar character = text.at(index);
        bool boundary = false;

        if (isCjkTerminator(character)) {
            boundary = true;
        } else if (character.unicode() == u'.') {
            const QChar previous = index > 0 ? text.at(index - 1) : QChar();
            const QChar next = index + 1 < length ? text.at(index + 1) : QChar();
            const bool decimal = previous.isDigit() && next.isDigit();
            const QString token = tokenBefore(text, index);
            boundary = !decimal
                && (!isAbbreviation(token)
                    || !suppressesSplitAfterAbbreviation(token, nextNonSpace(text, index + 1)));
        } else if (character.unicode() == u'!' || character.unicode() == u'?') {
            boundary = true;
        }

        if (!boundary) {
            ++index;
            continue;
        }

        int end = index + 1;
        while (end < length && isSentenceTerminator(text.at(end))) {
            ++end;
        }
        while (end < length && isClosingPunctuation(text.at(end))) {
            ++end;
        }

        const QString chunk = text.mid(start, end - start).trimmed();
        if (!chunk.isEmpty()) {
            chunks.append(chunk);
        }
        start = end;
        index = end;
    }

    const QString tail = text.mid(start).trimmed();
    if (!tail.isEmpty()) {
        chunks.append(tail);
    }
    return chunks;
}

void SpeechController::speak()
{
    if (m_state == State::Speaking) {
        return;
    }
    if (m_state == State::Paused) {
        resume();
        return;
    }
    if (m_chunks.isEmpty()) {
        return;
    }
    if (m_current < 0 || m_current >= m_chunks.size()) {
        m_current = 0;
    }
    speakCurrent();
}

void SpeechController::pause()
{
    if (m_state != State::Speaking) {
        return;
    }
    m_service->stop();
    setState(State::Paused);
}

void SpeechController::resume()
{
    if (m_state != State::Paused) {
        return;
    }
    speakCurrent();
}

void SpeechController::stop()
{
    m_service->stop();
    setState(State::Idle);
}

void SpeechController::next()
{
    if (m_chunks.isEmpty()) {
        return;
    }
    const int target = std::min(m_current + 1, static_cast<int>(m_chunks.size()) - 1);
    if (target == m_current) {
        return;
    }
    m_current = target;
    if (m_state != State::Idle) {
        speakCurrent();
    }
}

void SpeechController::previous()
{
    if (m_chunks.isEmpty()) {
        return;
    }
    const int target = std::max(m_current - 1, 0);
    if (target == m_current) {
        return;
    }
    m_current = target;
    if (m_state != State::Idle) {
        speakCurrent();
    }
}

void SpeechController::speakCurrent()
{
    if (m_current < 0 || m_current >= m_chunks.size()) {
        setState(State::Idle);
        emit finished();
        return;
    }

    const QString text = m_chunks.at(m_current);
    const Status status = m_service->speak(text, m_rate);
    if (!status) {
        setState(State::Idle);
        emit speechUnavailable(status.error().toString());
        return;
    }

    setState(State::Speaking);
    emit chunkStarted(m_current, text);
}

void SpeechController::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(m_state);
}

void SpeechController::handleSpeechFinished()
{
    if (m_state != State::Speaking) {
        return;
    }

    emit chunkFinished(m_current);
    ++m_current;

    if (m_current >= m_chunks.size()) {
        setState(State::Idle);
        emit finished();
        return;
    }
    speakCurrent();
}

} // namespace averunie
