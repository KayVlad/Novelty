#include "presentation.h"
#include "app_settings.h"
#include <QtGui/qpainter.h>
#include <QtGui/qevent.h>
#include <QtGui/qpainterpath.h>
#include <QtGui/qtextlayout.h>
#include <QtGui/qimagereader.h>
#include <QtCore/qcache.h>
#include <random>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qsavefile.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qstyle.h>
#include <QtWidgets/qstyleoption.h>
#include <QtWidgets/qscrollbar.h>
#include <algorithm>

namespace novelty {
namespace {
constexpr int landscapeHeight = 160;
constexpr int cardWidth = 220;
constexpr int cardInset = 10;
int cardHeight(int width) { return qRound((width - cardInset) * 4.0 / 3.0) + cardInset; }
void paintStatusDot(QPainter &p, const QPointF &center, QColor color, qreal beat, bool compact = false) {
    const qreal radius = (compact ? 3.5 : 4.0) + beat;
    const qreal glow = (compact ? 6.0 : 7.0) + 3 * beat;
    QColor halo = color;
    halo.setAlpha((compact ? 45 : 48) + qRound(48 * beat));
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawEllipse(center, glow, glow);
    p.setBrush(color.lighter(100 + qRound(30 * beat)));
    p.drawEllipse(center, radius, radius);
}
QCache<QString, QImage> &coverCache() { static QCache<QString, QImage> cache(32 * 1024); return cache; }

QImage renderAsset(const QString &name) {
    QImage img(28, 28, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    if (name == "check" || name == "check-disabled") {
        QPainterPath check;
        check.moveTo(6.5, 14.5);
        check.lineTo(12.0, 20.0);
        check.lineTo(21.5, 8.5);
        p.setPen(QPen(name == "check" ? QColor("#f4f9ff") : QColor("#7b90a8"), 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(check);
    } else if (name == "chevron-down" || name == "chevron-down-disabled") {
        QPainterPath arrow;
        arrow.moveTo(7.0, 10.5);
        arrow.lineTo(14.0, 17.8);
        arrow.lineTo(21.0, 10.5);
        p.setPen(QPen(name == "chevron-down" ? QColor("#9eb5cf") : QColor("#5d738d"), 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(arrow);
    }
    return img;
}

// Give unlinked games a recognizable, repeatable illustration in every view.
void drawLandscape(QPainter &p, const QRectF &r, const QString &name, bool remote) {
    std::minstd_rand random(quint32(qHash(name, 0)));
    const auto sample = [&] { return double(random()) / (double(random.max()) + 1.0); };
    struct Sky { QRgb zenith, horizon, ridge; };
    static constexpr Sky skies[] = {
        {0x172b5a, 0x7ad4d7, 0x12375a}, {0x292852, 0xf2a99c, 0x432d52},
        {0x192956, 0xaf9eeb, 0x352f64}, {0x103246, 0x84d8be, 0x134253},
        {0x28355a, 0xf9cd89, 0x374463}, {0x132657, 0x74b7f1, 0x1d4376}
    };
    const auto sky = skies[random() % std::size(skies)];
    const auto color = [remote](QRgb rgb) {
        return remote ? QColor::fromHsl(0, 0, qGray(rgb)) : QColor::fromRgb(rgb);
    };
    QLinearGradient dusk(r.topLeft(), r.bottomLeft());
    dusk.setColorAt(0, color(sky.zenith));
    dusk.setColorAt(0.56, color(sky.horizon));
    dusk.setColorAt(1, color(sky.ridge));
    p.fillRect(r, dusk);
    p.setPen(Qt::NoPen);
    const auto point = [&](double x, double y) {
        return QPointF(r.left() + r.width() * x, r.top() + r.height() * y);
    };
    const double moonX = 0.22 + sample() * 0.56;
    const auto moon = point(moonX, 0.21 + sample() * 0.15);
    const auto radius = qMin(r.width(), r.height()) * (0.055 + sample() * 0.05);
    QRadialGradient halo(moon, 3.5 * radius);
    halo.setColorAt(0, QColor(255, 255, 255, 105));
    halo.setColorAt(1, QColor(255, 255, 255, 0));
    p.fillRect(r, halo);
    p.setBrush(QColor(255, 255, 255, 224));
    p.drawEllipse(moon, radius, radius);
    if (r.width() > 80) {
        auto stars = random;
        for (int n = 0; n < 36; ++n) {
            const double x = double(stars()) / stars.max();
            const auto star = point(x, 0.4 * stars() / stars.max());
            p.setBrush(QColor(255, 255, 255, 75 + stars() % 145));
            const double size = 0.9 * stars() / stars.max() + 0.35;
            p.drawEllipse(star, size, size);
        }
    }
    for (int layer = 0; layer < 4; ++layer) {
        const double base = 0.48 + 0.09 * layer;
        QPainterPath ridge(point(0, 1));
        for (int n = 0; n <= 12; ++n)
            ridge.lineTo(point(n / 12., base + 0.065 * sample() - 0.085 * qAbs(n - 6) / 6.));
        ridge.lineTo(point(1, 1));
        auto shade = color(sky.ridge).darker(100 + layer * 24);
        shade.setAlpha(96 + layer * 52);
        p.fillPath(ridge, shade);
    }
}

QImage coverImage(const QModelIndex &index) {
    const auto cover = index.data(CoverRole);
    auto image = cover.canConvert<QImage>() ? cover.value<QImage>() : cachedCover(cover.toString());
    if (index.data(RemoteRole).toBool() && !image.isNull()) image = image.convertToFormat(QImage::Format_Grayscale8);
    return image;
}

} // namespace

void paintCover(QPainter &p, const QRectF &r, const QString &name, const QImage &image, bool remote) {
    if (r.width() <= 0 || r.height() <= 0) return;
    p.save(); p.setClipRect(r, Qt::IntersectClip);
    if (!image.isNull()) {
        const double targetRatio = r.width() / r.height();
        const double imageRatio = double(image.width()) / image.height();
        QRectF source(0, 0, image.width(), image.height());
        if (imageRatio > targetRatio) {
            source.setWidth(image.height() * targetRatio);
            source.moveLeft((image.width() - source.width()) / 2);
        } else {
            source.setHeight(image.width() / targetRatio);
            source.moveTop((image.height() - source.height()) / 2);
        }
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, image, source);
    } else {
        drawLandscape(p, r, name, remote);
    }
    p.restore();
}

namespace {
void textLine(QPainter &p, const QRect &r, const QString &text, const QColor &color, QFont::Weight weight = QFont::Normal, int pixels = 14) {
    QFont font = p.font(); font.setPixelSize(pixels); font.setWeight(weight); p.setFont(font); p.setPen(color);
    p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(text, Qt::ElideRight, r.width()));
}
} // namespace

QString uiAssetPath(const QString &name) {
    QString dir = appDataDirectory() + "/cache/ui-v1";
    if (!QDir().mkpath(dir)) dir = QDir::tempPath() + "/novelty-ui-v1";
    QDir().mkpath(dir);
    const QString path = dir + '/' + name + ".png";
    if (!QFileInfo::exists(path)) {
        const QImage img = renderAsset(name);
        if (!img.isNull()) {
            QSaveFile out(path);
            if (out.open(QIODevice::WriteOnly) && img.save(&out, "PNG")) out.commit();
        }
    }
    return path;
}

namespace {
class ComboWheelGuard : public QObject {
public:
    using QObject::QObject;
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Wheel && qobject_cast<QComboBox *>(watched)) {
            event->ignore();
            return true;
        }
        return false;
    }
};
} // namespace

void installComboWheelGuard() {
    if (!qApp || qApp->property("noveltyComboWheelGuard").toBool()) return;
    qApp->setProperty("noveltyComboWheelGuard", true);
    qApp->installEventFilter(new ComboWheelGuard(qApp));
}

QImage cachedCover(const QString &path) {
    if (path.isEmpty()) return {};
    if (auto image = coverCache().object(path)) return *image;
    QImageReader reader(path); reader.setAutoTransform(true);
    auto image = reader.read();
    if (!image.isNull()) coverCache().insert(path, new QImage(image), std::max(1, int(image.sizeInBytes() / 1024)));
    return image;
}
void invalidateCover(const QString &path) { coverCache().remove(path); }

QColor statusColor(const QString &status, bool setupPending) {
    if (setupPending || status == "Starting" || status == "Preparing" || status == "Downloading") return QColor("#8dcfff");
    if (status == "Ready" || status == "Running") return QColor("#83ce9c");
    if (status == "Sync pending" || status == "Save conflict") return QColor("#dfb676");
    if (status.contains("attention", Qt::CaseInsensitive) || status.contains("rename", Qt::CaseInsensitive)) return QColor("#dfb676");
    return QColor("#91a3b8");
}

QIcon uiIcon(const QString &name) {
    const int size = name == "book" ? 256 : 48;
    QPixmap pix(size, size); pix.fill(Qt::transparent);
    QPainter p(&pix); p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24., size / 24.);
    const QColor ink("#dce6f3");
    p.setPen(QPen(ink, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (name == "book") {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#62aff3"));
        p.drawPolygon(QPolygonF{{1, 5}, {11.25, 9.5}, {11.25, 22}, {1, 17.5}});
        p.setBrush(QColor("#98deeb"));
        p.drawPolygon(QPolygonF{{12.75, 9.5}, {23, 5}, {23, 17.5}, {12.75, 22}});
        p.setBrush(QColor("#e2f6ff"));
        p.drawPolygon(QPolygonF{{12, 0}, {13.1, 3}, {16, 4}, {13.1, 5}, {12, 8}, {10.9, 5}, {8, 4}, {10.9, 3}});
    } else if (name == "plus") {
        p.drawLine(QPointF(12, 5.5), QPointF(12, 18.5));
        p.drawLine(QPointF(5.5, 12), QPointF(18.5, 12));
    } else if (name == "grid") {
        for (qreal y : {5.0, 13.5}) for (qreal x : {5.0, 13.5}) p.drawRoundedRect(QRectF(x, y, 5.5, 5.5), 1.4, 1.4);
    } else if (name == "list") {
        for (qreal y : {6.5, 12.0, 17.5}) {
            p.drawEllipse(QPointF(5.2, y), 0.9, 0.9);
            p.drawLine(QPointF(9.5, y), QPointF(19.5, y));
        }
    } else if (name == "search") {
        p.drawEllipse(QRectF(4.5, 4.5, 11.0, 11.0));
        p.drawLine(QPointF(14.2, 14.2), QPointF(19.5, 19.5));
    } else if (name == "play") {
        p.setBrush(ink); p.setPen(Qt::NoPen);
        QPainterPath path; path.moveTo(7.5, 5.0); path.lineTo(19.0, 12.0); path.lineTo(7.5, 19.0); path.closeSubpath();
        p.drawPath(path);
    } else if (name == "trash") {
        p.setPen(QPen(QColor("#e99494"), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(5.5, 6.5), QPointF(18.5, 6.5));
        p.drawLine(QPointF(9.5, 3.8), QPointF(14.5, 3.8));
        p.drawRoundedRect(QRectF(7.2, 6.8, 9.6, 13.2), 1.5, 1.5);
        p.drawLine(QPointF(10.3, 10.2), QPointF(10.3, 16.8));
        p.drawLine(QPointF(13.7, 10.2), QPointF(13.7, 16.8));
    } else if (name == "rescan") {
        p.drawArc(QRectF(4.5, 4.5, 15.0, 15.0), 38 * 16, 275 * 16);
        p.drawLine(QPointF(18.8, 4.8), QPointF(19.6, 10.0));
        p.drawLine(QPointF(19.6, 10.0), QPointF(14.4, 9.3));
    } else if (name == "gear") {
        p.drawEllipse(QRectF(6.5, 6.5, 11.0, 11.0));
        p.drawEllipse(QRectF(10.0, 10.0, 4.0, 4.0));
        for (int a = 0; a < 360; a += 45) {
            p.save(); p.translate(12, 12); p.rotate(a);
            p.drawLine(QPointF(0, -6.8), QPointF(0, -9.8));
            p.restore();
        }
    } else if (name == "manage") {
        for (qreal x : {6.5, 12.0, 17.5}) p.drawLine(QPointF(x, 4.5), QPointF(x, 19.5));
        p.setBrush(QColor("#14263b"));
        p.drawEllipse(QPointF(6.5, 9.2), 2.1, 2.1);
        p.drawEllipse(QPointF(12.0, 15.0), 2.1, 2.1);
        p.drawEllipse(QPointF(17.5, 8.2), 2.1, 2.1);
    } else if (name == "more") {
        p.setBrush(ink); p.setPen(Qt::NoPen);
        for (qreal x : {6.5, 12.0, 17.5}) p.drawEllipse(QPointF(x, 12.0), 1.6, 1.6);
    } else if (name == "hook") {
        p.drawRoundedRect(QRectF(4.5, 5.5, 15.0, 11.0), 2.5, 2.5);
        p.drawLine(QPointF(8.0, 9.5), QPointF(16.0, 9.5));
        p.drawLine(QPointF(8.0, 13.0), QPointF(13.2, 13.0));
        p.drawLine(QPointF(9.0, 16.5), QPointF(7.0, 19.5));
    } else if (name == "folder") {
        QPainterPath path;
        path.moveTo(4.0, 7.2); path.lineTo(9.2, 7.2); path.lineTo(11.0, 9.2);
        path.lineTo(20.0, 9.2); path.lineTo(20.0, 18.2); path.lineTo(4.0, 18.2); path.closeSubpath();
        p.drawPath(path);
    } else if (name == "stats") {
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(4.5, 13.0, 3.6, 6.2), 1.0, 1.0);
        p.drawRoundedRect(QRectF(10.2, 8.8, 3.6, 10.4), 1.0, 1.0);
        p.drawRoundedRect(QRectF(15.9, 5.0, 3.6, 14.2), 1.0, 1.0);
    }
    return QIcon(pix);
}

Cover::Cover(QWidget *parent) : QWidget(parent) { setFixedHeight(landscapeHeight); setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); }
void Cover::updateCoverHeight() {
    const auto &image = metadata_.cover;
    const int height = image.isNull() || width() < 1 ? landscapeHeight : qMax(1, qRound(double(width()) * image.height() / image.width()));
    if (this->height() != height) setFixedHeight(height);
}
void Cover::setGame(const QString &name, const GameMetadata &metadata) {
    name_ = name; metadata_ = metadata; updateCoverHeight(); update();
}
void Cover::resizeEvent(QResizeEvent *event) { QWidget::resizeEvent(event); updateCoverHeight(); }
void Cover::paintEvent(QPaintEvent *) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath clip; clip.addRoundedRect(rect(), 8, 8); p.setClipPath(clip);
    if (metadata_.cover.isNull()) paintCover(p, rect(), name_, {}, metadata_.remote);
    else p.drawImage(rect(), metadata_.cover);
    p.setClipping(false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(122, 174, 219, 44), 1.0));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
}

