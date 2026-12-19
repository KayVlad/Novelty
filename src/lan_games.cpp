#include "filesystem_checks.h"
#include "transfer_hash.h"
#include "filesystem_durability.h"
#include "lan_games.h"
#include "game_environment.h"
#include "game_environment_bundle.h"
#include "saves.h"
#include "playtime.h"
#include "devices.h"
#include <QtCore/qdir.h>
#include <QtCore/qdatetime.h>
#include <QtCore/qdiriterator.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qpointer.h>
#include <QtCore/qscopeguard.h>
#include <QtCore/qregularexpression.h>
#include <QtCore/qset.h>
#include <QtCore/quuid.h>
#include <QtCore/qsysinfo.h>
#include <algorithm>
#include <stdexcept>

namespace novelty {
namespace {
constexpr qint64 maxGameBytes = 512LL * 1024 * 1024 * 1024;
constexpr int maxGameEntries = 100000;
constexpr int batchSize = 128;
bool environmentPart(const QString &path) {
    return path.startsWith(QString(environmentPartsName) + '/');
}
constexpr int allowedFileMode = int(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner |
                                    QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup |
                                    QFile::ReadOther | QFile::WriteOther | QFile::ExeOther);
bool transferableBackend(const QString &backend) { return backend == "umu" || backend == "native"; }
QString rebaseToken(QString value, const QString &from, const QString &to) {
    if (from.isEmpty()) return value;
    return value.replace(QRegularExpression(QRegularExpression::escape(from) + R"((?=$|[/\\\s"'=:;,]))"), to);
}
void checkNativePortableValue(const QString &value, const QString &folder, const QString &label) {
    static const QRegularExpression externalPath(R"((?:^|[=;,\s])/(?!/))");
    const auto rebased = rebaseToken(value, folder, "@game");
    if (externalPath.match(rebased).hasMatch())
        throw std::runtime_error(("Cannot reproduce uncaptured host path in " + label + ": " + value).toStdString());
}
bool uuid(const QString &id) { return !QUuid(id).isNull() && !id.contains('/'); }
bool safePath(const QString &path, bool internalPartFile = false) {
    if (path.isEmpty() || path.size() > 1024 || path.startsWith('/') ||
        path.contains('\\') || path.contains(QChar::Null) || QDir::cleanPath(path) != path ||
        path == ".novelty-transfer.json" || (!internalPartFile && path.endsWith(".novelty-part"))) return false;
    for (const auto &part : path.split('/')) if (part.isEmpty() || part == "." || part == "..") return false;
    return true;
}
bool safeName(const QString &name) {
    if (name.isEmpty() || name.size() > 100 || name.startsWith('.')) return false;
    for (const auto c : name) if (c.unicode() < 0x20 || c.unicode() == 0x7f) return false;
    return name != ".novelty" && !name.contains('/') && !name.contains('\\') &&
        !name.contains(QChar::Null) && name.trimmed() == name;
}
bool digest(const QString &hash) {
    if (hash.size() != 64) return false;
    for (const auto c : hash)
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
              (c >= QLatin1Char('a') && c <= QLatin1Char('f')))) return false;
    return true;
}
QString relativePath(const QString &root, const QString &path) {
    if (path.isEmpty()) return {};
    const auto relative = QDir(root).relativeFilePath(path);
    return safePath(relative) && !relative.startsWith("../") ? relative : QString();
}
void noLinks(const QString &path, const QString &root, bool internalPartFile = false) {
    auto current = root;
    if (QFileInfo(current).isSymbolicLink()) throw std::runtime_error("LAN staging root is a symbolic link.");
    const auto relative = QDir(root).relativeFilePath(path);
    if (!safePath(relative, internalPartFile)) throw std::runtime_error("Unsafe LAN game path.");
    for (const auto &part : relative.split('/')) {
        current += '/' + part;
        if (QFileInfo(current).isSymbolicLink())
            throw std::runtime_error("LAN game path contains a symbolic link.");
    }
}
void collect(const QString &folder, const QSet<QString> &excluded,
             QList<LanGameExchange::Entry> &entries, qint64 &bytes, std::stop_token stop,
             std::atomic<qint64> *progress = nullptr) {
    if (QFileInfo(folder).isSymbolicLink() || !QFileInfo(folder).isDir())
        throw std::runtime_error("Only a real game folder can be transferred.");
    const auto walk = [&](auto &&self, const QString &directory) -> void {
        for (const auto &info : checkedDirectoryEntries(directory, maxGameEntries)) {
            if (stop.stop_requested()) throw std::runtime_error("Game manifest scan was cancelled.");
            const auto relative = QDir(folder).relativeFilePath(info.absoluteFilePath());
            if (!safePath(relative) || info.isSymbolicLink() || (!info.isDir() && !info.isFile()))
                throw std::runtime_error(("Game folder contains an unsupported or unsafe path: " + relative).toStdString());
            if (excluded.contains(relative)) continue;
            if (info.isDir()) {
                entries.append({relative, true, 0, {}});
                self(self, info.absoluteFilePath());
            } else {
                if (info.size() < 0 || info.size() > maxGameBytes - bytes)
                    throw std::runtime_error("Game exceeds the LAN transfer limit.");
                bytes += info.size();
                const int mode = int(info.permissions() & allowedFileMode);
                LanGameExchange::Entry entry{relative, false, info.size(), {}, mode};
                entry.sha256 = transferHash(info.absoluteFilePath(), stop, &entry.checkpoints, progress);
                entries.append(std::move(entry));
            }
            if (entries.size() > maxGameEntries)
                throw std::runtime_error("Game contains too many files for LAN transfer.");
        }
    };
    walk(walk, folder);
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.path < b.path; });
}
QSet<QString> transferExclusions(const SaveConfig &config) {
    QSet<QString> excluded;
    for (const auto &mapping : config.mappings)
        if (mapping.scope == "game") excluded.insert(mapping.path);
    return excluded;
}
QJsonObject descriptor(const Library &lib, const Game &game) {
    const auto config = loadSaveConfig(lib, game.id);
    QJsonArray mappings;
    for (const auto &item : config.mappings)
        mappings.append(QJsonObject{{"scope", item.scope}, {"path", item.path}});
    const auto metadata = QJsonDocument(game.metadata).toJson(QJsonDocument::Compact).size() <= 16 * 1024
        ? game.metadata : QJsonObject{};
    QJsonArray arguments;
    for (const auto &arg : game.arguments)
        arguments.append(game.backend == "native" ? rebaseToken(arg, game.folder, "@game") : arg);
    QJsonObject result{{"environment_schema", 2}, {"backend", game.backend},
            {"folder_name", QFileInfo(game.folder).fileName()},
            {"profile_game_id", config.profileGameId}, {"name", game.name.left(100)},
            {"engine", game.engine.left(60)}, {"executable", relativePath(game.folder, game.executable)},
            {"cwd", relativePath(game.folder, game.workingDirectory)},
            {"locale", game.locale.left(80)}, {"game_identity", config.gameIdentity},
            {"release_identity", config.releaseIdentity},
            {"save_compatibility", config.saveCompatibility}, {"mappings", mappings},
            {"server_game_key", config.serverGameKey},
            {"arguments", arguments}, {"metadata", metadata}};
    if (game.backend == "native") {
        result["architecture"] = QSysInfo::currentCpuArchitecture();
        QJsonObject env;
        for (auto it = game.environment.cbegin(); it != game.environment.cend(); ++it)
            env.insert(it.key(), rebaseToken(it.value(), game.folder, "@game"));
        result["environment"] = env;
    }
    return result;
}
QJsonObject summary(const QJsonObject &full) {
    return {{"profile_game_id", full["profile_game_id"]}, {"name", full["name"]},
            {"engine", full["engine"]}, {"game_identity", full["game_identity"]},
            {"release_identity", full["release_identity"]},
            {"save_compatibility", full["save_compatibility"]}};
}
bool validSummary(const QJsonObject &item) {
    if (!uuid(item["profile_game_id"].toString()) || !safeName(item["name"].toString()) ||
        item["engine"].toString().size() > 60) return false;
    for (const auto &key : {"game_identity", "release_identity", "save_compatibility"})
        if (item[key].toString().size() > 256) return false;
    return true;
}
bool validDescriptor(const QJsonObject &item) {
    if (item.contains("server_game_key")) {
        if (!item["server_game_key"].isString() || item["server_game_key"].toString().toUtf8().size() > 256)
            return false;
        for (const auto c : item["server_game_key"].toString())
            if (c.isNull() || c.category() == QChar::Other_Control) return false;
    }
    if (item.contains("backend") && !transferableBackend(item["backend"].toString())) return false;
    if (item.contains("architecture")) {
        const auto arch = item["architecture"].toString();
        if (arch.isEmpty() || arch.size() > 64) return false;
    }
    if (item.contains("environment")) {
        if (!item["environment"].isObject() || item["environment"].toObject().size() > 64) return false;
        const auto env = item["environment"].toObject();
        for (auto it = env.begin(); it != env.end(); ++it)
            if (!it.value().isString() || !supportedGameEnvironment(it.key(), it.value().toString())) return false;
    }
    if ((item.contains("environment_schema") && (item["environment_schema"] != 2 || !safeName(item["folder_name"].toString()))) ||
        !validSummary(item) ||
        item["engine"].toString().size() > 60 || item["locale"].toString().size() > 80 ||
        !item["mappings"].isArray() || item["mappings"].toArray().size() > 32 ||
        !item["arguments"].isArray() || item["arguments"].toArray().size() > 64 ||
        !item["metadata"].isObject() ||
        QJsonDocument(item["metadata"].toObject()).toJson(QJsonDocument::Compact).size() > 16 * 1024 ||
        QJsonDocument(item).toJson(QJsonDocument::Compact).size() > 48 * 1024) return false;
    int argumentBytes = 0;
    for (const auto &value : item["arguments"].toArray()) {
        if (!value.isString() || value.toString().contains(QChar::Null)) return false;
        argumentBytes += value.toString().toUtf8().size() + 1;
        if (argumentBytes > 64 * 1024) return false;
    }
    if (item["executable"].toString().isEmpty()) return false;
    for (const auto &key : {"executable", "cwd"})
        if (!item[key].toString().isEmpty() && !safePath(item[key].toString())) return false;
    for (const auto &key : {"game_identity", "release_identity", "save_compatibility"})
        if (item[key].toString().size() > 256) return false;
    QList<QPair<QString, QString>> mappings;
    for (const auto &value : item["mappings"].toArray()) {
        const auto mapping = value.toObject();
        const auto scope = mapping["scope"].toString();
        const auto path = mapping["path"].toString();
        if (!QStringList{"game", "prefix", "appdata", "documents", "renpy"}.contains(scope) ||
            (scope == "renpy" && (path.contains('/') || path.startsWith('.'))) ||
            path.size() > 512 || !safePath(path))
            return false;
        for (const auto &[otherScope, otherPath] : mappings)
            if (scope == otherScope && (path == otherPath || path.startsWith(otherPath + '/') ||
                                        otherPath.startsWith(path + '/'))) return false;
        mappings.append({scope, path});
    }
    return true;
}
}

