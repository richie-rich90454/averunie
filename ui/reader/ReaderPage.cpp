#include "ReaderPage.h"

#include <QApplication>
#include <QAbstractTextDocumentLayout>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QProgressBar>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QSpinBox>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include "core/services/BookmarkService.h"
#include "core/services/SettingsService.h"
#include "pdf/printing/PrintPipeline.h"
#include "reader/speech/SpeechController.h"
#include "reader/speech/SpeechService.h"
#include "ui/workspace/PrintJob.h"

#ifdef AVERUNIE_HAVE_PRINTSUPPORT
#include <QAbstractPrintDialog>
#include <QPrintDialog>
#include <QPrinter>
#endif

namespace averunie {
namespace {

struct ThemeColors
{
    QColor background;
    QColor foreground;
    QColor muted;
    QColor link;
    QColor border;
};

ThemeColors themeColors(const QString &id)
{
    if (id == QStringLiteral("dark")) {
        return {QColor(0x00, 0x00, 0x00), QColor(0xFF, 0xFF, 0xFF),
                QColor(0xB4, 0xB4, 0xB4), QColor(0x8A, 0xB4, 0xFF),
                QColor(0x3A, 0x3A, 0x3A)};
    }
    if (id == QStringLiteral("highContrast")) {
        return {QColor(0x00, 0x00, 0x00), QColor(0xFF, 0xFF, 0xFF),
                QColor(0xE0, 0xE0, 0xE0), QColor(0xFF, 0xFF, 0xFF),
                QColor(0xFF, 0xFF, 0xFF)};
    }
    if (id == QStringLiteral("mutedGray")) {
        return {QColor(0xEC, 0xEC, 0xEC), QColor(0x2A, 0x2A, 0x2A),
                QColor(0x55, 0x55, 0x55), QColor(0x1F, 0x4F, 0xD8),
                QColor(0xB0, 0xB0, 0xB0)};
    }
    return {QColor(0xFF, 0xFF, 0xFF), QColor(0x11, 0x11, 0x11),
            QColor(0x55, 0x55, 0x55), QColor(0x1F, 0x4F, 0xD8),
            QColor(0xCC, 0xCC, 0xCC)};
}

double relativeLuminance(const QColor &color)
{
    const auto channel = [](double value) {
        value /= 255.0;
        return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(color.red()) + 0.7152 * channel(color.green())
        + 0.0722 * channel(color.blue());
}

/// WCAG 2 contrast ratio. Every reading preset is a fixed, tested pair, so this
/// only reports how readable the chosen pair already is.
double contrastRatio(const QColor &foreground, const QColor &background)
{
    double first = relativeLuminance(foreground);
    double second = relativeLuminance(background);
    if (first < second) {
        std::swap(first, second);
    }
    return (first + 0.05) / (second + 0.05);
}

/// Translucent horizontal guide drawn over the reading viewport for the
/// reading ruler. It never takes mouse input, so the text view keeps working.
class ReadingRulerOverlay : public QWidget
{
public:
    explicit ReadingRulerOverlay(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        hide();
    }

    void setGuideY(int y)
    {
        if (m_y == y) {
            return;
        }
        m_y = y;
        update();
    }

    void setBandColor(const QColor &color)
    {
        m_color = color;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_y < 0) {
            return;
        }
        QPainter painter(this);
        QColor band = m_color;
        band.setAlpha(48);
        painter.fillRect(0, m_y - 10, width(), 20, band);
        QPen pen(m_color);
        pen.setWidth(1);
        painter.setPen(pen);
        painter.drawLine(0, m_y, width(), m_y);
    }

private:
    int m_y = -1;
    QColor m_color{0xFF, 0xA5, 0x00};
};

QString key(const char *name)
{
    return QString::fromLatin1(name);
}

QString escape(const QString &text)
{
    return text.toHtmlEscaped();
}

QString wrap(const QString &tag, const QString &content)
{
    return QStringLiteral("<") + tag + QStringLiteral(">") + content
        + QStringLiteral("</") + tag + QStringLiteral(">");
}

QString wrapClass(const QString &tag, const QString &className, const QString &content)
{
    const QString open = QStringLiteral("<%1 class=\"%2\">").arg(tag, className);
    const QString close = QStringLiteral("</%1>").arg(tag);
    return open + content + close;
}

QString readerBlockText(const Block &block)
{
    if (!block.text.isEmpty()) {
        return block.text;
    }
    QStringList parts;
    for (const TextSpan &span : block.spans) {
        if (!span.text.isEmpty()) {
            parts << span.text;
        }
    }
    return parts.join(QLatin1Char(' '));
}

QString readerListItemText(const ListItem &item)
{
    QStringList parts;
    for (const TextSpan &span : item.spans) {
        if (!span.text.isEmpty()) {
            parts << span.text;
        }
    }
    return parts.join(QLatin1Char(' '));
}

int readerRowCount(const TableData &table)
{
    int rows = table.rows;
    for (const TableCell &cell : table.cells) {
        rows = qMax(rows, cell.row + qMax(1, cell.rowSpan));
    }
    return rows;
}

int readerColumnCount(const TableData &table)
{
    int columns = table.columns;
    for (const TableCell &cell : table.cells) {
        columns = qMax(columns, cell.column + qMax(1, cell.columnSpan));
    }
    return columns;
}

QString readerTableHtml(const Block &block)
{
    const int rows = readerRowCount(block.table);
    const int columns = readerColumnCount(block.table);
    QStringList parts;
    parts << QStringLiteral("<table>");
    if (!block.table.caption.isEmpty()) {
        parts << wrap(QStringLiteral("caption"), escape(block.table.caption));
    }
    for (int row = 0; row < rows; ++row) {
        parts << QStringLiteral("<tr>");
        for (int column = 0; column < columns; ++column) {
            const TableCell *cell = block.table.cell(row, column);
            if (cell == nullptr) {
                continue;
            }
            const QString tag = cell->header ? QStringLiteral("th") : QStringLiteral("td");
            QString attributes;
            if (cell->header) {
                const QString scope = row == 0
                    ? QStringLiteral("col")
                    : (column == 0 ? QStringLiteral("row") : QStringLiteral("col"));
                attributes = QStringLiteral(" scope=\"%1\"").arg(scope);
            }
            if (cell->rowSpan > 1) {
                attributes += QStringLiteral(" rowspan=\"%1\"").arg(cell->rowSpan);
            }
            if (cell->columnSpan > 1) {
                attributes += QStringLiteral(" colspan=\"%1\"").arg(cell->columnSpan);
            }
            parts << QStringLiteral("<") + tag + attributes + QStringLiteral(">")
                         + escape(cell->text) + QStringLiteral("</") + tag
                         + QStringLiteral(">");
        }
        parts << QStringLiteral("</tr>");
    }
    parts << QStringLiteral("</table>");
    return parts.join(QLatin1Char('\n'));
}

QString readerListHtml(const Block &block)
{
    QStringList items;
    if (!block.listItems.isEmpty()) {
        for (const ListItem &item : block.listItems) {
            items << wrap(QStringLiteral("li"), escape(readerListItemText(item)));
        }
    } else {
        items << wrap(QStringLiteral("li"), escape(readerBlockText(block)));
    }
    return wrap(QStringLiteral("ul"), QStringLiteral("\n")
                                          + items.join(QLatin1Char('\n'))
                                          + QStringLiteral("\n"));
}

QString readerBlockHtml(const Block &block)
{
    switch (block.type) {
    case BlockType::Heading: {
        const int level = qBound(1, block.headingLevel, 6);
        return wrap(QStringLiteral("h%1").arg(level), escape(readerBlockText(block)));
    }
    case BlockType::Paragraph:
        return wrap(QStringLiteral("p"), escape(readerBlockText(block)));
    case BlockType::List:
        return readerListHtml(block);
    case BlockType::Table:
        return readerTableHtml(block);
    case BlockType::Image: {
        QString alt = block.image.altText;
        if (alt.isEmpty()) {
            alt = QStringLiteral("Image");
        }
        QString source = block.image.sourceReference;
        if (source.isEmpty()) {
            source = block.sourceReference;
        }
        QStringList content;
        content << QStringLiteral("<img src=\"%1\" alt=\"%2\">")
                       .arg(escape(source), escape(alt));
        if (!block.text.isEmpty() && block.text != alt) {
            content << wrap(QStringLiteral("figcaption"), escape(block.text));
        }
        return wrap(QStringLiteral("figure"), content.join(QLatin1Char('\n')));
    }
    case BlockType::Link:
        return wrap(QStringLiteral("p"),
                    QStringLiteral("<a href=\"%1\">%2</a>")
                        .arg(escape(block.link.uri),
                             escape(block.link.label.isEmpty()
                                        ? readerBlockText(block)
                                        : block.link.label)));
    case BlockType::Footnote:
        return wrapClass(QStringLiteral("aside"), QStringLiteral("footnote"),
                         escape(readerBlockText(block)));
    case BlockType::Caption:
        return wrapClass(QStringLiteral("p"), QStringLiteral("caption"),
                         escape(readerBlockText(block)));
    case BlockType::Formula:
        return wrapClass(QStringLiteral("p"), QStringLiteral("formula"),
                         escape(readerBlockText(block)));
    case BlockType::FormField:
        return wrapClass(QStringLiteral("p"), QStringLiteral("form-field"),
                         escape(readerBlockText(block)));
    case BlockType::Annotation:
        return wrapClass(QStringLiteral("aside"), QStringLiteral("annotation"),
                         escape(readerBlockText(block)));
    case BlockType::Separator:
        return QStringLiteral("<hr>");
    }
    return {};
}

QString readerDocumentHtml(const Document &document)
{
    QStringList parts;
    parts << QStringLiteral("<body>");
    for (int index = 0; index < document.pages.size(); ++index) {
        const Page &page = document.pages.at(index);
        parts << QStringLiteral("<section class=\"page\" aria-label=\"Page %1\">")
                     .arg(QString::number(index + 1));
        if (page.blocks.isEmpty() && !page.plainText.isEmpty()) {
            QString paragraph = escape(page.plainText);
            paragraph.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
            parts << wrap(QStringLiteral("p"), paragraph);
        }
        for (const Block &block : page.blocks) {
            parts << readerBlockHtml(block);
        }
        parts << QStringLiteral("</section>");
    }
    parts << QStringLiteral("</body>");
    return parts.join(QLatin1Char('\n'));
}

QString readerStylesheet(const QString &family, int fontSize, const ThemeColors &colors,
                         int paragraphSpacingPercent)
{
    QString css = QStringLiteral(
        "body { color: @foreground; font-family: \"@family\"; font-size: @sizept; }\n"
        "p { margin: 0 0 @paragraph em 0; }\n"
        "h1, h2, h3, h4, h5, h6 { color: @foreground; margin: 1.1em 0 0.35em 0; }\n"
        "ul, ol { margin: 0 0 @paragraph em 0; }\n"
        "li { margin: 0 0 0.2em 0; }\n"
        "a { color: @link; text-decoration: underline; }\n"
        "table { border-collapse: collapse; margin: 0.6em 0; }\n"
        "th, td { border: 1px solid @border; padding: 4px 6px; }\n"
        "th { font-weight: bold; }\n"
        "figure { margin: 0.8em 0; }\n"
        "figcaption { color: @muted; }\n"
        "hr { border: 0; border-top: 1px solid @border; }\n"
        ".page + .page { margin-top: 1.4em; }\n");
    css.replace(QStringLiteral("@foreground"), colors.foreground.name());
    css.replace(QStringLiteral("@family"), family);
    css.replace(QStringLiteral("@size"), QString::number(fontSize));
    css.replace(QStringLiteral("@link"), colors.link.name());
    css.replace(QStringLiteral("@border"), colors.border.name());
    css.replace(QStringLiteral("@muted"), colors.muted.name());
    css.replace(QStringLiteral("@paragraph"),
                QString::number(paragraphSpacingPercent / 100.0, 'f', 2));
    return css;
}

void applyLineHeight(QTextDocument *document, int percent)
{
    if (document == nullptr || document->isEmpty()) {
        return;
    }
    QTextCursor cursor(document);
    cursor.beginEditBlock();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        QTextBlockFormat format = block.blockFormat();
        format.setLineHeight(percent, QTextBlockFormat::ProportionalHeight);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
}

void updatePositionLabel(QLabel *label, QProgressBar *progress, const Document &document,
                         QTextBrowser *view)
{
    if (label == nullptr || view == nullptr) {
        return;
    }
    const int pageCount = static_cast<int>(document.pages.size());
    if (pageCount == 0) {
        label->clear();
        if (progress != nullptr) {
            progress->setValue(0);
        }
        return;
    }
    const QScrollBar *bar = view->verticalScrollBar();
    const int maximum = bar->maximum();
    const int percent = maximum > 0
        ? qBound(0, bar->value() * 100 / maximum, 100)
        : 100;
    const int page = qBound(1, 1 + percent * (pageCount - 1) / 100, pageCount);
    label->setText(QStringLiteral("Page %1 of %2 \u00b7 %3%")
                       .arg(page)
                       .arg(pageCount)
                       .arg(percent));
    if (progress != nullptr) {
        progress->setValue(percent);
    }
}

QString currentThemeId(const QComboBox *combo)
{
    return combo != nullptr ? combo->currentData().toString()
                            : QStringLiteral("light");
}

constexpr int kBookmarkIdRole = Qt::UserRole;
constexpr int kBookmarkPageRole = Qt::UserRole + 1;
constexpr int kBookmarkLocationRole = Qt::UserRole + 2;

QString scrollLocation(int value)
{
    return QStringLiteral("scroll:%1").arg(value);
}

int scrollFromLocation(const QString &location)
{
    if (!location.startsWith(QStringLiteral("scroll:"))) {
        return -1;
    }
    bool ok = false;
    const int value = location.mid(7).toInt(&ok);
    return ok ? value : -1;
}

void applyReaderPalette(QWidget *widget, const ThemeColors &colors)
{
    if (widget == nullptr) {
        return;
    }
    QPalette palette = widget->palette();
    palette.setColor(QPalette::Window, colors.background);
    palette.setColor(QPalette::WindowText, colors.foreground);
    palette.setColor(QPalette::Base, colors.background);
    palette.setColor(QPalette::AlternateBase, colors.background);
    palette.setColor(QPalette::Text, colors.foreground);
    palette.setColor(QPalette::Button, colors.background);
    palette.setColor(QPalette::ButtonText, colors.foreground);
    palette.setColor(QPalette::Highlight, colors.link);
    palette.setColor(QPalette::HighlightedText, colors.background);
    palette.setColor(QPalette::Disabled, QPalette::Text, colors.muted);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, colors.muted);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, colors.muted);
    widget->setPalette(palette);
    widget->setAutoFillBackground(true);
}

} // namespace

