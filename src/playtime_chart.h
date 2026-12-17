#pragma once
#include "playtime.h"
#include <QtGui/qcolor.h>
#include <QtGui/qimage.h>
#include <QtWidgets/qwidget.h>
#include <functional>

namespace novelty {
class PlaytimeChart final : public QWidget {
public:
    explicit PlaytimeChart(QWidget *parent = nullptr);
    void setDays(const QList<PlaytimeDay> &days);
    double dailyAxisHours() const;
    double cumulativeAxisHours() const;
protected:
    void paintEvent(QPaintEvent *) override;
    bool event(QEvent *) override;
private:
    QList<PlaytimeDay> days_;
};

class PlaytimeHeatmap final : public QWidget {
public:
    explicit PlaytimeHeatmap(QWidget *parent = nullptr);
    void setDays(const QList<PlaytimeDay> &days);
protected:
    void paintEvent(QPaintEvent *) override;
    bool event(QEvent *) override;
private:
    QList<PlaytimeDay> days_;
    QRectF cellRect(QDate day) const;
};

struct MonthlySliceDisplay {
    QString gameId;
    QString title;
    qint64 ms = 0;
    QColor color;
    QImage cover;
};

struct MonthlyBarDisplay {
    int month = 1; // 1..12
    qint64 totalMs = 0;
    QList<MonthlySliceDisplay> slices;
};

class MonthlyPlaytimeChart final : public QWidget {
public:
    explicit MonthlyPlaytimeChart(QWidget *parent = nullptr);
    void setYearData(int year, qint64 yearTotalMs, const QList<MonthlyBarDisplay> &months);
    void setHoveredMonth(int monthIndex, int sliceIndex = 0);
    int hoveredMonth() const { return hoveredMonth_; }
    std::function<void(const QString &gameId)> onGameSelected;
protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
private:
    struct SegmentHit {
        QRectF rect;
        int sliceIndex = 0;
    };
    struct MonthlyAxis {
        double maxUnits = 4.0;
        double unitMs = 3600000.0;
        bool minutes = false;
        double maxMs() const { return maxUnits * unitMs; }
    };
    QRectF plotArea() const;
    MonthlyAxis axisScale() const;
    QList<SegmentHit> monthSegments(int monthIndex, const QRectF &plot, double maxMs) const;
    int year_ = QDate::currentDate().year();
    qint64 yearTotalMs_ = 0;
    QList<MonthlyBarDisplay> months_;
    int hoveredMonth_ = -1;
    int hoveredSlice_ = 0;
};
}