QPair<QList<LanGameExchange::Entry>, qint64> previewLanGameManifest(const Library &lib, const QString &gameId) {
    const auto game = lib.game(gameId);
    const auto excluded = transferExclusions(loadSaveConfig(lib, gameId));
    QList<LanGameExchange::Entry> entries;
    qint64 bytes = 0;
    collect(game.folder, excluded, entries, bytes, {});
    return {entries, bytes};
}

void validateLanGameManifest(const QJsonObject &item,
                             const QList<LanGameExchange::Entry> &entries, qint64 totalBytes) {
    if (!validDescriptor(item) || entries.isEmpty() || entries.size() > maxGameEntries ||
        totalBytes < 0 || totalBytes > maxGameBytes)
        throw std::runtime_error("Invalid paired-device game manifest.");
    const bool streamed = item["environment_schema"] == 2 && item["backend"].toString("umu") == "umu";
    int ordinal = 0;
    QHash<QString, bool> paths;
    qint64 bytes = 0;
    for (const auto &entry : entries) {
        if (!safePath(entry.path) || paths.contains(entry.path) || entry.size < 0 ||
            (entry.directory && (entry.size != 0 || !entry.sha256.isEmpty() || entry.mode != -1)) ||
            (!entry.directory && (!digest(entry.sha256) || entry.size > maxGameBytes - bytes ||
                                  (entry.mode != -1 && (entry.mode < 0 || (entry.mode & ~allowedFileMode))))))
            throw std::runtime_error("Invalid game manifest entry.");
        if (streamed && entry.path == environmentPartsName && !entry.directory)
            throw std::runtime_error("Invalid environment staging directory.");
        if (streamed && environmentPart(entry.path) &&
            (entry.directory || entry.path != QString(environmentPartsName) + '/' + QString::number(ordinal++)))
            throw std::runtime_error("Invalid environment file order.");
        if (!entry.reusePath.isEmpty() && (!streamed || !environmentPart(entry.path) ||
            !safePath(entry.reusePath) || !(entry.reusePath.startsWith("runners/") ||
                                           entry.reusePath.startsWith("runtime/umu/"))))
            throw std::runtime_error("Invalid runtime file reference.");
        for (const auto &value : item["mappings"].toArray()) {
            const auto mapping = value.toObject();
            const auto path = mapping["path"].toString();
            if (mapping["scope"] == "game" && (entry.path == path || entry.path.startsWith(path + '/')))
                throw std::runtime_error("Game transfer includes a mapped save location. Transfer saves separately.");
        }
        paths.insert(entry.path, entry.directory);
        if (!entry.directory) bytes += entry.size;
    }
    for (const auto &entry : entries)
        for (auto parent = QFileInfo(entry.path).path(); parent != "."; parent = QFileInfo(parent).path())
            if (!paths.contains(parent) || !paths.value(parent))
                throw std::runtime_error("Game manifest omits a parent directory.");
    if (bytes != totalBytes) throw std::runtime_error("Game manifest byte count differs.");
    const auto backend = item["backend"].toString("umu");
    if (backend == "umu" && item["environment_schema"] == 2 && (!paths.contains(environmentArchiveName) || paths.value(environmentArchiveName)))
        throw std::runtime_error("Peer game has no reproducible environment bundle. Update both devices.");
    const auto executable = item["executable"].toString();
    const auto cwd = item["cwd"].toString();
    if (streamed && (!ordinal || !paths.value(environmentPartsName) || executable == environmentArchiveName ||
                     environmentPart(executable) || cwd == environmentPartsName))
        throw std::runtime_error("Incomplete environment file list.");
    if (!paths.contains(executable) || paths.value(executable) ||
        (!cwd.isEmpty() && (!paths.contains(cwd) || !paths.value(cwd))))
        throw std::runtime_error("Game manifest does not contain its executable or working directory.");
}

