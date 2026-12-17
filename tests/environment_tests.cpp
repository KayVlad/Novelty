#include "core.h"
#include "game_environment_bundle.h"
#include "setup.h"
#include "saves.h"
#include "recipes.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qdir.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qcryptographichash.h>
#include <QtCore/qdiriterator.h>
#include <QtCore/qprocess.h>
#include <cstdio>
#include <functional>
#include <stdexcept>
using namespace novelty;
namespace {
void require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
void write(const QString &path, const QByteArray &bytes = {}) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "create fixture directory");
    QFile f(path); require(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size(), "write fixture");
}
QByteArray read(const QString &path) { QFile f(path); require(f.open(QIODevice::ReadOnly), "read fixture"); return f.readAll(); }
void executable(const QString &path) { require(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner), "fixture executable"); }
QString hash(const QString &path) { return QString::fromLatin1(QCryptographicHash::hash(read(path), QCryptographicHash::Sha256).toHex()); }
void rejects(const std::function<void()> &action, const char *message) {
    try { action(); } catch (const std::exception &) { return; } throw std::runtime_error(message);
}
void rewriteArchive(const QString &source, const QString &destination, const std::function<void(QJsonObject &)> &edit) {
    auto bytes = read(source); quint32 length = 0;
    for (int i = 8; i < 12; ++i) length = (length << 8) | quint8(bytes[i]);
    auto manifest = QJsonDocument::fromJson(bytes.mid(12, length)).object(); edit(manifest);
    const auto json = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    QByteArray header = bytes.left(8); for (int shift = 24; shift >= 0; shift -= 8) header.append(char((quint32(json.size()) >> shift) & 0xff));
    write(destination, header + json + bytes.mid(12 + length));
}
void rewriteLauncher(const QString &source, const QString &destination, const QByteArray &launcher) {
    const auto bytes = read(source); quint32 length = 0;
    for (int i = 8; i < 12; ++i) length = (length << 8) | quint8(bytes[i]);
    auto manifest = QJsonDocument::fromJson(bytes.mid(12, length)).object();
    auto payload = bytes.mid(12 + length);
    auto entries = manifest["entries"].toArray(); qint64 offset = 0;
    for (int i = 0; i < entries.size(); ++i) {
        auto entry = entries[i].toObject();
        if (entry["type"] != "file") continue;
        const auto size = qint64(entry["size"].toDouble());
        if (entry["path"] == "tool") {
            payload.replace(offset, size, launcher);
            entry["size"] = launcher.size();
            entry["sha256"] = QString::fromLatin1(QCryptographicHash::hash(launcher, QCryptographicHash::Sha256).toHex());
            entries[i] = entry;
            manifest["bytes"] = manifest["bytes"].toDouble() + launcher.size() - size;
            break;
        }
        offset += size;
    }
    manifest["entries"] = entries;
    const auto json = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    QByteArray header = bytes.left(8);
    for (int shift = 24; shift >= 0; shift -= 8) header.append(char((quint32(json.size()) >> shift) & 0xff));
    write(destination, header + json + payload);
}
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir temporary; require(temporary.isValid(), "temporary directory");
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temporary.path() + "/app"));
        const auto sourceRoot = temporary.path() + "/Source library 日本語";
        const auto targetRoot = temporary.path() + "/Different target";
        write(sourceRoot + "/Stable folder/game.exe", "game"); write(targetRoot + "/Stable folder/game.exe", "game");
        Library source(sourceRoot), target(targetRoot);
        const auto runner = temporary.path() + "/GE-Proton-fixture";
        write(runner + "/proton", "#!/bin/sh\nexit 0\n"); executable(runner + "/proton");
        write(runner + "/protonfixes/winetricks", "#!/bin/sh\nexit 0\n"); executable(runner + "/protonfixes/winetricks");
        write(runner + "/version", "source-exact-version"); write(runner + "/lib/fixture.dll", "component");
        require(QFile::link(runner + "/lib/fixture.dll", runner + "/fixture-link.dll"), "runner link");
        const auto umu = temporary.path() + "/source-umu"; write(umu, "#!/bin/sh\nexit 0\n"); executable(umu);
        source.setSettings({{"umu", umu}, {"runner", runner}, {"default_recipe", "general-vn"}});
        source.import(discover(sourceRoot), runner); target.import(discover(targetRoot), {});
        auto game = source.games().first(); const auto local = target.games().first();
        game.name = "Display title differs from folder"; game.recipeId = "unavailable-on-target"; game.recipeRevision = "revision-123";
        game.arguments = {"--asset=" + game.folder + "/assets"}; game.winetricks = {"corefonts", "quartz"};
        game.environment["NOVELTY_APP_ASSETS"] = game.folder + "/assets"; source.save(game);
        auto mapping = loadSaveConfig(source, game.id); mapping.mappings = {{"prefix", "drive_c/users/steamuser/AppData/Roaming/GameSaves"}};
        saveSaveConfig(source, game.id, mapping);
        const auto prefix = source.prefix(game.id);
        auto windowsPath = game.folder; windowsPath.replace('/', "\\\\");
        write(prefix + "/system.reg", "WINE REGISTRY Version 2\n[Software\\\\Game]\n\"InstallDir\"=\"Z:" + windowsPath.toUtf8() + "\"\n");
        write(prefix + "/user.reg", "WINE REGISTRY Version 2\n\"Prefix\"=\"" + prefix.toUtf8() + "\"\n");
        write(prefix + "/drive_c/windows/system32/component.dll", "installed component");
        write(prefix + "/drive_c/users/steamuser/AppData/Roaming/GameSaves/slot.sav", "private progress");
        QDir().mkpath(prefix + "/dosdevices");
        require(QFile::link(prefix + "/drive_c", prefix + "/dosdevices/c:"), "C drive");
        require(QFile::link("/", prefix + "/dosdevices/z:"), "Z drive");
        require(QFile::link(temporary.path(), prefix + "/dosdevices/d:"), "host removable drive link");
        require(QFile::link("/dev/null", prefix + "/dosdevices/d::"), "host raw block device link");
        require(QFile::link("/dev/null", prefix + "/dosdevices/com1"), "host serial device link");
        QDir().mkpath(prefix + "/drive_c/users/steamuser");
        require(QFile::link(temporary.path(), prefix + "/drive_c/users/steamuser/Documents"), "host user directory");
        require(QFile::link(temporary.path(), prefix + "/drive_c/users/steamuser/Saved Games"), "host saved games directory");
        preparePrefix(source, game, [] { return 0; }); ensureGameMappings(source, game);
        auto receipt = readJson(source.gamePath(game.id, "recipe.lock.json")); receipt["winetricks_applied"] = QJsonArray{"corefonts"}; writeJson(source.gamePath(game.id, "recipe.lock.json"), receipt);
        write(source.dataRoot() + "/runtime/umu/steamrt3/.installed.ok", "ready");
        write(source.dataRoot() + "/runtime/umu/steamrt3/_v2-entry-point", "runtime");
        QDir().mkpath(source.dataRoot() + "/runtime/umu/steamrt3/var/tmp-TEST01/usr/bin");
        require(QFile::link("/run/host/usr/bin/getconf", source.dataRoot() + "/runtime/umu/steamrt3/var/tmp-TEST01/usr/bin/getconf"), "ephemeral pressure-vessel link");
        write(source.dataRoot() + "/runtime/umu/umu.lock", {});
        QString font;
        QDirIterator fonts("/usr/share/fonts", {"*.ttf", "*.otf"}, QDir::Files, QDirIterator::Subdirectories);
        if (fonts.hasNext()) {
            font = fonts.next();
            require(QFile::link(font, prefix + "/drive_c/system-font.ttf"), "system font fixture");
        }
        const auto archive = temporary.path() + "/environment.nve";
        writeGameEnvironment(source, source.game(game.id), archive);
        auto restored = restoreGameEnvironment(target, local, archive, hash(archive));
        require(restored.recipeId == "unavailable-on-target" && restored.recipeRevision == "revision-123" && restored.locale == "ja_JP.UTF-8", "source settings retained independently of target recipes");
        require(restored.arguments == QStringList{"--asset=" + local.folder + "/assets"} && restored.environment["NOVELTY_APP_ASSETS"] == local.folder + "/assets", "settings paths rebound");
        require(restored.runner != runner && read(restored.runner + "/version") == "source-exact-version" && read(restored.umuResolved) == read(umu), "exact Proton and launcher reproduced");
        require(QFileInfo(restored.runner).fileName() == QFileInfo(runner).fileName(), "source runner name retained for component integration");
        if (!font.isEmpty())
            require(!QFileInfo(target.prefix(local.id) + "/drive_c/system-font.ttf").isSymLink() &&
                    read(target.prefix(local.id) + "/drive_c/system-font.ttf") == read(font), "reviewed system fonts are copied by value");
        require(canonicalPath(restored.runner + "/fixture-link.dll") == restored.runner + "/lib/fixture.dll", "runner links rebound");
        require(read(target.prefix(local.id) + "/drive_c/windows/system32/component.dll") == "installed component", "installed prefix component retained");
        require(!QFileInfo::exists(target.prefix(local.id) + "/drive_c/users/steamuser/AppData/Roaming/GameSaves/slot.sav"), "mapped prefix saves excluded");
        require(QFileInfo(target.prefix(local.id) + "/drive_c/users/steamuser/Documents").isDir() && !QFileInfo(target.prefix(local.id) + "/drive_c/users/steamuser/Documents").isSymLink(), "personal directory links become private directories");
        require(QFileInfo(target.prefix(local.id) + "/drive_c/users/steamuser/Saved Games").isDir() && !QFileInfo(target.prefix(local.id) + "/drive_c/users/steamuser/Saved Games").isSymLink(), "extra Wine user folder links become private directories");
        require(!QFileInfo::exists(target.prefix(local.id) + "/dosdevices/d:") && !QFileInfo(target.prefix(local.id) + "/dosdevices/d:").isSymLink() &&
                !QFileInfo::exists(target.prefix(local.id) + "/dosdevices/com1") && !QFileInfo(target.prefix(local.id) + "/dosdevices/com1").isSymLink(),
                "machine-local Wine dosdevices links are omitted on transfer");
        auto targetWindows = local.folder; targetWindows.replace('/', "\\\\");
        require(read(target.prefix(local.id) + "/system.reg").contains(targetWindows.toUtf8()) && !read(target.prefix(local.id) + "/system.reg").contains(windowsPath.toUtf8()), "registry install paths rebound");
        require(read(target.prefix(local.id) + "/user.reg").contains(target.prefix(local.id).toUtf8()), "registry prefix path rebound");
        require(canonicalPath(target.prefix(local.id) + "/dosdevices/n:") == local.folder && canonicalPath(target.prefix(local.id) + "/drive_c/NoveltyGames") == target.root(), "Windows install aliases recreated");
        require(setupComplete(target, restored) && pendingWinetricks(target, restored) == QStringList{"quartz"}, "new local receipts preserve installed and pending components");
        require(launchCommand(target, restored, true).environment.value("UMU_FOLDERS_PATH") == gameEnvironmentRuntime(target, restored), "captured runtime is selected");
        target.save(restored);
        require(restoreGameEnvironment(target, target.game(local.id), archive, hash(archive)).runner == restored.runner, "restore retry reuses owned environment");
        require(supervise(target, local.id, true, {}, std::nullopt, false, false, winetricksApproval(target, restored)) == 0 &&
                pendingWinetricks(target, restored).isEmpty(), "pending transferred component installs through the real supervisor");
        restored.winetricks.append("wmp11"); target.save(restored);
        require(supervise(target, local.id, true, {}, std::nullopt, false, false, winetricksApproval(target, restored)) == 0 &&
                pendingWinetricks(target, restored).isEmpty(), "components added after transfer also install");
        const auto malformed = temporary.path() + "/malformed.nve";
        rewriteArchive(archive, malformed, [](QJsonObject &manifest) {
            auto entries = manifest["entries"].toArray(); auto entry = entries.first().toObject(); entry["path"] = "../escape"; entries[0] = entry; manifest["entries"] = entries;
        });
        rejects([&] { restoreGameEnvironment(target, local, malformed, hash(malformed)); }, "reject traversal before touching environment");
        rewriteArchive(archive, malformed, [](QJsonObject &manifest) {
            auto entries = manifest["entries"].toArray(); entries.append(QJsonObject{{"path", "prefix/bad-link"}, {"type", "link"}, {"target", "@prefix/../../escape"}}); manifest["entries"] = entries;
        });
        rejects([&] { restoreGameEnvironment(target, local, malformed, hash(malformed)); }, "reject escaping link");
        rewriteArchive(archive, malformed, [](QJsonObject &manifest) { manifest["runner_name"] = "../escape"; });
        rejects([&] { restoreGameEnvironment(target, local, malformed, hash(malformed)); }, "reject unsafe runner names");
        auto corrupt = read(archive); corrupt[corrupt.size() - 1] ^= 1; write(malformed, corrupt);
        write(targetRoot + "/Other/game.exe", "game"); target.import({inspect(targetRoot + "/Other", targetRoot)}, {});
        Game other; for (const auto &g : target.games()) if (g.folder.endsWith("/Other")) other = g;
        rejects([&] { restoreGameEnvironment(target, other, malformed, hash(malformed)); }, "reject corrupted archive payload");
        require(!QFileInfo::exists(target.gamePath(other.id, "environment")) && !QFileInfo::exists(target.prefix(other.id)), "failed extraction never publishes a prefix");
        rewriteLauncher(archive, malformed, "#!/source-only/interpreter\nexit 0\n");
        rejects([&] { restoreGameEnvironment(target, other, malformed, hash(malformed)); }, "receiver rejects uncaptured interpreters from older peers too");
        require(!QFileInfo::exists(target.gamePath(other.id, "environment")) && !QFileInfo::exists(target.prefix(other.id)), "unsupported launcher cannot publish a prefix");
        rewriteArchive(archive, malformed, [](QJsonObject &manifest) { manifest.remove("runner_name"); });
        const auto legacy = restoreGameEnvironment(target, other, malformed, hash(malformed));
        require(legacy.runner == target.gamePath(other.id, "environment") + "/runner", "old environment archives retain their storage layout");

        const auto secret = temporary.path() + "/private-font.ttf";
        write(secret, "private host contents");
        const auto privateLink = prefix + "/drive_c/private-font.ttf";
        require(QFile::link(secret, privateLink), "private file link fixture");
        const auto blockedArchive = temporary.path() + "/blocked.nve";
        rejects([&] { writeGameEnvironment(source, game, blockedArchive); }, "font-named private host files cannot be exported");
        require(!QFileInfo::exists(blockedArchive) && read(secret) == "private host contents", "private file blocked before archive publication and retained");
        require(QFile::remove(privateLink), "remove private link fixture");
        const auto interpreter = temporary.path() + "/source-interpreter";
        write(interpreter, "#!/bin/sh\nexec /bin/sh \"$@\"\n"); executable(interpreter);
        write(umu, "#!" + interpreter.toUtf8() + "\nexit 0\n"); executable(umu);
        QProcess sourceProcess; sourceProcess.start(umu, QStringList{});
        require(sourceProcess.waitForFinished() && sourceProcess.exitCode() == 0, "source custom interpreter works");
        rejects([&] { writeGameEnvironment(source, game, blockedArchive); }, "working source-only interpreters block transfer");
        write(umu, "#!/usr/bin/env python3\nimport umu\n");
        rejects([&] { writeGameEnvironment(source, game, blockedArchive); }, "host-module Python wrappers block transfer");
        // A real executable Python zipapp remains portable through a second transfer.
        QProcess zipapp;
        zipapp.start("python3", {"-c", "import sys,zipfile\np=sys.argv[1]\nopen(p,'wb').write(b'#!/usr/bin/env python3\\n')\nwith zipfile.ZipFile(p,'a') as z:z.writestr('__main__.py','raise SystemExit(0)\\n')", umu});
        require(zipapp.waitForFinished() && zipapp.exitCode() == 0, "create self-contained zipapp");
        executable(umu);
        writeGameEnvironment(source, game, blockedArchive);
        write(targetRoot + "/Zipapp/game.exe", "game"); target.import({inspect(targetRoot + "/Zipapp", targetRoot)}, {});
        Game zipGame; for (const auto &g : target.games()) if (g.folder.endsWith("/Zipapp")) zipGame = g;
        const auto zipRestored = restoreGameEnvironment(target, zipGame, blockedArchive, hash(blockedArchive));
        QProcess receivedProcess; receivedProcess.start(zipRestored.umuResolved, QStringList{});
        require(receivedProcess.waitForFinished() && receivedProcess.exitCode() == 0, "transferred zipapp starts successfully");
        write(umu, "#!/bin/sh\nexit 0\n"); executable(umu);
        require(QFile::link(temporary.path(), prefix + "/unreproducible"), "external link fixture");
        rejects([&] { writeGameEnvironment(source, game, temporary.path() + "/external.nve"); }, "unsupported external dependency is a concrete blocker");
        std::puts("PASS: environment reproduction, registry rebinding, exact tools/runtime, save exclusion, recovery and malformed archives");
        return 0;
    } catch (const std::exception &e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