QSize CardDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const {
    if (const auto view = qobject_cast<const QListView *>(option.widget)) return view->gridSize();
    return QSize(cardWidth, cardHeight(cardWidth));
}

void CardDelegate::paint(QPainter *painter, const QStyleOptionViewItem &o, const QModelIndex &i) const {
    auto &p = *painter; p.save(); p.setRenderHint(QPainter::Antialiasing);
    const auto r = o.rect.adjusted(5, 5, -5, -5);
    const bool selected = o.state & QStyle::State_Selected;
    const bool hovered = o.state & QStyle::State_MouseOver;

    if (selected) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(98, 164, 220, 32));
        p.drawRoundedRect(r.adjusted(-2, -2, 2, 2), 10, 10);
    }

    p.setBrush(QColor("#112136"));
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(r, 8, 8);

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(QRectF(r).adjusted(1.0, 1.0, -1.0, -1.0), 7.2, 7.2);
    p.setClipPath(clip);

    const bool remote = i.data(RemoteRole).toBool();
    paintCover(p, r, i.data().toString(), coverImage(i), remote);

    // Subtle luminous top sheen on hover/selection
    if (hovered || selected) {
        QLinearGradient sheen(r.topLeft(), QPointF(r.left(), r.top() + r.height() * 0.28));
        sheen.setColorAt(0.0, QColor(140, 198, 245, selected ? 28 : 18));
        sheen.setColorAt(1.0, QColor(140, 198, 245, 0));
        p.fillRect(r, sheen);
    }

    // Anchor the gradient to the captions so contrast holds across grid sizes.
    QLinearGradient fade(QPointF(r.left(), r.bottom() - 132), r.bottomLeft());
    fade.setColorAt(0.0, QColor(7, 16, 30, 0));
    fade.setColorAt(0.40, QColor(7, 16, 30, 192));
    fade.setColorAt(0.88, QColor(8, 18, 33, 242));
    fade.setColorAt(1.0, QColor(9, 20, 36, 252));
    p.fillRect(r, fade);

    // Remote covers are also marked in text.
    if (remote) {
        const QRectF badge(r.right() - 46, r.top() + 9, 36, 19);
        p.setPen(QPen(QColor(146, 184, 218, 95), 1));
        p.setBrush(QColor(10, 22, 38, 205));
        p.drawRoundedRect(badge, 9.5, 9.5);
        QFont badgeFont = p.font(); badgeFont.setPixelSize(10); badgeFont.setWeight(QFont::DemiBold);
        p.setFont(badgeFont); p.setPen(QColor("#cfe2f5"));
        p.drawText(badge, Qt::AlignCenter, "LAN");
    }
    p.restore();

    // Card outline
    p.setBrush(Qt::NoBrush);
    if (selected) p.setPen(QPen(QColor(o.state & QStyle::State_HasFocus ? "#bdeaff" : "#71c2ff"), 2.5));
    else if (hovered) p.setPen(QPen(QColor("#4e7fae"), 1.3));
    else p.setPen(QPen(QColor("#243954"), 1.0));
    p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);

    // Let Qt find a natural line break for long titles, including Japanese text.
    const auto title = i.data().toString().simplified();
    const int textWidth = r.width() - 24;
    QFont titleFont = o.font;
    titleFont.setPixelSize(15);
    titleFont.setWeight(QFont::DemiBold);
    QTextLayout lines(title, titleFont);
    QTextOption wrap;
    wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    lines.setTextOption(wrap);
    lines.beginLayout();
    auto first = lines.createLine();
    if (first.isValid()) first.setLineWidth(textWidth);
    const int split = first.isValid() ? first.textLength() : 0;
    lines.endLayout();
    const QRect titleLine(r.left() + 12, r.bottom() - 61, textWidth, 22);
    if (split > 0 && split < title.size())
        textLine(p, titleLine.translated(0, -21), title.left(split).trimmed(), QColor("#f2f7fd"), QFont::DemiBold, 15);
    textLine(p, titleLine, split < title.size() ? title.mid(split).trimmed() : title, QColor("#f2f7fd"), QFont::DemiBold, 15);
    const QString developer = i.data(DeveloperRole).toString();
    const QString subtitle = (remote || developer.isEmpty()) ? i.data(StatusRole).toString() : developer;
    textLine(p, QRect(r.left() + 12, r.bottom() - 37, r.width() - 46, 20), subtitle, QColor("#b7cce3"), QFont::Normal, 13);

    const QColor dotColor = statusColor(i.data(StatusRole).toString(), i.data(SetupPendingRole).toBool());
    paintStatusDot(p, {qreal(r.right() - 18), qreal(r.bottom() - 27)}, dotColor, i.data(HeartbeatRole).toReal());
    p.restore();
}

