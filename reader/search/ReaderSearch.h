#pragma once

#include <QString>
#include <QVector>

namespace averunie {

/// Options for one reader search pass.
struct SearchOptions
{
    bool caseSensitive = false;
    bool wholeWord = false;
    bool regularExpression = false;
};

/// One match inside the searched text. Offsets are UTF-16 positions, which is
/// what QString and QTextDocument use, so matches can be turned into cursors
/// without a second conversion.
struct SearchMatch
{
    int position = 0;
    int length = 0;

    [[nodiscard]] int end() const { return position + length; }
};

/// Widget-free text search used by the reader.
///
/// Literal search is a linear scan. Regular expression search is bounded: the
/// pattern and the input are size limited, invalid patterns are reported
/// instead of run, and a large document is rejected on the GUI thread so an
/// untrusted pattern cannot freeze the interface.
class ReaderSearch
{
public:
    static constexpr int kMaxRegexPatternLength = 1024;
    static constexpr int kMaxRegexInputLength = 1000000;
    static constexpr int kMaxRegexGuiInputLength = 250000;

    /// Replaces the matches. Returns false and sets errorString() when the
    /// query cannot be run (for example an invalid regular expression).
    bool search(const QString &text, const QString &query, const SearchOptions &options);

    void clear();

    [[nodiscard]] const QVector<SearchMatch> &matches() const { return m_matches; }
    [[nodiscard]] int count() const { return static_cast<int>(m_matches.size()); }
    [[nodiscard]] bool hasMatches() const { return !m_matches.isEmpty(); }
    [[nodiscard]] const QString &errorString() const { return m_error; }
    [[nodiscard]] bool ok() const { return m_error.isEmpty(); }

    /// Index of the match navigation currently points at, or -1.
    [[nodiscard]] int current() const { return m_current; }
    void setCurrent(int index);
    [[nodiscard]] const SearchMatch *currentMatch() const;

    /// Move to the following or preceding match, wrapping at the ends.
    /// Returns the new index, or -1 when there are no matches.
    int next();
    int previous();

private:
    QVector<SearchMatch> m_matches;
    QString m_error;
    int m_current = -1;
};

} // namespace averunie