ReaderPage::ReaderPage(SettingsService *settings, QWidget *parent, BookmarkService *bookmarks)
    : QWidget(parent), m_settings(settings), m_bookmarks(bookmarks)
{
    buildUi();
    loadSettings();
    refreshBookmarks();
}

ReaderPage::~ReaderPage()
{
    flushReadingPosition();
}

void ReaderPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(8);

    auto *toolbar = new QWidget(this);
    auto *toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(8);

    const auto addControl = [toolbar, toolbarLayout](const QString &text, QWidget *control) {
        auto *label = new QLabel(text, toolbar);
        label->setBuddy(control);
        toolbarLayout->addWidget(label);
        toolbarLayout->addWidget(control);
    };

    m_fontCombo = new QComboBox(toolbar);
    m_fontCombo->setAccessibleName(QStringLiteral("Reading font"));
    m_fontCombo->setMinimumContentsLength(18);
    m_fontCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    const QStringList families = QFontDatabase::families();
    for (const QString &family : families) {
        m_fontCombo->addItem(family, family);
    }
    addControl(QStringLiteral("Font"), m_fontCombo);

    m_fontSize = new QSpinBox(toolbar);
    m_fontSize->setRange(8, 72);
    m_fontSize->setSuffix(QStringLiteral(" pt"));
    m_fontSize->setAccessibleName(QStringLiteral("Font size"));
    addControl(QStringLiteral("Size"), m_fontSize);

    m_lineHeight = new QSlider(Qt::Horizontal, toolbar);
    m_lineHeight->setRange(100, 250);
    m_lineHeight->setValue(160);
    m_lineHeight->setMinimumWidth(90);
    m_lineHeight->setAccessibleName(QStringLiteral("Line height"));
    m_lineHeight->setToolTip(QStringLiteral("Line height"));
    addControl(QStringLiteral("Line height"), m_lineHeight);

    m_margin = new QSlider(Qt::Horizontal, toolbar);
    m_margin->setRange(0, 160);
    m_margin->setValue(40);
    m_margin->setMinimumWidth(90);
    m_margin->setAccessibleName(QStringLiteral("Reading margin"));
    m_margin->setToolTip(QStringLiteral("Reading margin"));
    addControl(QStringLiteral("Margin"), m_margin);

    m_themeCombo = new QComboBox(toolbar);
    m_themeCombo->setAccessibleName(QStringLiteral("Reading theme"));
    m_themeCombo->addItem(QStringLiteral("Light"), QStringLiteral("light"));
    m_themeCombo->addItem(QStringLiteral("Dark"), QStringLiteral("dark"));
    m_themeCombo->addItem(QStringLiteral("High contrast"), QStringLiteral("highContrast"));
    m_themeCombo->addItem(QStringLiteral("Muted gray"), QStringLiteral("mutedGray"));
    addControl(QStringLiteral("Theme"), m_themeCombo);

    m_tocCombo = new QComboBox(toolbar);
    m_tocCombo->setAccessibleName(QStringLiteral("Table of contents"));
    m_tocCombo->setAccessibleDescription(QStringLiteral(
        "Headings in the document. Choosing one scrolls the reading view to it."));
    m_tocCombo->setToolTip(QStringLiteral("Jump to a heading (Ctrl+Shift+T)"));
    m_tocCombo->setMinimumContentsLength(20);
    m_tocCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_tocCombo->setPlaceholderText(QStringLiteral("Contents"));
    m_tocCombo->setEnabled(false);
    addControl(QStringLiteral("Contents"), m_tocCombo);
    connect(m_tocCombo, qOverload<int>(&QComboBox::activated), this,
            &ReaderPage::goToHeading);

    toolbarLayout->addStretch(1);

    m_speech = new SpeechController(createPlatformSpeechProvider(), this);

    m_voiceCombo = new QComboBox(toolbar);
    m_voiceCombo->setAccessibleName(QStringLiteral("Speech voice"));
    m_voiceCombo->setAccessibleDescription(QStringLiteral(
        "Locally installed voices. Voices are never downloaded."));
    m_voiceCombo->setMinimumContentsLength(16);
    m_voiceCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    addControl(QStringLiteral("Voice"), m_voiceCombo);

    m_speechRate = new QDoubleSpinBox(toolbar);
    m_speechRate->setRange(0.5, 2.0);
    m_speechRate->setSingleStep(0.1);
    m_speechRate->setDecimals(1);
    m_speechRate->setValue(1.0);
    m_speechRate->setSuffix(QStringLiteral("x"));
    m_speechRate->setAccessibleName(QStringLiteral("Speech rate"));
    m_speechRate->setToolTip(QStringLiteral("Speaking speed, from 0.5x to 2.0x"));
    addControl(QStringLiteral("Rate"), m_speechRate);

    m_speakButton = new QToolButton(toolbar);
    m_speakButton->setText(QStringLiteral("Speak"));
    m_speakButton->setToolTip(QStringLiteral("Read the document aloud using a local voice"));
    m_speakButton->setAccessibleName(QStringLiteral("Read document aloud"));
    m_speechStopButton = new QToolButton(toolbar);
    m_speechStopButton->setText(QStringLiteral("Stop"));
    m_speechStopButton->setAccessibleName(QStringLiteral("Stop reading aloud"));
    m_speechStopButton->setEnabled(false);
    m_speechPreviousButton = new QToolButton(toolbar);
    m_speechPreviousButton->setText(QStringLiteral("Previous sentence"));
    m_speechPreviousButton->setToolTip(QStringLiteral("Go back one sentence"));
    m_speechPreviousButton->setAccessibleName(QStringLiteral("Previous sentence"));
    m_speechNextButton = new QToolButton(toolbar);
    m_speechNextButton->setText(QStringLiteral("Next sentence"));
    m_speechNextButton->setToolTip(QStringLiteral("Skip to the next sentence"));
    m_speechNextButton->setAccessibleName(QStringLiteral("Next sentence"));
    toolbarLayout->addWidget(m_speakButton);
    toolbarLayout->addWidget(m_speechStopButton);
    toolbarLayout->addWidget(m_speechPreviousButton);
    toolbarLayout->addWidget(m_speechNextButton);

    populateSpeechVoices();

    connect(m_voiceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        m_speech->setVoice(m_voiceCombo->currentData().toString());
        saveSettings();
    });
    connect(m_speechRate, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        m_speech->setRate(value);
        saveSettings();
    });
    connect(m_speakButton, &QToolButton::clicked, this, [this]() {
        switch (m_speech->state()) {
        case SpeechController::State::Idle:
            m_speech->speak();
            break;
        case SpeechController::State::Speaking:
            m_speech->pause();
            break;
        case SpeechController::State::Paused:
            m_speech->resume();
            break;
        }
    });
    connect(m_speechStopButton, &QToolButton::clicked, m_speech, &SpeechController::stop);
    connect(m_speechPreviousButton, &QToolButton::clicked, this,
            [this]() { stepSpeechChunk(false); });
    connect(m_speechNextButton, &QToolButton::clicked, this,
            [this]() { stepSpeechChunk(true); });
    connect(m_speech, &SpeechController::stateChanged, this,
            [this](SpeechController::State state) {
                updateSpeechButtons();
                if (state == SpeechController::State::Idle) {
                    clearSpeechHighlight();
                }
            });
    connect(m_speech, &SpeechController::chunkStarted, this,
            &ReaderPage::highlightSpeechChunk);
    connect(m_speech, &SpeechController::speechUnavailable, this, [this](const QString &message) {
        m_speakButton->setEnabled(false);
        m_speakButton->setToolTip(message);
    });
    if (!m_speech->available()) {
        const QString reason =
            QStringLiteral("No local text-to-speech voice is available on this platform.");
        for (QWidget *control : {static_cast<QWidget *>(m_voiceCombo),
                 static_cast<QWidget *>(m_speechRate),
                 static_cast<QWidget *>(m_speakButton),
                 static_cast<QWidget *>(m_speechPreviousButton),
                 static_cast<QWidget *>(m_speechNextButton)}) {
            control->setEnabled(false);
            control->setToolTip(reason);
        }
    }

    m_positionLabel = new QLabel(toolbar);
    m_positionLabel->setObjectName(QStringLiteral("subtle"));
    m_positionLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_positionLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    toolbarLayout->addWidget(m_positionLabel);

    auto *readingRow = new QWidget(this);
    auto *readingLayout = new QHBoxLayout(readingRow);
    readingLayout->setContentsMargins(0, 0, 0, 0);
    readingLayout->setSpacing(8);

    const auto addReadingControl = [readingRow, readingLayout](const QString &text,
                                                               QWidget *control) {
        auto *label = new QLabel(text, readingRow);
        label->setBuddy(control);
        readingLayout->addWidget(label);
        readingLayout->addWidget(control);
    };

    m_textWidth = new QSlider(Qt::Horizontal, readingRow);
    m_textWidth->setRange(320, 1600);
    m_textWidth->setSingleStep(20);
    m_textWidth->setPageStep(100);
    m_textWidth->setValue(900);
    m_textWidth->setMinimumWidth(90);
    m_textWidth->setAccessibleName(QStringLiteral("Text column width"));
    m_textWidth->setToolTip(QStringLiteral("Width of the reading column in pixels"));
    addReadingControl(QStringLiteral("Text width"), m_textWidth);

    m_paragraphSpacing = new QSlider(Qt::Horizontal, readingRow);
    m_paragraphSpacing->setRange(0, 200);
    m_paragraphSpacing->setValue(65);
    m_paragraphSpacing->setMinimumWidth(90);
    m_paragraphSpacing->setAccessibleName(QStringLiteral("Paragraph spacing"));
    m_paragraphSpacing->setToolTip(QStringLiteral("Space between paragraphs"));
    addReadingControl(QStringLiteral("Paragraph"), m_paragraphSpacing);

    m_contrastLabel = new QLabel(readingRow);
    m_contrastLabel->setObjectName(QStringLiteral("subtle"));
    m_contrastLabel->setAccessibleName(QStringLiteral("Text contrast ratio"));
    m_contrastLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    readingLayout->addWidget(m_contrastLabel);

    readingLayout->addStretch(1);

    m_focusButton = new QToolButton(readingRow);
    m_focusButton->setText(QStringLiteral("Focus"));
    m_focusButton->setCheckable(true);
    m_focusButton->setToolTip(
        QStringLiteral("Focused reading hides the toolbar and sidebar (Ctrl+Shift+F)"));
    m_focusButton->setAccessibleName(QStringLiteral("Focused reading mode"));
    m_focusButton->setAccessibleDescription(
        QStringLiteral("Hides the toolbar and bookmark sidebar so only the text remains. "
                       "Press Escape or Ctrl+Shift+F to leave."));
    readingLayout->addWidget(m_focusButton);

    m_rulerButton = new QToolButton(readingRow);
    m_rulerButton->setText(QStringLiteral("Ruler"));
    m_rulerButton->setCheckable(true);
    m_rulerButton->setToolTip(
        QStringLiteral("Show a horizontal reading guide that follows the mouse (Ctrl+Shift+R)"));
    m_rulerButton->setAccessibleName(QStringLiteral("Reading ruler"));
    m_rulerButton->setAccessibleDescription(
        QStringLiteral("A horizontal guide that follows the mouse pointer over the text."));
    readingLayout->addWidget(m_rulerButton);

    m_fullScreenButton = new QToolButton(readingRow);
    m_fullScreenButton->setText(QStringLiteral("Full screen"));
    m_fullScreenButton->setToolTip(QStringLiteral("Toggle full-screen reading (F11)"));
    m_fullScreenButton->setAccessibleName(QStringLiteral("Toggle full-screen reading"));
    readingLayout->addWidget(m_fullScreenButton);

    m_printButton = new QToolButton(readingRow);
    m_printButton->setText(QStringLiteral("Print"));
    m_printButton->setToolTip(QStringLiteral("Print the reading view (Ctrl+Shift+P)"));
    m_printButton->setAccessibleName(QStringLiteral("Print the reading view"));
    readingLayout->addWidget(m_printButton);

    m_toolbar = new QWidget(this);
    auto *toolbarStack = new QVBoxLayout(m_toolbar);
    toolbarStack->setContentsMargins(0, 0, 0, 0);
    toolbarStack->setSpacing(4);
    toolbarStack->addWidget(toolbar);
    toolbarStack->addWidget(readingRow);

    m_textView = new QTextBrowser(this);
    m_textView->setObjectName(QStringLiteral("readerView"));
    m_textView->setFrameShape(QFrame::NoFrame);
    m_textView->setOpenLinks(false);
    m_textView->setOpenExternalLinks(false);
    m_textView->setFocusPolicy(Qt::StrongFocus);
    m_textView->setAccessibleName(QStringLiteral("Document reading view"));
    m_textView->setAccessibleDescription(QStringLiteral(
        "Reflowable document text. Use the arrow keys, Page Up, and Page Down to read."));
    m_textView->setPlaceholderText(QStringLiteral("Open a document to start reading."));

    m_positionTimer = new QTimer(this);
    m_positionTimer->setSingleShot(true);
    m_positionTimer->setInterval(400);
    connect(m_positionTimer, &QTimer::timeout, this, &ReaderPage::flushReadingPosition);

    m_textContainer = new QWidget(this);
    auto *textLayout = new QHBoxLayout(m_textContainer);
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(0);
    textLayout->addStretch(1);
    textLayout->addWidget(m_textView);
    textLayout->addStretch(1);

    m_readingRuler = new ReadingRulerOverlay(m_textView->viewport());
    m_textView->viewport()->installEventFilter(this);
    m_textView->viewport()->setMouseTracking(true);

    m_bookmarkPanel = buildBookmarkSidebar();
    m_searchBar = buildSearchBar();

    auto *readingArea = new QSplitter(Qt::Horizontal, this);
    readingArea->setObjectName(QStringLiteral("readerArea"));
    readingArea->setChildrenCollapsible(false);
    readingArea->addWidget(m_textContainer);
    readingArea->addWidget(m_bookmarkPanel);
    readingArea->setStretchFactor(0, 1);
    readingArea->setStretchFactor(1, 0);
    readingArea->setSizes({900, 240});

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("readerProgress"));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setMaximumHeight(16);
    m_progress->setAccessibleName(QStringLiteral("Reading progress"));
    m_progress->setAccessibleDescription(
        QStringLiteral("How far through the document you have read."));

    m_exitFullScreenButton = new QToolButton(this);
    m_exitFullScreenButton->setText(QStringLiteral("Exit full screen"));
    m_exitFullScreenButton->setToolTip(QStringLiteral("Leave full-screen reading (F11 or Esc)"));
    m_exitFullScreenButton->setAccessibleName(QStringLiteral("Exit full-screen reading"));
    m_exitFullScreenButton->hide();

    layout->addWidget(m_toolbar);
    layout->addWidget(m_searchBar);
    layout->addWidget(readingArea, 1);
    layout->addWidget(m_progress);

    auto *findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, &ReaderPage::showSearchBar);

    auto *focusShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")), this);
    focusShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(focusShortcut, &QShortcut::activated, this, &ReaderPage::toggleFocusMode);

    auto *rulerShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")), this);
    rulerShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(rulerShortcut, &QShortcut::activated, this, [this]() {
        setReadingRulerEnabled(!m_rulerEnabled);
        saveSettings();
    });

    auto *fullScreenShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    fullScreenShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(fullScreenShortcut, &QShortcut::activated, this, &ReaderPage::toggleFullScreen);

    auto *printShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+P")), this);
    printShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(printShortcut, &QShortcut::activated, this, &ReaderPage::printDocument);

    auto *tocShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+T")), this);
    tocShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(tocShortcut, &QShortcut::activated, this, [this]() {
        if (m_tocCombo != nullptr && m_tocCombo->isEnabled()) {
            m_tocCombo->setFocus();
            m_tocCombo->showPopup();
        }
    });

    auto *escapeShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), m_textView);
    escapeShortcut->setContext(Qt::WidgetShortcut);
    connect(escapeShortcut, &QShortcut::activated, this, [this]() {
        if (m_searchBar != nullptr && m_searchBar->isVisible()) {
            closeSearch();
        } else if (window() != nullptr && window()->isFullScreen()) {
            toggleFullScreen();
        } else if (m_focusMode) {
            setFocusMode(false);
            saveSettings();
        }
    });

    QWidget::setTabOrder(m_fontCombo, m_fontSize);
    QWidget::setTabOrder(m_fontSize, m_lineHeight);
    QWidget::setTabOrder(m_lineHeight, m_margin);
    QWidget::setTabOrder(m_margin, m_textWidth);
    QWidget::setTabOrder(m_textWidth, m_paragraphSpacing);
    QWidget::setTabOrder(m_paragraphSpacing, m_themeCombo);
    QWidget::setTabOrder(m_themeCombo, m_tocCombo);
    QWidget::setTabOrder(m_tocCombo, m_searchEdit);
    QWidget::setTabOrder(m_searchEdit, m_searchCaseCheck);
    QWidget::setTabOrder(m_searchCaseCheck, m_searchWholeWordCheck);
    QWidget::setTabOrder(m_searchWholeWordCheck, m_searchRegexCheck);
    QWidget::setTabOrder(m_searchRegexCheck, m_searchPreviousButton);
    QWidget::setTabOrder(m_searchPreviousButton, m_searchNextButton);
    QWidget::setTabOrder(m_searchNextButton, m_searchCloseButton);
    QWidget::setTabOrder(m_searchCloseButton, m_textView);
    QWidget::setTabOrder(m_textView, m_bookmarkList);
    QWidget::setTabOrder(m_bookmarkList, m_addBookmarkButton);
    QWidget::setTabOrder(m_addBookmarkButton, m_renameBookmarkButton);
    QWidget::setTabOrder(m_renameBookmarkButton, m_removeBookmarkButton);
    QWidget::setTabOrder(m_removeBookmarkButton, m_noteButton);
    QWidget::setTabOrder(m_noteButton, m_copyButton);
    QWidget::setTabOrder(m_copyButton, m_voiceCombo);
    QWidget::setTabOrder(m_voiceCombo, m_speechRate);
    QWidget::setTabOrder(m_speechRate, m_speakButton);
    QWidget::setTabOrder(m_speakButton, m_speechStopButton);
    QWidget::setTabOrder(m_speechStopButton, m_speechPreviousButton);
    QWidget::setTabOrder(m_speechPreviousButton, m_speechNextButton);
    QWidget::setTabOrder(m_speechNextButton, m_focusButton);
    QWidget::setTabOrder(m_focusButton, m_rulerButton);
    QWidget::setTabOrder(m_rulerButton, m_fullScreenButton);
    QWidget::setTabOrder(m_fullScreenButton, m_printButton);

    const auto connectChange = [this](auto sender, auto signal) {
        connect(sender, signal, this, [this] {
            applyTypography();
            saveSettings();
        });
    };
    connectChange(m_fontCombo, qOverload<int>(&QComboBox::currentIndexChanged));
    connectChange(m_fontSize, qOverload<int>(&QSpinBox::valueChanged));
    connectChange(m_themeCombo, qOverload<int>(&QComboBox::currentIndexChanged));
    connect(m_themeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { updateContrastLabel(); });

    connect(m_lineHeight, &QSlider::valueChanged, this, [this](int value) {
        applyLineHeight(m_textView->document(), value);
        saveSettings();
    });
    connect(m_margin, &QSlider::valueChanged, this, [this](int value) {
        m_textView->document()->setDocumentMargin(value);
        saveSettings();
    });
    connect(m_textWidth, &QSlider::valueChanged, this, [this](int) {
        updateTextColumn();
        saveSettings();
    });
    connect(m_paragraphSpacing, &QSlider::valueChanged, this, [this](int) {
        applyTypography();
        saveSettings();
    });

    connect(m_focusButton, &QToolButton::toggled, this, [this](bool checked) {
        setFocusMode(checked);
        saveSettings();
    });
    connect(m_rulerButton, &QToolButton::toggled, this, [this](bool checked) {
        setReadingRulerEnabled(checked);
        saveSettings();
    });
    connect(m_fullScreenButton, &QToolButton::clicked, this, &ReaderPage::toggleFullScreen);
    connect(m_exitFullScreenButton, &QToolButton::clicked, this, &ReaderPage::toggleFullScreen);
    connect(m_printButton, &QToolButton::clicked, this, &ReaderPage::printDocument);

    connect(m_textView->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
        updatePositionLabel(m_positionLabel, m_progress, m_document, m_textView);
        scheduleReadingPositionSave();
    });
    connect(m_textView->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) {
        updatePositionLabel(m_positionLabel, m_progress, m_document, m_textView);
    });
    connect(m_textView, &QTextBrowser::selectionChanged, this, &ReaderPage::updateBookmarkActions);
    connect(m_textView, &QTextBrowser::cursorPositionChanged, this, [this]() {
        updateBookmarkActions();
        if (m_focusMode) {
            applyReaderHighlights();
        }
    });
}