QSize LibraryRowDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const {
    QSize base = QStyledItemDelegate::sizeHint(option, index);
    const QString text = index.data(Qt::DisplayRole).toString();
    QFont f = option.font;
    f.setPixelSize(index.column() == 1 ? 12 : index.column() == 2 ? 13 : 14);
    f.setWeight(QFont::Medium);
    const int textW = QFontMetrics(f).horizontalAdvance(text);
    if (index.column() == 1) return QSize(std::min(158, textW + 38), 46);
    if (index.column() == 2) return QSize(std::min(175, textW + 46), 46);
    return QSize(base.width(), 46);
}

void LibraryRowDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const {
    auto &p = *painter;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);

    bool selected = option.state & QStyle::State_Selected;
    if (!selected) {
        if (const auto *view = qobject_cast<const QAbstractItemView *>(option.widget)) {
            if (const auto *sm = view->selectionModel()) {
                const auto cur = sm->currentIndex();
                if (cur.isValid() && cur.row() == index.row() && sm->hasSelection()) selected = true;
            }
        }
    }
    const bool hovered = option.state & QStyle::State_MouseOver;
    const QRect r = option.rect;

    QColor bg = (index.row() % 2 == 0) ? QColor("#0f1e33") : QColor("#12233a");
    if (hovered) bg = QColor("#182d47");
    if (selected) bg = QColor("#1d3c5e");
    p.fillRect(r, bg);

    // Crisp bottom row divider
    p.setPen(QPen(QColor("#1a2f4a"), 1));
    p.drawLine(r.bottomLeft(), r.bottomRight());

    // VNDB left accent bar on selected row
    if (selected && index.column() == 0) {
        p.fillRect(QRect(r.left(), r.top() + 3, 3, r.height() - 6), QColor("#62a4dc"));
    }

    const QString text = index.data(Qt::DisplayRole).toString();
    const bool remote = index.data(RemoteRole).toBool();

    if (index.column() == 0) {
        QFont f = option.font;
        f.setPixelSize(14);
        f.setWeight(selected ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(selected ? QColor("#f2f7ff") : QColor("#dce6f3"));
        const int rightReserve = remote ? 54 : 12;
        const QRectF thumbnail(r.left() + 12, r.center().y() - 16, 25, 33);
        p.save();
        QPainterPath clip; clip.addRoundedRect(thumbnail, 3, 3);
        p.setClipPath(clip, Qt::IntersectClip);
        paintCover(p, thumbnail, text, coverImage(index), remote);
        p.restore();
        const QRect textRect = r.adjusted(48, 0, -rightReserve, 0);
        p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(text, Qt::ElideRight, textRect.width()));
        if (remote) {
            const QRectF badge(r.right() - 46, r.center().y() - 9, 36, 18);
            p.setPen(QPen(QColor("#385578"), 1));
            p.setBrush(QColor("#13253c"));
            p.drawRoundedRect(badge, 9, 9);
            QFont bf = option.font; bf.setPixelSize(10); bf.setWeight(QFont::DemiBold);
            p.setFont(bf); p.setPen(QColor("#b6cce3"));
            p.drawText(badge, Qt::AlignCenter, "LAN");
        }
    } else if (index.column() == 1) {
        QFont f = option.font;
        f.setPixelSize(12);
        f.setWeight(QFont::Medium);
        p.setFont(f);
        if (text.isEmpty() || text == "—") {
            p.setPen(QColor("#69809b"));
            p.drawText(r.adjusted(10, 0, -10, 0), Qt::AlignLeft | Qt::AlignVCenter, "—");
        } else {
            const int textW = p.fontMetrics().horizontalAdvance(text);
            const QRectF pill(r.left() + 8, r.center().y() - 11, std::min<qreal>(r.width() - 16, textW + 18), 22);
            p.setPen(QPen(selected ? QColor("#3d658f") : QColor("#253c59"), 1));
            p.setBrush(selected ? QColor("#23476d") : QColor("#162942"));
            p.drawRoundedRect(pill, 5, 5);
            p.setPen(selected ? QColor("#d6e7f8") : QColor("#9db4ce"));
            p.drawText(pill.adjusted(8, 0, -8, 0), Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(text, Qt::ElideRight, int(pill.width()) - 16));
        }
    } else {
        const QColor dotColor = statusColor(index.data(StatusRole).toString(), index.data(SetupPendingRole).toBool());
        paintStatusDot(p, QPointF(r.left() + 14, r.center().y()), dotColor, index.data(HeartbeatRole).toReal(), true);

        QFont f = option.font;
        f.setPixelSize(13);
        f.setWeight(QFont::Medium);
        p.setFont(f);
        p.setPen(dotColor);
        const QRect textRect = r.adjusted(26, 0, -12, 0);
        p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(text, Qt::ElideRight, textRect.width()));
    }
    p.restore();
}

