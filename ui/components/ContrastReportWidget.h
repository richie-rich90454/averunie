#pragma once

#include <QColor>
#include <QWidget>

#include "processing/accessibility/ContrastAnalyzer.h"

class QLabel;

namespace averunie {

/// Small preview that paints sample text in the measured colors.
class ContrastSwatch : public QWidget
{
public:
    explicit ContrastSwatch(QWidget *parent = nullptr);

    void setColors(const QColor &foreground, const QColor &background, double ratio);

    [[nodiscard]] QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QColor m_foreground{Qt::black};
    QColor m_background{Qt::white};
    double m_ratio = 21.0;
};

/// Compact panel that reports one contrast measurement.
///
/// The panel never hard-codes text colors, so it follows the active light or
/// dark theme, while the swatch shows the actual measured colors.
class ContrastReportWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ContrastReportWidget(QWidget *parent = nullptr);

    void setResult(const ContrastResult &result);
    void clear();

private:
    void buildUi();

    ContrastSwatch *m_swatch = nullptr;
    QLabel *m_ratioLabel = nullptr;
    QLabel *m_verdictLabel = nullptr;
    QLabel *m_requiredLabel = nullptr;
    QLabel *m_colorsLabel = nullptr;
    QLabel *m_explanationLabel = nullptr;
};

} // namespace averunie
