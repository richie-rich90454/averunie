#include "ReaderSearch.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QThread>

namespace averunie {
namespace {

bool isWordCharacter(QChar character)
{
    return character.isLetterOrNumber() || character.unicode() == u'_';
}

bool isWholeWord(const QString &text, int position, int length)
{
    if (position > 0 && isWordCharacter(text.at(position - 1))) {
        return false;
    }
    const int end = position + length;
    return end >= text.size() || !isWordCharacter(text.at(end));
}

bool onGuiThread()
{
    const QCoreApplication *application = QCoreApplication::instance();
    return application != nullptr && QThread::currentThread() == application->thread();
}

} // namespace

bool ReaderSearch::search(const QString &text, const QString &query,
                          const SearchOptions &options)
{
    m_matches.clear();
    m_error.clear();
    m_current = -1;

    if (query.isEmpty() || text.isEmpty()) {
        return true;
    }

    if (options.regularExpression) {
        if (query.size() > kMaxRegexPatternLength) {
            m_error = QStringLiteral("The regular expression is too long.");
            return false;
        }
        if (text.size() > kMaxRegexInputLength) {
            m_error = QStringLiteral(
                "The document is too large for regular expression search.");
            return false;
        }
        if (onGuiThread() && text.size() > kMaxRegexGuiInputLength) {
            m_error = QStringLiteral(
                "Regular expression search is limited on large documents.");
            return false;
        }

        const QRegularExpression expression(
            query, options.caseSensitive ? QRegularExpression::NoPatternOption
                                         : QRegularExpression::CaseInsensitiveOption);
        if (!expression.isValid()) {
            m_error = expression.errorString();
            return false;
        }

        QRegularExpressionMatchIterator iterator = expression.globalMatch(text);
        while (iterator.hasNext()) {
            const QRegularExpressionMatch match = iterator.next();
            const int length = static_cast<int>(match.capturedLength());
            // Zero-length matches cannot be highlighted or navigated to.
            if (length == 0) {
                continue;
            }
            const int position = static_cast<int>(match.capturedStart());
            if (options.wholeWord && !isWholeWord(text, position, length)) {
                continue;
            }
            m_matches.append({position, length});
        }
    } else {
        const Qt::CaseSensitivity sensitivity =
            options.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        int from = 0;
        while (from <= text.size()) {
            const int position = text.indexOf(query, from, sensitivity);
            if (position < 0) {
                break;
            }
            if (!options.wholeWord || isWholeWord(text, position, query.size())) {
                m_matches.append({position, static_cast<int>(query.size())});
                from = position + qMax(1, static_cast<int>(query.size()));
            } else {
                from = position + 1;
            }
        }
    }

    if (!m_matches.isEmpty()) {
        m_current = 0;
    }
    return true;
}

void ReaderSearch::clear()
{
    m_matches.clear();
    m_error.clear();
    m_current = -1;
}

void ReaderSearch::setCurrent(int index)
{
    if (m_matches.isEmpty()) {
        m_current = -1;
        return;
    }
    const int count = static_cast<int>(m_matches.size());
    m_current = ((index % count) + count) % count;
}

const SearchMatch *ReaderSearch::currentMatch() const
{
    if (m_current < 0 || m_current >= m_matches.size()) {
        return nullptr;
    }
    return &m_matches.at(m_current);
}

int ReaderSearch::next()
{
    if (m_matches.isEmpty()) {
        return -1;
    }
    m_current = (m_current + 1) % static_cast<int>(m_matches.size());
    return m_current;
}

int ReaderSearch::previous()
{
    if (m_matches.isEmpty()) {
        return -1;
    }
    const int count = static_cast<int>(m_matches.size());
    m_current = (m_current - 1 + count) % count;
    return m_current;
}

} // namespace averunie