static QString finalizeReceivedGame(Library &library, QString stage, const QJsonObject &descriptor,
                                    const QList<LanGameExchange::Entry> &entries, const QString &remoteGameId,
                                    const QSet<QString> &verifiedStagedFiles) {
    QSet<QString> expected{QStringLiteral(".novelty-transfer.json")};
    for (const auto &entry : entries) {
        expected.insert(entry.path);
        const auto path = stage + '/' + entry.path;
        noLinks(path, stage);
        const QFileInfo info(path);
        if (entry.directory ? !info.isDir() : (!info.isFile() || info.size() != entry.size ||
            !verifiedStagedFiles.contains(entry.path)))
            throw std::runtime_error("Staged game failed final verification.");
    }
    QDirIterator it(stage, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto info = it.nextFileInfo();
        const auto relative = QDir(stage).relativeFilePath(info.absoluteFilePath());
        if (info.isSymbolicLink() || !expected.contains(relative))
            throw std::runtime_error("Staged game contains an unverified file.");
    }
    const auto destination = library.root() + '/' + descriptor["folder_name"].toString();
    for (const auto &local : library.games())
        if (loadSaveConfig(library, local.id).profileGameId == remoteGameId && local.folder != destination)
            throw std::runtime_error("This paired-device game was installed during the transfer.");
    persistTree(stage); persistParent(stage);
    if (stage != destination) {
        if (QFileInfo(destination).exists() || QFileInfo(destination).isSymbolicLink())
            throw std::runtime_error("A game folder with this name already exists in Games. The verified transfer is kept.");
        if (!QDir().rename(stage, destination)) throw std::runtime_error("Cannot place verified game in Games.");
        persistParent(destination); persistParent(stage);
        stage = destination;
    }
    Game local;
    for (const auto &game : library.games()) if (game.folder == destination) local = game;
    if (local.id.isEmpty()) {
        const auto preferred = library.settings()["runner"].toString();
        const auto localRunner = QFileInfo(QDir(preferred).filePath("proton")).isFile() ? preferred : QString();
        if (library.import({inspect(destination, library.root())}, localRunner) != 1)
            throw std::runtime_error("Game files arrived, but registration failed. Retry the LAN installation.");
        for (const auto &game : library.games()) if (game.folder == destination) local = game;
    }
    if (local.id.isEmpty()) throw std::runtime_error("Transferred game was not registered.");
    const auto backend = descriptor["backend"].toString("umu");
    if (backend == "umu") {
        QString environmentHash;
        for (const auto &entry : entries) if (entry.path == environmentArchiveName) environmentHash = entry.sha256;
        const int parts = std::count_if(entries.cbegin(), entries.cend(),
            [](const auto &entry) { return environmentPart(entry.path); });
        local = restoreGameEnvironment(library, local, destination + '/' + environmentArchiveName, environmentHash, parts);
        if (!QDir(destination + '/' + environmentPartsName).removeRecursively())
            throw std::runtime_error("Cannot finish environment cleanup. Retry the LAN installation.");
        local.backend = "umu";
    } else if (backend == "native") {
        if (descriptor.contains("architecture") &&
            descriptor["architecture"].toString() != QSysInfo::currentCpuArchitecture())
            throw std::runtime_error("The source native game uses a different CPU architecture.");
        local.backend = "native";
        local.source = "peer";
        local.installPending = false;
        local.installer.clear();
        local.runner.clear();
        local.runnerSelector.clear();
        local.runnerRevision.clear();
        local.umuLauncher.clear();
        local.umuResolved.clear();
        local.winetricks.clear();
        local.arguments.clear();
        for (const auto &arg : descriptor["arguments"].toArray())
            local.arguments.append(rebaseToken(arg.toString(), "@game", destination));
        local.environment.clear();
        const auto env = descriptor["environment"].toObject();
        for (auto it = env.begin(); it != env.end(); ++it) {
            const auto value = rebaseToken(it.value().toString(), "@game", destination);
            if (!supportedGameEnvironment(it.key(), value))
                throw std::runtime_error(("Unsupported environment variable in source game: " + it.key()).toStdString());
            local.environment.insert(it.key(), value);
        }
    } else {
        throw std::runtime_error("Unsupported peer game backend.");
    }
    local.name = descriptor["name"].toString();
    local.locale = descriptor["locale"].toString();
    local.metadata = descriptor["metadata"].toObject();
    // For umu, restoreGameEnvironment has already rebound materialized launch settings.
    // For native, arguments and environment were rebased above.
    const auto executable = descriptor["executable"].toString();
    if (!executable.isEmpty()) {
        const auto path = destination + '/' + executable;
        if (!QFileInfo(path).isFile() || QFileInfo(path).isSymbolicLink())
            throw std::runtime_error("Transferred game executable is missing.");
        if (backend == "native" && !nativeExecutable(path))
            throw std::runtime_error("Transferred native game executable is not runnable.");
        local.executable = path;
    }
    const auto cwd = descriptor["cwd"].toString();
    local.workingDirectory = cwd.isEmpty() ? destination : destination + '/' + cwd;
    if (!QFileInfo(local.workingDirectory).isDir())
        throw std::runtime_error("Transferred game working directory is missing.");
    auto config = loadSaveConfig(library, local.id);
    config.profileGameId = remoteGameId;
    config.gameIdentity = descriptor["game_identity"].toString();
    config.releaseIdentity = descriptor["release_identity"].toString();
    config.saveCompatibility = descriptor["save_compatibility"].toString();
    config.serverGameKey = descriptor["server_game_key"].toString();
    config.mappings.clear();
    for (const auto &value : descriptor["mappings"].toArray()) {
        const auto item = value.toObject();
        // A peer may suggest a home directory but cannot authorize reading or replacing it.
        if (item["scope"] == "renpy") {
            config.mappings.clear();
            config.candidates = descriptor["mappings"].toArray();
            break;
        }
        config.mappings.append({item["scope"].toString(), item["path"].toString()});
    }
    if (config.mappings.isEmpty()) { config.discoveryState = "searching"; config.discoverySource.clear(); }
    library.save(local, &config);
    persistTree(library.gamePath(local.id, "saves.json"));
    persistParent(library.gamePath(local.id, "saves.json"));
    if (!QFile::remove(destination + "/.novelty-transfer.json"))
        throw std::runtime_error("Game settings were saved, but transfer cleanup is pending. Retry the LAN installation.");
    persistParent(destination + "/.novelty-transfer.json");
    if (backend == "umu") {
        QFile::remove(destination + '/' + environmentArchiveName); // Registration committed; an interrupted cleanup is harmless.
        persistParent(destination + '/' + environmentArchiveName);
    }
    return local.id;
}

LanGameExchange::LanGameExchange(Library &library, LanConnection &connection,
                                 LanSaveExchange &router, QObject *parent)
    : QObject(parent), library_(library), connection_(connection), router_(router), timeout_(this), manifestPoll_(this), resumePoll_(this), sendingTimeout_(this), finalPoll_(this) {
    timeout_.setSingleShot(true);
    QObject::connect(&timeout_, &QTimer::timeout, this, [this] {
        fail("LAN game transfer stalled. Reconnect to retry completed files.");
    });
    sendingTimeout_.setSingleShot(true);
    QObject::connect(&sendingTimeout_, &QTimer::timeout, this, [this] { fail("Source game transfer stalled."); });
    QPointer<LanGameExchange> guard(this);
    connection_.onClosed = [guard, previous = std::move(connection_.onClosed)] {
        if (previous) previous();
        if (guard) guard->releaseSending();
    };
    connection_.onGameBlock = [guard](const QString &id, const QByteArray &bytes) {
        if (!guard) throw std::runtime_error("Unexpected game block.");
        guard->receiveChunk(id, bytes);
    };
    router_.onOtherMessage = [guard](const QJsonObject &message) {
        if (guard) guard->handle(message);
    };
    router_.onTransportDrain = [guard] { if (guard) {
        if (!guard->sendingRequest_.isEmpty()) guard->sendingTimeout_.start(120000);
        guard->pump();
    } };
    manifestPoll_.setInterval(50);
    QObject::connect(&manifestPoll_, &QTimer::timeout, this, [this] {
        if (!manifestFuture_.valid()) return;
        if (manifestFuture_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            const auto now = QDateTime::currentMSecsSinceEpoch();
            if (now - lastManifestHeartbeat_ >= 1000) {
                lastManifestHeartbeat_ = now;
                try {
                    connection_.send({{"type", "game-manifest-progress"}, {"request_id", sendingRequest_},
                                      {"phase", scanPhase_.load()}, {"checked", scannedBytes_.load()}});
                } catch (const std::exception &e) { fail(QString::fromUtf8(e.what())); }
            }
            return;
        }
        manifestPoll_.stop();
        try {
            auto result = manifestFuture_.get();
            if (manifestWorker_.joinable()) manifestWorker_.join();
            sendingEntries_ = std::move(result.first); sendingBytes_ = result.second;
            if (sendingEntries_.isEmpty()) throw std::runtime_error("Game folder has no transferable files.");

            sendingIndex_ = 0;
            connection_.send({{"type", "game-manifest-begin"}, {"request_id", sendingRequest_},
                {"profile_game_id", sendingDescriptor_["profile_game_id"].toString()},
                {"descriptor", sendingDescriptor_}, {"entries", sendingEntries_.size()},
                {"bytes", static_cast<double>(sendingBytes_)}});
            sendingManifest_ = true; pump();
        } catch (const std::exception &e) { fail(QString::fromUtf8(e.what())); }
    });
    finalPoll_.setInterval(100);
    QObject::connect(&finalPoll_, &QTimer::timeout, this, [this] {
        if (!finalFuture_.valid() || finalFuture_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            const auto now = QDateTime::currentMSecsSinceEpoch();
            if (connection_.ready() && now - lastManifestHeartbeat_ >= 10000) {
                lastManifestHeartbeat_ = now;
                try { connection_.send({{"type", "game-install-progress"}, {"request_id", requestId_}}); }
                catch (const std::exception &) { connection_.close(); }
            }
            return;
        }
        finalPoll_.stop();
        try {
            const auto id = finalFuture_.get(); if (finalWorker_.joinable()) finalWorker_.join();
            // The installation already committed. A disconnected sender will
            // release the source lock independently.
            try { if (connection_.ready()) connection_.send({{"type", "game-received"}, {"request_id", requestId_}}); }
            catch (const std::exception &) { connection_.close(); }
            requestId_.clear(); if (onInstalled) onInstalled(id);
        } catch (const std::exception &e) { fail(QString::fromUtf8(e.what())); }
    });
    resumePoll_.setInterval(50);
    QObject::connect(&resumePoll_, &QTimer::timeout, this, [this] {
        if (!resumeFuture_.valid()) return;
        if (resumeFuture_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            const auto now = QDateTime::currentMSecsSinceEpoch();
            if (now - lastManifestHeartbeat_ >= 10000) {
                lastManifestHeartbeat_ = now;
                try { connection_.send({{"type", "game-install-progress"}, {"request_id", requestId_}}); }
                catch (const std::exception &e) { fail(QString::fromUtf8(e.what())); }
            }
            return;
        }
        resumePoll_.stop();
        try {
            resume_ = resumeFuture_.get();
            verifiedStagedFiles_ = std::move(resume_.verified);
            if (onReused) onReused(resume_.reused);
            qint64 remaining = 0;
            for (const auto &entry : entries_)
                if (!entry.directory && !verifiedStagedFiles_.contains(entry.path)) remaining += entry.size;
            requireAvailableSpace(stage_, remaining - resume_.offset);
            networkBytes_ = 0;
            networkTotal_ = remaining;
            if (resumeWorker_.joinable()) resumeWorker_.join();
            requestNext();
        } catch (const std::exception &e) { fail(QString::fromUtf8(e.what())); }
    });
}

