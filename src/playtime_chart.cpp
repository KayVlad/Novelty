#include "playtime_chart.h"
#include <QtGui/qevent.h>
#include <QtGui/qpainter.h>
#include <QtGui/qpainterpath.h>
#include <QtWidgets/qtooltip.h>
#include <algorithm>
#include <cmath>
namespace novelty {
namespace {
constexpr double hourMs = 3600000.0;
const QColor cardBg("#0e1c2f"), cardBorder("#203550");
const QColor inkPrimary("#dce6f3"), inkMuted("#8aa3be"), gridLine(138, 163, 190, 38);
const QColor barColor("#4a91d4"), barHighlight("#66aceb"), lineColor("#e6a34c"), heatActive("#5bb998");
QRectF plotRect(const QWidget *widget) { return QRectF(78, 44, std::max(1, widget->width()-176), std::max(1, widget->height()-96)); }
struct Axis {
    double maximum, unitMs;
    QString unit;
    double hours() const { return maximum * unitMs / hourMs; }
};
Axis axisFor(const QList<PlaytimeDay> &days, bool cumulative) {
    qint64 maximum = 0;
    for (const auto &day : days) maximum = std::max(maximum, cumulative ? day.cumulativeMs : day.foregroundMs);
    const bool minutes = maximum < hourMs;
    const double unitMs = minutes ? 60000.0 : hourMs;
    const double value = std::max(1.0, maximum / unitMs);
    const auto magnitude = std::pow(10.0, std::floor(std::log10(value)));
    return {std::ceil(value / magnitude * 2) * magnitude / 2, unitMs, minutes ? "minutes" : "hours"};
}
QString duration(qint64 ms) { return formatTrackedTime(ms, true); }
}
PlaytimeChart::PlaytimeChart(QWidget *parent) : QWidget(parent) {
    setObjectName("playtimeChart"); setMinimumSize(360, 260);
    setAccessibleName("Daily and cumulative foreground playtime over the last 30 local calendar days");
}
void PlaytimeChart::setDays(const QList<PlaytimeDay> &days) { days_ = days; update(); }
double PlaytimeChart::dailyAxisHours() const { return axisFor(days_, false).hours(); }
double PlaytimeChart::cumulativeAxisHours() const { return axisFor(days_, true).hours(); }
void PlaytimeChart::paintEvent(QPaintEvent *) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setBrush(cardBg); p.setPen(QPen(cardBorder, 1));
    p.drawRoundedRect(card, 8, 8);

    const auto plot = plotRect(this);
    QFont labelFont = p.font(); labelFont.setPixelSize(11);
    QFont legendFont = p.font(); legendFont.setPixelSize(12); legendFont.setWeight(QFont::Medium);

    // Legend
    p.setFont(legendFont);
    p.setPen(Qt::NoPen); p.setBrush(barColor); p.drawRoundedRect(QRectF(plot.left(), 16, 12, 10), 2.5, 2.5);
    p.setPen(inkPrimary); p.drawText(QRectF(plot.left()+18, 9, 120, 24), Qt::AlignVCenter, "Daily playtime");
    p.setPen(QPen(lineColor, 2.5, Qt::SolidLine, Qt::RoundCap)); p.drawLine(QPointF(plot.left()+146, 21), QPointF(plot.left()+166, 21));
    p.setPen(inkPrimary); p.drawText(QRectF(plot.left()+174, 9, 180, 24), Qt::AlignVCenter, "Cumulative playtime");

    const auto left = axisFor(days_, false), right = axisFor(days_, true);
    p.setFont(labelFont);
    for (int tick = 0; tick <= 4; ++tick) {
        const auto y = plot.bottom() - plot.height()*tick/4;
        p.setPen(QPen(tick == 0 ? QColor(138, 163, 190, 75) : gridLine, 1, tick == 0 ? Qt::SolidLine : Qt::DashLine));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(inkMuted);
        p.drawText(QRectF(30, y-10, 41, 20), Qt::AlignRight|Qt::AlignVCenter, QString::number(left.maximum*tick/4, 'g', 3));
        p.drawText(QRectF(plot.right()+7, y-10, 44, 20), Qt::AlignLeft|Qt::AlignVCenter, QString::number(right.maximum*tick/4, 'g', 3));
    }
    p.setPen(inkMuted);
    p.save(); p.translate(18, plot.center().y()); p.rotate(-90);
    p.drawText(QRectF(-plot.height()/2, -20, plot.height(), 40), Qt::AlignCenter, "Daily (" + left.unit + ")"); p.restore();
    p.save(); p.translate(width()-18, plot.center().y()); p.rotate(90);
    p.drawText(QRectF(-plot.height()/2, -20, plot.height(), 40), Qt::AlignCenter, "Cumulative (" + right.unit + ")"); p.restore();