QWidget *ReaderPage::buildBookmarkSidebar()
{
    auto *panel = new QWidget(this);
    panel->setObjectName(QStringLiteral("readerBookmarks"));
    panel->setMinimumWidth(190);
    panel->setMaximumWidth(340);

    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(8, 0, 0, 0);
    layout->setSpacing(6);

    auto *title = new QLabel(QStringLiteral("Bookmarks"), panel);
    title->setObjectName(QStringLiteral("sectionTitle"));
    layout->addWidget(title);

    m_bookmarkList = new QListWidget(panel);
    m_bookmarkList->setObjectName(QStringLiteral("readerBookmarkList"));
    m_bookmarkList->setAccessibleName(QStringLiteral("Document bookmarks and reader notes"));
    m_bookmarkList->setAccessibleDescription(QStringLiteral(
        "Bookmarks and reader notes for this document. Press Enter or double-click an entry "
        "to return to its reading position."));
    m_bookmarkList->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(m_bookmarkList, 1);

    m_bookmarkHint = new QLabel(
        QStringLiteral("Reader notes are saved as bookmarks in the application database. "
                       "They are not written into the document."),
        panel);
    m_bookmarkHint->setObjectName(QStringLiteral("subtle"));
    m_bookmarkHint->setWordWrap(true);
    layout->addWidget(m_bookmarkHint);

    auto *actions = new QWidget(panel);
    auto *actionsLayout = new QGridLayout(actions);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(4);

    const auto makeButton = [actions](const QString &text, const QString &accessibleName) {
        auto *button = new QToolButton(actions);
        button->setText(text);
        button->setAccessibleName(accessibleName);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        return button;
    };

    m_addBookmarkButton = makeButton(QStringLiteral("Add"), QStringLiteral("Add bookmark at the current position"));
    m_addBookmarkButton->setObjectName(QStringLiteral("readerAddBookmark"));
    m_renameBookmarkButton = makeButton(QStringLiteral("Rename"), QStringLiteral("Rename the selected bookmark"));
    m_renameBookmarkButton->setObjectName(QStringLiteral("readerRenameBookmark"));
    m_removeBookmarkButton = makeButton(QStringLiteral("Remove"), QStringLiteral("Remove the selected bookmark"));
    m_removeBookmarkButton->setObjectName(QStringLiteral("readerRemoveBookmark"));
    m_noteButton = makeButton(QStringLiteral("Add note"), QStringLiteral("Add a reader note at the current position"));
    m_noteButton->setObjectName(QStringLiteral("readerAddNote"));
    m_copyButton = makeButton(QStringLiteral("Copy selection"), QStringLiteral("Copy the selected text"));
    m_copyButton->setObjectName(QStringLiteral("readerCopyButton"));

    actionsLayout->addWidget(m_addBookmarkButton, 0, 0);
    actionsLayout->addWidget(m_renameBookmarkButton, 0, 1);
    actionsLayout->addWidget(m_removeBookmarkButton, 1, 0);
    actionsLayout->addWidget(m_noteButton, 1, 1);
    actionsLayout->addWidget(m_copyButton, 2, 0, 1, 2);
    layout->addWidget(actions);

    connect(m_addBookmarkButton, &QToolButton::clicked, this, &ReaderPage::addBookmark);
    connect(m_renameBookmarkButton, &QToolButton::clicked, this, &ReaderPage::renameBookmark);
    connect(m_removeBookmarkButton, &QToolButton::clicked, this, &ReaderPage::removeBookmark);
    connect(m_noteButton, &QToolButton::clicked, this, &ReaderPage::addReaderNote);
    connect(m_copyButton, &QToolButton::clicked, this, &ReaderPage::copySelection);
    connect(m_bookmarkList, &QListWidget::itemActivated, this, &ReaderPage::activateBookmark);
    connect(m_bookmarkList, &QListWidget::itemDoubleClicked, this, &ReaderPage::activateBookmark);
    connect(m_bookmarkList, &QListWidget::itemSelectionChanged, this,
            &ReaderPage::updateBookmarkActions);

    return panel;
}

