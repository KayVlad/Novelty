#include "compatibility.h"
#include "game_environment_bundle.h"
#include "launch_recovery.h"
#include "runtime_migration.h"
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qregularexpression.h>
#include "core.h"
#include <QtCore/qdatetime.h>
#include <QtCore/qfile.h>
#include <QtCore/qjsonarray.h>
#include <QtCore/qjsonobject.h>

namespace novelty {
namespace {
QJsonObject safeRecord(const QString &path, const QStringList &fields) {
    QJsonObject source;
    try { source = readJson(path); }
    catch (const std::exception &e) { return {{"read_error", QString::fromUtf8(e.what())}}; }
    QJsonObject result;
    for (const auto &field : fields) if (source.contains(field)) result.insert(field, source[field]);
    return result;
}
}
QString requiredSteamRuntime(const QString &runner, const QString &libraryRoot) {
    if (runner.isEmpty()) return {};
    QFile manifest(QDir(runner).filePath("toolmanifest.vdf"));
    if (!manifest.open(QIODevice::ReadOnly)) return {};
    const auto bytes = manifest.read(64 * 1024 + 1);
    if (bytes.size() > 64 * 1024) return {};
    static const QRegularExpression appId("\\\"require_tool_appid\\\"\\s+\\\"([0-9]+)\\\"");
    const auto match = appId.match(QString::fromUtf8(bytes));
    if (!match.hasMatch()) return {};
    const auto value = readJson(libraryRoot + "/.novelty/runtime-appids.json")[match.captured(1)];
    const auto variant = value.toString();
    static const QRegularExpression valid("^[a-z0-9][a-z0-9-]{0,39}$");
    return valid.match(variant).hasMatch() ? variant : QString();
}
QString steamRuntimeVersion(const QString &directory) {
    QFile file(directory + "/VERSIONS.txt");
    if (!QFileInfo(file).isFile() || QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly)) return {};
    static const QRegularExpression depot(R"(^depot\s+([0-9]+(?:[.][0-9]+)+)(?:\s|$))", QRegularExpression::MultilineOption);
    return depot.match(QString::fromUtf8(file.read(64 * 1024))).captured(1);
}
static QString ansiCodePage(const QString &prefix) {
    QFile registry(prefix + "/system.reg");
    if (!QFileInfo(registry).isFile() || QFileInfo(registry).isSymLink() || !registry.open(QIODevice::ReadOnly)) return {};
    static const QRegularExpression section(R"(^\[System\\\\(?:CurrentControlSet|ControlSet001)\\\\Control\\\\Nls\\\\Codepage\])",
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression acp(R"re(^"ACP"="([0-9]{1,5})"$)re");
    bool inSection = false;
    while (!registry.atEnd() && registry.pos() < 16 * 1024 * 1024) {
        const auto line = registry.readLine(8192);
        if (line.startsWith('[')) inSection = section.match(QString::fromLatin1(line)).hasMatch();
        else if (inSection && line.startsWith("\"ACP\"="))
            return acp.match(QString::fromLatin1(line.trimmed())).captured(1);
    }
    return {};
}
QJsonObject compatibilityDiagnostics(const Library &lib, const Game &game) {
    if (game.backend != "umu") return {};
    QJsonObject result{{"requested_locale", game.locale.isEmpty() ? "system" : game.locale}};
    const auto prefix = lib.prefix(game.id);
    const auto acp = ansiCodePage(prefix);
    if (!acp.isEmpty()) result["ansi_code_page"] = acp;
    const QFileInfo font(prefix + "/drive_c/windows/Fonts/msgothic.ttc");
    result["ms_gothic"] = font.isFile() ? (font.isSymLink() ? "linked" : "installed") :
        font.isSymLink() ? "broken link" : acp.isEmpty() ? "unverified" : "not found";
    try {
        const auto runner = launchRunner(lib, game);
        result["runner"] = runner;
        result["umu"] = launchUmu(lib, game);
        const auto variant = requiredSteamRuntime(runner, lib.root());
        if (!variant.isEmpty()) {
            const auto transferred = gameEnvironmentRuntime(lib, game) + "/umu";
            const auto base = QFileInfo(transferred).isDir() ? transferred :
                lib.managedRuntimeStorage() ? lib.dataRoot() + "/runtime/umu" : legacyUmuRuntimePath();
            result["steam_runtime"] = variant;
            result["steam_runtime_version"] = steamRuntimeVersion(base + '/' + variant);
            result["runtime_storage"] = base == transferred ? "peer" : lib.managedRuntimeStorage() ? "library" : "legacy";
        }
    } catch (const std::exception &error) { result["read_error"] = QString::fromUtf8(error.what()); }
    return result;
}
QJsonObject diagnosticReport(const Library &lib, const QString &id) {
    const auto g = lib.game(id);
    QJsonArray names;
    for (auto it = g.environment.cbegin(); it != g.environment.cend(); ++it) names.append(it.key());
    QJsonObject game{{"id", g.id}, {"name", g.name}, {"folder", g.folder}, {"executable", g.executable},
        {"cwd", g.workingDirectory}, {"engine", g.engine},
        {"backend", g.backend}, {"runner", g.runner}, {"runner_revision", g.runnerRevision},
        {"recipe", g.recipeId}, {"locale", g.locale}, {"install_pending", g.installPending},
        {"environment_names", names}};
    const auto statePath = [&](const QString &file) { return lib.gamePath(id, file); };
    auto readLog = [&](const QString &file) {
        QFile log(statePath(file));
        if (log.open(QIODevice::ReadOnly)) return QString::fromUtf8(log.read(1024 * 1024));
        if (log.exists()) return "Cannot read " + file + ": " + log.errorString();
        return QString();
    };
    const auto logText = readLog("launch.log"), previousLog = readLog("launch.log.previous");
    const auto status = safeRecord(statePath("status.json"), {"state", "message", "updated"});
    const auto setup = safeRecord(statePath("setup.json"), {"state", "step", "attempt", "started_at", "completed_at", "failed_at", "message"});
    const auto recipe = safeRecord(statePath("recipe.lock.json"), {"schema", "attempt", "prefix_identity", "prepared_at"});
    const auto runtime = safeRecord(statePath("runtime.json"), {"schema", "boot_id", "supervisor_pid", "started_at"});
    const auto extra = safeRecord(statePath("extra-launch.json"), {"kind", "state", "attempt", "started_at", "finished_at", "exit_code", "message", "executable", "cwd"});
    QString display;
    try { display = lib.status(g); }
    catch (const std::exception &e) { display = "Cannot read status: " + QString::fromUtf8(e.what()); }
    return {{"schema", 1}, {"created_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"status_display", display}, {"game", game}, {"status", status}, {"setup", setup},
        {"compatibility", compatibilityDiagnostics(lib, g)},
        {"recipe", recipe}, {"runtime", runtime}, {"operation", extra}, {"launch_log", logText}, {"launch_log_previous", previousLog}};
}
} // namespace novelty
