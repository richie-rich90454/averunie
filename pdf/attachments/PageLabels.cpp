#include "PageLabels.h"

#include <QFileInfo>

#include <algorithm>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#endif

namespace averunie {
namespace {

constexpr int kMaxNumberTreeDepth = 64;

QString romanNumeral(int number, bool uppercase)
{
    if (number <= 0) {
        return {};
    }
    static constexpr struct
    {
        int value;
        const char *symbol;
    } kSymbols[] = {
        {1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"},
        {50, "L"},   {40, "XL"}, {10, "X"},  {9, "IX"},  {5, "V"},   {4, "IV"},
        {1, "I"},
    };
    QString result;
    for (const auto &entry : kSymbols) {
        while (number >= entry.value) {
            result += QLatin1String(entry.symbol);
            number -= entry.value;
        }
    }
    return uppercase ? result : result.toLower();
}

int romanValue(const QString &text)
{
    if (text.isEmpty()) {
        return -1;
    }
    const QString upper = text.toUpper();
    int total = 0;
    int previous = 0;
    // Right to left: a smaller numeral before a larger one is subtracted.
    for (int index = upper.size() - 1; index >= 0; --index) {
        int value = 0;
        switch (upper.at(index).unicode()) {
        case 'I': value = 1; break;
        case 'V': value = 5; break;
        case 'X': value = 10; break;
        case 'L': value = 50; break;
        case 'C': value = 100; break;
        case 'D': value = 500; break;
        case 'M': value = 1000; break;
        default: return -1;
        }
        if (value < previous) {
            total -= value;
        } else {
            total += value;
            previous = value;
        }
    }
    // Only canonical numerals round-trip; "IIII" is not a page label a
    // conforming writer produces.
    if (total <= 0 || romanNumeral(total, true) != upper) {
        return -1;
    }
    return total;
}

QString letterNumeral(int number, bool uppercase)
{
    if (number <= 0) {
        return {};
    }
    QString result;
    while (number > 0) {
        --number;
        result.prepend(QChar(QLatin1Char('A').unicode() + number % 26));
        number /= 26;
    }
    return uppercase ? result : result.toLower();
}

int letterValue(const QString &text)
{
    if (text.isEmpty()) {
        return -1;
    }
    int total = 0;
    for (QChar character : text.toUpper()) {
        if (character < QLatin1Char('A') || character > QLatin1Char('Z')) {
            return -1;
        }
        total = total * 26 + (character.unicode() - QLatin1Char('A').unicode() + 1);
    }
    return total;
}

#ifdef AVERUNIE_HAVE_QPDF

QString objectText(QPDFObjectHandle object)
{
    if (object.isString()) {
        try {
            return QString::fromStdString(object.getUTF8Value()).trimmed();
        } catch (const std::exception &) {
            return QString::fromStdString(object.getStringValue()).trimmed();
        }
    }
    return {};
}

PageLabelStyle styleFromName(const QString &name)
{
    if (name == QStringLiteral("D")) {
        return PageLabelStyle::Decimal;
    }
    if (name == QStringLiteral("R")) {
        return PageLabelStyle::RomanUppercase;
    }
    if (name == QStringLiteral("r")) {
        return PageLabelStyle::RomanLowercase;
    }
    if (name == QStringLiteral("A")) {
        return PageLabelStyle::LettersUppercase;
    }
    if (name == QStringLiteral("a")) {
        return PageLabelStyle::LettersLowercase;
    }
    return PageLabelStyle::None;
}

void collectNumberTree(QPDFObjectHandle node, int depth,
                       std::vector<std::pair<int, QPDFObjectHandle>> &entries)
{
    if (depth > kMaxNumberTreeDepth || !node.isDictionary()) {
        return;
    }
    QPDFObjectHandle numbers = node.getKey("/Nums");
    if (numbers.isArray()) {
        for (int index = 0; index + 1 < numbers.getArrayNItems(); index += 2) {
            QPDFObjectHandle key = numbers.getArrayItem(index);
            if (key.isInteger()) {
                entries.emplace_back(static_cast<int>(key.getIntValue()),
                                     numbers.getArrayItem(index + 1));
            }
        }
    }
    QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectNumberTree(kids.getArrayItem(index), depth + 1, entries);
        }
    }
}

PageLabelRange rangeFromDictionary(int startPageIndex, QPDFObjectHandle dictionary)
{
    PageLabelRange range;
    range.startPageIndex = startPageIndex;
    if (!dictionary.isDictionary()) {
        return range;
    }
    QPDFObjectHandle style = dictionary.getKey("/S");
    if (style.isName()) {
        QString name = QString::fromStdString(style.getName());
        if (name.startsWith(QLatin1Char('/'))) {
            name.remove(0, 1);
        }
        range.style = styleFromName(name);
    }
    range.prefix = objectText(dictionary.getKey("/P"));
    QPDFObjectHandle start = dictionary.getKey("/St");
    if (start.isInteger() && start.getIntValue() > 0) {
        range.startNumber = static_cast<int>(start.getIntValue());
    }
    return range;
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    const std::string secret = password.toStdString();
    pdf.processFile(filename.c_str(), secret.c_str());
}

std::unexpected<Error> openError(const QString &password)
{
    if (password.isEmpty()) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The PDF could not be opened"),
                    QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
    }
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may be damaged."));
}

#endif // AVERUNIE_HAVE_QPDF

} // namespace

