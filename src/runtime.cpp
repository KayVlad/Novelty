#include "playtime.h"
#include "runtime.h"
#include "hook_session.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qdatetime.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qdir.h>
#include <QtCore/qjsonarray.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qjsonobject.h>
#include <QtCore/qsavefile.h>
#include <QtCore/quuid.h>
#include <cerrno>
#include <stdexcept>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <signal.h>
#endif

namespace novelty {
namespace {
QString bootId() {
    QFile file("/proc/sys/kernel/random/boot_id");
    const auto value = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
    return QUuid(value).isNull() ? QString() : value;
}
QString processStart(qint64 pid) {
    if (pid <= 1) return {};
    QFile file("/proc/" + QString::number(pid) + "/stat");
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto bytes = file.readAll();
    const auto fields = bytes.mid(bytes.lastIndexOf(')') + 2).simplified().split(' ');
    return fields.size() >= 20 && fields[0] != "Z" && fields[0] != "X" ? QString::fromLatin1(fields[19]) : QString();
}
class RuntimeGuard {
public:
    RuntimeGuard(const QString &root, const QString &id, PlaytimeSession *playtime, HookSession *hook)
        : path_(root + "/.novelty/installations/" + id + "/runtime.json"),
          stopPath_(root + "/.novelty/installations/" + id + "/force-close.json"),
          playtime_(playtime), hook_(hook) {
#ifdef __linux__
        if (prctl(PR_GET_CHILD_SUBREAPER, &previous_) != 0 || prctl(PR_SET_CHILD_SUBREAPER, 1L) != 0)
            throw std::runtime_error("Cannot enable descendant process tracking; launch was not started.");
        auto state = readJson(path_);
        token_ = state["token"].toString();
        state["monitor_pid"] = double(getpid()); state["monitor_start"] = processStart(getpid());
        state["track_game"] = playtime != nullptr;
        writeJson(path_, state);
#else
        throw std::runtime_error("Descendant process tracking requires Linux.");
#endif
    }
    ~RuntimeGuard() {
#ifdef __linux__
        // QProcess has already destroyed/reaped its direct child. Orphaned descendants
        // are now our children, including double-forked processes and new sessions.
        // A killed monitor cannot execute this cleanup; its marker remains.
        bool stopped = false;
        for (;;) {
            if (hook_ && hook_->poll() && playtime_) playtime_->complete();
            killIfRequested();
            const auto child = waitpid(-1, nullptr, playtime_ ? WNOHANG : 0);
            if (child > 0) continue;
            if (child == 0) {
                if (playtime_) playtime_->checkpoint();
                ::usleep(hook_ ? 100000 : 250000);
                continue;
            }
            if (errno == EINTR) continue;
            stopped = errno == ECHILD; break;
        }
        if (stopped) {
            if (playtime_) playtime_->complete();
            QFile::remove(path_);
            // Leave a matching force-close request for the supervisor to distinguish
            // a deliberate stop from a clean exit, including during descendant reaping.
            if (!stopping_) QFile::remove(stopPath_);
        }
        prctl(PR_SET_CHILD_SUBREAPER, static_cast<long>(previous_));
#endif
    }
    RuntimeGuard(const RuntimeGuard &) = delete;
    RuntimeGuard &operator=(const RuntimeGuard &) = delete;
    void killIfRequested() noexcept {
#ifdef __linux__
        try {
            if (!playtime_ || token_.isEmpty()) return;
            if (!stopping_) stopping_ = readJson(stopPath_)["token"].toString() == token_;
            if (!stopping_) return;
            // The monitor remains alive to reap children, finish accounting and
            // release launch/save barriers. Kill every descendant, including
            // processes that detached into a new session or were adopted later.
            for (const auto &name : QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                bool numeric = false; const auto pid = name.toLongLong(&numeric);
                if (!numeric || pid <= 1 || pid == getpid()) continue;
                // A Wine process can retain worker threads after its main thread exits.
                const auto start = supervisedWindowProcess(pid, getpid(), true);
                if (start.isEmpty()) continue;
                const int descriptor = int(syscall(SYS_pidfd_open, pid, 0));
                if (descriptor < 0) continue;
                // pidfd pins the process identity; ancestry and start time are
                // checked again after opening it so PID reuse cannot target another app.
                if (supervisedWindowProcess(pid, getpid(), true) == start)
                    syscall(SYS_pidfd_send_signal, descriptor, SIGKILL, nullptr, 0);
                close(descriptor);
            }
        } catch (...) { /* Keep monitoring; a later poll can retry the request. */ }
#endif
    }
    bool forced() const { return stopping_; }
private:
    bool stopping_ = false;
    QString path_, stopPath_, token_;
    PlaytimeSession *playtime_;
    HookSession *hook_;
    int previous_ = 0;
};
int runTrackedWorker(const QString &root, const QString &id, Command cmd, QFile &log, bool trackPlaytime,
                     const QString &hookSession = {}, const QString &hookGameExe = {},
                     const QString &hookGameRunner = {}, const QString &hookManager = {}) {
    HookSession hook;
    if (!hookSession.isEmpty())
        hook.prepare(root, id, hookGameExe, hookGameRunner, hookSession, cmd, hookManager);
    PlaytimeSession playtime(root, id, log);
    RuntimeGuard guard(root, id, trackPlaytime ? &playtime : nullptr, hookSession.isEmpty() ? nullptr : &hook);
    QProcess process;
    process.setProgram(cmd.program); process.setArguments(cmd.arguments);
    process.setWorkingDirectory(cmd.cwd); process.setProcessEnvironment(cmd.environment);
    process.setProcessChannelMode(QProcess::MergedChannels);
    qint64 written = log.pos();
    auto drain = [&] {
        const auto bytes = process.readAllStandardOutput();
        const auto remaining = 1024 * 1024 - written;
        if (remaining > 0) { auto part = bytes.left(remaining); log.write(part); written += part.size(); }
    };
    if (trackPlaytime) playtime.prepareFocus(); // Compositor setup is outside opened-time measurement.
    process.start();
    if (!process.waitForStarted(10000))
        throw std::runtime_error(("Could not start " + cmd.program + ": " + process.errorString()).toStdString());
    if (trackPlaytime) playtime.start(); // exec succeeded; preparation and sync are outside this invocation.
    while (process.state() != QProcess::NotRunning) {
        if (!hookSession.isEmpty() && hook.poll() && trackPlaytime) playtime.complete();
        guard.killIfRequested();
        process.waitForReadyRead(hookSession.isEmpty() ? 250 : 100); drain();
        if (trackPlaytime) playtime.checkpoint();
    }
    drain(); log.flush();
    if (guard.forced()) { log.write("Game force closed with SIGKILL.\n"); log.flush(); return 0; }
    if (process.exitStatus() == QProcess::CrashExit)
        throw std::runtime_error("The launch process crashed. See the launch log.");
    return process.exitCode();
}
}
namespace {
bool forceCloseTarget(const QJsonObject &state) {
    const auto pid = qint64(state["monitor_pid"].toDouble());
    return state["schema"] == 1 && state["track_game"].toBool() &&
        !QUuid(state["token"].toString()).isNull() && state["boot_id"].toString() == bootId() &&
        !state["monitor_start"].toString().isEmpty() && processStart(pid) == state["monitor_start"].toString();
}
}
bool canForceCloseGame(const Library &lib, const QString &id) {
    try { return forceCloseTarget(readJson(lib.gamePath(id, "runtime.json"))); }
    catch (...) { return false; }
}
void forceCloseGame(const Library &lib, const QString &id) {
    const auto state = readJson(lib.gamePath(id, "runtime.json"));
    if (!forceCloseTarget(state)) throw std::runtime_error("This game has no active managed game process to force close.");
    writeJson(lib.gamePath(id, "force-close.json"), {{"token", state["token"]}});
}
QString runtimeRecoveryIssue(const Library &lib, const QString &id) {
    const auto path = lib.gamePath(id, "runtime.json");
    if (!QFileInfo::exists(path)) return {};
    try {
        const auto state = readJson(path);
        const auto previousBoot = state["boot_id"].toString();
        if (state["schema"].toInt() != 1 || QUuid(previousBoot).isNull())
            throw std::runtime_error("Invalid process recovery record");
        const auto currentBoot = bootId();
        if (!currentBoot.isEmpty() && currentBoot != previousBoot) return {};
        return "The previous launch is still being monitored or its monitor stopped unexpectedly. "
               "Wait for the game or tool to close, then press Rescan. If recovery remains blocked, "
               "Restart the Steam Deck/system before launching, editing, relinking or removing this game.";
    } catch (const std::exception &) {
        return "Process recovery data is unreadable or damaged. Game operations are blocked until this record can be inspected and recovered.";
    }
}
int runMonitorFromSpec(const QString &specPath) {
#ifdef __linux__
    const auto spec = readJson(specPath);
    QFile::remove(specPath);
    const auto root = spec["root"].toString(), id = spec["id"].toString(), logPath = spec["log_path"].toString();
    if (root.isEmpty() || id.isEmpty() || logPath.isEmpty()) return 1;
    Command cmd;
    cmd.program = spec["program"].toString();
    cmd.cwd = spec["cwd"].toString();
    for (const auto &arg : spec["arguments"].toArray()) cmd.arguments.append(arg.toString());
    const auto env = spec["environment"].toObject();
    cmd.environment = QProcessEnvironment();
    for (auto it = env.begin(); it != env.end(); ++it) cmd.environment.insert(it.key(), it.value().toString());
    QFile log(logPath);
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append)) return 1;
    try {
        return runTrackedWorker(root, id, cmd, log, spec["track_playtime"].toBool(),
                                spec["hook_session"].toString(), spec["hook_game_exe"].toString(),
                                spec["hook_game_runner"].toString(), spec["hook_manager"].toString());
    } catch (const std::exception &e) {
        log.write("Novelty monitor: "); log.write(e.what()); log.write("\n"); log.flush();
        return 1;
    }