QWidget *ReaderPage::buildSearchBar()
{
    auto *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("readerSearchBar"));

    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto *findLabel = new QLabel(QStringLiteral("Find"), bar);
    m_searchEdit = new QLineEdit(bar);
    m_searchEdit->setAccessibleName(QStringLiteral("Search text"));
    m_searchEdit->setPlaceholderText(QStringLiteral("Find in document"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setMinimumWidth(180);
    findLabel->setBuddy(m_searchEdit);
    layout->addWidget(findLabel);
    layout->addWidget(m_searchEdit, 1);

    m_searchCountLabel = new QLabel(bar);
    m_searchCountLabel->setObjectName(QStringLiteral("subtle"));
    m_searchCountLabel->setAccessibleName(QStringLiteral("Search results"));
    m_searchCountLabel->setMinimumWidth(110);
    layout->addWidget(m_searchCountLabel);

    m_searchCaseCheck = new QCheckBox(QStringLiteral("Match case"), bar);
    m_searchCaseCheck->setAccessibleName(QStringLiteral("Match case"));
    m_searchWholeWordCheck = new QCheckBox(QStringLiteral("Whole word"), bar);
    m_searchWholeWordCheck->setAccessibleName(QStringLiteral("Whole word"));
    m_searchRegexCheck = new QCheckBox(QStringLiteral("Regex"), bar);
    m_searchRegexCheck->setAccessibleName(QStringLiteral("Regular expression"));
    layout->addWidget(m_searchCaseCheck);
    layout->addWidget(m_searchWholeWordCheck);
    layout->addWidget(m_searchRegexCheck);

    m_searchPreviousButton = new QToolButton(bar);
    m_searchPreviousButton->setText(QStringLiteral("Previous"));
    m_searchPreviousButton->setToolTip(QStringLiteral("Previous match"));
    m_searchPreviousButton->setAccessibleName(QStringLiteral("Previous match"));
    m_searchNextButton = new QToolButton(bar);
    m_searchNextButton->setText(QStringLiteral("Next"));
    m_searchNextButton->setToolTip(QStringLiteral("Next match"));
    m_searchNextButton->setAccessibleName(QStringLiteral("Next match"));
    m_searchCloseButton = new QToolButton(bar);
    m_searchCloseButton->setText(QStringLiteral("Close"));
    m_searchCloseButton->setToolTip(QStringLiteral("Close search"));
    m_searchCloseButton->setAccessibleName(QStringLiteral("Close search"));
    layout->addWidget(m_searchPreviousButton);
    layout->addWidget(m_searchNextButton);
    layout->addWidget(m_searchCloseButton);

    m_searchTimer = new QTimer(bar);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(150);
    connect(m_searchTimer, &QTimer::timeout, this, &ReaderPage::runSearch);

    connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() { m_searchTimer->start(); });
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &ReaderPage::nextSearchMatch);
    connect(m_searchCaseCheck, &QCheckBox::toggled, this, [this]() { runSearch(); });
    connect(m_searchWholeWordCheck, &QCheckBox::toggled, this, [this]() { runSearch(); });
    connect(m_searchRegexCheck, &QCheckBox::toggled, this, [this]() { runSearch(); });
    connect(m_searchPreviousButton, &QToolButton::clicked, this,
            &ReaderPage::previousSearchMatch);
    connect(m_searchNextButton, &QToolButton::clicked, this, &ReaderPage::nextSearchMatch);
    connect(m_searchCloseButton, &QToolButton::clicked, this, &ReaderPage::closeSearch);

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), bar);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &ReaderPage::closeSearch);

    bar->hide();
    return bar;
}

