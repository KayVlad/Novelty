#pragma once
#include "playtime_focus.h"
#include <QtCore/qdatetime.h>
#include <QtCore/qfile.h>
#include <QtCore/qhash.h>
#include <QtCore/qjsonarray.h>
#include <QtCore/qlist.h>
#include <QtCore/qstring.h>
#include <optional>

namespace novelty {
class Library;
struct PlaySession {
    QString id, state;
    QDateTime started, ended, checkpoint;
    qint64 durationMs = 0, foregroundMs = 0;
    bool foregroundRecorded = false;
};
struct PlaytimeDay {
    QDate day;
    qint64 foregroundMs = 0, cumulativeMs = 0;
};
struct PlaytimeStats {
    qint64 totalMs = 0, sessions = 0, currentMs = 0;
    qint64 foregroundMs = 0, currentForegroundMs = 0;
    QDateTime lastPlayed, firstPlay;
    bool incompleteForeground = false;
    QString focusStatus;
    QList<PlaytimeDay> days, heatmap;
    bool active = false;
    QList<PlaySession> recent;
};
struct GamePlaytimeSummary {
    QString gameId;
    qint64 foregroundMs = 0, totalMs = 0, sessions = 0;
    QDateTime lastPlayed;
    bool incompleteForeground = false;
};
QHash<QString, GamePlaytimeSummary> playtimeSummaries(const QString &root, const QString &id = {});
struct MonthlyGameSlice {
    QString gameId;
    qint64 foregroundMs = 0;
};
struct AllGamesPlaytimeStats {
    qint64 totalMs = 0, foregroundMs = 0, sessions = 0;
    qint64 yearForegroundMs = 0;
    int year = 0;
    int activeDays = 0;
    int yearActiveDays = 0;
    bool incompleteForeground = false;
    bool active = false;
    QList<int> availableYears;
    QList<PlaytimeDay> days, heatmap;
    QList<QList<MonthlyGameSlice>> months; // 12 entries: index 0 = Jan .. 11 = Dec
    QList<GamePlaytimeSummary> perGame;
};
// LAN pages contain finalized counters and original local calendar days only.
QHash<QString, QString> playtimeRevisions(const QString &root);
QJsonArray playtimePage(const QString &root, const QString &gameId, const QString &after);
int mergePlaytime(const QString &root, const QString &gameId, const QJsonArray &page);
// An explicit nullopt clears this library. An empty game ID is never a wildcard.
void clearPlaytime(const Library &library, const std::optional<QString> &gameId);

// Own short-lived SQLite connections: these never use Library's inherited connection.
void recoverPlaytime(const QString &libraryRoot, const QString &gameId = {});
PlaytimeStats readPlaytime(const QString &libraryRoot, const QString &gameId, int recentLimit = 8, QDate today = QDate::currentDate());
AllGamesPlaytimeStats readAllPlaytime(const QString &libraryRoot, int year = 0, QDate today = QDate::currentDate());
QString formatTrackedTime(qint64 milliseconds, bool seconds = false);
QString formatLastPlayed(const QDateTime &);

// Used only in the detached process monitor. Statistics errors are logged and
// retried, never propagated into launch/save recovery. No background service.
class PlaytimeSession {
public:
    PlaytimeSession(QString libraryRoot, QString gameId, QFile &log);
    ~PlaytimeSession();
    void prepareFocus() noexcept;
    void start() noexcept;
    void checkpoint() noexcept;
    void complete() noexcept;
private:
    void persist(bool completed) noexcept;
    QString root_, game_, id_, boot_, ownerStart_;
    QDateTime started_;
    qint64 startMs_ = -1, lastAttemptMs_ = -1, owner_ = 0;
    QFile &log_;
    bool warned_ = false;
    FocusLedger focus_;
    std::unique_ptr<FocusMonitor> monitor_;
};
}
