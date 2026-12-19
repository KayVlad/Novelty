#include "game_environment_bundle.h"
#include "game_environment.h"
#include "transfer_hash.h"
#include "filesystem_durability.h"
#include "filesystem_checks.h"
#include "save_internal.h"
#include "setup.h"
#include "recipes.h"
#include "runner_manager.h"
#include <QtCore/qfileinfo.h>
#include <QtCore/qsavefile.h>
#include <QtCore/qstandardpaths.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qregularexpression.h>
#include <QtCore/qsysinfo.h>
#include <algorithm>
#include <fcntl.h>
#include <unistd.h>

namespace novelty {
namespace {
constexpr qint64 maxPayload = 512LL * 1024 * 1024 * 1024;
constexpr int maxEntries = 300000;
constexpr quint32 maxMetadata = 64 * 1024 * 1024;
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }
bool exists(const QString &p) { return QFileInfo(p).exists() || QFileInfo(p).isSymLink(); }
bool safe(const QString &p) {
    if (p.isEmpty() || p.size() > 4096 || p.startsWith('/') || p.contains('\\') || p.contains(QChar::Null) || QDir::cleanPath(p) != p) return false;
    for (const auto &part : p.split('/')) if (part.isEmpty() || part == "." || part == "..") return false;
    return true;
}
void validateTransferLauncher(const QString &path) {
    QFile launcher(path);
    if (!launcher.open(QIODevice::ReadOnly)) fail("Cannot read source umu launcher.");
    const auto header = launcher.read(8192);
    if (!header.startsWith("#!")) fail("Transfer requires an umu zipapp or a launcher using a standard shell.");
    const auto interpreter = QString::fromUtf8(header.mid(2).split('\n').first()).simplified();
    const bool shell = QStringList{"/bin/sh", "/usr/bin/sh", "/bin/bash", "/usr/bin/bash",
                                  "/usr/bin/env sh", "/usr/bin/env bash"}.contains(interpreter);
    const bool python = QStringList{"/usr/bin/python3", "/usr/bin/env python3"}.contains(interpreter);
    if (!shell && !python)
        fail("Cannot reproduce the umu launcher's uncaptured interpreter: " + interpreter);
    if (python && !header.contains(QByteArray("PK\3\4", 4)))
        fail("The source umu launcher depends on uncaptured host Python modules. Choose a self-contained umu zipapp.");
    const auto executable = interpreter.startsWith("/usr/bin/env ") ? interpreter.mid(13) : interpreter;
    if (resolveProgram(executable).isEmpty())
        fail("The umu launcher's required interpreter is unavailable: " + executable);
}
bool supportedSystemFont(const QFileInfo &info) {
    // Resolve the entire link chain: a font-looking link into a home directory
    // must never authorize reading that directory's contents.
    const auto target = info.canonicalFilePath();
    const auto suffix = QFileInfo(target).suffix().toLower();
    return info.isFile() && target.startsWith("/usr/share/fonts/") &&
        (QStringList{"ttf", "otf", "ttc", "fon", "pfb", "pcf"}.contains(suffix) || target.endsWith(".pcf.gz"));
}
void checkCancelled(std::stop_token stop) { if (stop.stop_requested()) fail("Environment capture cancelled."); }
void writeAll(QIODevice &out, const QByteArray &data) {
    if (out.write(data) != data.size()) fail("Cannot write game environment.");
}
QByteArray readExact(QIODevice &in, qint64 length) {
    QByteArray result;
    while (result.size() < length) {
        const auto bytes = in.read(std::min<qint64>(length - result.size(), 1024 * 1024));
        if (bytes.isEmpty()) fail("Game environment is truncated.");
        result += bytes;
    }
    return result;
}
// Longest source roots first, so a game/prefix/runner is rebound before its library.
using Roots = QList<QPair<QString, QString>>;
Roots rootsFrom(const QJsonObject &sources, const QJsonObject &targets) {
    Roots roots;
    for (auto it = sources.begin(); it != sources.end(); ++it)
        if (!it.value().toString().isEmpty() && !targets[it.key()].toString().isEmpty())
            roots.append({it.value().toString(), targets[it.key()].toString()});
    std::sort(roots.begin(), roots.end(), [](const auto &a, const auto &b) { return a.first.size() > b.first.size(); });
    return roots;
}
QString rebase(QString value, const Roots &roots) {
    // Placeholders prevent a destination containing another source root from being replaced twice.
    for (int i = 0; i < roots.size(); ++i) {
        auto from = roots[i].first;
        value.replace(QRegularExpression(QRegularExpression::escape(from) + R"((?=$|[/\\\s"'=:;,]))"), QString("\x1e%1\x1f").arg(i));
        from.replace('/', "\\\\"); // registry strings escape Windows separators
        value.replace(QRegularExpression(QRegularExpression::escape(from) + R"((?=$|[/\\\s"'=:;,]))"), QString("\x1d%1\x1f").arg(i));
    }
    for (int i = 0; i < roots.size(); ++i) {
        value.replace(QString("\x1e%1\x1f").arg(i), roots[i].second);
        auto target = roots[i].second; target.replace('/', "\\\\");
        value.replace(QString("\x1d%1\x1f").arg(i), target);
    }
    return value;
}
QJsonValue rebaseJson(const QJsonValue &v, const Roots &roots) {
    if (v.isString()) return rebase(v.toString(), roots);
    if (v.isArray()) { QJsonArray a; for (const auto &item : v.toArray()) a.append(rebaseJson(item, roots)); return a; }
    if (v.isObject()) { auto o = v.toObject(); for (auto it = o.begin(); it != o.end(); ++it) it.value() = rebaseJson(it.value(), roots); return o; }
    return v;
}
void durableTree(const QString &root) {
    // syncfs includes file contents, symlinks, modes and directory entries. Never follows a supplied link.
    const int fd = open(QFile::encodeName(root).constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) fail("Cannot persist received environment.");
    const int result = syncfs(fd); close(fd);
    if (result != 0) fail("Cannot persist received environment.");
    persistParent(root);
}
QJsonObject readHeader(QFile &input) {
    const auto header = readExact(input, 12);
    if (header.left(8) != QByteArray("NVGE\0\1\0\0", 8)) fail("Unsupported game environment archive.");
    quint32 length = 0; for (int i = 8; i < 12; ++i) length = (length << 8) | quint8(header[i]);
    if (length == 0 || length > maxMetadata) fail("Game environment metadata is too large.");
    QJsonParseError error; const auto doc = QJsonDocument::fromJson(readExact(input, length), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) fail("Invalid game environment metadata.");
    return doc.object();
}
}
QString gameEnvironmentRuntime(const Library &lib, const Game &g) {
    return lib.gamePath(g.id, "environment") + "/runtime";
}
void writeGameEnvironment(const Library &lib, const Game &original, const QString &archive, std::stop_token stop,
                          QList<EnvironmentPart> *parts, std::atomic<qint64> *progress) {
    if (parts) parts->clear();
    auto game = original;
    if (game.runner.isEmpty() && !game.runnerSelector.isEmpty()) game.runner = resolveRunnerSelector(lib.root(), game.runnerSelector);
    if (game.runner.isEmpty()) game.runner = resolveRunnerSelector(lib.root(), lib.settings()["runner"].toString());
    if (game.runner.isEmpty()) fail("The source game's Proton build is unavailable. Its environment cannot be reproduced.");
    // The same validation and resolution as a launch; no destination defaults enter the bundle.
    const auto command = launchCommand(lib, game, true);
    const auto runner = canonicalPath(game.runner);
    const auto tool = canonicalPath(command.program);
    const auto prefix = lib.prefix(game.id);
    auto runtime = gameEnvironmentRuntime(lib, game);
    if (!QFileInfo(runtime + "/umu").isDir()) {
        runtime = lib.managedRuntimeStorage() ? lib.dataRoot() + "/runtime" :
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    }
    const auto runtimeTree = runtime + "/umu";
    QJsonObject sources{{"game", game.folder}, {"library", lib.root()}, {"prefix", prefix},
        {"runner", runner}, {"tool", tool}, {"runtime", runtimeTree}};
    QJsonObject logical; for (auto it = sources.begin(); it != sources.end(); ++it) logical[it.key()] = "@" + it.key();
    const auto logicalRoots = rootsFrom(sources, logical);
    const auto checkValue = [&](const QString &value, const QString &label) {
        static const QRegularExpression externalPath(R"((?:^|[=;,\s])/(?!/))");
        if (externalPath.match(rebase(value, logicalRoots)).hasMatch() || rebase(value, logicalRoots).contains("@library"))
            fail("Cannot reproduce uncaptured host path in " + label + ": " + value);
    };
    for (auto it = game.environment.begin(); it != game.environment.end(); ++it) checkValue(it.value(), "environment " + it.key());
    for (const auto &argument : game.arguments) checkValue(argument, "game arguments");
    validateTransferLauncher(tool);

    QSet<QString> exclusions;
    for (const auto &mapping : loadSaveConfig(lib, game.id).mappings) {
        if (mapping.scope == "game") continue;
        const auto target = save_detail::targetPath(lib, game, mapping);
        if (target.startsWith(prefix + '/')) exclusions.insert("prefix/" + QDir(prefix).relativeFilePath(target));
    }
    QJsonArray entries; QMap<QString, QString> files; qint64 total = 0;
    const auto add = [&](QJsonObject entry) {
        if (entries.size() >= maxEntries) fail("Game environment contains too many entries.");
        entries.append(entry);
    };
    const auto walk = [&](auto &&self, const QString &absolute, const QString &path) -> void {
        checkCancelled(stop);
        if (!safe(path)) fail("Environment contains an unsupported path: " + path);
        if (exclusions.contains(path)) return;
        // Skip pressure-vessel ephemeral container scratch trees (e.g. runtime/umu/steamrt4/var/tmp-*)
        // and transient umu lock files, which hold host symlinks and are recreated on every launch.
        static const QRegularExpression ephemeralRuntime("^runtime/umu/(?:[^/]+/var(?:/.*)?|umu\\.lock)$");
        if (ephemeralRuntime.match(path).hasMatch()) return;
        const QFileInfo info(absolute);
        if (info.isSymLink()) {
            const auto target = info.symLinkTarget();
            // Host user folders must become private local folders, never copies of the host's personal files.
            static const QRegularExpression userFolder(
                "^prefix/drive_c/users/[^/]+/(?:Desktop|Documents|Downloads|Music|Pictures|Videos|"
                "My Documents|My Music|My Pictures|My Videos|Saved Games|Templates|Contacts|Favorites|Links|Searches)$");
            if (userFolder.match(path).hasMatch() && !target.startsWith(prefix + '/')) {
                add({{"path", path}, {"type", "directory"}}); return;
            }
            const auto reference = rebase(target, logicalRoots);
            if (reference.startsWith('@')) {
                add({{"path", path}, {"type", "link"}, {"target", reference}}); return;
            }
            if (path == "prefix/dosdevices/z:" && target == "/") {
                add({{"path", path}, {"type", "link"}, {"target", "@host-root"}}); return;
            }
            // Host-specific Wine device/mount symlinks (e.g. d:, d::, e::, com1, lpt1) are machine-local
            // and cannot be reproduced on another device; skip them rather than aborting transfer.
            static const QRegularExpression hostDosDevice("^prefix/dosdevices/(?:[a-z]::?|com[0-9]+|lpt[0-9]+|unc)$",
                                                          QRegularExpression::CaseInsensitiveOption);
            if (hostDosDevice.match(path).hasMatch() && path != "prefix/dosdevices/c:" && path != "prefix/dosdevices/z:")
                return;
            if (!supportedSystemFont(info))
                fail("Cannot transfer an external host-file or directory link: " + absolute + " -> " + target);
        }
        if (info.isDir()) {
            add({{"path", path}, {"type", "directory"}});
            for (const auto &child : checkedDirectoryEntries(absolute, maxEntries))
                self(self, child.absoluteFilePath(), path + '/' + child.fileName());
        } else if (info.isFile()) {
            if (info.size() < 0 || info.size() > maxPayload - total) fail("Game environment exceeds the transfer limit.");
            total += info.size();
            QByteArray checkpoints;
            const auto sha = transferHash(absolute, stop, parts ? &checkpoints : nullptr, progress);
            if (parts) {
                QString reuse;
                if (path.startsWith("runner/")) reuse = "runners/" + QFileInfo(runner).fileName() + path.mid(6);
                if (path.startsWith("runtime/umu/")) reuse = path;
                parts->append({info.canonicalFilePath(), reuse, sha, info.size(), std::move(checkpoints)});
            } else files.insert(path, absolute);
            add({{"path", path}, {"type", "file"}, {"size", double(info.size())},
                {"sha256", sha}, {"mode", int(info.permissions() & (QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther))}});
        } else fail("Unsupported environment file: " + absolute);
    };
    walk(walk, runner, "runner");
    walk(walk, tool, "tool");
    const bool hasPrefix = QFileInfo(prefix).isDir();
    if (hasPrefix) {
        if (!QFileInfo(prefix + "/system.reg").isFile()) fail("Source prefix is incomplete: system.reg is missing.");
        walk(walk, prefix, "prefix");
    }
    if (QFileInfo(runtimeTree).isDir()) { add({{"path", "runtime"}, {"type", "directory"}}); walk(walk, runtimeTree, "runtime/umu"); }
    auto config = game.json();
    config["runner"] = runner; config["runner_selector"] = QString(); config["runner_revision"] = runnerVersion(runner);
    config["umu_launcher"] = tool; config["umu_resolved"] = tool;
    const auto receipt = readJson(lib.gamePath(game.id, "recipe.lock.json"));
    const auto applied = receipt["prefix_identity"].toString() == folderIdentity(prefix) ? receipt["winetricks_applied"].toArray() : QJsonArray{};
    QJsonObject manifest{{"schema", 1}, {"architecture", QSysInfo::currentCpuArchitecture()}, {"sources", sources}, {"game", config}, {"entries", entries},
        {"bytes", double(total)}, {"prefix_present", hasPrefix}, {"winetricks_applied", applied},
        {"runner_name", QFileInfo(runner).fileName()}};
    if (parts) manifest["schema"] = 2;
    const auto metadata = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    if (metadata.size() > maxMetadata) fail("Game environment metadata is too large.");
    requireAvailableSpace(QFileInfo(archive).absolutePath(), (parts ? 0 : total) + metadata.size() + 12);
    QSaveFile output(archive); if (!output.open(QIODevice::WriteOnly)) fail("Cannot create game environment archive.");
    QByteArray header("NVGE\0\1\0\0", 8);
    for (int shift = 24; shift >= 0; shift -= 8) header.append(char((quint32(metadata.size()) >> shift) & 0xff));
    writeAll(output, header); writeAll(output, metadata);
    if (parts) {
        if (!output.commit()) fail("Cannot finish game environment manifest.");
        return;
    }
    for (const auto &v : entries) {
        const auto entry = v.toObject(); if (entry["type"] != "file") continue;
        checkCancelled(stop);
        QFile input(files[entry["path"].toString()]);
        if (!input.open(QIODevice::ReadOnly) || input.size() != qint64(entry["size"].toDouble())) fail("Environment changed during capture.");
        QCryptographicHash hash(QCryptographicHash::Sha256);
        while (!input.atEnd()) {
            checkCancelled(stop); const auto bytes = input.read(1024 * 1024);
            if (bytes.isEmpty() && input.error() != QFile::NoError) fail("Environment changed during capture.");
            writeAll(output, bytes); hash.addData(bytes);
        }
        if (QString::fromLatin1(hash.result().toHex()) != entry["sha256"].toString()) fail("Environment changed during capture.");
    }
    if (!output.commit()) fail("Cannot finish game environment archive.");
}
Game restoreGameEnvironment(const Library &lib, const Game &local, const QString &archive, const QString &sha256,
                            int stagedParts) {
    const bool streamed = stagedParts >= 0;
    save_detail::noLinks(archive);
    if (!sha256.isEmpty() && transferHash(archive, {}) != sha256) fail("Received game environment checksum mismatch.");
    QFile input(archive); if (!input.open(QIODevice::ReadOnly)) fail("Received game environment is missing.");
    const auto manifest = readHeader(input);
    if (manifest["architecture"] != QSysInfo::currentCpuArchitecture()) fail("The source environment uses a different CPU architecture.");
    if (manifest["schema"] != (streamed ? 2 : 1) || !manifest["entries"].isArray() || !manifest["game"].isObject() || !manifest["sources"].isObject())
        fail("Invalid game environment manifest.");
    const auto entries = manifest["entries"].toArray();
    if (entries.isEmpty() || entries.size() > maxEntries) fail("Invalid game environment entry count.");
    const auto sources = manifest["sources"].toObject();
    for (const auto &key : {"game", "library", "prefix", "runner", "tool", "runtime"}) {
        const auto source = sources[key].toString();
        if (!QDir::isAbsolutePath(source) || source == "/" || source.contains(QChar::Null)) fail("Invalid source environment root.");
    }
    const auto destination = lib.gamePath(local.id, "environment");
    const auto runnerName = manifest["runner_name"].toString();
    if (manifest.contains("runner_name") && (!safe(runnerName) || runnerName.contains('/') || runnerName.size() > 200))
        fail("Invalid source Proton directory name.");
    // Older archives keep their original storage layout. New transfers retain
    // the runner's name, which Proton's component integration also relies on.
    const auto runnerRelative = QString("runner") + (runnerName.isEmpty() ? QString() : '/' + runnerName);
    const auto storagePath = [&](const QString &entry) {
        return entry == "runner" || entry.startsWith("runner/") ? runnerRelative + entry.mid(6) : entry;
    };
    QJsonObject targets{{"game", local.folder}, {"library", lib.root()}, {"prefix", lib.prefix(local.id)},
        {"runner", destination + '/' + runnerRelative}, {"tool", destination + "/tool"}, {"runtime", destination + "/runtime/umu"}};
    const auto roots = rootsFrom(sources, targets);
    auto config = rebaseJson(manifest["game"], roots).toObject();
    config["id"] = local.id; config["folder"] = local.folder; config["folder_identity"] = local.folderIdentity;
    config["install_pending"] = false; config["installer"] = QString(); config["source"] = "peer";
    config["runner"] = targets["runner"]; config["runner_selector"] = QString();
    config["umu_launcher"] = targets["tool"]; config["umu_resolved"] = targets["tool"];
    auto game = Game::fromJson(config);
    if (game.backend != "umu") fail("Source environment needs a resolved Proton game configuration.");
    validateWinetricks(game.winetricks);
    for (auto it = game.environment.begin(); it != game.environment.end(); ++it)
        if (!supportedGameEnvironment(it.key(), it.value())) fail("Unsupported environment variable in source game: " + it.key());
    if (!game.executable.startsWith(local.folder + '/') ||
        !(game.workingDirectory == local.folder || game.workingDirectory.startsWith(local.folder + '/')))
        fail("Source environment references game files outside its installation.");
    QStringList applied; for (const auto &verb : manifest["winetricks_applied"].toArray()) applied.append(verb.toString());
    validateWinetricks(applied);
    QHash<QString, QString> types; qint64 total = 0;
    int files = 0;
    for (const auto &value : entries) {
        const auto entry = value.toObject(); const auto path = entry["path"].toString();
        const auto type = entry["type"].toString(); const auto scope = path.section('/', 0, 0);
        if (!safe(path) || !QStringList{"prefix", "runner", "runtime", "tool"}.contains(scope) || types.contains(path))
            fail("Unsafe or duplicate game environment path.");
        if (type != "file" && type != "directory" && type != "link") fail("Unsupported game environment entry.");
        types.insert(path, type);
        if (type == "file") {
            const auto size = entry["size"].toDouble(-1);
            const auto hash = entry["sha256"].toString();
            static const QRegularExpression digest("^[a-f0-9]{64}$");
            const int allowed = int(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther);
            if (size < 0 || size > maxPayload - total || size != qint64(size) || !digest.match(hash).hasMatch() ||
                entry["mode"].toInt(-1) < 0 || (entry["mode"].toInt() & ~allowed)) fail("Invalid game environment file.");
            ++files;
            total += qint64(size);
        } else if (type == "link") {
            const auto target = entry["target"].toString(); const auto root = target.section('/', 0, 0).mid(1);
            const auto tail = target.section('/', 1);
            if (target == "@host-root" && path == "prefix/dosdevices/z:") continue;
            if (!target.startsWith('@') || !targets.contains(root) || (!tail.isEmpty() && !safe(tail)) ||
                (root == "library" && (path != "prefix/drive_c/NoveltyGames" || !tail.isEmpty())) ||
                (scope != "prefix" && root != scope)) fail("Unsafe game environment link.");
        }
    }
    for (auto it = types.begin(); it != types.end(); ++it)
        for (auto parent = QFileInfo(it.key()).path(); parent != "."; parent = QFileInfo(parent).path())
            if (types.value(parent) != "directory") fail("Environment entry passes through an undeclared directory or link.");
    if (total != qint64(manifest["bytes"].toDouble(-1)) || input.size() - input.pos() != (streamed ? 0 : total) ||
        (streamed && files != stagedParts) ||
        types.value("runner") != "directory" || (types.value("runner/proton") != "file" && types.value("runner/proton") != "link") || types.value("tool") != "file" ||
        (types.contains("prefix") != manifest["prefix_present"].toBool()) ||
        (manifest["prefix_present"].toBool() && (types.value("prefix") != "directory" || types.value("prefix/system.reg") != "file")))
        fail("Incomplete game environment payload.");
    save_detail::noLinks(destination); save_detail::noLinks(lib.prefix(local.id));
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) fail("Cannot create received environment storage.");
    const QJsonObject ownership{{"schema", 1}, {"sha256", sha256}, {"game_id", local.id}};
    if (exists(destination)) {
        auto saved = readJson(destination + "/ownership.json");
        const auto savedPrefixId = saved.take("prefix_identity").toString();
        if (saved != ownership) {
            // If a prior LAN transfer failed mid-finalization and the source regenerated the
            // environment bundle on retry, replace only our own unfinished transfer state.
            const bool unfinishedTransfer = QFileInfo::exists(local.folder + "/.novelty-transfer.json") &&
                saved["schema"].toInt() == 1 && saved["game_id"].toString() == local.id;
            const bool ownedPrefix = !exists(lib.prefix(local.id)) ||
                (!savedPrefixId.isEmpty() && folderIdentity(lib.prefix(local.id)) == savedPrefixId);
            if (!unfinishedTransfer || !ownedPrefix)
                fail("A different local environment already exists.");
            if (exists(lib.prefix(local.id)) && !QDir(lib.prefix(local.id)).removeRecursively())
                fail("Cannot replace unfinished transferred prefix.");
            if (!QDir(destination).removeRecursively())
                fail("Cannot replace unfinished transferred environment.");
            persistParent(destination);
        }
    }
    if (!exists(destination)) {
        if (exists(lib.prefix(local.id))) fail("A local prefix already exists; refusing to replace it with peer state.");
        // v2 files already occupy space on the library filesystem.
        requireAvailableSpace(lib.root(), streamed ? 0 : total);
        int part = 0;
        QTemporaryDir temporary(lib.gamePath(local.id, "environment-stage-XXXXXX"));
        if (!temporary.isValid()) fail("Cannot stage received environment.");
        const auto stage = temporary.path();
        for (const auto &value : entries) {
            const auto entry = value.toObject(); const auto path = stage + '/' + storagePath(entry["path"].toString());
            const auto type = entry["type"].toString();
            if (type == "directory") { if (!QDir().mkpath(path)) fail("Cannot create environment directory."); }
            else if (type == "file") {
                if (!QDir().mkpath(QFileInfo(path).absolutePath())) fail("Cannot create environment parent.");
                if (streamed) {
                    const auto source = local.folder + '/' + environmentPartsName + '/' + QString::number(part++);
                    save_detail::noLinks(source);
                    if (!QFileInfo(source).isFile() || QFileInfo(source).size() != entry["size"].toInteger() ||
                        transferHash(source, {}) != entry["sha256"].toString() || !QFile::rename(source, path))
                        fail("Staged environment file failed verification.");
                } else {
                    QFile output(path); if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) fail("Cannot create environment file.");
                    auto remaining = qint64(entry["size"].toDouble()); QCryptographicHash hash(QCryptographicHash::Sha256);
                    while (remaining > 0) {
                        const auto bytes = readExact(input, std::min<qint64>(remaining, 1024 * 1024));
                        writeAll(output, bytes); hash.addData(bytes); remaining -= bytes.size();
                    }
                    if (QString::fromLatin1(hash.result().toHex()) != entry["sha256"].toString() || !output.flush()) fail("Game environment failed verification.");
                    output.close();
                }
                const auto relative = entry["path"].toString();
                // Wine registry hives and Proton's tracked source paths are text; binaries stay byte-exact.
                if (QStringList{"prefix/system.reg", "prefix/user.reg", "prefix/userdef.reg", "prefix/tracked_files"}.contains(relative)) {
                    QFile registry(path); if (!registry.open(QIODevice::ReadOnly)) fail("Cannot read received registry.");
                    if (registry.size() > 64 * 1024 * 1024) fail("Received registry exceeds the rebinding limit.");
                    const auto bytes = registry.readAll(); registry.close();
                    const auto text = QString::fromUtf8(bytes);
                    if (text.toUtf8() != bytes) fail("Received Wine registry is not valid UTF-8; it cannot be rebound safely.");
                    const auto rebased = rebase(text, roots).toUtf8();
                    if (rebased != bytes) { QSaveFile updated(path); if (!updated.open(QIODevice::WriteOnly)) fail("Cannot rebind received registry."); writeAll(updated, rebased); if (!updated.commit()) fail("Cannot save rebound registry."); }
                }
                if (!QFile::setPermissions(path, QFile::Permissions(entry["mode"].toInt()) | QFile::ReadOwner | QFile::WriteOwner)) fail("Cannot restore environment permissions.");
            }
        }
        validateTransferLauncher(stage + "/tool");
        if (!types.contains("runner/version")) {
            QFile version(stage + '/' + runnerRelative + "/version");
            if (!version.open(QIODevice::WriteOnly | QIODevice::NewOnly)) fail("Cannot preserve source Proton version.");
            writeAll(version, game.runnerRevision.toUtf8()); version.close();
        }
        // All files are verified before any link is created; links never participate in extraction.
        for (const auto &value : entries) {
            const auto entry = value.toObject(); if (entry["type"] != "link") continue;
            const auto reference = entry["target"].toString();
            auto target = reference == "@host-root" ? QString("/") : targets[reference.section('/', 0, 0).mid(1)].toString() +
                (reference.contains('/') ? '/' + reference.section('/', 1) : QString());
            const auto relative = entry["path"].toString();
            const auto finalPath = relative.startsWith("prefix/") ? lib.prefix(local.id) + relative.mid(6) : destination + '/' + storagePath(relative);
            if (target == lib.root() || target.startsWith(lib.root() + '/'))
                target = QDir(QFileInfo(finalPath).absolutePath()).relativeFilePath(target);
            const auto path = stage + '/' + storagePath(relative);
            if (!QDir().mkpath(QFileInfo(path).absolutePath()) || ::symlink(QFile::encodeName(target).constData(), QFile::encodeName(path).constData()) != 0) fail("Cannot recreate received environment link.");
        }
        auto publishedOwnership = ownership;
        if (manifest["prefix_present"].toBool()) publishedOwnership["prefix_identity"] = folderIdentity(stage + "/prefix");
        writeJson(stage + "/ownership.json", publishedOwnership);
        durableTree(stage);
        if (!QDir().rename(stage, destination)) fail("Cannot publish received environment.");
        temporary.setAutoRemove(false); persistParent(destination);
    }
    validateTransferLauncher(game.umuResolved);
    if (!runnerInstallationReady(lib.root(), game.runner) || resolveProgram(game.umuResolved).isEmpty() ||
        !QFileInfo(game.workingDirectory).isDir()) fail("Received environment has unavailable tools or working directory.");
    if (manifest["prefix_present"].toBool()) {
        const auto stagedPrefix = destination + "/prefix";
        if (exists(stagedPrefix)) {
            if (exists(lib.prefix(local.id)) || !QDir().mkpath(QFileInfo(lib.prefix(local.id)).absolutePath()) || !QDir().rename(stagedPrefix, lib.prefix(local.id)))
                fail("Cannot publish received prefix.");
            persistParent(lib.prefix(local.id)); persistParent(stagedPrefix);
        }
        if (folderIdentity(lib.prefix(local.id)) != readJson(destination + "/ownership.json")["prefix_identity"].toString() ||
            !QFileInfo(lib.prefix(local.id) + "/system.reg").isFile()) fail("Received prefix is missing or has changed.");
        ensureGameMappings(lib, game);
        // Reissue device-local setup evidence only after validating the received prefix and runner.
        preparePrefix(lib, game, [] { return 0; });
        auto receipt = readJson(lib.gamePath(local.id, "recipe.lock.json"));
        receipt["winetricks_applied"] = QJsonArray::fromStringList(applied);
        writeDurableJson(lib.gamePath(local.id, "recipe.lock.json"), receipt);
    }
    if (runnerVersion(game.runner) != game.runnerRevision) fail("Received Proton version differs from the source environment.");
    durableTree(destination);
    return game;
}
} // namespace novelty