void ReaderPage::showSearchBar()
{
    if (m_searchBar == nullptr || m_searchEdit == nullptr) {
        return;
    }
    m_searchBar->show();
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
    if (!m_searchEdit->text().isEmpty()) {
        runSearch();
    }
}

void ReaderPage::closeSearch()
{
    if (m_searchTimer != nullptr) {
        m_searchTimer->stop();
    }
    if (m_searchBar != nullptr) {
        m_searchBar->hide();
    }
    m_search.clear();
    applyReaderHighlights();
    if (m_textView != nullptr) {
        m_textView->setFocus();
    }
}

void ReaderPage::runSearch()
{
    if (m_searchEdit == nullptr || m_textView == nullptr) {
        return;
    }
    SearchOptions options;
    options.caseSensitive = m_searchCaseCheck != nullptr && m_searchCaseCheck->isChecked();
    options.wholeWord = m_searchWholeWordCheck != nullptr && m_searchWholeWordCheck->isChecked();
    options.regularExpression = m_searchRegexCheck != nullptr && m_searchRegexCheck->isChecked();
    m_search.search(m_textView->toPlainText(), m_searchEdit->text(), options);
    if (m_search.hasMatches()) {
        gotoSearchMatch(m_search.current());
    } else {
        updateSearchResults();
        applyReaderHighlights();
    }
}

void ReaderPage::updateSearchResults()
{
    if (m_searchCountLabel == nullptr) {
        return;
    }
    if (!m_search.ok()) {
        m_searchCountLabel->setText(m_search.errorString());
        return;
    }
    if (m_searchEdit == nullptr || m_searchEdit->text().isEmpty()) {
        m_searchCountLabel->clear();
        return;
    }
    if (!m_search.hasMatches()) {
        m_searchCountLabel->setText(QStringLiteral("No matches"));
        return;
    }
    m_searchCountLabel->setText(
        QStringLiteral("%1 of %2").arg(m_search.current() + 1).arg(m_search.count()));
}

void ReaderPage::gotoSearchMatch(int index)
{
    if (m_textView == nullptr) {
        return;
    }
    m_search.setCurrent(index);
    const SearchMatch *match = m_search.currentMatch();
    if (match == nullptr) {
        updateSearchResults();
        applyReaderHighlights();
        return;
    }
    QTextCursor cursor(m_textView->document());
    cursor.setPosition(match->position);
    cursor.setPosition(match->end(), QTextCursor::KeepAnchor);
    m_textView->setTextCursor(cursor);
    m_textView->ensureCursorVisible();
    updateSearchResults();
    applyReaderHighlights();
}

void ReaderPage::nextSearchMatch()
{
    if (!m_search.hasMatches()) {
        return;
    }
    gotoSearchMatch(m_search.next());
}

void ReaderPage::previousSearchMatch()
{
    if (!m_search.hasMatches()) {
        return;
    }
    gotoSearchMatch(m_search.previous());
}

void ReaderPage::applyReaderHighlights()
{
    if (m_textView == nullptr) {
        return;
    }
    QList<QTextEdit::ExtraSelection> selections;
    if (m_focusMode) {
        const QTextBlock block = m_textView->textCursor().block();
        if (block.isValid()) {
            QTextCursor paragraph(block);
            paragraph.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            QTextEdit::ExtraSelection focus;
            focus.cursor = paragraph;
            QColor band = themeColors(currentThemeId(m_themeCombo)).link;
            band.setAlpha(40);
            focus.format.setBackground(band);
            selections.append(focus);
        }
    }
    const QColor currentColor(0xFF, 0xA5, 0x00);
    const QColor matchColor(0xFF, 0xEB, 0x82);
    for (int index = 0; index < m_search.count(); ++index) {
        const SearchMatch &match = m_search.matches().at(index);
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(m_textView->document());
        selection.cursor.setPosition(match.position);
        selection.cursor.setPosition(match.end(), QTextCursor::KeepAnchor);
        selection.format.setBackground(index == m_search.current() ? currentColor : matchColor);
        selection.format.setForeground(QColor(0x11, 0x11, 0x11));
        selections.append(selection);
    }
    if (m_speechHighlight.hasSelection()) {
        const ThemeColors colors = themeColors(currentThemeId(m_themeCombo));
        QColor band = colors.link;
        band.setAlpha(70);
        QTextEdit::ExtraSelection selection;
        selection.cursor = m_speechHighlight;
        selection.format.setBackground(band);
        selection.format.setForeground(colors.foreground);
        selections.append(selection);
    }
    m_textView->setExtraSelections(selections);
}

void ReaderPage::highlightSpeechChunk(int index, const QString &text)
{
    if (m_textView == nullptr || text.isEmpty()) {
        return;
    }
    QTextDocument *document = m_textView->document();
    int from = 0;
    if (index == m_speechChunkIndex) {
        from = m_speechChunkStart;
    } else if (index > m_speechChunkIndex) {
        from = m_speechSearchFrom;
    }
    QTextCursor cursor = document->find(text, from);
    if (cursor.isNull() && from > 0) {
        cursor = document->find(text);
    }
    if (cursor.isNull()) {
        m_speechHighlight = QTextCursor();
        applyReaderHighlights();
        return;
    }
    m_speechChunkIndex = index;
    m_speechChunkStart = cursor.selectionStart();
    m_speechSearchFrom = cursor.selectionEnd();
    m_speechHighlight = cursor;
    m_textView->setTextCursor(cursor);
    m_textView->ensureCursorVisible();
    applyReaderHighlights();
}

