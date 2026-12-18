#include "window.h"
#include "playtime.h"
#include "playtime_chart.h"
#include <QtWidgets/qtabwidget.h>
#include <QtWidgets/qcombobox.h>
#include "app_settings.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qlistwidget.h>
#include <QtGui/qevent.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qset.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qthread.h>
#include <QtSql/qsqldatabase.h>
#include <QtSql/qsqlquery.h>
#include <cstdio>
#include <stdexcept>
using namespace novelty;
namespace {
void require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
void file(const QString &path, const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath()); QFile output(path);
    require(output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size(), "fixture file");
}
bool waitFor(const std::function<bool()> &predicate, int limit = 7000) {
    QElapsedTimer clock; clock.start();
    while (clock.elapsed() < limit) { QCoreApplication::processEvents(); if (predicate()) return true; QThread::msleep(10); }
    return false;
}
QString label(Window &window, const char *name) {
    const auto field = window.findChild<QLabel *>(name);
    require(field, "missing playtime label"); return field->text();
}
void confirmReset(QPushButton *action, bool all, const QString &expectedPath, int cancelAt = 0) {
    QObject driver;
    int step = 0;
    bool valid = true;
    std::function<void()> inspect = [&] {
        auto prompt = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!prompt || prompt->objectName() != "clearPlaytimePrompt") {
            valid = false;
            if (prompt) prompt->reject();
            return;
        }
        ++step;
        auto box = prompt->findChild<QCheckBox *>("confirmClearPlaytime");
        auto proceed = prompt->findChild<QPushButton *>("commitClearPlaytime");
        if (!box || !proceed) { valid = false; prompt->reject(); return; }
        valid &= !box->isChecked() && !proceed->isEnabled();
        if (step == 1) {
            const auto detail = prompt->findChild<QLabel *>("clearPlaytimeDetail");
            valid &= detail && detail->text().split('\n').contains(expectedPath);
        }
        if (step == 2) valid &= prompt->windowTitle() == "Why would you do this?" &&
                                box->text() == "I'm not drunk" && proceed->text() == "Delete";
        const auto preview = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR");
        if (!preview.isEmpty()) prompt->grab().save(preview + (step == 2 ? "/stats-final.png" :
                                                               all ? "/stats-clear-all.png" : "/stats-clear-game.png"));
        box->click(); valid &= proceed->isEnabled();
        box->click(); valid &= !proceed->isEnabled();
        if (step == cancelAt) { prompt->reject(); return; }
        box->click();
        if (all && step == 1) QTimer::singleShot(0, &driver, inspect);
        proceed->click();
    };
    QTimer::singleShot(0, &driver, inspect);
    action->click();
    require(valid && step == (cancelAt ? cancelAt : all ? 2 : 1), "clear confirmation gates failed");
}
void inspectPlaytime(Window &window, bool empty, bool unmeasured, const QString &name) {
    bool okay = false;
    QTimer::singleShot(0, &window, [&] {
        auto dialog = window.findChild<QDialog *>("statsDialog"); if (!dialog) return;
        auto tabs = dialog->findChild<QTabWidget *>("statsTabs"); tabs->setCurrentIndex(0);
        const auto chart = dialog->findChild<QWidget *>("playtimeChart");
        const auto heatmap = dialog->findChild<QWidget *>("playtimeHeatmap");
        const auto notice = dialog->findChild<QLabel *>("statisticsNotice");
        const auto total = dialog->findChild<QLabel *>("statisticsTotal");
        okay = chart && heatmap && notice && total && chart->isVisible() == (!empty && !unmeasured) && heatmap->isVisible() == chart->isVisible() &&
            (empty ? notice->text() == "No recorded sessions." : unmeasured ? total->text() == "Unmeasured" : total->text() != "Unmeasured");
        const auto directory = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR");
        if (!directory.isEmpty()) for (const auto size : {QSize(960,680), QSize(760,560)}) {
            dialog->resize(size); QCoreApplication::processEvents();
            okay &= dialog->grab().save(directory + '/' + name + (size.width() == 760 ? "-small" : "") + ".png");
        }
        dialog->reject();
    });
    window.stats(); require(okay, "playtime empty/unmeasured/measured presentation incorrect");
}
}
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    try {
        require(argc == 2, "launcher argument"); QTemporaryDir temp;
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temp.path() + "/app"));
        setAppSetting("autoGeUpdates", false);
        const auto root = temp.path() + "/Games", executable = root + "/Game/play.sh";
        file(executable, "#!/bin/sh\nsleep 4\n");
        QFile::setPermissions(executable, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Library library(root); library.import({inspect(root + "/Game")}, {});
        auto game = library.games().first(); game.metadata = {{"expected_play_time", "12 hours"}}; library.save(game);
        {
            Window window(root, QString::fromLocal8Bit(argv[1])); window.show();
            require(waitFor([&] { return label(window, "gameLastPlayed") == "Never"; }), "new game last played");
            require(label(window, "gameTimePlayed") == "0m" && label(window, "metadataPlaytime") == "12 hours", "actual/expected playtime are distinct");
            require(!window.findChild<QLabel *>("gameTimePlayed")->isVisible(), "unplayed game must hide time played");
            inspectPlaytime(window, true, false, "stats-playtime-empty");
            window.launch();
            require(waitFor([&] { return readPlaytime(root, game.id).active; }), "GUI did not start a tracked session");
            for (const auto &scope : {std::optional<QString>(game.id), std::optional<QString>()}) {
                bool blocked = false;
                try { clearPlaytime(library, scope); } catch (const std::exception &) { blocked = true; }
                require(blocked && readPlaytime(root, game.id).active, "active session was erased");
            }
            auto play = window.findChild<QPushButton *>("detailPrimaryAction");
            require(waitFor([&] { return label(window, "libraryNotice") == "Playing " + game.name &&
                play && play->text() == "Running" && !play->isEnabled(); }), "launcher did not switch from Starting to Running");
            require(waitFor([&] { return label(window, "gameLastPlayed") == "Today"; }), "last played does not update live");
        } // Close the GUI while the existing detached monitor and real subprocess run.
        require(readPlaytime(root, game.id).active, "closing GUI stopped tracking");
        require(waitFor([&] { const auto stats = readPlaytime(root, game.id); return stats.sessions == 1 && !stats.active; }), "session did not complete after GUI shutdown");
        require(readPlaytime(root, game.id).totalMs >= 3900, "GUI shutdown lost session duration");
        {
            Window reopened(root, QString::fromLocal8Bit(argv[1])); reopened.show();
            require(waitFor([&] { return label(reopened, "gameLastPlayed") == "Today"; }), "reopened GUI did not read tracked history");
            require(label(reopened, "gameTimePlayed") == "0m" && label(reopened, "metadataPlaytime") == "12 hours", "reopened totals or expected time changed");
            require(!reopened.findChild<QLabel *>("gameTimePlayed")->isVisible(), "opened time alone must not show measured playtime");
            bool inspected = false;
            QTimer::singleShot(0, &reopened, [&] {
                auto dialog = reopened.findChild<QDialog *>("statsDialog");
                if (dialog) {
                    const auto count = dialog->findChild<QLabel *>("statisticsCount");
                    const auto history = dialog->findChild<QListWidget *>("statisticsHistory");
                    const auto tabs = dialog->findChild<QTabWidget *>("statsTabs");
                    const auto chart = dialog->findChild<QWidget *>("playtimeChart");
                    const auto heatmap = dialog->findChild<QWidget *>("playtimeHeatmap");
                    const auto monthly = dialog->findChild<QWidget *>("monthlyPlaytimeChart");
                    inspected = tabs && tabs->count() == 2 && tabs->tabText(0) == "Game" && tabs->tabText(1) == "All Games" &&
                        chart && heatmap && monthly && count && count->text() == "1" && history && history->count() == 1 && !history->item(0)->text().contains("completed");
                    dialog->reject();
                }
            });
            reopened.stats(); require(inspected, "Stats dialog tabs/history missing");
            const auto stats = readPlaytime(root, game.id);
            inspectPlaytime(reopened, false, stats.incompleteForeground && stats.foregroundMs == 0, "stats-playtime-unmeasured");
        }
        // A fully observed zero remains a measured zero; do not confuse it with missing tracking.
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", "presentation-fixture");
            database.setDatabaseName(root + "/.novelty/library.sqlite"); require(database.open(), "open presentation fixture");
            QSqlQuery query(database);
            require(query.exec("UPDATE play_focus SET foreground_ms=0, observed_ms=(SELECT elapsed_ms FROM play_sessions WHERE play_sessions.session_id=play_focus.session_id)"), "measured zero fixture");
            query.finish(); database.close();
        }
        QSqlDatabase::removeDatabase("presentation-fixture");
        {
            Window measured(root, QString::fromLocal8Bit(argv[1])); measured.show();
            inspectPlaytime(measured, false, false, "stats-playtime-measured-zero");
        }
        // Multi-game monthly Replay fixture + All Games Stats verification & preview
        {
            const auto multiRoot = temp.path() + "/MonthlyGames";
            file(multiRoot + "/Kugayama Shiori's Death Diary/play.sh", "#!/bin/sh\n");
            QFile::setPermissions(multiRoot + "/Kugayama Shiori's Death Diary/play.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            file(multiRoot + "/Dokyusei Bangin Summer/play.sh", "#!/bin/sh\n");
            QFile::setPermissions(multiRoot + "/Dokyusei Bangin Summer/play.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            file(multiRoot + "/White Album 2/play.sh", "#!/bin/sh\n");
            QFile::setPermissions(multiRoot + "/White Album 2/play.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            Library multiLib(multiRoot);
            multiLib.import(discover(multiRoot), {});
            QString gameA, gameB, gameC;
            for (const auto &g : multiLib.games()) {
                if (g.name.contains("Dokyusei")) gameA = g.id;
                else if (g.name.contains("Kugayama")) gameB = g.id;
                else gameC = g.id;
            }
            require(!gameA.isEmpty() && !gameB.isEmpty() && !gameC.isEmpty(), "multi-game stats fixture");
            auto renamed = multiLib.game(gameB);
            renamed.name = "Death Diary";
            multiLib.save(renamed);
            {
                auto db = QSqlDatabase::addDatabase("QSQLITE", "monthly-fixture");
                db.setDatabaseName(multiRoot + "/.novelty/library.sqlite"); require(db.open(), "open monthly fixture");
                QSqlQuery q(db);
                require(q.exec("CREATE TABLE IF NOT EXISTS play_sessions (session_id TEXT PRIMARY KEY, game_id TEXT NOT NULL, started_utc TEXT NOT NULL, elapsed_ms INTEGER NOT NULL, ended_utc TEXT, state TEXT NOT NULL, checkpoint_utc TEXT NOT NULL, start_monotonic_ms INTEGER NOT NULL, boot_id TEXT NOT NULL, owner_pid INTEGER NOT NULL, owner_start_ticks TEXT NOT NULL)"), "create sessions");
                require(q.exec("CREATE TABLE IF NOT EXISTS play_focus (session_id TEXT PRIMARY KEY, foreground_ms INTEGER NOT NULL, observed_ms INTEGER NOT NULL, status TEXT NOT NULL)"), "create focus");
                require(q.exec("CREATE TABLE IF NOT EXISTS play_focus_days (session_id TEXT NOT NULL, local_day TEXT NOT NULL, elapsed_ms INTEGER NOT NULL, PRIMARY KEY(session_id,local_day))"), "create focus days");
                const int yr = QDate::currentDate().year();
                const auto addDay = [&](const QString &sid, const QString &gid, int month, int day, qint64 ms) {
                    const QString isoDay = QDate(yr, month, day).toString(Qt::ISODate);
                    const QString isoUtc = isoDay + "T12:00:00.000Z";
                    q.prepare("INSERT INTO play_sessions VALUES(?,?,?,?,?,'completed',?,0,'b',1,'1')");
                    q.addBindValue(sid); q.addBindValue(gid); q.addBindValue(isoUtc); q.addBindValue(ms); q.addBindValue(isoUtc); q.addBindValue(isoUtc);
                    require(q.exec(), "insert session");
                    q.prepare("INSERT INTO play_focus VALUES(?,?,?,'ok')");
                    q.addBindValue(sid); q.addBindValue(ms); q.addBindValue(ms);
                    require(q.exec(), "insert focus");
                    q.prepare("INSERT INTO play_focus_days VALUES(?,?,?)");
                    q.addBindValue(sid); q.addBindValue(isoDay); q.addBindValue(ms);
                    require(q.exec(), "insert focus day");
                };
                addDay("m1", gameA, 6, 12, 5400000);
                addDay("m2", gameB, 6, 14, 3600000);
                addDay("m3", gameA, 7, 10, 42000000);
                addDay("m4", gameB, 7, 18, 4200000);
                addDay("m5", gameC, 7, 22, 1800000);
                addDay("m6", gameA, 8, 8, 25000000);
                addDay("m7", gameB, 8, 16, 2000000);
                addDay("m8", gameB, 9, 4, 3600000);
                addDay("m9", gameC, 10, 9, 7200000);
                addDay("m10", gameC, 11, 12, 9000000);
                addDay("m11", gameC, 12, 5, 11000000);
                // Orphaned session for a removed game ID must not leak raw IDs into All Games stats.
                addDay("m_orphan", "99999999", 8, 20, 18000000);
                q.finish(); db.close();
            }
            QSqlDatabase::removeDatabase("monthly-fixture");

            const auto all = readAllPlaytime(multiRoot, QDate::currentDate().year());
            require(all.months.size() == 12 && all.months[6].size() == 3 && all.months[7].size() == 2 && all.perGame.size() == 3 && all.yearForegroundMs > 100000000,
                    "readAllPlaytime monthly aggregation or orphan filtering incorrect");

            Window multi(multiRoot, QString::fromLocal8Bit(argv[1])); multi.show();
            bool verifiedStats = false;
            QTimer::singleShot(0, &multi, [&] {
                auto dialog = multi.findChild<QDialog *>("statsDialog");
                if (!dialog) return;
                auto tabs = dialog->findChild<QTabWidget *>("statsTabs");
                auto selector = dialog->findChild<QComboBox *>("statsGameSelector");
                auto monthly = dynamic_cast<MonthlyPlaytimeChart *>(dialog->findChild<QWidget *>("monthlyPlaytimeChart"));
                auto topList = dialog->findChild<QListWidget *>("topGamesList");
                require(tabs && selector && monthly && topList, "stats controls missing");
                require(selector->count() == 3, "game switcher missing library titles");
                selector->setCurrentIndex(selector->findData(gameA));
                const int beforeWheel = selector->currentIndex();
                QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(selector, &wheel);
                require(selector->currentIndex() == beforeWheel && !wheel.isAccepted(), "wheel scroll must not change combo box selection");
                QCoreApplication::processEvents();
                const auto preview = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR");
                if (!preview.isEmpty()) dialog->grab().save(preview + "/stats-game-tab.png");
                tabs->setCurrentIndex(1);
                monthly->setHoveredMonth(7, 0); // Hover August to show the Steam Replay-style breakdown card
                QCoreApplication::processEvents();
                if (!preview.isEmpty()) dialog->grab().save(preview + "/stats-all-games-tab.png");
                verifiedStats = dialog->findChild<QLabel *>("allStatsTitles")->text() == "3 / 3" && topList->count() == 3;
                auto one = dialog->findChild<QPushButton *>("clearGamePlaytime");
                auto every = dialog->findChild<QPushButton *>("clearAllPlaytime");
                require(one && every && !one->isVisible() && every->isVisible(), "wrong library clear controls");
                tabs->setCurrentIndex(0);
                selector->setCurrentIndex(selector->findData(gameB));
                require(one->isVisible() && !every->isVisible(), "wrong game clear controls");
                confirmReset(one, false, renamed.folder, 1);
                require(readPlaytime(multiRoot, gameB).sessions == 4, "cancel removed sessions");
                confirmReset(one, false, renamed.folder);
                require(!one->isEnabled() && label(multi, "statisticsCount") == "0" &&
                        readPlaytime(multiRoot, gameB).sessions == 0 && readPlaytime(multiRoot, gameA).sessions == 3 &&
                        readPlaytime(multiRoot, gameC).sessions == 4,
                        "game clear ignored Stats selector or left stale totals");
                {
                    auto db = QSqlDatabase::addDatabase("QSQLITE", "after-game-clear");
                    db.setDatabaseName(multiRoot + "/.novelty/library.sqlite");
                    db.setConnectOptions("QSQLITE_OPEN_READONLY");
                    require(db.open(), "open library after game clear");
                    QSqlQuery query(db);
                    for (const auto table : {"play_sessions", "play_focus", "play_focus_days", "cleared_play_sessions"}) {
                        require(query.exec(QString("SELECT session_id FROM %1 WHERE session_id != 'm_orphan'").arg(table)),
                                "read session IDs after game clear");
                        QSet<QString> ids;
                        while (query.next()) ids.insert(query.value(0).toString());
                        const QSet<QString> kept{"m1", "m3", "m5", "m6", "m9", "m10", "m11"};
                        const QSet<QString> cleared{"m2", "m4", "m7", "m8"};
                        require(ids == (QString(table) == "cleared_play_sessions" ? cleared : kept),
                                "single-game clear affected the wrong session IDs");
                    }
                }
                QSqlDatabase::removeDatabase("after-game-clear");
                tabs->setCurrentIndex(1);
                require(label(multi, "allStatsTitles") == "2 / 3" && topList->count() == 2, "stale library totals");
                confirmReset(every, true, multiRoot, 1);
                confirmReset(every, true, multiRoot, 2);
                require(readAllPlaytime(multiRoot).sessions == 7, "cancel cleared all sessions");
                confirmReset(every, true, multiRoot);
                require(!every->isEnabled() && label(multi, "allStatsSessions") == "0" &&
                        topList->count() == 0 && multiLib.games().size() == 3, "all-game clear failed");
                dialog->reject();
            });
            multi.stats(gameA, false);
            require(verifiedStats, "All Games stats tab or game switcher failed");
            {
                auto db = QSqlDatabase::addDatabase("QSQLITE", "after-clear");
                db.setDatabaseName(multiRoot + "/.novelty/library.sqlite");
                require(db.open(), "open cleared library");
                QSqlQuery query(db);
                for (const auto table : {"play_sessions", "play_focus", "play_focus_days"})
                    require(query.exec(QString("SELECT COUNT(*) FROM ") + table) && query.next() &&
                            query.value(0).toInt() == 0, "leftover playtime records");
            }
            QSqlDatabase::removeDatabase("after-clear");
            require(readPlaytime(root, game.id).sessions == 1, "clear crossed into a different library");
        }
        {
            PlaytimeChart chart; chart.resize(700,300);
            chart.setDays({{QDate(2026,1,1),3600000,360000000},{QDate(2026,1,2),0,360000000}});
            require(chart.dailyAxisHours() == 1 && chart.cumulativeAxisHours() == 100, "chart axes must scale independently");
            require(!chart.grab().isNull(), "native chart painting failed");
            PlaytimeHeatmap heatmap; heatmap.resize(800,160); heatmap.setDays(readPlaytime(root,game.id).heatmap);
            require(!heatmap.grab().isNull(), "native heatmap painting failed");
        }
        game = library.game(game.id); game.backend = "steam"; game.steamId = "123"; library.save(game);
        {
            Window steam(root, QString::fromLocal8Bit(argv[1])); steam.show();
            require(waitFor([&] { return label(steam, "gameLastPlayed") == "Today"; }), "Steam selection lost recorded history");
        }
        std::puts("PASS: live actual playtime, expected metadata, GUI shutdown/restart, Stats dialog (Game + All Games monthly chart) and Steam availability");
        return 0;
    } catch (const std::exception &error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