LanGameExchange::~LanGameExchange() {
    manifestPoll_.stop(); resumePoll_.stop(); finalPoll_.stop();
    if (finalWorker_.joinable()) finalWorker_.join();
    if (manifestWorker_.joinable()) { manifestWorker_.request_stop(); manifestWorker_.join(); }
    if (resumeWorker_.joinable()) { resumeWorker_.request_stop(); resumeWorker_.join(); }
}

void LanGameExchange::catalogue() {
    if (!connection_.ready() || !requestId_.isEmpty())
        throw std::runtime_error("Connect to a trusted peer before listing games.");
    requestId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    catalogueAfter_.clear(); catalogueGames_ = {}; catalogueGameIds_.clear();
    connection_.send({{"type", "game-list"}, {"request_id", requestId_}, {"catalogue_schema", 1}});
    timeout_.start(30000);
}

void LanGameExchange::history(const QString &remoteId, const QString &localId) {
    if (!connection_.ready() || !requestId_.isEmpty() || !uuid(remoteId) || !uuid(localId))
        throw std::runtime_error("Invalid history request.");
    historyId_ = remoteId; historyLocal_ = localId; historyAfter_.clear();
    requestId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    connection_.send({{"type", "game-history-get"}, {"request_id", requestId_}, {"profile_game_id", remoteId}});
    timeout_.start(30000);
}

void LanGameExchange::preview(const QString &id) {
    if (!connection_.ready() || !requestId_.isEmpty() || !uuid(id))
        throw std::runtime_error("Cannot fetch this game preview.");
    previewId_ = id;
    requestId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    connection_.send({{"type", "game-list"}, {"request_id", requestId_}, {"preview_id", id}});
    timeout_.start(30000);
}

void LanGameExchange::install(const QJsonObject &selected) {
    if (!connection_.ready() || !requestId_.isEmpty() || !validSummary(selected))
        throw std::runtime_error("Choose a valid paired-device game to install.");
    for (const auto &local : library_.games()) {
        const auto config = loadSaveConfig(library_, local.id);
        if (config.profileGameId == selected["profile_game_id"].toString() &&
            !QFileInfo::exists(local.folder + "/.novelty-transfer.json"))
            throw std::runtime_error("This paired-device game is already installed locally.");
        if (!config.gameIdentity.isEmpty() &&
            config.gameIdentity == selected["game_identity"].toString() &&
            config.releaseIdentity != selected["release_identity"].toString())
            throw std::runtime_error("This title has a different local build. Review save compatibility before installing another copy.");
    }
    stage_.clear();
    descriptor_ = summary(selected); // Preview fields are presentation data, not install identity.
    remoteGameId_ = selected["profile_game_id"].toString();
    requestId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    connection_.send({{"type", "game-manifest"}, {"request_id", requestId_},
                      {"profile_game_id", remoteGameId_}, {"environment_schema", 2}});
    timeout_.start(120000);
}

void LanGameExchange::sendCatalogue(const QJsonObject &request) {
    const auto id = request["request_id"].toString();
    if (!uuid(id)) throw std::runtime_error("Invalid LAN game catalogue request.");
    if (request.contains("head_id")) {
        const auto key = request["head_id"].toString();
        if (!uuid(key)) throw std::runtime_error("Invalid save head request.");
        QString head;
        for (const auto &game : library_.games()) {
            try {
                if (loadSaveConfig(library_, game.id).profileGameId != key) continue;
                if (!library_.busy(game.id) && !game.uninstalled && !game.installPending && QFileInfo(game.folder).isDir())
                    head = appliedSaveSnapshotId(library_, game.id);
                break;
            } catch (const std::exception &) {}
        }
        connection_.send({{"type", "game-head"}, {"request_id", id}, {"profile_game_id", key}, {"snapshot_id", head}});
        return;
    }
    const auto preview = request["preview_id"].toString();
    if (!preview.isEmpty() && !uuid(preview)) throw std::runtime_error("Invalid game preview request.");
    const bool paginated = request["catalogue_schema"] == 1;
    const auto after = request["after"].toString();
    if ((request.contains("catalogue_schema") && !paginated) ||
        (request.contains("after") && (!paginated || !request["after"].isString() ||
                                     (!after.isEmpty() && !uuid(after)))) ||
        (paginated && !preview.isEmpty()))
        throw std::runtime_error("Invalid game catalogue continuation.");
    QJsonArray games;
    QString last;
    bool more = false;
    if (preview.isEmpty() && after.isEmpty()) {
        previewGames_.clear();
        try { historyRevisions_ = playtimeRevisions(library_.root()); }
        catch (const std::exception &) { historyRevisions_.clear(); }
    }
    QList<Game> available;
    if (previewGames_.contains(preview)) {
        try { available.append(library_.game(previewGames_.value(preview))); }
        catch (const std::exception &) { /* Removed after the catalogue was sent. */ }
    } else available = library_.games();
    std::sort(available.begin(), available.end(), [](const auto &a, const auto &b) { return a.id < b.id; });
    for (const auto &game : available) {
        if (paginated && game.id <= after) continue;
        if (!transferableBackend(game.backend) || game.uninstalled || game.installPending || QFileInfo::exists(game.folder + "/.novelty-transfer.json") || library_.busy(game.id) ||
            !QFileInfo(game.folder).isDir() || QFileInfo(game.folder).isSymbolicLink() ||
            folderIdentity(game.folder) != game.folderIdentity ||
            QFileInfo(game.folder).absolutePath() != library_.root()) continue;
        if (game.backend == "native" && !nativeExecutable(game.executable)) continue;
        try {
            const auto full = descriptor(library_, game);
            if (validDescriptor(full)) {
                if (!preview.isEmpty() && full["profile_game_id"] != preview) continue;
                auto item = summary(full);
                previewGames_.insert(full["profile_game_id"].toString(), game.id);
                if (historyRevisions_.contains(game.id)) item["history_revision"] = historyRevisions_.value(game.id);
                // Optional fields on the existing catalogue message. Old clients ignore
                // them; new clients still show titles from servers without previews.
                if (previewData) {
                    item["preview_available"] = true;
                    auto revision = QJsonDocument(full["metadata"].toObject()).toJson(QJsonDocument::Compact);
                    if (coverStamp) revision += coverStamp(game.id).toUtf8();
                    item["preview_revision"] = QString::fromLatin1(QCryptographicHash::hash(revision, QCryptographicHash::Sha256).toHex());
                }
                if (!preview.isEmpty() && previewData) {
                    item["metadata"] = full["metadata"];
                    const auto data = previewData(game.id);
                    item["cover_absent"] = data["cover_absent"].toBool();
                    if (data["cover"].toString().size() <= 40 * 1024) item["cover"] = data["cover"];
                }
                auto next = games; next.append(item);
                if (games.size() >= 64 || QJsonDocument(next).toJson(QJsonDocument::Compact).size() > 60 * 1024) {
                    more = true; break;
                }
                games = next;
                last = game.id;
            }
        } catch (const std::exception &) { /* One damaged game does not hide healthy games. */ }
    }
    if (more && !paginated)
        throw std::runtime_error("Update both devices to browse the complete game library.");
    QJsonObject response{{"type", "game-found"}, {"request_id", id}, {"games", games}};
    if (paginated) {
        response["catalogue_schema"] = 1; response["after"] = after;
        if (more) response["next_after"] = last;
    }
    response["device_name"] = QSysInfo::machineHostName().left(80);
    if (!preview.isEmpty()) response["preview_id"] = preview;
    connection_.send(response);
}

