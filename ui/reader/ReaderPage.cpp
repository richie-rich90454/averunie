#include "ReaderPage.h"

#include <QColor>
#include <QComboBox>
#include <QFont>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>

#include "core/services/SettingsService.h"
#include "reader/speech/SpeechController.h"
#include "reader/speech/SpeechService.h"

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

QString readerStylesheet(const QString &family, int fontSize, const ThemeColors &colors)
{
    QString css = QStringLiteral(
        "body { color: @foreground; font-family: \"@family\"; font-size: @sizept; }\n"
        "p { margin: 0 0 0.65em 0; }\n"
        "h1, h2, h3, h4, h5, h6 { color: @foreground; margin: 1.1em 0 0.35em 0; }\n"
        "ul, ol { margin: 0 0 0.65em 0; }\n"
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

void updatePositionLabel(QLabel *label, const Document &document, QTextBrowser *view)
{
    if (label == nullptr || view == nullptr) {
        return;
    }
    const int pageCount = static_cast<int>(document.pages.size());
    if (pageCount == 0) {
        label->clear();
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
}

QString currentThemeId(const QComboBox *combo)
{
    return combo != nullptr ? combo->currentData().toString()
                            : QStringLiteral("light");
}

} // namespace

ReaderPage::ReaderPage(SettingsService *settings, QWidget *parent)
    : QWidget(parent), m_settings(settings)
{
    buildUi();
    loadSettings();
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

    toolbarLayout->addStretch(1);

    m_speech = new SpeechController(createPlatformSpeechProvider(), this);
    m_speakButton = new QToolButton(toolbar);
    m_speakButton->setText(QStringLiteral("Speak"));
    m_speakButton->setToolTip(QStringLiteral("Read the document aloud using a local voice"));
    m_speechStopButton = new QToolButton(toolbar);
    m_speechStopButton->setText(QStringLiteral("Stop"));
    m_speechStopButton->setEnabled(false);
    toolbarLayout->addWidget(m_speakButton);
    toolbarLayout->addWidget(m_speechStopButton);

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
    connect(m_speech, &SpeechController::stateChanged, this, [this]() { updateSpeechButtons(); });
    connect(m_speech, &SpeechController::speechUnavailable, this, [this](const QString &message) {
        m_speakButton->setEnabled(false);
        m_speakButton->setToolTip(message);
    });
    if (!m_speech->available()) {
        m_speakButton->setEnabled(false);
        m_speakButton->setToolTip(QStringLiteral("No local text-to-speech voice is available."));
    }

    m_positionLabel = new QLabel(toolbar);
    m_positionLabel->setObjectName(QStringLiteral("subtle"));
    m_positionLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_positionLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    toolbarLayout->addWidget(m_positionLabel);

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

    layout->addWidget(toolbar);
    layout->addWidget(m_textView, 1);

    QWidget::setTabOrder(m_fontCombo, m_fontSize);
    QWidget::setTabOrder(m_fontSize, m_lineHeight);
    QWidget::setTabOrder(m_lineHeight, m_margin);
    QWidget::setTabOrder(m_margin, m_themeCombo);
    QWidget::setTabOrder(m_themeCombo, m_textView);

    const auto connectChange = [this](auto sender, auto signal) {
        connect(sender, signal, this, [this] {
            applyTypography();
            saveSettings();
        });
    };
    connectChange(m_fontCombo, qOverload<int>(&QComboBox::currentIndexChanged));
    connectChange(m_fontSize, qOverload<int>(&QSpinBox::valueChanged));
    connectChange(m_themeCombo, qOverload<int>(&QComboBox::currentIndexChanged));

    connect(m_lineHeight, &QSlider::valueChanged, this, [this](int value) {
        applyLineHeight(m_textView->document(), value);
        saveSettings();
    });
    connect(m_margin, &QSlider::valueChanged, this, [this](int value) {
        m_textView->document()->setDocumentMargin(value);
        saveSettings();
    });

    connect(m_textView->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
        updatePositionLabel(m_positionLabel, m_document, m_textView);
    });
    connect(m_textView->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) {
        updatePositionLabel(m_positionLabel, m_document, m_textView);
    });
}

void ReaderPage::updateSpeechButtons()
{
    if (m_speech == nullptr || m_speakButton == nullptr || m_speechStopButton == nullptr) {
        return;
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
    m_document = document;
    if (document.pages.isEmpty()) {
        m_textView->clear();
        m_positionLabel->clear();
        return;
    }
    m_textView->setHtml(readerDocumentHtml(document));
    m_textView->document()->setDocumentMargin(m_margin->value());
    applyLineHeight(m_textView->document(), m_lineHeight->value());
    m_textView->verticalScrollBar()->setValue(0);
    updatePositionLabel(m_positionLabel, m_document, m_textView);
    if (m_speech != nullptr) {
        m_speech->setText(document.plainText());
        updateSpeechButtons();
    }
}

void ReaderPage::clearDocument()
{
    m_document = {};
    if (m_speech != nullptr) {
        m_speech->stop();
        m_speech->setText(QString());
        updateSpeechButtons();
    }
    m_textView->clear();
    m_positionLabel->clear();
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
    document->setDefaultStyleSheet(readerStylesheet(family, fontSize, colors));

    QPalette palette = m_textView->palette();
    palette.setColor(QPalette::Base, colors.background);
    palette.setColor(QPalette::Text, colors.foreground);
    m_textView->setPalette(palette);

    QFont font(family);
    font.setPointSize(fontSize);
    document->setDefaultFont(font);

    if (!m_document.pages.isEmpty()) {
        const int scroll = m_textView->verticalScrollBar()->value();
        m_textView->setHtml(readerDocumentHtml(m_document));
        m_textView->verticalScrollBar()->setValue(scroll);
    }
    document->setDocumentMargin(m_margin->value());
    applyLineHeight(document, m_lineHeight->value());
    updatePositionLabel(m_positionLabel, m_document, m_textView);
}

void ReaderPage::loadSettings()
{
    if (m_settings == nullptr) {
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

    {
        const QSignalBlocker blockFont(m_fontCombo);
        const QSignalBlocker blockSize(m_fontSize);
        const QSignalBlocker blockLineHeight(m_lineHeight);
        const QSignalBlocker blockMargin(m_margin);
        const QSignalBlocker blockTheme(m_themeCombo);

        int fontIndex = m_fontCombo->findData(family);
        if (fontIndex < 0) {
            m_fontCombo->addItem(family, family);
            fontIndex = m_fontCombo->count() - 1;
        }
        m_fontCombo->setCurrentIndex(fontIndex);
        m_fontSize->setValue(qBound(8, fontSize, 72));
        m_lineHeight->setValue(qBound(100, lineHeight, 250));
        m_margin->setValue(qBound(0, margin, 160));
        const int themeIndex = m_themeCombo->findData(theme);
        m_themeCombo->setCurrentIndex(themeIndex >= 0 ? themeIndex : 0);
    }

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
}

} // namespace averunie