QString pageLabelStyleName(PageLabelStyle style)
{
    switch (style) {
    case PageLabelStyle::Decimal:
        return QStringLiteral("Decimal");
    case PageLabelStyle::RomanUppercase:
        return QStringLiteral("Roman numerals (I, II, III)");
    case PageLabelStyle::RomanLowercase:
        return QStringLiteral("Roman numerals (i, ii, iii)");
    case PageLabelStyle::LettersUppercase:
        return QStringLiteral("Letters (A, B, C)");
    case PageLabelStyle::LettersLowercase:
        return QStringLiteral("Letters (a, b, c)");
    case PageLabelStyle::None:
        break;
    }
    return QStringLiteral("Prefix only");
}

QString formatPageLabelNumber(PageLabelStyle style, int number)
{
    switch (style) {
    case PageLabelStyle::Decimal:
        return number > 0 ? QString::number(number) : QString();
    case PageLabelStyle::RomanUppercase:
        return romanNumeral(number, true);
    case PageLabelStyle::RomanLowercase:
        return romanNumeral(number, false);
    case PageLabelStyle::LettersUppercase:
        return letterNumeral(number, true);
    case PageLabelStyle::LettersLowercase:
        return letterNumeral(number, false);
    case PageLabelStyle::None:
        break;
    }
    return {};
}

int parsePageLabelNumber(PageLabelStyle style, const QString &text)
{
    switch (style) {
    case PageLabelStyle::Decimal: {
        bool ok = false;
        const int value = text.toInt(&ok);
        return ok && value > 0 ? value : -1;
    }
    case PageLabelStyle::RomanUppercase:
    case PageLabelStyle::RomanLowercase:
        return romanValue(text);
    case PageLabelStyle::LettersUppercase:
    case PageLabelStyle::LettersLowercase:
        return letterValue(text);
    case PageLabelStyle::None:
        break;
    }
    return -1;
}

QString PageLabelMapping::labelForPage(int pageIndex) const
{
    if (pageIndex < 0) {
        return {};
    }
    const PageLabelRange *range = nullptr;
    for (const PageLabelRange &candidate : ranges) {
        if (candidate.startPageIndex > pageIndex) {
            break;
        }
        range = &candidate;
    }
    if (range == nullptr) {
        return QString::number(pageIndex + 1);
    }
    const int number = range->startNumber + (pageIndex - range->startPageIndex);
    return range->prefix + formatPageLabelNumber(range->style, number);
}

int PageLabelMapping::pageForLabel(const QString &label) const
{
    if (label.isEmpty()) {
        return -1;
    }
    for (int index = 0; index < ranges.size(); ++index) {
        const PageLabelRange &range = ranges.at(index);
        const int end = index + 1 < ranges.size()
            ? ranges.at(index + 1).startPageIndex - 1
            : (pageCount > 0 ? pageCount - 1 : range.startPageIndex + 1000000);
        if (!label.startsWith(range.prefix)) {
            continue;
        }
        const int number = parsePageLabelNumber(range.style, label.mid(range.prefix.size()));
        if (number < range.startNumber) {
            continue;
        }
        const int page = range.startPageIndex + (number - range.startNumber);
        if (page <= end) {
            return page;
        }
    }
    // Pages before the first range use plain decimal numbering.
    if (ranges.isEmpty() || ranges.first().startPageIndex > 0) {
        const int number = parsePageLabelNumber(PageLabelStyle::Decimal, label);
        const int page = number - 1;
        if (page >= 0 && (ranges.isEmpty() || page < ranges.first().startPageIndex)) {
            return page;
        }
    }
    return -1;
}

QString PageLabelMapping::summary() const
{
    QStringList lines;
    if (!inspected) {
        lines << QStringLiteral("Page labels: not inspected.");
        if (!reason.isEmpty()) {
            lines << reason;
        }
        return lines.join(QLatin1Char('\n'));
    }
    if (ranges.isEmpty()) {
        lines << QStringLiteral("Page labels: none. Pages use their physical numbers.");
    } else {
        lines << QStringLiteral("Page labels: %1 range(s).").arg(ranges.size());
        for (const PageLabelRange &range : ranges) {
            lines << QStringLiteral("From page %1: %2%3 starting at %4.")
                         .arg(range.startPageIndex + 1)
                         .arg(range.prefix, pageLabelStyleName(range.style))
                         .arg(range.startNumber);
        }
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

Status PageLabelRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to read page labels from."));
    }
    return {};
}

bool PageLabelReader::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PageLabelReader::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf, so page labels cannot be read. Install qpdf and rebuild.");
#endif
}

Result<PageLabelMapping> PageLabelReader::read(const PageLabelRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

    PageLabelMapping mapping;

#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request.password);
    mapping.inspected = false;
    mapping.reason = unavailableReason();
    return mapping;
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.path, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        mapping.inspected = true;
        QPDFObjectHandle pages = pdf.getRoot().getKey("/Pages");
        if (pages.isDictionary() && pages.getKey("/Count").isInteger()) {
            mapping.pageCount = static_cast<int>(pages.getKey("/Count").getIntValue());
        }

        QPDFObjectHandle labels = pdf.getRoot().getKey("/PageLabels");
        std::vector<std::pair<int, QPDFObjectHandle>> entries;
        collectNumberTree(labels, 0, entries);
        std::sort(entries.begin(), entries.end(),
                  [](const auto &left, const auto &right) { return left.first < right.first; });

        for (const auto &[startPageIndex, dictionary] : entries) {
            if (startPageIndex < 0) {
                continue;
            }
            PageLabelRange range = rangeFromDictionary(startPageIndex, dictionary);
            if (!mapping.ranges.isEmpty()
                && mapping.ranges.last().startPageIndex == range.startPageIndex) {
                mapping.ranges.last() = range;
            } else {
                mapping.ranges.append(range);
            }
        }
        if (mapping.ranges.isEmpty()) {
            mapping.notes << QStringLiteral("The document defines no page labels.");
        }
        return mapping;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The page labels could not be read"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