void LanGameExchange::sendManifest(const QJsonObject &request) {
    const auto id = request["request_id"].toString();
    const auto profileGameId = request["profile_game_id"].toString();
    if (request["environment_schema"] != 2)
        throw std::runtime_error("Update both devices to transfer the complete game environment.");
    if (!uuid(id) || !uuid(profileGameId) || !sendingRequest_.isEmpty() || sendingManifest_ || sendingFileActive_ ||
        manifestPoll_.isActive())
        throw std::runtime_error("Invalid or busy LAN game request.");
    Game chosen;
    for (const auto &game : library_.games())
        if (loadSaveConfig(library_, game.id).profileGameId == profileGameId) {
            if (!chosen.id.isEmpty()) throw std::runtime_error("Peer game identity is duplicated.");
            chosen = game;
        }
    if (chosen.id.isEmpty() || !transferableBackend(chosen.backend) || chosen.installPending || QFileInfo::exists(chosen.folder + "/.novelty-transfer.json") ||
        library_.busy(chosen.id) || QFileInfo(chosen.folder).absolutePath() != library_.root() ||
        folderIdentity(chosen.folder) != chosen.folderIdentity)
        throw std::runtime_error("That game is unavailable for LAN installation.");
    QLockFile discoveryLock(library_.gamePath(chosen.id, "launch.lock")); discoveryLock.setStaleLockTime(0);
    if (!QDir().mkpath(QFileInfo(discoveryLock.fileName()).absolutePath()) || !discoveryLock.tryLock())
        throw std::runtime_error("This game is busy. Retry the transfer after it exits.");
    beginSaveObservation(library_, chosen);
    const auto undecided = unresolvedGameSaveLocations(library_, chosen.id);
    if (!undecided.isEmpty()) {
        connection_.send({{"type", "game-error"}, {"request_id", id},
            {"message", ("Choose the save location on the source device before transfer: " +
                         undecided.join(", ")).left(180)}});
        return;
    }
    if (chosen.backend == "native") {
        launchCommand(library_, chosen, false);
        for (auto it = chosen.environment.cbegin(); it != chosen.environment.cend(); ++it)
            checkNativePortableValue(it.value(), chosen.folder, "environment " + it.key());
        for (const auto &argument : chosen.arguments)
            checkNativePortableValue(argument, chosen.folder, "game arguments");
    }
    if (manifestWorker_.joinable()) manifestWorker_.join();
    sendingFolder_ = chosen.folder; sendingRequest_ = id; sendingTimeout_.start(120000);
    sendingDescriptor_ = descriptor(library_, chosen);
    auto excluded = transferExclusions(loadSaveConfig(library_, chosen.id));
    if (chosen.backend == "umu" && QFileInfo::exists(library_.gamePath(chosen.id, "environment") + "/ownership.json")) excluded.insert(environmentArchiveName);
    if (!validDescriptor(sendingDescriptor_))
        throw std::runtime_error("This game's portable settings exceed the LAN transfer limit.");
    if (chosen.backend == "umu") {
        sendingEnvironment_ = std::make_shared<QTemporaryDir>(library_.dataRoot() + "/transfer-environment-XXXXXX");
        if (!sendingEnvironment_->isValid()) throw std::runtime_error("Cannot stage the source game environment.");
    } else {
        sendingEnvironment_.reset();
    }
    lastManifestHeartbeat_ = QDateTime::currentMSecsSinceEpoch();
    sendingGameLock_ = std::make_shared<QLockFile>(library_.gamePath(chosen.id, "launch.lock"));
    sendingGameLock_->setStaleLockTime(0);
    discoveryLock.unlock();
    std::promise<QPair<QList<Entry>, qint64>> promise;
    manifestFuture_ = promise.get_future();
    scanPhase_ = 0;
    scannedBytes_ = 0;
    manifestWorker_ = std::jthread([this, folder = chosen.folder, excluded, root = library_.root(),
                                    gameId = chosen.id, expected = sendingDescriptor_, lock = sendingGameLock_, environment = sendingEnvironment_, promise = std::move(promise)]
                                   (std::stop_token stop) mutable {
        try {
            if (stop.stop_requested()) throw std::runtime_error("Game manifest scan was cancelled.");
            Library worker(root);
            captureAvailableSaveSnapshot(worker, gameId, "before game transfer");
            const auto workerGame = worker.game(gameId);
            if (!lock->tryLock() || !worker.recoveryIssue(gameId).isEmpty() ||
                workerGame.folder != folder || descriptor(worker, workerGame) != expected)
                throw std::runtime_error("Game settings changed or Play started. Retry the transfer.");
            if (stop.stop_requested()) throw std::runtime_error("Game manifest scan was cancelled.");
            QList<Entry> entries; qint64 bytes = 0;
            scanPhase_ = 1;
            collect(folder, excluded, entries, bytes, stop, &scannedBytes_);
            if (workerGame.backend == "umu") {
                scanPhase_ = 2;
                for (const auto &entry : entries)
                    if (entry.path == environmentArchiveName || entry.path == environmentPartsName)
                        throw std::runtime_error("Game folder uses a reserved environment transfer name.");
                const auto header = environment->path() + '/' + environmentArchiveName;
                QList<EnvironmentPart> parts;
                writeGameEnvironment(worker, workerGame, header, stop, &parts, &scannedBytes_);
                const auto headerSize = QFileInfo(header).size();
                if (headerSize > maxGameBytes - bytes || entries.size() + parts.size() + 2 > maxGameEntries)
                    throw std::runtime_error("Game and environment exceed the transfer limit.");
                entries.append({environmentArchiveName, false, headerSize, transferHash(header, stop)});
                bytes += headerSize;
                entries.append({environmentPartsName, true, 0, {}});
                int ordinal = 0;
                for (const auto &part : parts) {
                    if (part.size > maxGameBytes - bytes || part.source.isEmpty())
                        throw std::runtime_error("Cannot transfer this environment file.");
                    const auto path = QString(environmentPartsName) + '/' + QString::number(ordinal++);
                    entries.append({path, false, part.size, part.sha256, -1,
                                    part.reusePath, part.source, part.checkpoints});
                    bytes += part.size;
                }
            }
            promise.set_value({std::move(entries), bytes});
        } catch (...) { promise.set_exception(std::current_exception()); }
    });
    manifestPoll_.start();
}

void LanGameExchange::sendFile(const QJsonObject &request) {
    const auto id = request["request_id"].toString();
    const auto indices = request["files"].toArray();
    if (id != sendingRequest_ || !uuid(id) || sendingManifest_ || sendingFileActive_ ||
        !sendQueue_.isEmpty() || sendingFolder_.isEmpty() || indices.isEmpty() || indices.size() > batchSize)
        throw std::runtime_error("Unexpected LAN game file request.");
    for (const auto &value : indices) {
        const int index = value.toInt(-1);
        if (index < 0 || index >= sendingEntries_.size() || sendingEntries_.at(index).directory ||
            (!sendQueue_.isEmpty() && index <= sendQueue_.last()))
            throw std::runtime_error("Requested game file is not in the manifest.");
        sendQueue_.append(index);
    }
    const auto &first = sendingEntries_.at(sendQueue_.first());
    const auto offset = request["offset"].toInteger(0);
    resumeOffset_ = 0;
    if (offset > 0 && offset <= first.size && offset % transferCheckpoint == 0) {
        const auto proof = first.checkpoints.mid((offset / transferCheckpoint - 1) * 32, 32);
        if (proof.size() == 32 && proof.toHex() == request["proof"].toString().toLatin1())
            resumeOffset_ = offset;
    }
    pump();
}

void LanGameExchange::openNextFile() {
    sendingCurrent_ = sendQueue_.takeFirst();
    const auto &entry = sendingEntries_.at(sendingCurrent_);
    const auto root = entry.path == environmentArchiveName && sendingEnvironment_ ? sendingEnvironment_->path() : sendingFolder_;
    const auto file = entry.source.isEmpty() ? root + '/' + entry.path : entry.source;
    if (entry.source.isEmpty()) noLinks(file, root);
    else if (QFileInfo(file).canonicalFilePath() != file)
        throw std::runtime_error("Environment path changed during transfer.");
    sendingFile_.setFileName(file);
    if (!sendingFile_.open(QIODevice::ReadOnly) || sendingFile_.size() != entry.size || !sendingFile_.seek(resumeOffset_))
        throw std::runtime_error("Game file changed during transfer.");
    sendingPath_ = entry.path;
    sendingCurrentBytes_ = resumeOffset_;
    resumeOffset_ = 0;
    sendingFileActive_ = true;
    connection_.send({{"type", "game-file-begin"}, {"request_id", sendingRequest_},
        {"path", entry.path}, {"size", entry.size}, {"offset", sendingCurrentBytes_}, {"sha256", entry.sha256}});
}

void LanGameExchange::pump() {
    if (!connection_.ready()) return;
    try {
        while (sendingManifest_ && connection_.pendingBytes() < LanConnection::highWater) {
            if (sendingIndex_ == sendingEntries_.size()) {
                connection_.send({{"type", "game-manifest-end"}, {"request_id", sendingRequest_}});
                sendingManifest_ = false; break;
            }
            const auto &entry = sendingEntries_[sendingIndex_++];
            QJsonObject entryMessage{{"type", "game-entry"}, {"request_id", sendingRequest_},
                {"path", entry.path}, {"directory", entry.directory},
                {"size", static_cast<double>(entry.size)}, {"sha256", entry.sha256}};
            if (!entry.directory && entry.mode >= 0) entryMessage["mode"] = entry.mode;
            if (!entry.reusePath.isEmpty()) entryMessage["reuse"] = entry.reusePath;
            connection_.send(entryMessage);
        }
        while ((sendingFileActive_ || !sendQueue_.isEmpty()) && connection_.pendingBytes() < LanConnection::highWater) {
            if (!sendingFileActive_) openNextFile();
            const auto bytes = sendingFile_.read(LanConnection::blockSize);
            if (!bytes.isEmpty()) {
                sendingCurrentBytes_ += bytes.size();
                connection_.sendBlock(LanConnection::Stream::Game, sendingRequest_, bytes);
            } else {
                if (sendingFile_.error() != QFile::NoError)
                    throw std::runtime_error("Cannot read game file during transfer.");
                sendingFile_.close();
                if (sendingCurrentBytes_ != sendingEntries_.at(sendingCurrent_).size)
                    throw std::runtime_error("Game file changed during transfer.");
                connection_.send({{"type", "game-file-end"}, {"request_id", sendingRequest_},
                                  {"path", sendingPath_}});
                sendingPath_.clear(); sendingFileActive_ = false;
            }
        }
    } catch (const std::exception &e) { fail(QString::fromUtf8(e.what())); }
}

