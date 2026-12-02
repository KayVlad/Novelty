#include "window.h"
#include "runtime.h"
#include "playtime.h"
#include "app_settings.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qtableview.h>
#include <QtGui/qaction.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qdir.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qthread.h>
#include <cstdio>
#include <functional>
#include <cstring>
#include <thread>
#include <pthread.h>
#include <unistd.h>
#include <stdexcept>
using namespace novelty;
namespace {
void require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
void write(const QString &path, const QByteArray &contents) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "fixture directory");
    QFile file(path); require(file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size(), "fixture write");
}
bool waitFor(const std::function<bool()> &condition, int timeout = 6000) {
    QElapsedTimer time; time.start();
    while (time.elapsed() < timeout) { QCoreApplication::processEvents(); if (condition()) return true; QThread::msleep(10); }
    return condition();
}
}
int main(int argc, char **argv) {
    if (argc == 2 && std::strcmp(argv[1], "--threaded-fixture") == 0) {
        std::thread([] {
            write(QString::fromLocal8Bit(qgetenv("NOVELTY_APP_CHILD")), QByteArray::number(getpid()));
            for (;;) pause();
        }).detach();
        pthread_exit(nullptr); // A dead leader and live worker, as observed with Wine.
    }
    QApplication app(argc, argv); if (argc != 2) return 2;
    QTemporaryDir temporary; QProcess unrelated, supervisor;
    try {
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temporary.path() + "/app"));
        setAppSetting("autoGeUpdates", false);
        const auto root = temporary.path() + "/Games"; const auto script = root + "/Game/start";
        write(script, "#!/bin/sh\ntrap '' TERM\necho $$ > \"$NOVELTY_APP_PID\"\nsetsid \"$NOVELTY_APP_THREAD_FIXTURE\" --threaded-fixture &\nwait\n");
        require(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner), "fixture mode");
        Library library(root); library.import(discover(root), {}); auto game = library.games().first();
        game.metadata = {{"id", "fixture"}}; game.environment["NOVELTY_APP_PID"] = temporary.path() + "/parent.pid";
        game.environment["NOVELTY_APP_THREAD_FIXTURE"] = QCoreApplication::applicationFilePath();
        game.environment["NOVELTY_APP_CHILD"] = temporary.path() + "/child.pid"; library.save(game);
        Window window(root, QString::fromLocal8Bit(argv[1])); window.show();
        auto table = window.findChild<QTableView *>("gameList");
        auto stop = table->findChild<QAction *>("listForceCloseAction");
        auto folder = table->findChild<QAction *>("listOpenDirectoryAction");
        auto prefix = table->findChild<QAction *>("listOpenPrefixAction");
        require(stop && !stop->isVisible() && folder && folder->isEnabled() && prefix && !prefix->isEnabled(), "idle native context menu actions");
        unrelated.start("sleep", {"30"}); require(unrelated.waitForStarted(), "unrelated process started");
        supervisor.start(QString::fromLocal8Bit(argv[1]), {"--root", root, "--run", game.id}); require(supervisor.waitForStarted(), "supervisor started");
        require(waitFor([&] { return canForceCloseGame(library, game.id) && QFileInfo::exists(temporary.path() + "/child.pid"); }), "managed game and detached child started");
        writeJson(library.gamePath(game.id, "force-close.json"), {{"token", "a-stale-session-token"}});
        QThread::msleep(300); require(supervisor.state() != QProcess::NotRunning, "stale close request cannot kill a later session");
        require(waitFor([&] { return stop->isVisible(); }), "running context menu exposes Force close");
        QFile childFile(temporary.path() + "/child.pid"); require(childFile.open(QIODevice::ReadOnly), "child pid readable");
        const auto childPid = QString::fromLatin1(childFile.readAll()).trimmed();
        stop->trigger();
        require(waitFor([&] { return supervisor.state() == QProcess::NotRunning && !QFileInfo::exists(library.gamePath(game.id, "runtime.json")); }), "force close reaps game descendants and clears runtime barrier");
        require(!QFileInfo::exists("/proc/" + childPid) && unrelated.state() == QProcess::Running, "detached game child killed without harming unrelated process");
        require(!library.busy(game.id) && !canForceCloseGame(library, game.id), "force close releases game operation lock");
        const auto stats = readPlaytime(root, game.id);
        require(!stats.active && stats.sessions == 1 && stats.totalMs > 0, "force close finalizes playtime");
        unrelated.kill(); unrelated.waitForFinished();
        std::puts("PASS: context actions, SIGKILL of tracked descendants, unrelated process isolation and cleanup"); return 0;
    } catch (const std::exception &error) {
        try { Library library(temporary.path() + "/Games"); for (const auto &game : library.games()) if (canForceCloseGame(library, game.id)) forceCloseGame(library, game.id); } catch (...) {}
        supervisor.waitForFinished(2000); unrelated.kill(); unrelated.waitForFinished(2000);
        std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1;
    }
}