void ReaderPage::clearSpeechHighlight()
{
    const QTextCursor speech = m_speechHighlight;
    m_speechHighlight = QTextCursor();
    m_speechChunkIndex = -1;
    m_speechChunkStart = 0;
    m_speechSearchFrom = 0;
    if (m_textView != nullptr && speech.hasSelection()) {
        QTextCursor cursor = m_textView->textCursor();
        if (cursor.hasSelection() && cursor.selectionStart() == speech.selectionStart()
            && cursor.selectionEnd() == speech.selectionEnd()) {
            cursor.clearSelection();
            m_textView->setTextCursor(cursor);
        }
    }
    applyReaderHighlights();
}

void ReaderPage::populateSpeechVoices()
{
    if (m_voiceCombo == nullptr || m_speech == nullptr) {
        return;
    }
    const QSignalBlocker blocker(m_voiceCombo);
    m_voiceCombo->clear();
    for (const SpeechVoice &voice : m_speech->voices()) {
        const QString label = voice.language.isEmpty()
            ? voice.name
            : QStringLiteral("%1 (%2)").arg(voice.name, voice.language);
        m_voiceCombo->addItem(label, voice.id);
    }
    const int current = m_voiceCombo->findData(m_speech->voice());
    if (current >= 0) {
        m_voiceCombo->setCurrentIndex(current);
    }
    m_voiceCombo->setEnabled(m_speech->available() && m_voiceCombo->count() > 0);
    if (m_speech->available() && m_voiceCombo->count() == 0) {
        m_voiceCombo->setToolTip(QStringLiteral("No local voices are installed."));
    }
}

void ReaderPage::stepSpeechChunk(bool forward)
{
    if (m_speech == nullptr) {
        return;
    }
    if (forward) {
        m_speech->next();
    } else {
        m_speech->previous();
    }
    if (m_speech->state() == SpeechController::State::Idle) {
        const int index = m_speech->currentChunk();
        if (index >= 0 && index < m_speech->chunks().size()) {
            highlightSpeechChunk(index, m_speech->chunks().at(index));
        }
    }
}

void ReaderPage::updateSpeechButtons()
{
    if (m_speech == nullptr || m_speakButton == nullptr || m_speechStopButton == nullptr) {
        return;
    }
    const bool hasChunks = m_speech->available() && !m_speech->chunks().isEmpty();
    if (m_speechPreviousButton != nullptr) {
        m_speechPreviousButton->setEnabled(hasChunks);
    }
    if (m_speechNextButton != nullptr) {
        m_speechNextButton->setEnabled(hasChunks);
    }
    switch (m_speech->state()) {
    case SpeechController::State::Idle:
        m_speakButton->setText(QStringLiteral("Speak"));
        m_speakButton->setEnabled(m_speech->available() && !m_speech->chunks().isEmpty());
        break;
    case SpeechController::State::Speaking:
        m_speakButton->setText(QStringLiteral("Pause"));
        m_speakButton->setEnabled(true);
        break;
    case SpeechController::State::Paused:
        m_speakButton->setText(QStringLiteral("Resume"));
        m_speakButton->setEnabled(true);
        break;
    }
    m_speechStopButton->setEnabled(m_speech->state() != SpeechController::State::Idle);
}

void ReaderPage::reloadPreferences()
{
    loadSettings();
    applyTypography();
}

void ReaderPage::setDocument(const Document &document)
{
    flushReadingPosition();
    m_document = document;
    m_search.clear();
    m_speechHighlight = QTextCursor();
    m_speechChunkIndex = -1;
    m_speechChunkStart = 0;
    m_speechSearchFrom = 0;
    refreshBookmarks();
    if (document.pages.isEmpty()) {
        m_textView->clear();
        m_positionLabel->clear();
        if (m_progress != nullptr) {
            m_progress->setValue(0);
        }
        applyReaderHighlights();
        return;
    }

    int pageIndex = 0;
    QString location;
    if (m_bookmarks != nullptr && !document.sourcePath.isEmpty()) {
        if (const auto saved = m_bookmarks->readingPosition(document.sourcePath)) {
            pageIndex = saved->first;
            location = saved->second;
        }
    }

    m_textView->setHtml(readerDocumentHtml(document));
    m_textView->document()->setDocumentMargin(m_margin->value());
    applyLineHeight(m_textView->document(), m_lineHeight->value());
    rebuildTableOfContents();
    restoreReadingPosition(pageIndex, location);
    if (m_speech != nullptr) {
        m_speech->setText(m_textView->toPlainText());
        updateSpeechButtons();
    }
    if (m_searchBar != nullptr && m_searchBar->isVisible() && m_searchEdit != nullptr
        && !m_searchEdit->text().isEmpty()) {
        runSearch();
    }
}

void ReaderPage::clearDocument()
{
    flushReadingPosition();
    m_document = {};
    m_search.clear();
    m_speechHighlight = QTextCursor();
    m_speechChunkIndex = -1;
    m_speechChunkStart = 0;
    m_speechSearchFrom = 0;
    if (m_speech != nullptr) {
        m_speech->stop();
        m_speech->setText(QString());
        updateSpeechButtons();
    }
    m_textView->clear();
    rebuildTableOfContents();
    m_positionLabel->clear();
    if (m_progress != nullptr) {
        m_progress->setValue(0);
    }
    applyReaderHighlights();
    refreshBookmarks();
}

void ReaderPage::applyTypography()
{
    if (m_textView == nullptr || m_fontCombo == nullptr || m_fontSize == nullptr
        || m_lineHeight == nullptr || m_margin == nullptr || m_themeCombo == nullptr) {
        return;
    }
    const ThemeColors colors = themeColors(currentThemeId(m_themeCombo));
    const QString family = m_fontCombo->currentData().toString();
    const int fontSize = m_fontSize->value();

    QTextDocument *document = m_textView->document();
    document->setDefaultStyleSheet(readerStylesheet(
        family, fontSize, colors,
        m_paragraphSpacing != nullptr ? m_paragraphSpacing->value() : 65));

    QPalette palette = m_textView->palette();
    palette.setColor(QPalette::Base, colors.background);
    palette.setColor(QPalette::Text, colors.foreground);
    m_textView->setPalette(palette);
    applyReaderPalette(m_textContainer, colors);
    applyReaderPalette(m_bookmarkPanel, colors);
    if (m_readingRuler != nullptr) {
        static_cast<ReadingRulerOverlay *>(m_readingRuler)->setBandColor(colors.link);
    }
    updateContrastLabel();

    QFont font(family);
    font.setPointSize(fontSize);
    document->setDefaultFont(font);

    if (!m_document.pages.isEmpty()) {
        const int scroll = m_textView->verticalScrollBar()->value();
        m_textView->setHtml(readerDocumentHtml(m_document));
        rebuildTableOfContents();
        m_textView->verticalScrollBar()->setValue(scroll);
    }
    document->setDocumentMargin(m_margin->value());
    applyLineHeight(document, m_lineHeight->value());
    m_speechHighlight = QTextCursor();
    m_speechChunkIndex = -1;
    m_speechChunkStart = 0;
    m_speechSearchFrom = 0;
    applyReaderHighlights();
    updatePositionLabel(m_positionLabel, m_progress, m_document, m_textView);
}

void ReaderPage::toggleFocusMode()
{
    setFocusMode(!m_focusMode);
    saveSettings();
}

void ReaderPage::setFocusMode(bool enabled)
{
    m_focusMode = enabled;
    if (m_toolbar != nullptr) {
        m_toolbar->setVisible(!enabled);
    }
    if (m_bookmarkPanel != nullptr) {
        m_bookmarkPanel->setVisible(!enabled);
    }
    if (enabled && m_searchBar != nullptr && m_searchBar->isVisible()) {
        closeSearch();
    }
    if (m_focusButton != nullptr) {
        const QSignalBlocker blocker(m_focusButton);
        m_focusButton->setChecked(enabled);
    }
    applyReaderHighlights();
    updateReadingRulerGeometry();
}

void ReaderPage::setReadingRulerEnabled(bool enabled)
{
    m_rulerEnabled = enabled;
    if (m_rulerButton != nullptr) {
        const QSignalBlocker blocker(m_rulerButton);
        m_rulerButton->setChecked(enabled);
    }
    if (m_readingRuler == nullptr) {
        return;
    }
    auto *ruler = static_cast<ReadingRulerOverlay *>(m_readingRuler);
    if (enabled) {
        updateReadingRulerGeometry();
        ruler->show();
        ruler->raise();
    } else {
        ruler->setGuideY(-1);
        ruler->hide();
    }
}

void ReaderPage::toggleFullScreen()
{
    QWidget *topLevel = window();
    if (topLevel == nullptr) {
        return;
    }
    if (topLevel->isFullScreen()) {
        topLevel->showNormal();
    } else {
        topLevel->showFullScreen();
    }
    updateFullScreenAffordance();
}

void ReaderPage::updateFullScreenAffordance()
{
    if (m_exitFullScreenButton == nullptr) {
        return;
    }
    const bool fullScreen = window() != nullptr && window()->isFullScreen();
    m_exitFullScreenButton->setVisible(fullScreen);
    if (fullScreen) {
        m_exitFullScreenButton->adjustSize();
        m_exitFullScreenButton->move(
            qMax(0, width() - m_exitFullScreenButton->width() - 18), 14);
        m_exitFullScreenButton->raise();
    }
}

void ReaderPage::updateTextColumn()
{
    if (m_textView == nullptr || m_textWidth == nullptr) {
        return;
    }
    m_textView->setMaximumWidth(m_textWidth->value());
    updateReadingRulerGeometry();
}