void LanGameExchange::receiveBegin(const QJsonObject &message) {
    const auto incoming = message["descriptor"].toObject();
    const auto count = message["entries"].toInt(-1);
    const auto bytes = message["bytes"].toDouble(-1);
    if (message["request_id"].toString() != requestId_ ||
        message["profile_game_id"].toString() != remoteGameId_ ||
        incoming["environment_schema"] != 2 || !validDescriptor(incoming) || summary(incoming) != descriptor_ ||
        count < 1 || count > maxGameEntries || bytes < 0 || bytes > maxGameBytes ||
        bytes != qint64(bytes) || receivingManifest_ || !stage_.isEmpty())
        throw std::runtime_error("Invalid paired-device game manifest.");
    if (QFileInfo(library_.root()).isSymbolicLink())
        throw std::runtime_error("Games root is a symbolic link.");
    descriptor_ = incoming;
    stage_ = library_.root() + "/.novelty-incoming-" + connection_.peerFingerprint().left(16) + '-' + remoteGameId_;
    if (QFileInfo(stage_).isSymbolicLink()) throw std::runtime_error("LAN game staging path is unsafe.");
    const auto marker = stage_ + "/.novelty-transfer.json";
    const QJsonObject identity{{"schema", 2}, {"peer", connection_.peerFingerprint()},
        {"profile_game_id", remoteGameId_},
        {"game_identity", descriptor_["game_identity"]},
        {"release_identity", descriptor_["release_identity"]},
        {"save_compatibility", descriptor_["save_compatibility"]}};
    // A prior attempt may have placed the verified folder but failed while registering
    // its settings. The same ownership marker makes that step retryable too.
    // Otherwise fail fast before downloading gigabytes into a conflicting folder name.
    const auto published = library_.root() + '/' + descriptor_["folder_name"].toString();
    if (!QFileInfo::exists(stage_) && QFileInfo::exists(published + "/.novelty-transfer.json")) {
        if (QFileInfo(published).isSymbolicLink() || QFileInfo(published + "/.novelty-transfer.json").isSymbolicLink() ||
            readJson(published + "/.novelty-transfer.json") != identity)
            throw std::runtime_error("An existing game folder belongs to a different transfer.");
        stage_ = published;
    } else if (QFileInfo(published).exists() || QFileInfo(published).isSymbolicLink()) {
        throw std::runtime_error(("A game folder named \"" + descriptor_["folder_name"].toString() +
            "\" already exists in Games. Remove or rename it before installing from a paired device.").toStdString());
    }
    const auto activeMarker = stage_ + "/.novelty-transfer.json";
    if (QFileInfo(stage_).exists()) {
        if (!QFileInfo(stage_).isDir() || QFileInfo(activeMarker).isSymbolicLink() || readJson(activeMarker) != identity)
            throw std::runtime_error("An incomplete game folder needs review before retrying this transfer.");
    } else {
        if (!QDir().mkdir(stage_)) throw std::runtime_error("Cannot stage the incoming game inside Games.");
        writeJson(marker, identity);
    }
    entries_.clear(); receivedPaths_.clear(); expectedEntries_ = count; receivedEntries_ = 0; totalBytes_ = qint64(bytes);
    completeBytes_ = 0; nextEntry_ = requestedThrough_ = 0; receivingManifest_ = true;
    if (onPhase) onPhase("Receiving file list");
    timeout_.start(120000);
}

void LanGameExchange::receiveEntry(const QJsonObject &message) {
    if (!receivingManifest_ || message["request_id"].toString() != requestId_ ||
        receivedEntries_ >= expectedEntries_)
        throw std::runtime_error("Unexpected game manifest entry.");
    const auto rawSize = message["size"].toDouble(-1);
    if (rawSize < 0 || rawSize > maxGameBytes || rawSize != qint64(rawSize))
        throw std::runtime_error("Invalid game manifest entry size.");
    int mode = -1;
    if (message.contains("mode")) {
        const double rawMode = message["mode"].toDouble(-1);
        if (rawMode < 0 || rawMode != int(rawMode) || (int(rawMode) & ~allowedFileMode))
            throw std::runtime_error("Invalid game manifest entry mode.");
        mode = int(rawMode);
    }
    Entry entry{message["path"].toString(), message["directory"].toBool(),
                qint64(rawSize), message["sha256"].toString(), mode, message["reuse"].toString()};
    if (!safePath(entry.path) ||
        (entry.directory && (entry.size != 0 || !entry.sha256.isEmpty() || entry.mode != -1)) ||
        (!entry.directory && (!digest(entry.sha256) || entry.size > maxGameBytes)))
        throw std::runtime_error("Invalid game manifest entry.");
    if (receivedPaths_.contains(entry.path)) throw std::runtime_error("Duplicate game manifest path.");
    receivedPaths_.insert(entry.path);
    entries_.append(entry); ++receivedEntries_;
    timeout_.start(120000);
}

