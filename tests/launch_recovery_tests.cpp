#include "app_settings.h"
#include "launch_recovery.h"
#include "runner_fixture.h"
#include "runner_manager.h"
#include "window.h"
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qthread.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qlistview.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qtabwidget.h>
#include <cstdio>

using namespace novelty;
namespace {
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
void put(const QString &path, const QByteArray &data = {}) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "create fixture directory");
    QFile f(path);
    require(f.open(QIODevice::WriteOnly) && f.write(data) == data.size(), "write fixture");
    if (data.startsWith("#!")) require(f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner), "fixture mode");
}
bool waitFor(const std::function<bool()> &done) {
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 7000) {
        QCoreApplication::processEvents();
        if (done()) return true;
        QThread::msleep(15);
    }
    return false;
}
}
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 2) return 2;
    QTemporaryDir tmp;
    try {
        require(tmp.isValid(), "temporary root");
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(tmp.path() + "/app"));
        setAppSetting("autoGeUpdates", false);
        const auto root = tmp.path() + "/Games", umu = tmp.path() + "/umu";
        put(root + "/Novel/start.exe");
        put(umu, R"(#!/bin/sh
if [ "$2" = /c ]; then
    mkdir -p "$WINEPREFIX/drive_c"
    touch "$WINEPREFIX/system.reg"
    exit 0
fi
if [ "$2" = dll ]; then
    echo '0024:err:module:import_dll Library quartz.dll (which is needed by L"start.exe") not found'
    echo '0024:err:module:loader_init Importing dlls for L"start.exe" failed, status c0000135'
    exit 3
fi
if [ "$2" = quick ]; then exit 0; fi
if [ "${PROTONPATH##*/}" != GE-Proton98-1 ]; then exit 1; fi
if [ "$2" != working ] || [ "$NOVELTY_APP_CHECK" != good ]; then exit 2; fi
if [ -f "$WINEPREFIX/first" ]; then touch "$WINEPREFIX/retried"; else sleep 10.1; touch "$WINEPREFIX/first"; fi
)");
        Library lib(root);
        lib.setSettings({{"runner", "ge-proton-latest"}, {"umu", umu}});
        const auto old = lib.dataRoot() + "/runners/GE-Proton98-1", newer = lib.dataRoot() + "/runners/GE-Proton98-2";
        managedRunnerFixture(old);
        lib.import(discover(root), {});
        auto g = lib.games().first();
        const auto id = g.id;
        g.selectRunner("ge-proton-latest");
        g.arguments = {"working"};
        g.environment["NOVELTY_APP_CHECK"] = "good";
        g.metadata = {{"id", "fixture"}};
        lib.save(g);
        require(supervise(lib, id, true) == 0 && !lastWorkingLaunch(lib, lib.game(id)), "preparation is not play");
        require(supervise(lib, id, false) == 0, "ordinary session");
        const auto last = lastWorkingLaunch(lib, lib.game(id));
        require(last && last->game.runner == old && last->game.runnerSelector.isEmpty() &&
                last->game.umuResolved == umu, "freeze concrete Proton and launcher");
        const auto record = readJson(lib.gamePath(id, "last-working.json"));
        require(!record["launch"].toObject().contains("metadata") &&
                record["launch"].toObject()["executable"] == "Novel/start.exe", "portable, launch-only record");
        managedRunnerFixture(newer);
        g = lib.game(id);
        require(g.runner == newer && !orphanedManagedRunners(lib).contains("GE-Proton98-1"), "update retains working runner");
        bool blocked = false;
        try { removeManagedRunner(lib, "GE-Proton98-1"); } catch (const std::exception &) { blocked = true; }
        require(blocked && QFileInfo(old).isDir(), "manual removal respects working runner");
        require(QFile::rename(umu, umu + ".offline") && !lastWorkingLaunch(lib, g) &&
                !orphanedManagedRunners(lib).contains("GE-Proton98-1"), "keep runner while launcher is offline");
        require(QFile::rename(umu + ".offline", umu), "restore launcher");
        blocked = false;
        try { checkedWorkingLaunch(lib, g, "stale"); } catch (const std::exception &) { blocked = true; }
        require(blocked, "a stale retry request cannot run a different configuration");
        g.arguments = {"quick"};
        lib.save(g);
        require(supervise(lib, id, false) == 0 && readJson(lib.gamePath(id, "last-working.json")) == record, "ignore quick exits");
        g.name = "Renamed";
        g.arguments = {"broken"};
        g.environment["NOVELTY_APP_CHECK"] = "different";
        lib.save(g);
        require(supervise(lib, id, false) != 0 && readJson(lib.gamePath(id, "last-working.json")) == record, "ignore failed launches");
        const auto before = lib.game(id).json();
        {
            Window window(root, argv[1], QUrl("http://127.0.0.1:1/kana/"));
            window.show();
            auto fix = window.findChild<QPushButton *>("launchFix");
            require(fix && fix->isVisible() && fix->text().startsWith("Retry"), "offer retry after regression");
            const auto previews = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR");
            if (!previews.isEmpty()) {
                QCoreApplication::processEvents();
                require(window.grab().save(previews + "/launch-recovery.png"), "capture recovery panel");
            }
            fix->click();
            require(waitFor([&] { return QFileInfo::exists(lib.prefix(id) + "/retried") && !lib.busy(id) && !fix->isVisible(); }),
                    "one-time retry launched with exact runner, arguments and environment");
            require(lib.game(id).json() == before, "retry left saved settings untouched");
            bool confirmed = false;
            QTimer::singleShot(3000, &window, [&] {
                if (auto dialog = QApplication::activeModalWidget()) {
                    std::fprintf(stderr, "Stalled in %s, confirmed %d\n", qPrintable(dialog->windowTitle()), confirmed);
                    for (auto label : dialog->findChildren<QLabel *>())
                        std::fprintf(stderr, "%s\n", qPrintable(label->text().left(120)));
                    std::_Exit(2);
                }
            });
            QTimer::singleShot(0, &window, [&] {
                auto pin = window.findChild<QPushButton *>("pinWorkingLaunch");
                if (!pin) { QApplication::activeModalWidget()->close(); return; }
                QTimer::singleShot(0, &window, [&] {
                    auto dialog = window.findChild<QMessageBox *>("pinWorkingConfirmation");
                    if (dialog) for (auto button : dialog->buttons())
                        if (button->text() == "Pin setup") { confirmed = true; button->click(); return; }
                    if (auto modal = QApplication::activeModalWidget()) {
                        std::fprintf(stderr, "Unexpected modal %s\n", qPrintable(modal->windowTitle()));
                        modal->close();
                    }
                });
                window.findChild<QTabWidget *>("manageTabs")->setCurrentIndex(3);
                pin->click();
            });
            window.manage();
            require(confirmed, "pin requires explicit confirmation");
        }
        g = lib.game(id);
        require(g.runner == old && g.runnerSelector.isEmpty() && g.name == "Renamed" && g.arguments == QStringList{"working"} &&
                g.environment["NOVELTY_APP_CHECK"] == "good" && g.metadata["id"] == "fixture", "pin preserves non-launch fields");
        put(old + "/protonfixes/winetricks", "#!/bin/sh\n");
        g.arguments = {"dll"};
        lib.save(g);
        require(supervise(lib, id, false) != 0 && readJson(lib.gamePath(id, "status.json"))["launch_failure"].toObject()["component"] == "quartz",
                "verified Wine loader failure");
        require(missingComponent("0024:err:module:import_dll Library quartz.dll (which is needed by L\"start.exe\") not found\n", g.executable).isEmpty(),
                "optional import is not a diagnosis");
        require(missingComponent("0024:err:module:import_dll Library qasf.dll (which is needed by L\"start.exe\") not found\n"
                                 "1024:err:module:loader_init Importing dlls for L\"start.exe\" failed, status c0000135\n",
                                 g.executable).isEmpty(), "unrelated Wine process cannot confirm a missing component");
        put(old + "/version", "changed");
        require(!lastWorkingLaunch(lib, g), "changed runner cannot be used for recovery");
        put(old + "/version", "GE-Proton98-1");
        put(lib.gamePath(id, "last-working.json"), "{");
        require(!lastWorkingLaunch(lib, g), "corrupt recovery file ignored");
        {
            Window review(root, argv[1], QUrl("http://127.0.0.1:1/kana/"));
            review.show();
            auto fix = review.findChild<QPushButton *>("launchFix");
            require(fix && fix->isVisible() && fix->text().contains("quartz"), "offer exact component review");
            bool reviewed = false;
            QTimer::singleShot(0, &review, [&] {
                auto field = review.findChild<QLineEdit *>("requestedWinetricks");
                reviewed = field && field->isVisible() && field->text() == "quartz";
                QApplication::activeModalWidget()->close();
            });
            fix->click();
            require(reviewed && lib.game(id).winetricks.isEmpty(), "review opens Compatibility without changing prefix or saved requests");
        }
        g.selectRunner(lib.dataRoot() + "/runners/GE-Proton98-3");
        lib.save(g);
        cacheGeCatalog(root, {{"GE-Proton98-3", {}, 123}});
        {
            Window missing(root, argv[1], QUrl("http://127.0.0.1:1/kana/"));
            missing.show();
            auto fix = missing.findChild<QPushButton *>("launchFix");
            require(fix && fix->isVisible() && fix->text() == "Reinstall GE-Proton98-3",
                    "a missing managed pin offers its exact release");
        }
        g.runner.clear();
        g.runnerSelector = "GE-Proton98-3";
        lib.save(g);
        GameModel model(nullptr);
        model.load(lib);
        require(model.states.first() == "Setup on Play" && !model.setupPending.first(),
                "a provisionable recipe needs no intervention");
        lib.recordStatus(id, "Sync pending", "Offline");
        model.load(lib);
        require(!model.setupPending.first(), "offline sync does not require game setup");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