    if (days_.isEmpty()) return;
    const auto step = plot.width()/days_.size();
    QPainterPath line, area;
    for (int i = 0; i < days_.size(); ++i) {
        const auto &day = days_[i]; const auto x = plot.left() + step*(i+.5);
        const auto barHeight = plot.height()*day.foregroundMs/left.unitMs/left.maximum;
        if (barHeight > 0.5) {
            const QRectF barRect(x - step*.33, plot.bottom() - barHeight, step*.66, barHeight);
            QLinearGradient bg(barRect.topLeft(), barRect.bottomLeft());
            bg.setColorAt(0.0, barHighlight);
            bg.setColorAt(1.0, barColor);
            p.setPen(Qt::NoPen); p.setBrush(bg);
            const qreal radius = std::min<qreal>(3.0, barHeight * 0.5);
            p.drawRoundedRect(barRect, radius, radius);
        }
        const QPointF point(x, plot.bottom()-plot.height()*day.cumulativeMs/right.unitMs/right.maximum);
        if (i == 0) {
            line.moveTo(point);
            area.moveTo(QPointF(point.x(), plot.bottom()));
            area.lineTo(point);
        } else {
            line.lineTo(point);
            area.lineTo(point);
        }
        if (i == days_.size() - 1) {
            area.lineTo(QPointF(point.x(), plot.bottom()));
            area.closeSubpath();
        }
        if (i == 0 || i == days_.size()-1 || (i % 7 == 0 && i < days_.size()-3)) {
            p.setPen(inkMuted); p.drawText(QRectF(x-30, plot.bottom()+8, 60, 18), Qt::AlignCenter, day.day.toString("dd MMM"));
        }
    }
    QLinearGradient areaFill(plot.topLeft(), plot.bottomLeft());
    areaFill.setColorAt(0.0, QColor(230, 163, 76, 46));
    areaFill.setColorAt(1.0, QColor(230, 163, 76, 4));
    p.setPen(Qt::NoPen); p.setBrush(areaFill); p.drawPath(area);
    p.setPen(QPen(lineColor, 2.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush); p.drawPath(line);
    p.setPen(inkMuted); p.drawText(QRectF(plot.left(), height()-24, plot.width(), 18), Qt::AlignCenter, "Last 30 days");
}
bool PlaytimeChart::event(QEvent *event) {
    if (event->type() == QEvent::ToolTip && !days_.isEmpty()) {
        auto help = static_cast<QHelpEvent *>(event); const auto plot = plotRect(this);
        if (plot.contains(help->pos())) {
            const auto i = std::clamp(int((help->pos().x()-plot.left())/plot.width()*days_.size()), 0, int(days_.size()-1));
            const auto &day = days_[i];
            QToolTip::showText(help->globalPos(), day.day.toString("dd-MM-yyyy") + "\nPlaytime: " + duration(day.foregroundMs) + "\nCumulative: " + duration(day.cumulativeMs), this);
        } else QToolTip::hideText();
        return true;
    }
    return QWidget::event(event);
}
PlaytimeHeatmap::PlaytimeHeatmap(QWidget *parent) : QWidget(parent) {
    setObjectName("playtimeHeatmap"); setMinimumSize(360, 168);
    setAccessibleName("Foreground playtime activity heatmap over the last year");
}
void PlaytimeHeatmap::setDays(const QList<PlaytimeDay> &days) { days_ = days; update(); }
QRectF PlaytimeHeatmap::cellRect(QDate day) const {
    if (days_.isEmpty()) return {};
    const auto first = days_.first().day.addDays(1-days_.first().day.dayOfWeek());
    const auto columns = std::max<qint64>(1, first.daysTo(days_.last().day)/7+1);
    const double step = std::min(15.0, std::max(1.0, (width()-64.0)/columns));
    const auto index = first.daysTo(day);
    return QRectF(48 + index/7*step, 38 + index%7*14, std::max(1.0, step-2.2), 11.8);
}
void PlaytimeHeatmap::paintEvent(QPaintEvent *) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setBrush(cardBg); p.setPen(QPen(cardBorder, 1));
    p.drawRoundedRect(card, 8, 8);

