#include "hook_session.h"
#include "app_settings.h"
#include "playtime_focus.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qdatetime.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/quuid.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdexcept>

namespace novelty {
namespace {
void fail(const char *message) { throw std::runtime_error(message); }
QByteArray readProc(const QString &path, int limit) {
    QFile input(path);
    return input.open(QIODevice::ReadOnly) ? input.read(limit) : QByteArray();
}
bool exited(int fd) {
    pollfd p{fd, POLLIN, 0};
    return fd >= 0 && ::poll(&p, 1, 0) == 1 && p.revents;
}
QString windowsPath(QString path) { return "Z:" + path.replace('/', '\\'); }
QString shellQuote(QString value) { return "'" + value.replace("'", "'\\''") + "'"; }
}
bool validHookId(const QString &id) {
    return !QUuid(id).isNull() && QUuid(id).toString(QUuid::WithoutBraces) == id;
}
QString hookDirectory(const QString &id) {
    if (!validHookId(id)) fail("Invalid one-shot hook session.");
    return appDataDirectory() + "/hook-sessions/" + id;
}
bool hookSessionInUse() {
    const int fd = open(QFile::encodeName(appDataDirectory() + "/tools/.lunahook-session.lock"), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    const bool busy = flock(fd, LOCK_EX | LOCK_NB) < 0;
    close(fd);
    return busy;
}
static int peMachine(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return 0;
    const auto dos = file.read(64);
    if (!dos.startsWith("MZ") || dos.size() != 64) return 0;
    const auto byte = [&](int n) { return quint32(quint8(dos[n])); };
    const auto offset = byte(60) | (byte(61)<<8) | (byte(62)<<16) | (byte(63)<<24);
    if (offset < 64 || !file.seek(offset)) return 0;
    auto pe = file.read(24);
    if (pe.size() != 24 || !pe.startsWith(QByteArray("PE\0\0",4)) || (quint8(pe[23]) & 0x20)) return 0;
    return quint8(pe[4]) | (quint8(pe[5]) << 8);
}
bool hookToolsAvailable(const QString &tool) {
    if (tool.isEmpty()) return false;
    if (qgetenv("NOVELTY_LUNAHOST") == "direct")
        return QFileInfo(tool + "/LunaSubprocess32.exe").isFile() &&
               QFileInfo(tool + "/LunaSubprocess64.exe").isFile();
    return QFileInfo(tool + "/kimochi-hookd-x64.exe").isFile();
}
bool hookGameEligible(const Game &g) {
    if (g.backend != "umu" || g.installPending ||
        !g.executable.endsWith(".exe", Qt::CaseInsensitive) || !QFileInfo(g.executable).isFile() ||
        !canonicalPath(g.executable).startsWith(canonicalPath(g.folder) + '/') ||
        QFileInfo::exists(g.folder + "/.novelty-transfer.json")) return false;
    const int machine = peMachine(g.executable);
    if (machine != 0x14c && machine != 0x8664) return false;
    const QDir folder(g.folder);
    return folder.entryList({"EasyAntiCheat*", "start_protected_game.exe", "BattlEye"}, QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty();
}
void claimHookRequest(const Library &lib, const Game &game, const QString &id) {
    const auto directory = hookDirectory(id);
    const auto path = directory + "/request.json";
    if (canonicalPath(directory) != directory || canonicalPath(path) != path)
        fail("The text inspector session has expired.");
    const auto request = readJson(path);
    const int port = request["port"].toInt();
    if (request["root"] != lib.root() || request["game"] != game.id || port < 1 || port > 65535 ||
        !validHookId(request["reply"].toString()) || !validHookId(request["token"].toString()))
        fail("The text inspector request does not match this launch.");
    if (!QFile::rename(path, directory + "/claimed.json"))
        fail("This text inspector request has already been used.");
}
HookSession::~HookSession() {
    if (!directory_.isEmpty()) {
        QFile::remove(directory_ + "/claimed.json");
        QFile::remove(directory_ + "/game.present");
        QDir(directory_ + "/engine").removeRecursively();
        QDir().rmdir(directory_); // Keep any error until the inspector has read it.
    }
    for (const int fd : {helperFd_, gameFd_, lease_}) if (fd >= 0) close(fd);
}
void HookSession::report(const QString &message) {
    if (!QFileInfo(directory_ + "/claimed.json").isFile()) return;
    try { writeJson(directory_ + "/status.json", {{"error", message}}); } catch (...) {}
}
void HookSession::prepare(const QString &libraryRoot, const QString &gameId, const QString &gameExecutable,
                          const QString &gameRunner, const QString &id, Command &cmd,
                          const QString &managerBinary) {
    directory_ = hookDirectory(id);
    try {
        if (canonicalPath(directory_) != directory_) fail("Hook session directory is unavailable.");
        const auto request = readJson(directory_ + "/claimed.json");
        const int port = request["port"].toInt();
        if (request["root"] != libraryRoot || request["game"] != gameId || port < 1 || port > 65535 ||
            !validHookId(request["reply"].toString()) || !validHookId(request["token"].toString()))
            fail("The text inspector session expired.");
        if (cmd.environment.contains("PROTON_REMOTE_DEBUG_CMD"))
            fail("This game already uses a Proton companion command.");
        const auto runner = readProc(gameRunner + "/proton", 2*1024*1024);
        if (!runner.contains("PROTON_REMOTE_DEBUG_CMD")) fail("This Proton build does not advertise companion support.");
        auto path = QCoreApplication::applicationDirPath() + "/novelty-text-companion.exe";
        if (!QFileInfo(path).isFile()) fail("The packaged Windows text companion is missing.");
        companion_ = canonicalPath(path); image_ = canonicalPath(gameExecutable);
        lease_ = open(QFile::encodeName(appDataDirectory() + "/tools/.lunahook-session.lock"), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (lease_ < 0 || flock(lease_, LOCK_SH | LOCK_NB)) fail("LunaHook is unavailable or being activated.");
        QProcess manager;
        manager.start(managerBinary.isEmpty() ? QCoreApplication::applicationFilePath() : managerBinary, {"--lunahook", "status"});
        if (!manager.waitForFinished(10000) || manager.exitCode() != 0) fail("LunaHook verification failed. Repair the tool and retry.");
        const auto tool = QJsonDocument::fromJson(manager.readAllStandardOutput()).object()["path"].toString();
        const bool direct = qgetenv("NOVELTY_LUNAHOST") == "direct";
        if (!hookToolsAvailable(tool)) fail("Install the approved text helper and retry.");
        cmd.environment.insert("NOVELTY_TEXT_PROVIDER", direct ? "direct" : "compatibility");
        // The provider retries with the other DLL on failure. Expose only the selected
        // game's architecture in its temporary engine directory.
        const auto engine = directory_ + "/engine";
        if (!QDir().mkdir(engine)) fail("Cannot prepare the session's engine directory.");
        const QString hook = peMachine(image_) == 0x14c ? "LunaHook32.dll" : "LunaHook64.dll";
        for (const QString &name : QStringList{"LunaHost64.dll", hook, "BakinClrHelper.dll", "LunaTmpFontLoader.dll"})
            if (!QFile::link(tool + '/' + name, engine + '/' + name)) fail("Cannot expose the verified engine files.");
        cmd.environment.insert("NOVELTY_TEXT_ENGINE", windowsPath(engine));
        cmd.environment.insert("NOVELTY_TEXT_PORT", QString::number(port));
        cmd.environment.insert("NOVELTY_TEXT_TOKEN", request["token"].toString());
        cmd.environment.insert("NOVELTY_TEXT_REPLY", request["reply"].toString());
        cmd.environment.insert("NOVELTY_TEXT_IMAGE", windowsPath(image_));
        cmd.environment.insert("NOVELTY_TEXT_TOOLS", windowsPath(tool));
        cmd.environment.insert("NOVELTY_TEXT_PRESENT", windowsPath(directory_ + "/game.present"));
        cmd.environment.insert("NOVELTY_TEXT_EARLIEST", QString::number((QDateTime::currentMSecsSinceEpoch() + 11644473600000LL)*10000));
        cmd.environment.insert("NOVELTY_TEXT_TIMEOUT_MS", "10000");
        cmd.environment.insert("PROTON_REMOTE_DEBUG_CMD", shellQuote(companion_));
        elapsed_.start(); active_ = true;
    } catch (const std::exception &e) { report(QString::fromUtf8(e.what())); }
}
void HookSession::discover() {
    QList<qint64> pending{getpid()};
    for (qsizetype index = 0; index < pending.size() && index < 2048; ++index) {
        const auto parent = QString::number(pending[index]);
        const auto taskRoot = "/proc/" + parent + "/task";
        // Wine and pressure-vessel may spawn children from non-main threads.
        for (const auto &task : QDir(taskRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const auto children = readProc(taskRoot + '/' + task + "/children", 16384).trimmed().split(' ');
            for (const auto &child : children) {
                const auto pid = child.toLongLong();
                if (pid > 1 && !pending.contains(pid)) pending.append(pid);
            }
        }
        if (!index) continue;
        auto root = "/proc/" + parent;
        const auto command = readProc(root + "/cmdline", 32768).split('\0').value(0).replace('\\','/');
        auto match = [&](const QString &path, int &fd) {
            if (fd >= 0 || !command.toLower().endsWith(QFileInfo(path).fileName().toUtf8().toLower())) return false;
            const int candidate = int(syscall(SYS_pidfd_open, pending[index], 0));
            if (candidate < 0) return false;
            const auto maps = readProc(root + "/maps", 8*1024*1024);
            if (!maps.contains(" " + QFile::encodeName(path) + "\n") ||
                supervisedWindowProcess(pending[index], getpid()).isEmpty() || exited(candidate)) {
                close(candidate); return false;
            }
            fd = candidate; return true;
        };
        if (match(companion_, helperFd_)) sinceHelper_.start();
        if (match(image_, gameFd_)) {
            QFile marker(directory_ + "/game.present");
            marker.open(QIODevice::WriteOnly | QIODevice::NewOnly);
        }
        if (gameFd_ >= 0 && helperFd_ >= 0) return;
    }
}
bool HookSession::poll() {
    if (!active_) return false;
    if ((gameFd_ < 0 || helperFd_ < 0) && elapsed_.elapsed() < 60000) discover();
    if (!ended_ && exited(gameFd_)) { ended_ = true; sinceExit_.start(); }
    if (helperFd_ >= 0 && !exited(helperFd_) && !signalled_ &&
        ((ended_ && sinceExit_.elapsed() >= 1600) || (gameFd_ < 0 && sinceHelper_.elapsed() >= 10500))) {
        syscall(SYS_pidfd_send_signal, helperFd_, SIGKILL, nullptr, 0); signalled_ = true;
        if (!ended_) report("The game process could not be verified in time.");
    }
    return ended_;
}
}