void ReaderPage::updateContrastLabel()
{
    if (m_contrastLabel == nullptr || m_themeCombo == nullptr) {
        return;
    }
    const ThemeColors colors = themeColors(currentThemeId(m_themeCombo));
    const double ratio = contrastRatio(colors.foreground, colors.background);
    QString grade;
    if (ratio >= 7.0) {
        grade = QStringLiteral("AAA");
    } else if (ratio >= 4.5) {
        grade = QStringLiteral("AA");
    } else if (ratio >= 3.0) {
        grade = QStringLiteral("AA large");
    } else {
        grade = QStringLiteral("Low");
    }
    m_contrastLabel->setText(
        QStringLiteral("Contrast %1:1 (%2)").arg(QString::number(ratio, 'f', 1), grade));
}

void ReaderPage::updateReadingRulerGeometry()
{
    if (m_readingRuler == nullptr || m_textView == nullptr) {
        return;
    }
    m_readingRuler->setGeometry(m_textView->viewport()->rect());
    m_readingRuler->raise();
}

void ReaderPage::rebuildTableOfContents()
{
    if (m_tocCombo == nullptr || m_textView == nullptr) {
        return;
    }
    const QSignalBlocker blocker(m_tocCombo);
    m_tocCombo->clear();

    QTextDocument *document = m_textView->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        const int level = block.blockFormat().headingLevel();
        if (level <= 0) {
            continue;
        }
        const QString text = block.text().trimmed();
        if (text.isEmpty()) {
            continue;
        }
        m_tocCombo->addItem(QString(2 * (level - 1), QLatin1Char(' ')) + text,
                            block.position());
    }

    if (m_tocCombo->count() == 0 && !m_document.outline.empty()) {
        // Some EPUBs carry a real outline but mark few headings in the text;
        // fall back to the outline's page targets. Negative data encodes a
        // page index so heading positions stay non-negative.
        const std::function<void(const std::vector<OutlineItem> &, int)> addItems =
            [&](const std::vector<OutlineItem> &items, int depth) {
                for (const OutlineItem &item : items) {
                    if (item.pageIndex >= 0 && !item.title.trimmed().isEmpty()) {
                        m_tocCombo->addItem(QString(2 * depth, QLatin1Char(' '))
                                                + item.title.trimmed(),
                                            -(item.pageIndex + 1));
                    }
                    addItems(item.children, depth + 1);
                }
            };
        addItems(m_document.outline, 0);
    }

    m_tocCombo->setEnabled(m_tocCombo->count() > 0);
    m_tocCombo->setCurrentIndex(-1);
    m_tocCombo->setToolTip(m_tocCombo->count() > 0
        ? QStringLiteral("Jump to a heading (Ctrl+Shift+T)")
        : QStringLiteral("This document has no headings."));
}

void ReaderPage::goToHeading(int index)
{
    if (m_tocCombo == nullptr || m_textView == nullptr || index < 0) {
        return;
    }
    const int value = m_tocCombo->itemData(index).toInt();
    if (value >= 0) {
        const QTextBlock block = m_textView->document()->findBlock(value);
        if (!block.isValid()) {
            return;
        }
        m_textView->setTextCursor(QTextCursor(block));
        const QRectF rect = m_textView->document()->documentLayout()
                                ->blockBoundingRect(block);
        m_textView->verticalScrollBar()->setValue(qMax(0, qRound(rect.top())));
    } else {
        const int pageIndex = -value - 1;
        const int pageCount = static_cast<int>(m_document.pages.size());
        QScrollBar *bar = m_textView->verticalScrollBar();
        const int target = pageCount > 1
            ? bar->maximum() * qBound(0, pageIndex, pageCount - 1) / (pageCount - 1)
            : 0;
        bar->setValue(target);
    }
    m_textView->setFocus();
}

void ReaderPage::printDocument()
{
#ifndef AVERUNIE_HAVE_PRINTSUPPORT
    QMessageBox::information(this, QStringLiteral("Print"),
                             QStringLiteral("Printing is unavailable in this build."));
#else
    if (m_textView == nullptr || m_document.pages.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Print"),
                                 QStringLiteral("Open a document first."));
        return;
    }
    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle(QStringLiteral("Print reading view"));
    // The text pipeline lays out the whole document; page ranges apply to PDF
    // input only, so do not offer a range that would be ignored.
    dialog.setOption(QAbstractPrintDialog::PrintPageRange, false);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    PrintPipeline pipeline;
    const std::unique_ptr<QTextDocument> layout(m_textView->document()->clone());
    const PrintJobOutcome outcome = runPrintJobWithProgress(
        this, QStringLiteral("Printing"),
        [&printer, &pipeline, &layout](std::stop_token token) {
            return pipeline.printText(*layout, printer, token);
        });
    if (!outcome.result) {
        if (outcome.cancelled) {
            QMessageBox::information(this, QStringLiteral("Print"),
                                     QStringLiteral("The print job was cancelled."));
        } else {
            QMessageBox::critical(
                this, QStringLiteral("Printing failed"),
                outcome.result.error().message
                    + (outcome.result.error().detail.isEmpty()
                           ? QString()
                           : QStringLiteral("\n\n") + outcome.result.error().detail));
        }
    }
#endif
}

void ReaderPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateFullScreenAffordance();
    updateReadingRulerGeometry();
}