    QFont titleFont = p.font(); titleFont.setPixelSize(11); titleFont.setWeight(QFont::Bold);
    p.setFont(titleFont); p.setPen(QColor("#84a5c7"));
    p.drawText(QRect(12, 8, width()-24, 18), Qt::AlignVCenter, "PLAYTIME ACTIVITY · LAST YEAR");

    QFont smallFont = p.font(); smallFont.setPixelSize(10); smallFont.setWeight(QFont::Normal);
    p.setFont(smallFont); p.setPen(inkMuted);
    for (int row : {0, 2, 4, 6})
        p.drawText(QRect(6, 36+row*14, 36, 15), Qt::AlignRight|Qt::AlignVCenter, QStringList{"Mon","Tue","Wed","Thu","Fri","Sat","Sun"}[row]);
    qint64 maximum = 1; for (const auto &day : days_) maximum = std::max(maximum, day.foregroundMs);
    p.setPen(Qt::NoPen);
    for (const auto &day : days_) {
        const auto rect = cellRect(day.day);
        QColor color("#172940");
        if (day.foregroundMs > 0) {
            color = heatActive;
            color.setAlphaF(.32 + .68*std::min(1.0, double(day.foregroundMs)/maximum));
        }
        p.setBrush(color);
        p.drawRoundedRect(rect, 2.2, 2.2);
        if (day.day.day() == 1 && rect.left() < width()-32) {
            p.setPen(inkMuted);
            p.drawText(QRectF(rect.left(), 23, 36, 14), day.day.toString("MMM"));
            p.setPen(Qt::NoPen);
        }
    }
    p.setPen(inkMuted); p.drawText(QRect(48, 140, 34, 18), Qt::AlignVCenter, "Less");
    for (int level = 0; level < 5; ++level) {
        QColor color = level ? heatActive : QColor("#172940");
        if (level) color.setAlphaF(.28 + .72 * level / 4.0);
        p.setPen(Qt::NoPen); p.setBrush(color);
        p.drawRoundedRect(QRectF(83 + level*15, 143, 11.5, 11.5), 2.2, 2.2);
    }
    p.setPen(inkMuted);
    p.drawText(QRect(164, 140, width()-176, 18), Qt::AlignVCenter, "More · measured foreground time");
}
bool PlaytimeHeatmap::event(QEvent *event) {
    if (event->type() == QEvent::ToolTip) {
        auto help = static_cast<QHelpEvent *>(event);
        for (const auto &day : days_) if (cellRect(day.day).contains(help->pos())) {
            QToolTip::showText(help->globalPos(), day.day.toString("dd-MM-yyyy") + "\nMeasured playtime: " + duration(day.foregroundMs), this); return true;
        }
    }
    return QWidget::event(event);
}