// A local match is only a source for an independent copy. Neither the managed
// runtime nor another game's writable files may become aliases of this install.
static bool reuseRuntimeFile(const QStringList &roots, const LanGameExchange::Entry &entry,
                             const QString &target, std::stop_token stop) {
    if (entry.reusePath.isEmpty()) return false;
    for (const auto &root : roots) {
        auto relative = entry.reusePath;
        if (root != roots.first() && relative.startsWith("runners/"))
            relative.replace(0, 8, "runner/");
        const auto candidate = root + '/' + relative;
        const QFileInfo info(candidate);
        if (!info.isFile() || info.size() != entry.size || info.canonicalFilePath() != candidate) continue;
        QFile source(candidate);
        if (!source.open(QIODevice::ReadOnly)) continue;
        QFile copy(target);
        if (!copy.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw std::runtime_error("Cannot stage local runtime files.");
        auto discard = qScopeGuard([&] { copy.remove(); });
        QCryptographicHash hash(QCryptographicHash::Sha256);
        qint64 remaining = entry.size;
        while (remaining > 0) {
            if (stop.stop_requested()) throw std::runtime_error("Runtime verification cancelled.");
            const auto bytes = source.read(std::min(remaining, transferCheckpoint));
            if (bytes.isEmpty()) break;
            if (copy.write(bytes) != bytes.size()) throw std::runtime_error("Cannot copy local runtime file.");
            hash.addData(bytes);
            remaining -= bytes.size();
        }
        if (remaining || hash.result().toHex() != entry.sha256.toLatin1()) continue;
        if (!copy.flush()) throw std::runtime_error("Cannot publish verified runtime file.");
        discard.dismiss();
        return true;
    }
    return false;
}

void LanGameExchange::receiveManifestEnd(const QJsonObject &message) {
    if (!receivingManifest_ || message["request_id"].toString() != requestId_ ||
        receivedEntries_ != expectedEntries_) throw std::runtime_error("Incomplete game manifest.");
    validateLanGameManifest(descriptor_, entries_, totalBytes_);
    receivingManifest_ = false;
    timeout_.stop();
    if (resumeWorker_.joinable()) resumeWorker_.join();
    const auto entries = entries_;
    const auto stage = stage_;
    if (onPhase) onPhase(descriptor_["backend"] == "native" ? "Checking local game files" :
                         "Checking local files and matching runtimes");
    QStringList roots{library_.dataRoot()};
    for (const auto &game : library_.games()) {
        const auto root = library_.gamePath(game.id, "environment");
        if (QFileInfo(root + "/ownership.json").isFile()) roots.append(root);
        // Avoid probing every other installation for each missing runtime file.
        if (roots.size() >= 5) break;
    }
    std::promise<Resume> promise;
    resumeFuture_ = promise.get_future();
    resumeWorker_ = std::jthread([entries, stage, roots, promise = std::move(promise)](std::stop_token stop) mutable {
        try {
            QSet<QString> expectedPaths{QStringLiteral(".novelty-transfer.json")};
            QSet<QString> expectedDirs;
            for (const auto &entry : entries) {
                expectedPaths.insert(entry.path);
                if (entry.directory) expectedDirs.insert(entry.path);
                else expectedPaths.insert(entry.path + ".novelty-part");
            }
            // Prune files removed on the source, preserving resumable partials
            // inside our verified transfer stage so resume stays self-healing.
            QStringList staleFiles, staleDirs;
            QDirIterator walk(stage, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                              QDirIterator::Subdirectories);
            while (walk.hasNext()) {
                if (stop.stop_requested()) throw std::runtime_error("Staged game verification was cancelled.");
                const auto info = walk.nextFileInfo();
                const auto relative = QDir(stage).relativeFilePath(info.absoluteFilePath());
                if (info.isSymbolicLink())
                    throw std::runtime_error("Staged game folder contains a symbolic link.");
                if (!expectedPaths.contains(relative)) {
                    if (info.isDir()) staleDirs.append(info.absoluteFilePath());
                    else staleFiles.append(info.absoluteFilePath());
                } else if (info.isDir() != expectedDirs.contains(relative)) {
                    if (info.isDir()) staleDirs.append(info.absoluteFilePath());
                    else staleFiles.append(info.absoluteFilePath());
                }
            }
            for (const auto &file : staleFiles) QFile::remove(file);
            std::sort(staleDirs.begin(), staleDirs.end(), [](const auto &a, const auto &b) { return a.size() > b.size(); });
            for (const auto &dir : staleDirs) QDir(dir).removeRecursively();

            Resume result;
            qint64 required = 0;
            for (const auto &entry : entries) {
                if (stop.stop_requested()) throw std::runtime_error("Staged game verification was cancelled.");
                const auto target = stage + '/' + entry.path;
                noLinks(target, stage);
                if (entry.directory) {
                    if (!QDir().mkpath(target)) throw std::runtime_error("Cannot create staged game directory.");
                    continue;
                }
                const auto part = target + ".novelty-part";
                noLinks(part, stage, true);
                const QFileInfo info(target);
                const bool present = info.isFile() && info.size() == entry.size && transferHash(target, stop) == entry.sha256;
                if (!present && info.exists() && !QFile::remove(target))
                    throw std::runtime_error("Cannot replace outdated staged game file.");
                if (!present) required += entry.size;
                if (present) {
                    if (entry.mode >= 0)
                        QFile::setPermissions(target, QFile::Permissions(entry.mode) | QFile::ReadOwner | QFile::WriteOwner);
                    result.verified.insert(entry.path);
                }
                if (!QFileInfo::exists(part)) continue;
                // Transfers are sequential. At most one interrupted file needs a
                // live hash state. Only resume a private, regular staging file.
                struct stat st{};
                if (::lstat(QFile::encodeName(part).constData(), &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1)
                    throw std::runtime_error("Unsafe partial game file.");
                const auto offset = st.st_size / transferCheckpoint * transferCheckpoint;
                if (present || !result.partial.isEmpty() || !offset || offset > entry.size) {
                    if (!QFile::remove(part)) throw std::runtime_error("Cannot clear outdated partial file.");
                    continue;
                }
                QFile file(part);
                if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot check partial game file.");
                result.hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
                while (file.pos() < offset) {
                    if (stop.stop_requested()) throw std::runtime_error("Transfer cancelled.");
                    const auto bytes = file.read(transferCheckpoint);
                    if (bytes.size() != transferCheckpoint) throw std::runtime_error("Partial file changed.");
                    result.hash->addData(bytes);
                }
                result.partial = entry.path;
                result.offset = offset;
            }
            // Account for local copies before writing any of them. A partial
            // already occupies space and can be resumed directly from the peer.
            requireAvailableSpace(stage, required - result.offset);
            for (const auto &entry : entries) {
                if (stop.stop_requested()) throw std::runtime_error("Runtime verification cancelled.");
                if (entry.reusePath.isEmpty() || result.verified.contains(entry.path) ||
                    entry.path == result.partial) continue;
                if (reuseRuntimeFile(roots, entry, stage + '/' + entry.path, stop)) {
                    result.reused += entry.size;
                    result.verified.insert(entry.path);
                }
            }
            promise.set_value(std::move(result));
        } catch (...) { promise.set_exception(std::current_exception()); }
    });
    resumePoll_.start();
}

void LanGameExchange::requestNext() {
    while (nextEntry_ < entries_.size()) {
        const auto &entry = entries_.at(nextEntry_);
        if (!entry.directory && !verifiedStagedFiles_.contains(entry.path)) break;
        completeBytes_ += entry.size;
        ++nextEntry_;
    }
    if (nextEntry_ == entries_.size()) { finalize(); return; }
    if (nextEntry_ < requestedThrough_) return;
    // Pipeline small files. A partial starts a fresh batch so its proof only
    // applies to the first file. Never queue data for a second batch here.
    QJsonArray indices;
    for (requestedThrough_ = nextEntry_; requestedThrough_ < entries_.size() && indices.size() < batchSize; ++requestedThrough_) {
        const auto &entry = entries_.at(requestedThrough_);
        if (entry.directory || verifiedStagedFiles_.contains(entry.path)) continue;
        if (entry.path == resume_.partial && !indices.isEmpty()) break;
        indices.append(requestedThrough_);
    }
    QJsonObject request{{"type", "game-file-get"}, {"request_id", requestId_}, {"files", indices}};
    if (entries_.at(nextEntry_).path == resume_.partial) {
        request["offset"] = resume_.offset;
        request["proof"] = QString::fromLatin1(resume_.hash->result().toHex());
    }
    connection_.send(request);
    timeout_.start(120000);
}

void LanGameExchange::receiveFileBegin(const QJsonObject &message) {
    if (nextEntry_ >= requestedThrough_ || nextEntry_ >= entries_.size() || currentFile_.isOpen() ||
        message["request_id"].toString() != requestId_)
        throw std::runtime_error("Unexpected paired-device game file.");
    const auto &entry = entries_[nextEntry_];
    if (entry.directory || message["path"].toString() != entry.path ||
        message["size"].toDouble(-1) != entry.size ||
        message["sha256"].toString() != entry.sha256)
        throw std::runtime_error("Game file does not match the verified manifest.");
    const auto path = stage_ + '/' + entry.path + ".novelty-part";
    noLinks(path, stage_, true);
    currentFile_.setFileName(path);
    const auto offset = message["offset"].toInteger(-1);
    if (offset > 0 && entry.path == resume_.partial && offset == resume_.offset && resume_.hash) {
        if (!currentFile_.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) ||
            currentFile_.size() < offset || !currentFile_.resize(offset) || !currentFile_.seek(offset))
            throw std::runtime_error("Cannot resume staged game file.");
        currentHash_ = std::move(resume_.hash);
        networkTotal_ -= offset;
    } else {
        if (offset != 0) throw std::runtime_error("Invalid resume offset.");
        if (QFileInfo(path).exists() && (!QFileInfo(path).isFile() || !QFile::remove(path)))
            throw std::runtime_error("Cannot replace incomplete staged game data.");
        if (!currentFile_.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            throw std::runtime_error("Cannot create staged game file.");
        currentHash_ = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    }
    currentPath_ = entry.path; currentBytes_ = offset;
    timeout_.start(120000);
}

void LanGameExchange::receiveChunk(const QString &id, const QByteArray &bytes) {
    if (!currentFile_.isOpen() || id != requestId_ || nextEntry_ >= entries_.size() ||
        bytes.size() > entries_.at(nextEntry_).size - currentBytes_)
        throw std::runtime_error("Invalid game data chunk.");
    if (currentFile_.write(bytes) != bytes.size())
        throw std::runtime_error("Cannot write staged game data.");
    currentHash_->addData(bytes); currentBytes_ += bytes.size();
    networkBytes_ += bytes.size();
    if (onProgress) onProgress(networkBytes_, networkTotal_);
    timeout_.start(120000);
}

void LanGameExchange::receiveFileEnd(const QJsonObject &message) {
    if (!currentFile_.isOpen() || message["request_id"].toString() != requestId_ ||
        nextEntry_ >= entries_.size()) throw std::runtime_error("Unexpected game file completion.");
    const auto &entry = entries_[nextEntry_];
    if (message["path"].toString() != currentPath_ || currentPath_ != entry.path ||
        currentBytes_ != entry.size || QString::fromLatin1(currentHash_->result().toHex()) != entry.sha256 ||
        !currentFile_.flush()) throw std::runtime_error("Transferred game file failed verification.");
    currentFile_.close();
    const auto part = stage_ + '/' + currentPath_ + ".novelty-part";
    const auto final = stage_ + '/' + currentPath_;
    if (QFileInfo(final).exists() || QFileInfo(final).isSymbolicLink() ||
        !QFile::rename(part, final))
        throw std::runtime_error("Cannot publish verified staged game file.");
    if (entry.mode >= 0 && !QFile::setPermissions(final, QFile::Permissions(entry.mode) | QFile::ReadOwner | QFile::WriteOwner))
        throw std::runtime_error("Cannot restore staged game file permissions.");
    completeBytes_ += entry.size; ++nextEntry_; currentPath_.clear();
    verifiedStagedFiles_.insert(entry.path);
    requestNext();
}

void LanGameExchange::finalize() {
    if (currentFile_.isOpen() || nextEntry_ != entries_.size() || completeBytes_ != totalBytes_ ||
        networkBytes_ != networkTotal_ || finalFuture_.valid())
        throw std::runtime_error("LAN game installation is incomplete.");
    timeout_.stop();
    if (onStatus) onStatus(descriptor_["backend"].toString("umu") == "native"
        ? "Finishing native game installation…" : "Reproducing the source game's environment…");
    std::promise<QString> promise; finalFuture_ = promise.get_future();
    finalWorker_ = std::jthread([root = library_.root(), stage = stage_, descriptor = descriptor_, entries = entries_,
        remote = remoteGameId_, verified = verifiedStagedFiles_, promise = std::move(promise)]() mutable {
        try { Library worker(root); promise.set_value(finalizeReceivedGame(worker, stage, descriptor, entries, remote, verified)); }
        catch (...) { promise.set_exception(std::current_exception()); }
    });
    finalPoll_.start();
}

void LanGameExchange::releaseSending() {
    sendingTimeout_.stop(); manifestPoll_.stop();
    if (manifestWorker_.joinable()) { manifestWorker_.request_stop(); manifestWorker_.join(); }
    sendingFile_.close(); sendingGameLock_.reset(); sendingEnvironment_.reset();
    sendingRequest_.clear(); sendingFolder_.clear(); sendQueue_.clear(); sendingEntries_.clear();
    sendingManifest_ = false; sendingFileActive_ = false;
}

void LanGameExchange::fail(const QString &reason) {
    const auto outgoing = sendingRequest_;
    releaseSending();
    timeout_.stop(); manifestPoll_.stop(); resumePoll_.stop(); finalPoll_.stop();
    if (resumeWorker_.joinable()) resumeWorker_.request_stop();
    currentFile_.close();
    if (!connection_.ready()) {
        if (onError) onError(reason);
        return;
    }
    if (!outgoing.isEmpty() && requestId_.isEmpty()) {
        try { connection_.send({{"type", "game-error"}, {"request_id", outgoing}, {"message", reason.left(180)}}); return; }
        catch (...) { /* Transport failure still closes the connection below. */ }
    }
    if (onError) onError(reason);
    connection_.close();
}

void LanGameExchange::handle(const QJsonObject &message) {
    const auto type = message["type"].toString();
    try {
        if (type == "game-received") {
            if (message.size() != 2 || sendingRequest_.isEmpty() || message["request_id"] != sendingRequest_)
                throw std::runtime_error("Unexpected game transfer acknowledgement.");
            releaseSending(); return;
        }
        if (type == "game-install-progress") {
            if (message["request_id"].toString() != sendingRequest_ || sendingRequest_.isEmpty())
                throw std::runtime_error("Unexpected game installation progress.");
            sendingTimeout_.start(120000); return;
        }
        if (type == "game-history-get") {
            const auto key = message["profile_game_id"].toString(), request = message["request_id"].toString();
            const auto local = previewGames_.value(key), after = message["after"].toString();
            if (!uuid(request) || !uuid(local) || (!after.isEmpty() && !uuid(after)) ||
                loadSaveConfig(library_, library_.game(local).id).profileGameId != key)
                throw std::runtime_error("Unknown history game.");
            connection_.send({{"type", "game-history"}, {"request_id", request}, {"profile_game_id", key},
                              {"sessions", playtimePage(library_.root(), local, after)}});
            return;
        }
        if (type == "game-history") {
            if (historyId_.isEmpty() || message["request_id"] != requestId_ ||
                message["profile_game_id"] != historyId_ || !message["sessions"].isArray())
                throw std::runtime_error("Unexpected paired-device history.");
            const auto page = message["sessions"].toArray();
            if (!page.isEmpty()) {
                const auto config = loadSaveConfig(library_, historyLocal_);
                auto linked = config.profileGameId;
                for (const auto &link : config.peerLinks)
                    if (link.fingerprint == connection_.peerFingerprint()) linked = link.profileGameId;
                if (linked != historyId_) throw std::runtime_error("Game link changed during history sync.");
                for (const auto &row : page) {
                    const auto id = row.toObject()["id"].toString();
                    if (id <= historyAfter_) throw std::runtime_error("Invalid history cursor.");
                    historyAfter_ = id;
                }
                mergePlaytime(library_.root(), historyLocal_, page);
                connection_.send({{"type", "game-history-get"}, {"request_id", requestId_},
                                  {"profile_game_id", historyId_}, {"after", historyAfter_}});
                timeout_.start(30000);
            } else {
                const auto id = historyId_;
                timeout_.stop(); requestId_.clear(); historyId_.clear();
                if (onHistory) onHistory(id);
            }
            return;
        }
        if (type == "game-list") { sendCatalogue(message); return; }
        if (type == "game-manifest") { sendManifest(message); return; }
        if (type == "game-file-get") { sendFile(message); return; }
        if (type == "game-error") {
            if (message["request_id"].toString() != requestId_ || !uuid(requestId_) ||
                message["message"].toString().size() > 180)
                throw std::runtime_error("Unexpected paired-device game error.");
            fail(message["message"].toString()); return;
        }
        if (type == "game-found") {
            if (message["request_id"].toString() != requestId_ || !message["games"].isArray() ||
                message["games"].toArray().size() > 64)
                throw std::runtime_error("Unexpected paired-device game catalogue.");
            const auto games = message["games"].toArray();
            for (const auto &game : games) if (!validSummary(game.toObject()))
                throw std::runtime_error("Peer game catalogue is invalid.");
            const auto name = message["device_name"].toString().trimmed();
            if (validDeviceName(name)) {
                for (const auto &peer : trustedPeers(library_)) if (peer.fingerprint == connection_.peerFingerprint() &&
                    (peer.name == "Other device" || peer.name == "Paired device"))
                    approvePairedPeer(library_, peer.fingerprint, name);
            }
            timeout_.stop();
            if (!previewId_.isEmpty()) {
                requestId_.clear();
                const auto id = previewId_; previewId_.clear();
                QJsonObject preview;
                if (message["preview_id"] == id && games.size() == 1 &&
                    games.first().toObject()["profile_game_id"] == id) preview = games.first().toObject();
                if (onPreview) onPreview(id, preview);
                return;
            }
            if (message["catalogue_schema"] != 1)
                throw std::runtime_error("Update both devices to browse the complete game library.");
            if (!message["after"].isString() || message["after"].toString() != catalogueAfter_ ||
                catalogueGames_.size() + games.size() > 100000)
                throw std::runtime_error("Invalid game catalogue continuation.");
            for (const auto &value : games) {
                const auto id = value.toObject()["profile_game_id"].toString();
                if (catalogueGameIds_.contains(id)) throw std::runtime_error("Peer reported duplicate game identities.");
                catalogueGameIds_.insert(id); catalogueGames_.append(value);
            }
            if (message.contains("next_after")) {
                const auto next = message["next_after"].toString();
                if (games.isEmpty() || !uuid(next) || next <= catalogueAfter_)
                    throw std::runtime_error("Invalid game catalogue continuation.");
                catalogueAfter_ = next;
                connection_.send({{"type", "game-list"}, {"request_id", requestId_},
                                  {"catalogue_schema", 1}, {"after", next}});
                timeout_.start(30000);
                return;
            }
            requestId_.clear();
            const auto complete = catalogueGames_;
            catalogueGames_ = {}; catalogueGameIds_.clear(); catalogueAfter_.clear();
            if (onCatalogue) onCatalogue(complete);
            return;
        }
        if (type == "game-manifest-progress") {
            if (message["request_id"].toString() != requestId_ || remoteGameId_.isEmpty() || receivingManifest_)
                throw std::runtime_error("Unexpected game manifest progress.");
            if (onPhase) {
                const auto phase = message["phase"].toInt();
                QString label = phase == 2 ? "Checking Proton, runtime and prefix on source" :
                                phase == 1 ? "Checking game files on source" : "Checking saves on source";
                const auto checked = message["checked"].toInteger();
                if (checked > 0) label += QString(" · %1 MiB checked").arg(checked / transferCheckpoint);
                onPhase(label);
            }
            timeout_.start(120000); return;
        }
        if (type == "game-manifest-begin") { receiveBegin(message); return; }
        if (type == "game-entry") { receiveEntry(message); return; }
        if (type == "game-manifest-end") { receiveManifestEnd(message); return; }
        if (type == "game-file-begin") { receiveFileBegin(message); return; }
        if (type == "game-file-end") { receiveFileEnd(message); return; }
        throw std::runtime_error("Unknown paired-device game message.");
    } catch (const std::exception &e) {
        if ((type == "game-list" || type == "game-manifest" || type == "game-file-get") && uuid(message["request_id"].toString()) && connection_.ready()) {
            releaseSending();
            try { connection_.send({{"type", "game-error"}, {"request_id", message["request_id"]}, {"message", QString::fromUtf8(e.what()).left(180)}}); return; }
            catch (...) {}
        }
        fail(QString::fromUtf8(e.what()));
    }
}

} // namespace novelty
