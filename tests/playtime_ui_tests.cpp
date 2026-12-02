#include "window.h"
#include "playtime.h"
#include "playtime_chart.h"
#include <QtWidgets/qtabwidget.h>
#include "app_settings.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qlistwidget.h>
#include <QtCore/qtemporarydir.h>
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
void inspectPlaytime(Window &window, bool empty, bool unmeasured, const QString &name) {
    bool okay = false;
    QTimer::singleShot(0, &window, [&] {
        auto dialog = window.findChild<QDialog *>("manageDialog"); if (!dialog) return;
        auto tabs = dialog->findChild<QTabWidget *>("manageTabs"); tabs->setCurrentIndex(2);
        const auto chart = dialog->findChild<QWidget *>("playtimeChart");
        const auto heatmap = dialog->findChild<QWidget *>("playtimeHeatmap");
        const auto notice = dialog->findChild<QLabel *>("statisticsNotice");
        const auto total = dialog->findChild<QLabel *>("statisticsTotal");
        okay = chart && heatmap && notice && total && chart->isVisible() == (!empty && !unmeasured) && heatmap->isVisible() == chart->isVisible() &&
            (empty ? notice->text() == "No recorded sessions." : unmeasured ? total->text() == "Unmeasured" : total->text() != "Unmeasured");
        const auto directory = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR");
        if (!directory.isEmpty()) for (const auto size : {QSize(860,650), QSize(760,560)}) {
            dialog->resize(size); QCoreApplication::processEvents();
            okay &= dialog->grab().save(directory + '/' + name + (size.width() == 760 ? "-small" : "") + ".png");
        }
        dialog->reject();
    });
    window.manage(); require(okay, "playtime empty/unmeasured/measured presentation incorrect");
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
            inspectPlaytime(window, true, false, "manage-c-playtime-empty");
            window.launch();
            require(waitFor([&] { return readPlaytime(root, game.id).active; }), "GUI did not start a tracked session");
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
                auto dialog = reopened.findChild<QDialog *>("manageDialog");
                if (dialog) {
                    const auto count = dialog->findChild<QLabel *>("statisticsCount");
                    const auto history = dialog->findChild<QListWidget *>("statisticsHistory");
                    const auto tabs = dialog->findChild<QTabWidget *>("manageTabs");
                    const auto chart = dialog->findChild<QWidget *>("playtimeChart");
                    const auto heatmap = dialog->findChild<QWidget *>("playtimeHeatmap");
                    bool playtimeTab = false;
                    for (int i = 0; tabs && i < tabs->count(); ++i) if (tabs->tabText(i) == "Playtime") { tabs->setCurrentIndex(i); playtimeTab = true; }
                    inspected = playtimeTab && chart && heatmap && count && count->text() == "1" && history && history->count() == 1 && !history->item(0)->text().contains("completed");
                    const auto preview = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR");
                    if (!preview.isEmpty()) { dialog->resize(1000,900); QCoreApplication::processEvents(); dialog->grab().save(preview+"/manage-playtime.png"); }
                    dialog->reject();
                }
            });
            reopened.manage(); require(inspected, "Manage statistics/history missing");
            const auto stats = readPlaytime(root, game.id);
            inspectPlaytime(reopened, false, stats.incompleteForeground && stats.foregroundMs == 0, "manage-c-playtime-unmeasured");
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
            inspectPlaytime(measured, false, false, "manage-c-playtime-measured-zero");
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
        std::puts("PASS: live actual playtime, expected metadata, GUI shutdown/restart, Manage history and Steam availability");
        return 0;
    } catch (const std::exception &error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