#else
    Q_UNUSED(specPath);
    return 1;
#endif
}
int executeTracked(const Library &lib, const QString &id, const Command &cmd, QFile &log, bool trackPlaytime,
                   const QString &hookSession, bool *forced) {
#ifdef __linux__
    // The worker is the backend's parent and subreaper. If the headless caller is
    // killed, this worker still owns descendants and can clear the barrier safely.
    const auto issue = lib.recoveryIssue(id);
    if (!issue.isEmpty()) throw std::runtime_error(issue.toStdString());
    const auto boot = bootId();
    if (boot.isEmpty()) throw std::runtime_error("Cannot establish the system boot identity; launch was not started.");
    const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString hookGameExe, hookGameRunner, hookManager;
    if (!hookSession.isEmpty()) {
        const auto game = lib.game(id);
        hookGameExe = game.executable;
        hookGameRunner = game.runner;
        hookManager = QCoreApplication::applicationFilePath();
    }
    auto monitorBinary = QCoreApplication::applicationFilePath();
    if (QFileInfo(monitorBinary).fileName() != "novelty") {
        const auto sibling = QCoreApplication::applicationDirPath() + "/novelty";
        if (QFileInfo(sibling).isExecutable()) monitorBinary = sibling;
    }
    const bool useExec = QFileInfo(monitorBinary).fileName() == "novelty" && QFileInfo(monitorBinary).isExecutable();
    QString specPath;
    QByteArray exeBytes, specBytes;
    if (useExec) {
        specPath = lib.gamePath(id, "monitor-" + token + ".json");
        QJsonObject env;
        for (const auto &key : cmd.environment.keys()) env.insert(key, cmd.environment.value(key));
        QSaveFile specFile(specPath);
        if (!specFile.open(QIODevice::WriteOnly) ||
            !specFile.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
            throw std::runtime_error("Cannot write monitor launch specification.");
        QJsonObject spec{
            {"schema", 1}, {"root", lib.root()}, {"id", id}, {"program", cmd.program},
            {"arguments", QJsonArray::fromStringList(cmd.arguments)}, {"cwd", cmd.cwd},
            {"environment", env}, {"log_path", log.fileName()}, {"track_playtime", trackPlaytime}
        };
        if (!hookSession.isEmpty()) {
            spec["hook_session"] = hookSession;
            spec["hook_game_exe"] = hookGameExe;
            spec["hook_game_runner"] = hookGameRunner;
            spec["hook_manager"] = hookManager;
        }
        const auto bytes = QJsonDocument(spec).toJson(QJsonDocument::Compact);
        if (specFile.write(bytes) != bytes.size() || !specFile.commit())
            throw std::runtime_error("Cannot publish monitor launch specification.");
        exeBytes = QFile::encodeName(monitorBinary);
        specBytes = QFile::encodeName(specPath);
    }
    // Publish before fork: a killed caller must never leave an unmarked worker.
    writeJson(lib.gamePath(id, "runtime.json"), {{"schema", 1}, {"boot_id", boot},
        {"token", token},
        {"supervisor_pid", QCoreApplication::applicationPid()},
        {"started_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}});
    log.flush();
    const pid_t worker = fork();
    if (worker < 0) {
        if (!specPath.isEmpty()) QFile::remove(specPath);
        QFile::remove(lib.gamePath(id, "runtime.json")); // No backend or monitor was started.
        throw std::runtime_error("Could not start the process monitor.");
    }
    if (worker == 0) {
        if (setsid() < 0) _exit(1);
        if (useExec) {
            // Async-signal-safe exec into a pristine monitor process (no inherited Qt/SQLite state).
            char flag[] = "--monitor";
            char *const argv[] = {exeBytes.data(), flag, specBytes.data(), nullptr};
            execv(exeBytes.constData(), argv);
            _exit(127);
        }
        int code = 1;
        try { code = runTrackedWorker(lib.root(), id, cmd, log, trackPlaytime, hookSession, hookGameExe, hookGameRunner, hookManager); }
        catch (const std::exception &e) { log.write("Novelty monitor: "); log.write(e.what()); log.write("\n"); log.flush(); }
        _exit(code >= 0 && code <= 255 ? code : 1);
    }
    int status = 0;
    while (waitpid(worker, &status, 0) < 0) {
        if (errno == EINTR) continue;
        throw std::runtime_error("Could not wait for the process monitor; recovery evidence was kept.");
    }
    if (!specPath.isEmpty()) QFile::remove(specPath);
    const auto stop = lib.gamePath(id, "force-close.json");
    if (forced) {
        try { *forced = readJson(stop)["token"] == token; }
        catch (const std::exception &) { *forced = true; }
    }
    QFile::remove(stop);
    if (log.isOpen()) log.seek(log.size());
    if (!WIFEXITED(status)) throw std::runtime_error("The process monitor stopped unexpectedly; recovery evidence was kept.");
    return WEXITSTATUS(status);
#else
    Q_UNUSED(lib); Q_UNUSED(id); Q_UNUSED(cmd); Q_UNUSED(log); Q_UNUSED(trackPlaytime); Q_UNUSED(hookSession); Q_UNUSED(forced);
    throw std::runtime_error("Descendant process tracking requires Linux.");
#endif
}
}