GameGrid::GameGrid(QWidget *parent) : QListView(parent) {
    setObjectName("gameGrid"); setViewMode(QListView::IconMode); setResizeMode(QListView::Adjust);
    setMovement(QListView::Static); setWrapping(true); setUniformItemSizes(true); setSpacing(0);
    setSelectionMode(QAbstractItemView::SingleSelection); setEditTriggers(QAbstractItemView::NoEditTriggers);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMouseTracking(true); viewport()->setMouseTracking(true);
    setItemDelegate(new CardDelegate(this)); setGridSize(QSize(cardWidth, cardHeight(cardWidth)));
}
void GameGrid::resizeEvent(QResizeEvent *event) {
    QListView::resizeEvent(event);
    // QListView reserves scrollbar space for icon layout even before the bar appears.
    // Use that stable budget, leaving a pixel for its inclusive wrapping boundary.
    const int scrollbar = std::max(verticalScrollBar()->sizeHint().width(),
                                  style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, verticalScrollBar()));
    const int width = std::max(1, maximumViewportSize().width() - scrollbar - 2 * frameWidth() - 1);
    const int columns = std::max(1, width / 210);
    const int cellWidth = std::max(1, width / columns);
    const QSize cell(cellWidth, cardHeight(cellWidth));
    if (gridSize() != cell) setGridSize(cell);
}
void GameGrid::contextMenuEvent(QContextMenuEvent *event) {
    const auto index = indexAt(event->pos());
    if (!index.isValid() || (!index.data(ManageableRole).toBool() && !index.data(RemoteRole).toBool()) || !contextAction) return;
    contextAction(index, event->globalPos());
    event->accept();
}
} // namespace novelty