bool ReaderPage::eventFilter(QObject *watched, QEvent *event)
{
    if (m_textView != nullptr && watched == m_textView->viewport()) {
        switch (event->type()) {
        case QEvent::Resize:
            updateReadingRulerGeometry();
            break;
        case QEvent::MouseMove:
            if (m_rulerEnabled && m_readingRuler != nullptr) {
                const auto *mouse = static_cast<QMouseEvent *>(event);
                static_cast<ReadingRulerOverlay *>(m_readingRuler)
                    ->setGuideY(mouse->position().toPoint().y());
            }
            break;
        case QEvent::Leave:
            if (m_rulerEnabled && m_readingRuler != nullptr) {
                static_cast<ReadingRulerOverlay *>(m_readingRuler)->setGuideY(-1);
            }
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ReaderPage::loadSettings()
{
    if (m_speech != nullptr && m_voiceCombo != nullptr && m_speechRate != nullptr) {
        const QSignalBlocker blockVoice(m_voiceCombo);
        const QSignalBlocker blockRate(m_speechRate);
        const QString voiceId = m_settings != nullptr
            ? m_settings->stringValue(QStringLiteral("reader/speechVoice"))
            : QString();
        int voiceIndex = voiceId.isEmpty() ? -1 : m_voiceCombo->findData(voiceId);
        if (voiceIndex < 0 && m_voiceCombo->count() > 0) {
            voiceIndex = qMax(0, m_voiceCombo->currentIndex());
        }
        if (voiceIndex >= 0) {
            m_voiceCombo->setCurrentIndex(voiceIndex);
        }
        m_speech->setVoice(m_voiceCombo->currentData().toString());
        const double rate = m_settings != nullptr
            ? m_settings->doubleValue(QStringLiteral("reader/speechRate"), 1.0)
            : 1.0;
        m_speechRate->setValue(qBound(0.5, rate, 2.0));
        m_speech->setRate(m_speechRate->value());
    }

    if (m_settings == nullptr) {
        updateTextColumn();
        setFocusMode(false);
        setReadingRulerEnabled(false);
        applyTypography();
        return;
    }
    const QString family = m_settings->stringValue(
        key(SettingsService::kReaderFontFamily), QStringLiteral("Noto Sans"));
    const int fontSize = m_settings->intValue(
        key(SettingsService::kReaderFontSize), 16);
    const int lineHeight = m_settings->intValue(
        key(SettingsService::kReaderLineHeight), 160);
    const int margin = m_settings->intValue(
        key(SettingsService::kReaderMargin), 40);
    const QString theme = m_settings->stringValue(
        key(SettingsService::kReaderTheme), QStringLiteral("light"));
    const int textWidth = m_settings->intValue(
        QStringLiteral("reader/textWidth"), 900);
    const int paragraphSpacing = m_settings->intValue(
        QStringLiteral("reader/paragraphSpacing"), 65);
    const bool focusMode = m_settings->boolValue(
        QStringLiteral("reader/focusMode"), false);
    const bool readingRuler = m_settings->boolValue(
        QStringLiteral("reader/readingRuler"), false);

    {
        const QSignalBlocker blockFont(m_fontCombo);
        const QSignalBlocker blockSize(m_fontSize);
        const QSignalBlocker blockLineHeight(m_lineHeight);
        const QSignalBlocker blockMargin(m_margin);
        const QSignalBlocker blockTheme(m_themeCombo);
        const QSignalBlocker blockTextWidth(m_textWidth);
        const QSignalBlocker blockParagraph(m_paragraphSpacing);

        int fontIndex = m_fontCombo->findData(family);
        if (fontIndex < 0) {
            m_fontCombo->addItem(family, family);
            fontIndex = m_fontCombo->count() - 1;
        }
        m_fontCombo->setCurrentIndex(fontIndex);
        m_fontSize->setValue(qBound(8, fontSize, 72));
        m_lineHeight->setValue(qBound(100, lineHeight, 250));
        m_margin->setValue(qBound(0, margin, 160));
        m_textWidth->setValue(qBound(320, textWidth, 1600));
        m_paragraphSpacing->setValue(qBound(0, paragraphSpacing, 200));
        const int themeIndex = m_themeCombo->findData(theme);
        m_themeCombo->setCurrentIndex(themeIndex >= 0 ? themeIndex : 0);
    }

    updateTextColumn();
    setFocusMode(focusMode);
    setReadingRulerEnabled(readingRuler);
    applyTypography();
}

void ReaderPage::saveSettings()
{
    if (m_settings == nullptr) {
        return;
    }
    m_settings->setValue(key(SettingsService::kReaderFontFamily),
                         m_fontCombo->currentData().toString());
    m_settings->setValue(key(SettingsService::kReaderFontSize),
                         m_fontSize->value());
    m_settings->setValue(key(SettingsService::kReaderLineHeight),
                         m_lineHeight->value());
    m_settings->setValue(key(SettingsService::kReaderMargin),
                         m_margin->value());
    m_settings->setValue(key(SettingsService::kReaderTheme),
                         m_themeCombo->currentData().toString());
    m_settings->setValue(QStringLiteral("reader/textWidth"), m_textWidth->value());
    m_settings->setValue(QStringLiteral("reader/paragraphSpacing"),
                         m_paragraphSpacing->value());
    m_settings->setValue(QStringLiteral("reader/focusMode"), m_focusMode);
    m_settings->setValue(QStringLiteral("reader/readingRuler"), m_rulerEnabled);
    if (m_voiceCombo != nullptr) {
        m_settings->setValue(QStringLiteral("reader/speechVoice"),
                             m_voiceCombo->currentData().toString());
    }
    if (m_speechRate != nullptr) {
        m_settings->setValue(QStringLiteral("reader/speechRate"), m_speechRate->value());
    }
}

int ReaderPage::currentPageIndex() const
{
    const int pageCount = static_cast<int>(m_document.pages.size());
    if (pageCount <= 0 || m_textView == nullptr) {
        return 0;
    }
    const QScrollBar *bar = m_textView->verticalScrollBar();
    if (bar->maximum() <= 0) {
        return 0;
    }
    const int percent = qBound(0, bar->value() * 100 / bar->maximum(), 100);
    return qBound(0, percent * (pageCount - 1) / 100, pageCount - 1);
}

QString ReaderPage::currentLocation() const
{
    return scrollLocation(m_textView != nullptr ? m_textView->verticalScrollBar()->value() : 0);
}

void ReaderPage::scheduleReadingPositionSave()
{
    if (m_positionTimer == nullptr || m_bookmarks == nullptr
        || m_document.sourcePath.isEmpty()) {
        return;
    }
    m_positionTimer->start();
}

void ReaderPage::flushReadingPosition()
{
    if (m_positionTimer != nullptr) {
        m_positionTimer->stop();
    }
    if (m_bookmarks == nullptr || m_document.sourcePath.isEmpty() || m_textView == nullptr) {
        return;
    }
    (void)m_bookmarks->saveReadingPosition(m_document.sourcePath, currentPageIndex(),
                                          currentLocation());
}

void ReaderPage::restoreReadingPosition(int pageIndex, const QString &location)
{
    if (m_textView == nullptr) {
        return;
    }
    QScrollBar *bar = m_textView->verticalScrollBar();
    int target = scrollFromLocation(location);
    const int pageCount = static_cast<int>(m_document.pages.size());
    if (target < 0 && pageCount > 0) {
        target = pageCount > 1
            ? bar->maximum() * qBound(0, pageIndex, pageCount - 1) / (pageCount - 1)
            : 0;
    }
    if (target < 0) {
        target = 0;
    }
    m_pendingRestoreScroll = target;
    bar->setValue(qMin(target, bar->maximum()));
    // The document layout may not have produced its final scroll range yet.
    QTimer::singleShot(0, this, [this, target]() {
        if (m_pendingRestoreScroll != target || m_textView == nullptr) {
            return;
        }
        QScrollBar *bar = m_textView->verticalScrollBar();
        bar->setValue(qMin(target, bar->maximum()));
        m_pendingRestoreScroll = -1;
    });
    updatePositionLabel(m_positionLabel, m_progress, m_document, m_textView);
}

void ReaderPage::refreshBookmarks()
{
    if (m_bookmarkList == nullptr) {
        return;
    }
    const QSignalBlocker blocker(m_bookmarkList);
    m_bookmarkList->clear();
    if (m_bookmarks != nullptr && !m_document.sourcePath.isEmpty()) {
        const QVector<BookmarkRecord> bookmarks = m_bookmarks->bookmarks(m_document.sourcePath);
        for (const BookmarkRecord &bookmark : bookmarks) {
            auto *item = new QListWidgetItem(bookmark.label, m_bookmarkList);
            item->setData(kBookmarkIdRole, bookmark.id);
            item->setData(kBookmarkPageRole, bookmark.pageIndex);
            item->setData(kBookmarkLocationRole, bookmark.location);
            item->setToolTip(QStringLiteral("%1 \u2014 page %2")
                                 .arg(bookmark.label)
                                 .arg(bookmark.pageIndex + 1));
        }
    }
    updateBookmarkActions();
}

void ReaderPage::updateBookmarkActions()
{
    const bool hasDocument = m_bookmarks != nullptr && !m_document.sourcePath.isEmpty();
    const bool hasSelection = m_bookmarkList != nullptr && m_bookmarkList->currentItem() != nullptr;
    if (m_addBookmarkButton != nullptr) {
        m_addBookmarkButton->setEnabled(hasDocument);
    }
    if (m_noteButton != nullptr) {
        m_noteButton->setEnabled(hasDocument);
    }
    if (m_renameBookmarkButton != nullptr) {
        m_renameBookmarkButton->setEnabled(hasDocument && hasSelection);
    }
    if (m_removeBookmarkButton != nullptr) {
        m_removeBookmarkButton->setEnabled(hasDocument && hasSelection);
    }
    if (m_copyButton != nullptr) {
        m_copyButton->setEnabled(m_textView != nullptr
                                 && m_textView->textCursor().hasSelection());
    }
    if (m_bookmarkHint != nullptr && m_bookmarks == nullptr) {
        m_bookmarkHint->setText(QStringLiteral("Bookmarks are unavailable in this view."));
    }
}

void ReaderPage::addBookmark()
{
    if (m_bookmarks == nullptr || m_document.sourcePath.isEmpty()) {
        return;
    }
    const QString selected = m_textView->textCursor().selectedText().simplified();
    const QString suggested = selected.isEmpty()
        ? QStringLiteral("Page %1").arg(currentPageIndex() + 1)
        : selected.left(60);
    bool accepted = false;
    const QString label = QInputDialog::getText(
        this, QStringLiteral("Add bookmark"), QStringLiteral("Bookmark name:"),
        QLineEdit::Normal, suggested, &accepted);
    if (!accepted || label.trimmed().isEmpty()) {
        return;
    }
    const Status status = m_bookmarks->addBookmark(m_document.sourcePath, label,
                                                   currentPageIndex(), currentLocation());
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Bookmark"), status.error().toString());
        return;
    }
    refreshBookmarks();
}

void ReaderPage::addReaderNote()
{
    if (m_bookmarks == nullptr || m_document.sourcePath.isEmpty()) {
        return;
    }
    const QString selected = m_textView->textCursor().selectedText().simplified();
    bool accepted = false;
    const QString note = QInputDialog::getMultiLineText(
        this, QStringLiteral("Add reader note"),
        QStringLiteral("Note (saved as a reader bookmark, not as a document annotation):"),
        selected, &accepted);
    if (!accepted || note.trimmed().isEmpty()) {
        return;
    }
    const QString label = QStringLiteral("Reader note: ") + note.simplified();
    const Status status = m_bookmarks->addBookmark(m_document.sourcePath, label,
                                                   currentPageIndex(), currentLocation());
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Reader note"), status.error().toString());
        return;
    }
    refreshBookmarks();
}

void ReaderPage::renameBookmark()
{
    QListWidgetItem *item = m_bookmarkList != nullptr ? m_bookmarkList->currentItem() : nullptr;
    if (m_bookmarks == nullptr || item == nullptr) {
        return;
    }
    bool accepted = false;
    const QString label = QInputDialog::getText(
        this, QStringLiteral("Rename bookmark"), QStringLiteral("Bookmark name:"),
        QLineEdit::Normal, item->text(), &accepted);
    if (!accepted || label.trimmed().isEmpty()) {
        return;
    }
    const Status status = m_bookmarks->renameBookmark(
        m_document.sourcePath, item->data(kBookmarkIdRole).toLongLong(), label);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Bookmark"), status.error().toString());
        return;
    }
    refreshBookmarks();
}

void ReaderPage::removeBookmark()
{
    QListWidgetItem *item = m_bookmarkList != nullptr ? m_bookmarkList->currentItem() : nullptr;
    if (m_bookmarks == nullptr || item == nullptr) {
        return;
    }
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Remove bookmark"), QStringLiteral("Remove \"%1\"?").arg(item->text()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }
    const Status status = m_bookmarks->removeBookmark(item->data(kBookmarkIdRole).toLongLong());
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Bookmark"), status.error().toString());
        return;
    }
    refreshBookmarks();
}

void ReaderPage::activateBookmark(QListWidgetItem *item)
{
    if (item == nullptr || m_textView == nullptr) {
        return;
    }
    QScrollBar *bar = m_textView->verticalScrollBar();
    int target = scrollFromLocation(item->data(kBookmarkLocationRole).toString());
    if (target < 0) {
        const int pageCount = static_cast<int>(m_document.pages.size());
        const int pageIndex = item->data(kBookmarkPageRole).toInt();
        target = pageCount > 1
            ? bar->maximum() * qBound(0, pageIndex, pageCount - 1) / (pageCount - 1)
            : 0;
    }
    bar->setValue(qBound(0, target, bar->maximum()));
    m_textView->setFocus();
}

void ReaderPage::copySelection()
{
    if (m_textView == nullptr) {
        return;
    }
    const QString text = m_textView->textCursor().selectedText();
    if (!text.isEmpty()) {
        QApplication::clipboard()->setText(text);
    }
}

} // namespace averunie