namespace {
const QStringList shortMonths{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const QStringList fullMonths{"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

QString formatPercent(double pct) {
    if (pct > 0.0 && pct < 1.0) return "<1%";
    return QString::number(qRound(pct)) + "%";
}

void drawMiniCover(QPainter &p, const QRectF &r, const QString &title, const QImage &image, const QColor &accent) {
    p.save();
    QPainterPath clip;
    clip.addRoundedRect(r, 5, 5);
    p.setClipPath(clip);
    if (!image.isNull()) {
        const double targetRatio = r.width() / r.height();
        const double imageRatio = double(image.width()) / image.height();
        QRectF src(0, 0, image.width(), image.height());
        if (imageRatio > targetRatio) {
            src.setWidth(image.height() * targetRatio);
            src.moveLeft((image.width() - src.width()) / 2.0);
        } else {
            src.setHeight(image.width() / targetRatio);
            src.moveTop((image.height() - src.height()) / 2.0);
        }
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, image, src);
    } else {
        QLinearGradient grad(r.topLeft(), r.bottomRight());
        grad.setColorAt(0.0, accent.darker(145));
        grad.setColorAt(1.0, QColor("#0d1c30"));
        p.fillRect(r, grad);
        QFont f = p.font();
        f.setPixelSize(22);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(QColor(235, 244, 255, 195));
        p.drawText(r, Qt::AlignCenter, title.isEmpty() ? "?" : title.left(1).toUpper());
    }
    p.restore();
    p.setPen(QPen(QColor(135, 178, 218, 85), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
}
} // namespace

MonthlyPlaytimeChart::MonthlyPlaytimeChart(QWidget *parent) : QWidget(parent) {
    setObjectName("monthlyPlaytimeChart");
    setMinimumSize(460, 320);
    setMouseTracking(true);
    setAccessibleName("Monthly playtime breakdown by title");
}

void MonthlyPlaytimeChart::setYearData(int year, qint64 yearTotalMs, const QList<MonthlyBarDisplay> &months) {
    year_ = year;
    yearTotalMs_ = yearTotalMs;
    months_ = months;
    if (hoveredMonth_ >= months_.size()) hoveredMonth_ = -1;
    hoveredSlice_ = 0;
    update();
}

void MonthlyPlaytimeChart::setHoveredMonth(int monthIndex, int sliceIndex) {
    hoveredMonth_ = (monthIndex >= 0 && monthIndex < 12) ? monthIndex : -1;
    hoveredSlice_ = std::max(0, sliceIndex);
    update();
}

QRectF MonthlyPlaytimeChart::plotArea() const {
    return QRectF(56, 52, std::max(1, width() - 78), std::max(1, height() - 96));
}

MonthlyPlaytimeChart::MonthlyAxis MonthlyPlaytimeChart::axisScale() const {
    qint64 highest = 0;
    for (const auto &m : months_) highest = std::max(highest, m.totalMs);
    if (highest <= 0) return {4.0, hourMs, false};
    if (highest < qint64(hourMs)) {
        const double mins = std::max(4.0, double(highest) / 60000.0);
        double step = 1.0;
        if (mins > 40.0) step = 15.0;
        else if (mins > 20.0) step = 10.0;
        else if (mins > 12.0) step = 5.0;
        else if (mins > 8.0) step = 3.0;
        else if (mins > 4.0) step = 2.0;
        const double maxUnits = std::ceil(mins / (step * 4.0)) * step * 4.0;
        return {std::max(4.0, maxUnits), 60000.0, true};
    }
    const double hours = double(highest) / hourMs;
    double step = 1.0;
    if (hours > 200.0) step = 50.0;
    else if (hours > 100.0) step = 25.0;
    else if (hours > 60.0) step = 20.0;
    else if (hours > 40.0) step = 15.0;
    else if (hours > 24.0) step = 10.0;
    else if (hours > 16.0) step = 5.0;
    else if (hours > 12.0) step = 4.0;
    else if (hours > 8.0) step = 3.0;
    else if (hours > 4.0) step = 2.0;
    const double maxUnits = std::ceil(hours / (step * 4.0)) * step * 4.0;
    return {std::max(4.0, maxUnits), hourMs, false};
}

QList<MonthlyPlaytimeChart::SegmentHit> MonthlyPlaytimeChart::monthSegments(int monthIndex, const QRectF &plot, double maxMs) const {
    QList<SegmentHit> hits;
    if (maxMs <= 0.0 || monthIndex < 0 || monthIndex >= months_.size()) return hits;
    const auto &bar = months_[monthIndex];
    if (bar.totalMs <= 0) return hits;
    const double colW = plot.width() / 12.0;
    const double barW = std::clamp(colW * 0.62, 16.0, 48.0);
    const double x = plot.left() + colW * (monthIndex + 0.5) - barW * 0.5;
    double yCursor = plot.bottom();
    for (int s = 0; s < bar.slices.size(); ++s) {
        const double h = std::max(2.0, plot.height() * (double(bar.slices[s].ms) / maxMs));
        const double top = std::max(plot.top(), yCursor - h);
        const double actualH = yCursor - top;
        if (actualH > 0.5) hits.append({QRectF(x, top, barW, actualH), s});
        yCursor = top;
    }
    return hits;
}

void MonthlyPlaytimeChart::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setBrush(cardBg);
    p.setPen(QPen(cardBorder, 1));
    p.drawRoundedRect(card, 8, 8);

    // Header
    QFont headFont = p.font(); headFont.setPixelSize(11); headFont.setWeight(QFont::Bold);
    p.setFont(headFont); p.setPen(QColor("#84a5c7"));
    p.drawText(QRectF(16, 12, width() - 180, 20), Qt::AlignVCenter | Qt::AlignLeft,
               QString("PLAYTIME BY MONTH · %1").arg(year_));

    QFont subFont = p.font(); subFont.setPixelSize(12); subFont.setWeight(QFont::Medium);
    p.setFont(subFont); p.setPen(inkMuted);
    const QString yearBadge = yearTotalMs_ > 0 ? ("Total: " + formatTrackedTime(yearTotalMs_)) : "No measured time";
    p.drawText(QRectF(width() - 180, 12, 164, 20), Qt::AlignVCenter | Qt::AlignRight, yearBadge);

    const QRectF plot = plotArea();
    const auto axis = axisScale();
    const double maxMs = axis.maxMs();
    const double colW = plot.width() / 12.0;

    // Horizontal grid & Y-axis hours/minutes labels
    QFont axisFont = p.font(); axisFont.setPixelSize(11);
    p.setFont(axisFont);
    for (int tick = 0; tick <= 4; ++tick) {
        const double y = plot.bottom() - plot.height() * tick / 4.0;
        p.setPen(QPen(tick == 0 ? QColor(138, 163, 190, 82) : gridLine, 1, tick == 0 ? Qt::SolidLine : Qt::DashLine));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(inkMuted);
        const QString tickLabel = QString::number(qRound(axis.maxUnits * tick / 4.0)) + (axis.minutes ? "m" : "h");
        p.drawText(QRectF(6, y - 9, 44, 18), Qt::AlignRight | Qt::AlignVCenter, tickLabel);
    }

    // Hover vertical column backdrop (Steam Replay style)
    if (hoveredMonth_ >= 0 && hoveredMonth_ < 12) {
        const QRectF colRect(plot.left() + hoveredMonth_ * colW + 2, plot.top(), colW - 4, plot.height());
        QLinearGradient colGlow(colRect.topLeft(), colRect.bottomLeft());
        colGlow.setColorAt(0.0, QColor(210, 232, 255, 34));
        colGlow.setColorAt(1.0, QColor(160, 205, 245, 16));
        p.setPen(Qt::NoPen);
        p.setBrush(colGlow);
        p.drawRoundedRect(colRect, 4, 4);
        p.setBrush(QColor("#62a4dc"));
        p.drawRect(QRectF(colRect.left(), colRect.top(), colRect.width(), 2.5));
    }

    // Draw 12 stacked monthly bars + rotated month labels
    for (int m = 0; m < 12; ++m) {
        const auto hits = monthSegments(m, plot, maxMs);
        const bool isHoveredMonth = (m == hoveredMonth_);
        for (int idx = 0; idx < hits.size(); ++idx) {
            const auto &hit = hits[idx];
            const auto &slice = months_[m].slices[hit.sliceIndex];
            QColor fill = slice.color;
            if (isHoveredMonth && hit.sliceIndex == hoveredSlice_) fill = fill.lighter(115);
            else if (hoveredMonth_ >= 0 && !isHoveredMonth) fill.setAlpha(190);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            if (idx == hits.size() - 1) {
                QPainterPath topRounded;
                const qreal rad = std::min<qreal>(3.5, hit.rect.height() * 0.5);
                topRounded.moveTo(hit.rect.bottomLeft());
                topRounded.lineTo(hit.rect.left(), hit.rect.top() + rad);
                topRounded.quadTo(hit.rect.topLeft(), QPointF(hit.rect.left() + rad, hit.rect.top()));
                topRounded.lineTo(hit.rect.right() - rad, hit.rect.top());
                topRounded.quadTo(hit.rect.topRight(), QPointF(hit.rect.right(), hit.rect.top() + rad));
                topRounded.lineTo(hit.rect.bottomRight());
                topRounded.closeSubpath();
                p.drawPath(topRounded);
            } else {
                p.drawRect(hit.rect);
            }
            if (idx > 0) {
                p.setPen(QPen(cardBg, 1.2));
                p.drawLine(QPointF(hit.rect.left(), hit.rect.bottom()), QPointF(hit.rect.right(), hit.rect.bottom()));
            }
        }

        // Month X-axis label
        const double cx = plot.left() + colW * (m + 0.5);
        p.save();
        p.translate(cx, plot.bottom() + 14);
        p.rotate(-28);
        QFont mf = p.font();
        mf.setPixelSize(11);
        mf.setWeight(isHoveredMonth ? QFont::Bold : QFont::Normal);
        p.setFont(mf);
        p.setPen(isHoveredMonth ? QColor("#f2f7ff") : inkMuted);
        p.drawText(QRectF(-24, -8, 36, 16), Qt::AlignRight | Qt::AlignVCenter, shortMonths[m]);
        p.restore();
    }

    if (yearTotalMs_ <= 0) {
        QFont emptyFont = p.font(); emptyFont.setPixelSize(13);
        p.setFont(emptyFont); p.setPen(inkMuted);
        p.drawText(plot, Qt::AlignCenter, QString("No measured playtime recorded in %1 yet.").arg(year_));
        return;
    }

    // Floating Steam Replay-inspired breakdown popover for hovered month
    if (hoveredMonth_ >= 0 && hoveredMonth_ < months_.size() && months_[hoveredMonth_].totalMs > 0) {
        const auto &bar = months_[hoveredMonth_];
        const int activeIdx = std::clamp(hoveredSlice_, 0, int(bar.slices.size()) - 1);
        const auto &featured = bar.slices[activeIdx];
        const double monthPct = 100.0 * double(bar.totalMs) / double(yearTotalMs_);

        // Build rows (up to 4 individual titles + optional "other games" rollup)
        struct PopRow { QString pctText; QString title; QString dur; QColor color; bool active = false; };
        QList<PopRow> rows;
        const int maxListed = 4;
        qint64 otherMs = 0;
        for (int s = 0; s < bar.slices.size(); ++s) {
            if (s < maxListed || s == activeIdx) {
                if (rows.size() == maxListed && s == activeIdx) {
                    otherMs += bar.slices[maxListed - 1].ms;
                    rows.removeLast();
                }
                const auto &sl = bar.slices[s];
                const double share = 100.0 * double(sl.ms) / double(bar.totalMs);
                rows.append({formatPercent(share), sl.title, formatTrackedTime(sl.ms), sl.color, s == activeIdx});
            } else {
                otherMs += bar.slices[s].ms;
            }
        }
        if (otherMs > 0) {
            const double share = 100.0 * double(otherMs) / double(bar.totalMs);
            rows.append({formatPercent(share), "other games", formatTrackedTime(otherMs), QColor("#536c87"), false});
        }

        const double popW = 294.0;
        const double headerH = 30.0;
        const double rowH = 24.0;
        const double bodyH = std::max(108.0, 26.0 + rows.size() * rowH + 10.0);
        const double popH = headerH + bodyH;

        const double colCenter = plot.left() + colW * (hoveredMonth_ + 0.5);
        double popX = colCenter + colW * 0.44;
        if (popX + popW > width() - 10.0) popX = colCenter - colW * 0.44 - popW;
        popX = std::clamp(popX, 10.0, std::max(10.0, width() - popW - 10.0));
        double popY = std::clamp(plot.bottom() - popH - 12.0, plot.top() + 4.0, std::max(plot.top() + 4.0, plot.bottom() - popH));
        const QRectF popRect(popX, popY, popW, popH);

        // Soft drop shadow
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(3, 8, 16, 150));
        p.drawRoundedRect(popRect.adjusted(3, 5, 5, 7), 8, 8);

        // Popover background & header
        p.save();
        QPainterPath popClip; popClip.addRoundedRect(popRect, 8, 8);
        p.setClipPath(popClip);
        p.setBrush(QColor("#14263e"));
        p.drawRect(popRect);
        p.setBrush(QColor("#1c3452"));
        p.drawRect(QRectF(popRect.left(), popRect.top(), popRect.width(), headerH));
        p.setPen(QPen(QColor("#2c4a6e"), 1));
        p.drawLine(QPointF(popRect.left(), popRect.top() + headerH), QPointF(popRect.right(), popRect.top() + headerH));
        p.restore();

        // Popover border
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#3c6087"), 1.2));
        p.drawRoundedRect(popRect, 8, 8);

        // Header text (hours first + % of year context)
        QFont popHead = p.font(); popHead.setPixelSize(11.5); popHead.setWeight(QFont::DemiBold);
        p.setFont(popHead); p.setPen(QColor("#eef5ff"));
        const QString heading = QString("%1 in %2 · %3 of %4")
            .arg(formatTrackedTime(bar.totalMs), fullMonths[hoveredMonth_], formatPercent(monthPct)).arg(year_);
        p.drawText(QRectF(popRect.left() + 10, popRect.top(), popRect.width() - 20, headerH),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(heading, Qt::ElideRight, int(popRect.width()) - 20));

        // Left portrait cover
        const QRectF coverRect(popRect.left() + 10, popRect.top() + headerH + 10, 64, 90);
        drawMiniCover(p, coverRect, featured.title, featured.cover, featured.color);

        // Right breakdown list
        const double listX = coverRect.right() + 10;
        const double listW = popRect.right() - listX - 10;
        QFont capFont = p.font(); capFont.setPixelSize(11); capFont.setWeight(QFont::Normal);
        p.setFont(capFont); p.setPen(inkMuted);
        p.drawText(QRectF(listX, popRect.top() + headerH + 7, listW, 18), Qt::AlignLeft | Qt::AlignVCenter,
                   "Breakdown:");

        double ry = popRect.top() + headerH + 27;
        for (const auto &row : rows) {
            const QRectF rowRect(listX, ry, listW, rowH - 2);
            if (row.active) {
                QColor tint = row.color; tint.setAlpha(68);
                p.setPen(Qt::NoPen); p.setBrush(tint);
                p.drawRoundedRect(rowRect, 4, 4);
                p.setBrush(row.color);
                p.drawRoundedRect(QRectF(rowRect.left(), rowRect.top() + 2, 3, rowRect.height() - 4), 1.5, 1.5);
            } else {
                p.setPen(Qt::NoPen); p.setBrush(row.color);
                p.drawEllipse(QPointF(rowRect.left() + 5, rowRect.center().y()), 3.2, 3.2);
            }
            QFont pctFont = p.font(); pctFont.setPixelSize(11.5); pctFont.setWeight(QFont::Bold);
            p.setFont(pctFont); p.setPen(row.active ? QColor("#ffffff") : QColor("#dce6f3"));
            const QString lineText = row.dur + " · " + row.title;
            p.drawText(rowRect.adjusted(13, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(lineText, Qt::ElideRight, int(rowRect.width()) - 17));
            ry += rowH;
        }
    }
}

void MonthlyPlaytimeChart::mouseMoveEvent(QMouseEvent *event) {
    const QRectF plot = plotArea();
    if (!plot.contains(event->pos()) || yearTotalMs_ <= 0) {
        if (hoveredMonth_ != -1) { hoveredMonth_ = -1; hoveredSlice_ = 0; setCursor(Qt::ArrowCursor); update(); }
        return;
    }
    const int m = std::clamp(int((event->pos().x() - plot.left()) / plot.width() * 12.0), 0, 11);
    int slice = 0;
    const auto hits = monthSegments(m, plot, axisScale().maxMs());
    for (const auto &hit : hits) {
        if (hit.rect.contains(event->pos())) { slice = hit.sliceIndex; break; }
    }
    const bool clickable = m < months_.size() && months_[m].totalMs > 0;
    setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (m != hoveredMonth_ || slice != hoveredSlice_) {
        hoveredMonth_ = m;
        hoveredSlice_ = slice;
        update();
    }
}

void MonthlyPlaytimeChart::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || !onGameSelected) { QWidget::mousePressEvent(event); return; }
    if (hoveredMonth_ >= 0 && hoveredMonth_ < months_.size() && !months_[hoveredMonth_].slices.isEmpty()) {
        const int idx = std::clamp(hoveredSlice_, 0, int(months_[hoveredMonth_].slices.size()) - 1);
        const auto id = months_[hoveredMonth_].slices[idx].gameId;
        if (!id.isEmpty()) onGameSelected(id);
    }
}

void MonthlyPlaytimeChart::leaveEvent(QEvent *event) {
    QWidget::leaveEvent(event);
    if (hoveredMonth_ != -1) {
        hoveredMonth_ = -1;
        hoveredSlice_ = 0;
        setCursor(Qt::ArrowCursor);
        update();
    }
}
}
