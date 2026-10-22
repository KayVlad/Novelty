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
        const auto runner = temporary.path() + "/Custom Proton";
        write(runner + "/proton", "#!/bin/sh\nexit 0\n"); executable(runner + "/proton");
        write(runner + "/version", "source-exact-version"); write(runner + "/lib/fixture.dll", "component");
        require(QFile::link(runner + "/lib/fixture.dll", runner + "/fixture-link.dll"), "runner link");
        const auto umu = temporary.path() + "/source-umu"; write(umu, "#!/bin/sh\nexit 0\n"); executable(umu);
        source.setSettings({{"umu", umu}, {"runner", runner}, {"default_recipe", "general-vn"}});
        source.import(discover(sourceRoot), runner); target.import(discover(targetRoot), {});
        auto game = source.games().first(); const auto local = target.games().first();
        game.name = "Display title differs from folder"; game.recipeId = "unavailable-on-target"; game.recipeRevision = "revision-123";
        game.arguments = {"--asset=" + game.folder + "/assets"}; game.winetricks = {"corefonts"};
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
        QDir().mkpath(prefix + "/drive_c/users/steamuser");
        require(QFile::link(temporary.path(), prefix + "/drive_c/users/steamuser/Documents"), "host user directory");
        preparePrefix(source, game, [] { return 0; }); ensureGameMappings(source, game);
        auto receipt = readJson(source.gamePath(game.id, "recipe.lock.json")); receipt["winetricks_applied"] = QJsonArray{"corefonts"}; writeJson(source.gamePath(game.id, "recipe.lock.json"), receipt);
        write(source.dataRoot() + "/runtime/umu/steamrt3/.installed.ok", "ready");
        write(source.dataRoot() + "/runtime/umu/steamrt3/_v2-entry-point", "runtime");
        const auto archive = temporary.path() + "/environment.nve";
        writeGameEnvironment(source, source.game(game.id), archive);
        auto restored = restoreGameEnvironment(target, local, archive, hash(archive));
        require(restored.recipeId == "unavailable-on-target" && restored.recipeRevision == "revision-123" && restored.locale == "ja_JP.UTF-8", "source settings retained independently of target recipes");
        require(restored.arguments == QStringList{"--asset=" + local.folder + "/assets"} && restored.environment["NOVELTY_APP_ASSETS"] == local.folder + "/assets", "settings paths rebound");
        require(restored.runner != runner && read(restored.runner + "/version") == "source-exact-version" && read(restored.umuResolved) == read(umu), "exact Proton and launcher reproduced");
        require(canonicalPath(restored.runner + "/fixture-link.dll") == restored.runner + "/lib/fixture.dll", "runner links rebound");
        require(read(target.prefix(local.id) + "/drive_c/windows/system32/component.dll") == "installed component", "installed prefix component retained");
        require(!QFileInfo::exists(target.prefix(local.id) + "/drive_c/users/steamuser/AppData/Roaming/GameSaves/slot.sav"), "mapped prefix saves excluded");
        require(QFileInfo(target.prefix(local.id) + "/drive_c/users/steamuser/Documents").isDir() && !QFileInfo(target.prefix(local.id) + "/drive_c/users/steamuser/Documents").isSymLink(), "personal directory links become private directories");
        auto targetWindows = local.folder; targetWindows.replace('/', "\\\\");
        require(read(target.prefix(local.id) + "/system.reg").contains(targetWindows.toUtf8()) && !read(target.prefix(local.id) + "/system.reg").contains(windowsPath.toUtf8()), "registry install paths rebound");
        require(read(target.prefix(local.id) + "/user.reg").contains(target.prefix(local.id).toUtf8()), "registry prefix path rebound");
        require(canonicalPath(target.prefix(local.id) + "/dosdevices/n:") == local.folder && canonicalPath(target.prefix(local.id) + "/drive_c/NoveltyGames") == target.root(), "Windows install aliases recreated");
        require(setupComplete(target, restored) && pendingWinetricks(target, restored).isEmpty(), "new local receipts preserve installed components");
        require(launchCommand(target, restored, true).environment.value("UMU_FOLDERS_PATH") == gameEnvironmentRuntime(target, restored), "captured runtime is selected");
        target.save(restored);
        require(restoreGameEnvironment(target, target.game(local.id), archive, hash(archive)).runner == restored.runner, "restore retry reuses owned environment");
        const auto malformed = temporary.path() + "/malformed.nve";
        rewriteArchive(archive, malformed, [](QJsonObject &manifest) {
            auto entries = manifest["entries"].toArray(); auto entry = entries.first().toObject(); entry["path"] = "../escape"; entries[0] = entry; manifest["entries"] = entries;
        });
        rejects([&] { restoreGameEnvironment(target, local, malformed, hash(malformed)); }, "reject traversal before touching environment");
        rewriteArchive(archive, malformed, [](QJsonObject &manifest) {
            auto entries = manifest["entries"].toArray(); entries.append(QJsonObject{{"path", "prefix/bad-link"}, {"type", "link"}, {"target", "@prefix/../../escape"}}); manifest["entries"] = entries;
        });
        rejects([&] { restoreGameEnvironment(target, local, malformed, hash(malformed)); }, "reject escaping link");
        auto corrupt = read(archive); corrupt[corrupt.size() - 1] ^= 1; write(malformed, corrupt);
        write(targetRoot + "/Other/game.exe", "game"); target.import({inspect(targetRoot + "/Other", targetRoot)}, {});
        Game other; for (const auto &g : target.games()) if (g.folder.endsWith("/Other")) other = g;
        rejects([&] { restoreGameEnvironment(target, other, malformed, hash(malformed)); }, "reject corrupted archive payload");
        require(!QFileInfo::exists(target.gamePath(other.id, "environment")) && !QFileInfo::exists(target.prefix(other.id)), "failed extraction never publishes a prefix");
        require(QFile::link(temporary.path(), prefix + "/unreproducible"), "external link fixture");
        rejects([&] { writeGameEnvironment(source, game, temporary.path() + "/external.nve"); }, "unsupported external dependency is a concrete blocker");
        std::puts("PASS: environment reproduction, registry rebinding, exact tools/runtime, save exclusion, recovery and malformed archives");
        return 0;
    } catch (const std::exception &e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
