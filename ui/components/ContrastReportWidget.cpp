#include "ContrastReportWidget.h"

#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPaintEvent>
#include <QVBoxLayout>

namespace averunie {
namespace {

QString formatRatio(double ratio)
{
    return QStringLiteral("%1:1").arg(QString::number(ratio, 'f', 2));
}

} // namespace

ContrastSwatch::ContrastSwatch(QWidget *parent) : QWidget(parent)
{
    setAccessibleName(QStringLiteral("Contrast preview"));
    setAccessibleDescription(
        QStringLiteral("Black text on a white background, a contrast ratio of 21.00 to 1."));
}

void ContrastSwatch::setColors(const QColor &foreground, const QColor &background, double ratio)
{
    m_foreground = foreground;
    m_background = background;
    m_ratio = ratio;
    setAccessibleDescription(QStringLiteral("%1 text on %2, a contrast ratio of %3.")
                                 .arg(foreground.name(QColor::HexRgb),
                                      background.name(QColor::HexRgb),
                                      formatRatio(ratio)));
    update();
}

QSize ContrastSwatch::sizeHint() const
{
    return {120, 44};
}

void ContrastSwatch::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal half = frame.width() / 2.0;
    const QRectF backgroundHalf(frame.left(), frame.top(), half, frame.height());
    const QRectF foregroundHalf(frame.left() + half, frame.top(), half, frame.height());

    painter.fillRect(backgroundHalf, m_background);
    painter.fillRect(foregroundHalf, m_foreground);

    QFont font = painter.font();
    font.setBold(true);
    font.setPointSizeF(12.0);
    painter.setFont(font);

    painter.setPen(m_foreground);
    painter.drawText(backgroundHalf, Qt::AlignCenter, QStringLiteral("Aa"));

    painter.setPen(m_background);
    painter.drawText(foregroundHalf, Qt::AlignCenter, QStringLiteral("Aa"));

    painter.setPen(palette().color(QPalette::Mid));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(frame, 3.0, 3.0);
}

ContrastReportWidget::ContrastReportWidget(QWidget *parent) : QWidget(parent)
{
    buildUi();
}

void ContrastReportWidget::buildUi()
{
    setAccessibleName(QStringLiteral("Contrast report"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(6);

    auto *header = new QLabel(QStringLiteral("Contrast"), this);
    header->setObjectName(QStringLiteral("sectionTitle"));
    layout->addWidget(header);

    auto *summary = new QWidget(this);
    auto *summaryLayout = new QHBoxLayout(summary);
    summaryLayout->setContentsMargins(0, 0, 0, 0);
    summaryLayout->setSpacing(10);

    m_swatch = new ContrastSwatch(summary);
    summaryLayout->addWidget(m_swatch);

    auto *numbers = new QVBoxLayout();
    numbers->setContentsMargins(0, 0, 0, 0);
    numbers->setSpacing(2);

    m_ratioLabel = new QLabel(summary);
    QFont ratioFont = m_ratioLabel->font();
    ratioFont.setPointSizeF(ratioFont.pointSizeF() + 6.0);
    ratioFont.setBold(true);
    m_ratioLabel->setFont(ratioFont);
    m_ratioLabel->setAccessibleName(QStringLiteral("Contrast ratio"));

    m_verdictLabel = new QLabel(summary);
    m_verdictLabel->setObjectName(QStringLiteral("subtle"));
    m_verdictLabel->setAccessibleName(QStringLiteral("Contrast result"));

    numbers->addWidget(m_ratioLabel);
    numbers->addWidget(m_verdictLabel);
    numbers->addStretch(1);
    summaryLayout->addLayout(numbers, 1);
    layout->addWidget(summary);

    m_requiredLabel = new QLabel(this);
    m_requiredLabel->setObjectName(QStringLiteral("subtle"));
    m_requiredLabel->setWordWrap(true);
    m_requiredLabel->setAccessibleName(QStringLiteral("Required contrast"));
    layout->addWidget(m_requiredLabel);

    m_colorsLabel = new QLabel(this);
    m_colorsLabel->setObjectName(QStringLiteral("monospace"));
    m_colorsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_colorsLabel->setAccessibleName(QStringLiteral("Measured colors"));
    layout->addWidget(m_colorsLabel);

    m_explanationLabel = new QLabel(this);
    m_explanationLabel->setObjectName(QStringLiteral("subtle"));
    m_explanationLabel->setWordWrap(true);
    m_explanationLabel->setAccessibleName(QStringLiteral("Contrast explanation"));
    layout->addWidget(m_explanationLabel);

    clear();
}

void ContrastReportWidget::setResult(const ContrastResult &result)
{
    m_swatch->setColors(result.foreground, result.background, result.ratio);

    m_ratioLabel->setText(formatRatio(result.ratio));

    QString verdict = contrastVerdictName(result.verdict);
    if (result.verdict == ContrastVerdict::Passed) {
        verdict += result.meetsEnhanced() ? QStringLiteral("  \u00b7  AA and AAA")
                                          : QStringLiteral("  \u00b7  AA");
    }
    m_verdictLabel->setText(verdict);

    m_requiredLabel->setText(
        QStringLiteral("Required %1 for %2  \u00b7  Enhanced 7:1 (AAA)")
            .arg(formatRatio(result.requiredRatio),
                 result.largeText ? QStringLiteral("large text") : QStringLiteral("normal text")));

    m_colorsLabel->setText(QStringLiteral("%1 on %2")
                               .arg(result.foreground.name(QColor::HexRgb),
                                    result.background.name(QColor::HexRgb)));

    m_explanationLabel->setText(result.explanation);

    setAccessibleDescription(
        QStringLiteral("%1. %2. Required %3. %4")
            .arg(verdict, formatRatio(result.ratio), formatRatio(result.requiredRatio),
                 result.explanation));
}

void ContrastReportWidget::clear()
{
    m_swatch->setColors(Qt::black, Qt::white, 21.0);
    m_ratioLabel->setText(QStringLiteral("\u2014"));
    m_verdictLabel->setText(QStringLiteral("No selection"));
    m_requiredLabel->setText(
        QStringLiteral("Large text needs 3:1  \u00b7  Normal text needs 4.5:1"));
    m_colorsLabel->clear();
    m_explanationLabel->setText(QStringLiteral("Choose text to measure its contrast."));
    setAccessibleDescription(QStringLiteral("No contrast measurement selected."));
}

} // namespace averunie
