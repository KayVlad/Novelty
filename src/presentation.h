#pragma once
#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>
#include <QtGui/qimage.h>
#include <QtGui/qicon.h>
#include <QtGui/qevent.h>
#include <QtWidgets/qlistview.h>
#include <QtWidgets/qstyleditemdelegate.h>
#include <functional>
#include <optional>

namespace novelty {
// Cached metadata shown by the library and detail views.
struct GameMetadata {
    QImage cover;
    QString description;
    QStringList tags;
    std::optional<QString> playtime;
    bool remote = false;
};
enum GameRole { StatusRole = Qt::UserRole + 1, LaunchableRole, ManageableRole, CoverRole, SetupPendingRole, RemoteRole, DeveloperRole, HeartbeatRole };
QImage cachedCover(const QString &path);
void paintCover(QPainter &p, const QRectF &rect, const QString &name, const QImage &image, bool remote = false);
void invalidateCover(const QString &path);
QIcon uiIcon(const QString &name);
QString uiAssetPath(const QString &name);
void installComboWheelGuard();
QColor statusColor(const QString &status, bool setupPending = false);
class Cover : public QWidget {
public:
    explicit Cover(QWidget *parent = nullptr);
    void setGame(const QString &name, const GameMetadata &metadata = {});
protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
private:
    void updateCoverHeight();
    QString name_;
    GameMetadata metadata_;
};
class CardDelegate : public QStyledItemDelegate {
public:
    explicit CardDelegate(QObject *parent) : QStyledItemDelegate(parent) {}
    void paint(QPainter *, const QStyleOptionViewItem &, const QModelIndex &) const override;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override;
};
class LibraryRowDelegate : public QStyledItemDelegate {
public:
    explicit LibraryRowDelegate(QObject *parent) : QStyledItemDelegate(parent) {}
    void paint(QPainter *, const QStyleOptionViewItem &, const QModelIndex &) const override;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override;
};
class GameGrid : public QListView {
public:
    explicit GameGrid(QWidget *parent = nullptr);
    std::function<void(const QModelIndex &, const QPoint &)> contextAction;
protected:
    void resizeEvent(QResizeEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
};
} // namespace novelty
