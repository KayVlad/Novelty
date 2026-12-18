#include "save_internal.h"
#include <QtCore/qcryptographichash.h>
#include "default_config.h"
#include <QtCore/qdatetime.h>
#include <QtCore/qregularexpression.h>
#include <iconv.h>

namespace novelty {
namespace save_detail {
void noLinks(const QString &path) {
    auto current = QString("/");
    for (const auto &part : QDir::cleanPath(QFileInfo(path).absoluteFilePath()).split('/', Qt::SkipEmptyParts)) {
        current = QDir(current).filePath(part);
        if (QFileInfo(current).isSymbolicLink()) fail("Save paths cannot pass through symbolic links: " + current);
    }
}
QString cleanMappingPath(const QString &path) {
    const auto trimmed = path.trimmed();
    if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed) || trimmed.contains('\\') || trimmed.contains(QChar::Null) ||
        trimmed == "." || trimmed == ".." || trimmed.startsWith("../") || trimmed.contains("/../") ||
        trimmed.endsWith("/..") || trimmed.startsWith("./") || trimmed.contains("//"))
        fail("Choose a file or folder below the game or prefix root, using a relative path.");
    for (const auto &part : trimmed.split('/')) if (part.isEmpty() || part == "." || part == "..")
        fail("Save paths cannot contain . or .. components.");
    return trimmed;
}
QString mappingRoot(const Library &lib, const Game &game, const QString &scope) {
    if (scope == "renpy") {
        if (game.backend != "native") fail("RenPy:/ is for native Linux builds.");
        return QDir::homePath() + "/.renpy";
    }
    if (scope == "prefix") return lib.prefix(game.id);
    if (scope == "appdata" || scope == "documents") {
        const auto users = lib.prefix(game.id) + "/drive_c/users";
        QString name = "steamuser";
        if (!QFileInfo(users + "/steamuser").isDir() && QFileInfo(users).isDir()) {
            QStringList available;
            for (const auto &entry : QDir(users).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name))
                if (entry.fileName().compare("Public", Qt::CaseInsensitive) != 0) available.append(entry.fileName());
            if (available.size() > 1) fail("Several Wine users exist. Choose an explicit prefix-relative save path.");
            if (available.size() == 1) name = available.first();
        }
        return users + '/' + name + (scope == "appdata" ? "/AppData/Roaming" : "/Documents");
    }
    if (scope == "game") {
        if (!QFileInfo(game.folder).isDir() ||
            (!game.folderIdentity.isEmpty() && folderIdentity(game.folder) != game.folderIdentity))
            fail("The game folder is unavailable or changed. Relink it before accessing mapped saves.");
        return game.folder;
    }
    fail("Save scope must be Game folder or Prefix.");
}
QString targetPath(const Library &lib, const Game &game, const SaveMapping &mapping) {
    const auto root = mappingRoot(lib, game, mapping.scope);
    const auto relative = cleanMappingPath(mapping.path);
    if (mapping.scope == "renpy" && (relative.contains('/') || relative.startsWith('.')))
        fail("Choose a single title directory below ~/.renpy.");
    const auto target = QDir(root).filePath(relative);
    if (mapping.scope == "renpy" && exists(target) && !QFileInfo(target).isDir())
        fail("Choose a Ren’Py save directory.");
    noLinks(target);
    if (canonicalPath(target) != QDir::cleanPath(target)) fail("Save path escapes its game or prefix root.");
    return target;
}
void validate(const Library &lib, const Game &game, const SaveConfig &config) {
    if (!validToken(config.profileId) || config.profileId != lib.profileId()) fail("Save mapping belongs to another local profile.");
    if (!validToken(config.profileGameId)) fail("The stable game identity is invalid.");
    if (!QStringList{"searching", "identified", "unidentified"}.contains(config.discoveryState))
        fail("Unknown save discovery state.");
    if (config.discoveryState == "identified" && config.mappings.isEmpty())
        fail("Identified saves need at least one confirmed location.");
    if (config.discoveryState == "unidentified" && !config.mappings.isEmpty())
        fail("Stop searching is available only when no save location is confirmed.");
    for (const auto &identity : {config.gameIdentity, config.releaseIdentity, config.saveCompatibility})
        if (identity.size() > 256 || identity.contains(QChar::Null)) fail("Save identity is too long or invalid.");
    if (config.serverGameKey.toUtf8().size() > 256) fail("Server game link is too long.");
    for (const auto ch : config.serverGameKey)
        if (ch.isNull() || ch.category() == QChar::Other_Control)
            fail("Server game link contains an invalid character.");
    if (config.mappings.size() > 32) fail("Use at most 32 save locations per game.");
    if (config.peerLinks.size() > 32) fail("Use at most 32 paired game links.");
    if (config.folderAliases.size() > 8) fail("Too many previous game folder names.");
    for (const auto &alias : config.folderAliases)
        if (alias.isEmpty() || alias.size() > 100 || alias.contains('/') || alias.contains(QChar::Null))
            fail("A previous game folder name is invalid.");
    QSet<QString> linkedPeers;
    for (const auto &link : config.peerLinks) {
        if (!validFingerprint(link.fingerprint) || !validToken(link.profileGameId) ||
            link.profileGameId == config.profileGameId || linkedPeers.contains(link.fingerprint))
            fail("A paired game link is invalid or duplicated.");
        linkedPeers.insert(link.fingerprint);
    }
    QStringList all;
    for (const auto &mapping : config.mappings) {
        // Archived games have no live game root. Only inspect the portable path here.
        const auto key = game.uninstalled && mapping.scope == "game"
            ? game.folder + '/' + cleanMappingPath(mapping.path) : targetPath(lib, game, mapping);
        for (const auto &other : all)
            if (key == other || key.startsWith(other + '/') || other.startsWith(key + '/'))
                fail("Save locations cannot overlap.");
        all.append(key);
    }
}
QJsonObject configJson(const SaveConfig &config) {
    QJsonArray mappings;
    for (const auto &mapping : config.mappings)
        mappings.append(QJsonObject{{"scope", mapping.scope}, {"path", mapping.path}});
    QJsonArray peerLinks;
    for (const auto &link : config.peerLinks)
        peerLinks.append(QJsonObject{{"fingerprint", link.fingerprint}, {"profile_game_id", link.profileGameId}});
    return {{"schema", 2}, {"profile_id", config.profileId}, {"profile_game_id", config.profileGameId},
            {"game_identity", config.gameIdentity}, {"release_identity", config.releaseIdentity},
            {"save_compatibility", config.saveCompatibility}, {"server_game_key", config.serverGameKey},
            {"discovery_state", config.discoveryState},
            {"discovery_source", config.discoverySource}, {"candidates", config.candidates},
            {"folder_aliases", QJsonArray::fromStringList(config.folderAliases)}, {"mappings", mappings},
            {"peer_links", peerLinks}};
}
SaveConfig parseConfig(const QJsonObject &data, const QString &gameId) {
    SaveConfig config; config.profileGameId = gameId;
    if (data.isEmpty()) return config;
    const auto schema = data["schema"].toInt();
    if ((schema != 1 && schema != 2) || !data["mappings"].isArray()) fail("Unsupported save mapping configuration.");
    if (schema == 2) {
        config.profileId = data["profile_id"].toString();
        config.profileGameId = data["profile_game_id"].toString();
        config.serverGameKey = data["server_game_key"].toString();
        config.discoveryState = data["discovery_state"].toString();
        config.discoverySource = data["discovery_source"].toString();
        config.candidates = data["candidates"].toArray();
        if (data.contains("folder_aliases") && !data["folder_aliases"].isArray()) fail("Previous folder names are damaged.");
        for (const auto &value : data["folder_aliases"].toArray()) {
            if (!value.isString()) fail("Previous folder name is damaged.");
            config.folderAliases.append(value.toString());
        }
        if (data.contains("peer_links") && !data["peer_links"].isArray()) fail("Paired game links are damaged.");
        for (const auto &value : data["peer_links"].toArray()) {
            if (!value.isObject()) fail("Paired game link is damaged.");
            const auto link = value.toObject();
            config.peerLinks.append({link["fingerprint"].toString(), link["profile_game_id"].toString()});
        }
    }
    config.gameIdentity = data["game_identity"].toString();
    config.releaseIdentity = data["release_identity"].toString();
    config.saveCompatibility = data["save_compatibility"].toString();
    for (const auto &item : data["mappings"].toArray()) {
        if (!item.isObject()) fail("Invalid save mapping.");
        const auto entry = item.toObject();
        SaveMapping mapping{entry["scope"].toString(), entry["path"].toString()};
        if (schema == 1 && mapping.scope == "prefix") {
            const QString appdata = "drive_c/users/steamuser/AppData/Roaming/";
            const QString documents = "drive_c/users/steamuser/Documents/";
            if (mapping.path.startsWith(appdata)) { mapping.scope = "appdata"; mapping.path = mapping.path.mid(appdata.size()); }
            else if (mapping.path.startsWith(documents)) { mapping.scope = "documents"; mapping.path = mapping.path.mid(documents.size()); }
        }
        config.mappings.append(mapping);
    }
    if (schema == 1 && !config.mappings.isEmpty()) {
        config.discoveryState = "identified"; config.discoverySource = "manual";
    }
    return config;
}
QString recipePath(const Library &lib, const SaveConfig &config) {
    if (config.gameIdentity.isEmpty() || config.releaseIdentity.isEmpty()) return {};
    const auto key = QCryptographicHash::hash((config.gameIdentity + '\n' + config.releaseIdentity).toUtf8(),
                                             QCryptographicHash::Sha256).toHex();
    return lib.dataRoot() + "/save-recipes/" + QString::fromLatin1(key) + "/recipe.json";
}
QList<SaveMapping> recipeMappings(const Library &lib, const SaveConfig &config) {
    const auto path = recipePath(lib, config);
    if (path.isEmpty() || !exists(path)) return {};
    noLinks(path);
    const auto recipe = readJson(path);
    if (recipe["schema"].toInt() != 1 || recipe["game_identity"].toString() != config.gameIdentity ||
        recipe["edition_identity"].toString() != config.releaseIdentity || !recipe["save_roots"].isArray())
        fail("Save recipe does not match the confirmed game and edition identities.");
    QList<SaveMapping> mappings;
    for (const auto &value : recipe["save_roots"].toArray()) {
        const auto root = value.toObject();
        mappings.append(SaveMapping{root["scope"].toString(), root["path"].toString()});
    }
    if (mappings.isEmpty()) fail("Save recipe declares no locations.");
    return mappings;
}
QList<QList<SaveMapping>> manifestVariants(const Library &lib, const Game &game, bool exact = false) {
    const auto vndbId = game.metadata["id"].toString().trimmed();
    if (vndbId.isEmpty()) return {};
    static const QJsonObject embeddedGames = [] {
        const auto doc = QJsonDocument::fromJson(defaults::saveManifest);
        return doc.isObject() ? doc.object()["games"].toObject() : QJsonObject{};
    }();
    QJsonObject entry;
    const auto customPath = lib.dataRoot() + "/save-manifest.json";
    if (exists(customPath)) {
        try {
            noLinks(customPath);
            const auto custom = readJson(customPath);
            if (custom["schema"].toInt() == 1 && custom["games"].isObject() &&
                custom["games"].toObject().contains(vndbId))
                entry = custom["games"].toObject()[vndbId].toObject();
        } catch (const std::exception &) { /* Ignore malformed optional user manifest. */ }
    }
    if (entry.isEmpty() && embeddedGames.contains(vndbId))
        entry = embeddedGames[vndbId].toObject();
    if (entry.isEmpty() || !entry["variants"].isArray()) return {};
    const auto backend = entry["backend"].toString("umu");
    if (backend != game.backend && !(backend == "mixed" && !exact)) return {};
    if (exact) {
        const auto digest = entry["executable_sha256"].toString();
        if (digest.size() != 64 || QFileInfo(game.executable).isSymbolicLink()) return {};
        QFile exe(game.executable);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!exe.open(QIODevice::ReadOnly) || !hash.addData(&exe) ||
            hash.result().toHex() != digest.toLatin1()) return {};
    }
    QList<QList<SaveMapping>> result;
    for (const auto &variantVal : entry["variants"].toArray()) {
        if (!variantVal.isArray()) continue;
        QList<SaveMapping> group;
        bool ok = true;
        for (const auto &itemVal : variantVal.toArray()) {
            const auto item = itemVal.toObject();
            SaveMapping m{item["scope"].toString(), item["path"].toString()};
            if (backend == "mixed" && (m.scope == "renpy") != (game.backend == "native")) { ok = false; break; }
            try { targetPath(lib, game, m); group.append(m); }
            catch (const std::exception &) { ok = false; break; }
        }
        if (ok && !group.isEmpty()) result.append(group);
    }
    return result;
}
QList<SaveMapping> resolvedManifestMappings(const Library &lib, const Game &game) {
    // VNDB identifies the story. Only a pinned build and a complete, unique
    // path set are strong enough to choose locations without confirmation.
    const auto variants = manifestVariants(lib, game, true);
    QList<QList<SaveMapping>> present;
    for (const auto &group : variants) {
        if (std::all_of(group.begin(), group.end(), [&](const SaveMapping &m) {
            return exists(targetPath(lib, game, m));
        })) present.append(group);
    }
    if (present.size() == 1) return present.first();
    return {};
}
std::optional<QString> decodeSiglusIni(const QByteArray &raw) {
    if (raw.isValidUtf8()) return QString::fromUtf8(raw);
    iconv_t cd = ::iconv_open("UTF-8", "CP932");
    if (cd == reinterpret_cast<iconv_t>(-1)) return std::nullopt;
    QByteArray out(raw.size() * 4 + 16, '\0');
    char *inPtr = const_cast<char *>(raw.constData());
    size_t inLeft = size_t(raw.size());
    char *outPtr = out.data();
    size_t outLeft = size_t(out.size());
    const size_t rc = ::iconv(cd, &inPtr, &inLeft, &outPtr, &outLeft);
    ::iconv_close(cd);
    if (rc == static_cast<size_t>(-1) || inLeft != 0) return std::nullopt;
    out.resize(qsizetype(out.size() - outLeft));
    if (!out.isValidUtf8()) return std::nullopt;
    return QString::fromUtf8(out);
}
QList<SaveMapping> engineConfirmedMappings(const Library &lib, const Game &game) {
    QStringList bases{game.folder};
    const auto exeDir = QFileInfo(game.executable).absolutePath();
    if (exeDir.startsWith(game.folder + '/')) bases.append(exeDir);

    // Siglus: only an exact studio/title declaration can identify a directory.
    // A sibling title or loose studio preferences are never proof of a match.
    static const QRegularExpression regExpr(
        R"ini(^[ \t]*#REGNAME[ \t]*=[ \t]*"([^"\\/\r\n]+)\\([^"\\/\r\n]+)"[ \t]*\r?$)ini",
        QRegularExpression::MultilineOption);
    QString declared;
    for (const auto &base : bases) {
        QFile f(base + "/reg.ini");
        const QFileInfo info(f);
        if (!info.isFile() || info.isSymbolicLink()) continue;
        if (!f.open(QIODevice::ReadOnly)) return {};
        const auto raw = f.read(65537);
        if (raw.size() > 65536 || f.error() != QFile::NoError) return {};
        const auto decoded = decodeSiglusIni(raw);
        if (!decoded) return {};
        const auto &text = *decoded;
        auto matches = regExpr.globalMatch(text);
        while (matches.hasNext()) {
            const auto match = matches.next();
            const auto studio = match.captured(1), title = match.captured(2);
            if (studio != studio.trimmed() || title != title.trimmed()) return {};
            const auto path = studio + '/' + title;
            if (!declared.isEmpty() && declared != path) return {};
            declared = path;
        }
    }
    if (declared.isEmpty()) return {};
    try {
        const SaveMapping mapping{"documents", declared};
        const auto target = targetPath(lib, game, mapping);
        if (QFileInfo(target).isDir() &&
            !QDir(target).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::NoSort).isEmpty())
            return {mapping};
    } catch (const std::exception &) { /* Unsafe paths cannot confirm a location. */ }
    return {};
}
bool isNoiseObservedFile(const QFileInfo &info) {
    if (!info.isFile() || info.isSymbolicLink() || info.size() > 64LL * 1024 * 1024) return true;
    const auto name = info.fileName().toLower();
    static const QSet<QString> noiseNames{"output_log.txt", "player.log", "player-prev.log",
                                          "crash.txt", "error.txt", "debug.txt", "reg.ini",
                                          "system.reg", "user.reg", "userdef.reg", ".update-timestamp"};
    if (noiseNames.contains(name)) return true;
    static const QStringList noiseSuffixes{".log", ".tmp", ".bak", ".old", ".exe", ".dll", ".so",
                                           ".pdb", ".dmp", ".mdmp", ".dxvk-cache", ".vkpipeline",
                                           ".foz", ".lock", ".lck"};
    for (const auto &s : noiseSuffixes) if (name.endsWith(s)) return true;
    return false;
}
static const QSet<QString> &prefixBoilerplate() {
    static const QSet<QString> boilerplate{
        "microsoft", "dxvk", "temp", "tmp", "pictures", "music", "videos", "desktop", "downloads",
        "mypictures", "mymusic", "myvideos", "cache", "caches", "logs", "shadercache", "crashdumps",
        "d3dscache", "vulkan", "mesa", "nvidia", "amd", "intel", "steam", "openxr", "packages",
        "packagecache", "low", "applicationdata", "localsettings", "templates", "favorites", "links",
        "searches", "contacts", "savedgames", "documents", "startmenu", "sendto", "recent",
        "nethood", "printhood", "cookies", "history", "inetcache", "windows", "wine",
        "gstreamer10", "fontconfig", "directx", "opengl", "vkd3d"
    };
    return boilerplate;
}
QList<SaveMapping> observedSaveMappings(const Library &lib, const Game &game, qint64 sessionStartMs) {
    if (sessionStartMs <= 0) return {};
    const qint64 cutoffMs = sessionStartMs - 1000;
    const auto &boilerplate = prefixBoilerplate();
    QList<SaveMapping> found;
    QSet<QString> paths;
    const auto add = [&](const QString &absolute) {
        if (QFileInfo(absolute).isSymbolicLink()) return;
        try {
            const auto mapping = saveMappingFromPath(lib, game, absolute);
            if (!paths.contains(absolute)) { paths.insert(absolute); found.append(mapping); }
        } catch (const std::exception &) {}
    };
    // 1. Scan isolated prefix user/common directories for files written during the session.
    QStringList prefixRoots;
    const auto prefixDir = lib.prefix(game.id);
    const auto users = prefixDir + "/drive_c/users";
    int userCount = 0;
    for (const auto &user : QDir(users).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
        if (user.fileName().compare("Public", Qt::CaseInsensitive) == 0 || ++userCount > 4) continue;
        for (const auto &rel : {"Saved Games", "Documents", "AppData/Roaming", "AppData/Local", "AppData/LocalLow"})
            prefixRoots.append(user.absoluteFilePath() + '/' + rel);
    }
    prefixRoots.append(users + "/Public/Documents");
    prefixRoots.append(prefixDir + "/drive_c/ProgramData");
    for (const auto &root : prefixRoots) {
        if (!QFileInfo(root).isDir() || QFileInfo(root).isSymbolicLink()) continue;
        int budget = 512;
        const auto walk = [&](auto &&self, const QString &dir, int depth) -> void {
            if (depth > 4 || budget <= 0) return;
            bool touchedHere = false;
            for (const auto &entry : QDir(dir).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                if (--budget < 0) return;
                if (!isNoiseObservedFile(entry) && entry.lastModified().toMSecsSinceEpoch() >= cutoffMs) {
                    touchedHere = true; break;
                }
            }
            if (touchedHere && dir != root) { add(dir); return; }
            for (const auto &sub : QDir(dir).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
                if (--budget < 0) return;
                if (boilerplate.contains(saveNameKey(sub.fileName()))) continue;
                self(self, sub.absoluteFilePath(), depth + 1);
            }
        };
        walk(walk, root, 1);
    }
    // 2. Scan top 2 levels of game folder & executable directory, rolling subdir writes up to their folder.
    static const QSet<QString> skipAssetDirs{"bgm", "koe", "wav", "mov", "movie", "movies", "cg", "g00",
                                             "gan", "voice", "voices", "sound", "audio", "music", "video",
                                             "videos", "lib", "renpy"};
    QStringList bases{game.folder};
    const auto exeDir = QFileInfo(game.executable).absolutePath();
    if (exeDir.startsWith(game.folder + '/') && exeDir != game.folder) bases.append(exeDir);
    for (const auto &base : bases) {
        if (!QFileInfo(base).isDir() || QFileInfo(base).isSymbolicLink()) continue;
        int budget = 512;
        for (const auto &sub : QDir(base).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
            if (--budget < 0) break;
            if (sub.fileName().startsWith('.') || skipAssetDirs.contains(sub.fileName().toLower())) continue;
            bool subTouched = false;
            for (const auto &f : QDir(sub.absoluteFilePath()).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                if (--budget < 0) break;
                if (!isNoiseObservedFile(f) && f.lastModified().toMSecsSinceEpoch() >= cutoffMs) { subTouched = true; break; }
            }
            if (subTouched) { add(sub.absoluteFilePath()); continue; }
            for (const auto &sub2 : QDir(sub.absoluteFilePath()).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
                if (--budget < 0) break;
                if (sub2.fileName().startsWith('.') || skipAssetDirs.contains(sub2.fileName().toLower())) continue;
                for (const auto &f : QDir(sub2.absoluteFilePath()).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                    if (--budget < 0) break;
                    if (!isNoiseObservedFile(f) && f.lastModified().toMSecsSinceEpoch() >= cutoffMs) { add(sub2.absoluteFilePath()); break; }
                }
            }
        }
        QStringList rootFiles;
        for (const auto &f : QDir(base).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
            if (--budget < 0) break;
            if (!isNoiseObservedFile(f) && f.lastModified().toMSecsSinceEpoch() >= cutoffMs)
                rootFiles.append(f.absoluteFilePath());
            if (rootFiles.size() > 8) break;
        }
        if (rootFiles.size() <= 8) for (const auto &rf : rootFiles) add(rf);
    }
    return found;
}
void resolveDeclaredSavePaths(Library &lib, const Game &game, SaveConfig &config) {
    if (config.discoveryState != "searching" || !config.mappings.isEmpty()) return;
    // Recent writes alone are suggestions, even when only one folder changed.
    auto recipe = recipeMappings(lib, config);
    if (!recipe.isEmpty()) {
        config.mappings = recipe; config.discoveryState = "identified"; config.discoverySource = "recipe";
    } else if (auto manifest = resolvedManifestMappings(lib, game); !manifest.isEmpty()) {
        config.mappings = manifest; config.discoveryState = "identified"; config.discoverySource = "manifest";
    } else if (auto engine = engineConfirmedMappings(lib, game); !engine.isEmpty()) {
        config.mappings = engine; config.discoveryState = "identified"; config.discoverySource = "engine";
    }
    validate(lib, game, config);
    if (config.discoveryState == "identified") {
        config.candidates = {};
        writeJson(configPath(lib, game.id), configJson(config));
    }
}
QString saveNameKey(const QString &name) {
    QString key;
    for (const auto ch : name.normalized(QString::NormalizationForm_KC).toCaseFolded())
        if (ch.isLetterOrNumber()) key.append(ch);
    return key;
}
QList<SaveMapping> heuristicSaveMappings(const Library &lib, const Game &game) {
    QList<SaveMapping> found;
    QSet<QString> paths;
    const auto add = [&](const QString &absolute, bool allowFile = false) {
        const QFileInfo info(absolute);
        if (info.isSymbolicLink() || (!info.isDir() && !(allowFile && info.isFile()))) return;
        try {
            const auto mapping = saveMappingFromPath(lib, game, absolute);
            if (!paths.contains(absolute)) { paths.insert(absolute); found.append(mapping); }
        } catch (const std::exception &) { /* Unsafe or unsupported paths are never candidates. */ }
    };
    const auto overlapsAdded = [&](const QString &absolute) {
        for (const auto &existing : paths)
            if (existing == absolute || existing.startsWith(absolute + '/') || absolute.startsWith(existing + '/'))
                return true;
        return false;
    };
    const QStringList conventional = {"save", "saves", "savedata", "save_data", "userdata", "user_data",
                                      "saved", "sav", "game/saves", "game/save", "game/savedata",
                                      "data/save", "data/saves", "data/savedata", "system/save", "www/save"};
    QStringList bases{game.folder};
    const auto executableDirectory = QFileInfo(game.executable).absolutePath();
    if (executableDirectory.startsWith(game.folder + '/') && executableDirectory != game.folder)
        bases.append(executableDirectory);
    for (const auto &base : bases) {
        for (const auto &relative : conventional) {
            QStringList current{base};
            for (const auto &part : QString(relative).split('/')) {
                QStringList next;
                for (const auto &parent : current) {
                    if (QFileInfo(parent).isSymbolicLink()) continue;
                    for (const auto &child : QDir(parent).entryInfoList(QDir::Dirs | QDir::NoSymLinks |
                                                      QDir::NoDotAndDotDot, QDir::Name))
                        if (child.fileName().compare(part, Qt::CaseInsensitive) == 0)
                            next.append(child.absoluteFilePath());
                }
                current = next;
                if (current.isEmpty()) break;
            }
            for (const auto &path : current) add(path);
        }
        // Catch standalone VN root save/global files (e.g. save0.dat, gloval.sav, savedata.dat)
        // when there are only a handful in the game or executable directory.
        static const QRegularExpression rootSaveFile(
            R"(^(?:save\d*|savedata\d*|global|gloval|sysdata|sav\d+)\.(?:dat|sav|ksd|bsd|asd|rsd|ns2|scn)$)",
            QRegularExpression::CaseInsensitiveOption);
        QStringList looseSaves;
        for (const auto &entry : QDir(base).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
            if (rootSaveFile.match(entry.fileName()).hasMatch()) looseSaves.append(entry.absoluteFilePath());
            if (looseSaves.size() > 8) break;
        }
        if (looseSaves.size() <= 8)
            for (const auto &file : looseSaves) add(file, true);
    }

    QSet<QString> titles;
    const auto addTitle = [&](const QString &name) {
        if (const auto key = saveNameKey(name); key.size() >= 3) titles.insert(key);
    };
    for (const auto &name : {game.name, QFileInfo(game.folder).fileName(),
                             game.metadata["title"].toString(), game.metadata["original_title"].toString()})
        addTitle(name);
    if (executableDirectory.startsWith(game.folder + '/') && executableDirectory != game.folder)
        addTitle(QFileInfo(executableDirectory).fileName());
    const auto stem = saveNameKey(QFileInfo(game.executable).completeBaseName());
    if (stem.size() >= 4 && !QSet<QString>{"game", "start", "launcher", "setup", "play", "autorun",
                                           "siglusengine", "bgi", "reallive", "kirikiri", "krkr"}.contains(stem))
        titles.insert(stem);

    const auto &boilerplate = prefixBoilerplate();
    const auto titleMatches = [&](const QString &key) {
        if (titles.contains(key)) return true;
        for (const auto &title : titles)
            if ((title.size() >= 4 && key.contains(title)) || (key.size() >= 4 && title.contains(key)))
                return true;
        return false;
    };
    const auto hasAnyFile = [&](const QString &directory) {
        int budget = 64;
        const auto check = [&](auto &&self, const QString &dir, int depth) -> bool {
            if (depth > 4 || budget <= 0) return false;
            if (!QDir(dir).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::NoSort).isEmpty()) return true;
            for (const auto &sub : QDir(dir).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
                if (--budget < 0) return false;
                if (boilerplate.contains(saveNameKey(sub.fileName()))) continue;
                if (self(self, sub.absoluteFilePath(), depth + 1)) return true;
            }
            return false;
        };
        return check(check, directory, 1);
    };
    const auto descendSingleWrapper = [&](QString dir) {
        for (int depth = 0; depth < 4; ++depth) {
            if (!QDir(dir).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::NoSort).isEmpty()) break;
            QStringList subs;
            for (const auto &sub : QDir(dir).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name))
                if (!boilerplate.contains(saveNameKey(sub.fileName()))) subs.append(sub.absoluteFilePath());
            if (subs.size() != 1) break;
            dir = subs.first();
        }
        return dir;
    };

    QStringList prefixRoots;
    const auto prefixDir = lib.prefix(game.id);
    const auto users = prefixDir + "/drive_c/users";
    int userCount = 0;
    for (const auto &user : QDir(users).entryInfoList(QDir::Dirs | QDir::NoSymLinks |
                                                     QDir::NoDotAndDotDot, QDir::Name)) {
        if (user.fileName().compare("Public", Qt::CaseInsensitive) == 0 || ++userCount > 4) continue;
        for (const auto &relative : {"Saved Games", "Documents", "AppData/Roaming", "AppData/Local",
                                     "AppData/LocalLow"})
            prefixRoots.append(user.absoluteFilePath() + '/' + relative);
    }
    prefixRoots.append(users + "/Public/Documents");
    prefixRoots.append(prefixDir + "/drive_c/ProgramData");

    for (const auto &root : prefixRoots) {
        if (!QFileInfo(root).isDir() || QFileInfo(root).isSymbolicLink()) continue;
        int budget = 512;
        const auto walk = [&](auto &&self, const QString &directory, int depth) -> void {
            if (depth > 4 || budget <= 0) return;
            for (const auto &child : QDir(directory).entryInfoList(QDir::Dirs | QDir::NoSymLinks |
                                                              QDir::NoDotAndDotDot, QDir::Name)) {
                if (--budget < 0) break;
                const auto key = saveNameKey(child.fileName());
                if (boilerplate.contains(key)) continue;
                if (titleMatches(key))
                    add(descendSingleWrapper(child.absoluteFilePath()));
                else if (depth < 4) self(self, child.absoluteFilePath(), depth + 1);
            }
        };
        walk(walk, root, 1);
        // Each umu game has its own isolated Wine prefix, so any non-boilerplate
        // folder under these user/common data roots that actually holds files is a
        // strong candidate even when named after a studio or localized edition.
        for (const auto &child : QDir(root).entryInfoList(QDir::Dirs | QDir::NoSymLinks |
                                                          QDir::NoDotAndDotDot, QDir::Name)) {
            if (boilerplate.contains(saveNameKey(child.fileName()))) continue;
            const auto leaf = descendSingleWrapper(child.absoluteFilePath());
            if (!overlapsAdded(leaf) && hasAnyFile(leaf)) add(leaf);
        }
    }
    return found;
}
QList<SaveMapping> candidateSaveMappings(const Library &lib, const Game &game, qint64 sessionStartMs = 0) {
    QList<SaveMapping> candidates;
    QSet<QString> targets;
    const auto append = [&](const SaveMapping &mapping) {
        try {
            const auto target = targetPath(lib, game, mapping);
            if (!targets.contains(target)) { targets.insert(target); candidates.append(mapping); }
        } catch (const std::exception &) {}
    };
    if (game.backend == "native") {
        // Read a literal declaration only. Never evaluate scripts or scan unrelated home folders.
        static const QRegularExpression declaration(
            R"rpy(^[ \t]*(?:define[ \t]+)?config\.save_directory[ \t]*=[ \t]*(["'])([^"'\\/\r\n]+)\1[ \t]*(?:#.*)?\r?$)rpy",
            QRegularExpression::MultilineOption);
        const auto exeDir = QFileInfo(game.executable).absolutePath();
        for (const auto &base : QSet<QString>{game.folder, exeDir}) {
            if (base != game.folder && !base.startsWith(game.folder + '/')) continue;
            QFile options(base + "/game/options.rpy");
            if (!QFileInfo(options).isFile() || options.size() > 262144) continue;
            try { noLinks(options.fileName()); } catch (const std::exception &) { continue; }
            if (!options.open(QIODevice::ReadOnly)) continue;
            const auto match = declaration.match(QString::fromUtf8(options.read(262144)));
            if (match.hasMatch()) append({"renpy", match.captured(2)});
            const auto sub = QDir(game.folder).relativeFilePath(base + "/game/saves");
            if (match.hasMatch() && QFileInfo(game.folder + '/' + sub).isDir()) append({"game", sub});
        }
    }
    // Priority order: observed post-play writes -> multi-variant manifest entries -> recipe hints -> heuristics.
    if (sessionStartMs > 0)
        for (const auto &m : observedSaveMappings(lib, game, sessionStartMs)) append(m);
    for (const auto &group : manifestVariants(lib, game))
        for (const auto &m : group) {
            try { if (exists(targetPath(lib, game, m))) append(m); }
            catch (const std::exception &) {}
        }
    for (const auto &value : game.recipeSaves) {
        const auto item = value.toObject();
        append({item["scope"].toString(), item["path"].toString()});
    }
    // Keep folder candidates ranked ahead of standalone root files.
    const auto heuristic = heuristicSaveMappings(lib, game);
    for (const auto &m : heuristic) {
        try { if (QFileInfo(targetPath(lib, game, m)).isDir()) append(m); }
        catch (const std::exception &) {}
    }
    for (const auto &m : heuristic) append(m);
    return candidates;
}
void discoverSavePaths(Library &lib, const Game &game, qint64 sessionStartMs) {
    auto config = loadSaveConfig(lib, game.id);
    if (!config.mappings.isEmpty()) return;
    if (config.discoveryState == "unidentified") {
        config.discoveryState = "searching";
        config.discoverySource.clear();
    }
    resolveDeclaredSavePaths(lib, game, config);
    if (config.discoveryState == "identified") return;
    config.candidates = {};
    config.discoverySource.clear();
    for (const auto &mapping : candidateSaveMappings(lib, game, sessionStartMs))
        config.candidates.append(QJsonObject{{"scope", mapping.scope}, {"path", mapping.path}});
    validate(lib, game, config);
    writeJson(configPath(lib, game.id), configJson(config));
}
} // namespace save_detail
using namespace save_detail;

QString normalizedSaveGameName(const QString &name) { return saveNameKey(name); }

SaveConfig loadSaveConfig(const Library &lib, const QString &gameId) {
    if (exists(lib.gamePath(gameId, "settings-change.json")))
        fail("An interrupted settings change needs recovery. Use Rescan before changing saves.");
    const auto game = lib.game(gameId);
    auto config = parseConfig(readJson(configPath(lib, gameId)), gameId);
    if (config.profileId.isEmpty()) config.profileId = lib.profileId();
    validate(lib, game, config);
    return config;
}
QString saveRecipePath(const Library &lib, const SaveConfig &config) { return recipePath(lib, config); }
QString saveMappingRoot(const Library &lib, const Game &game, const QString &scope) {
    const auto root = mappingRoot(lib, game, scope); noLinks(root); return root;
}
SaveMapping saveMappingFromPath(const Library &lib, const Game &game, const QString &path) {
    const auto input = path.trimmed();
    if (input.isEmpty()) fail("Choose a save file or folder first.");
    const auto checked = [&](const SaveMapping &mapping) {
        targetPath(lib, game, mapping);
        return mapping;
    };
    auto gameFolder = QDir(lib.root()).relativeFilePath(game.folder);
    if (gameFolder == "." || gameFolder == ".." || gameFolder.startsWith("../"))
        gameFolder = QFileInfo(game.folder).fileName();
    const auto displayRoot = '/' + QDir::cleanPath(gameFolder);
    if (input.startsWith(displayRoot + '/'))
        return checked({"game", input.mid(displayRoot.size() + 1)});
    if (input.startsWith("RenPy:/", Qt::CaseInsensitive)) return checked({"renpy", input.mid(7)});
    for (const auto &scope : {QString("appdata"), QString("documents"), QString("prefix")}) {
        const auto label = scope == "appdata" ? "AppData:/" : scope == "documents" ? "Documents:/" : "Prefix:/";
        if (input.startsWith(label, Qt::CaseInsensitive))
            return checked({scope, input.mid(QString(label).size())});
    }
    if (!QDir::isAbsolutePath(input)) return checked({"game", input});
    const auto absolute = QDir::cleanPath(input);
    const auto below = [&](const QString &scope) -> QString {
        const auto root = QDir::cleanPath(mappingRoot(lib, game, scope)) + '/';
        return absolute.startsWith(root) ? absolute.mid(root.size()) : QString();
    };
    if (game.backend == "native") {
        if (const auto relative = below("renpy"); !relative.isEmpty()) return checked({"renpy", relative});
    }
    if (const auto relative = below("game"); !relative.isEmpty()) return checked({"game", relative});
    for (const auto &scope : {QString("appdata"), QString("documents")}) {
        try {
            if (const auto relative = below(scope); !relative.isEmpty()) return checked({scope, relative});
        } catch (const std::exception &) { /* A prefix-relative path can still be used with several Wine users. */ }
    }
    if (const auto relative = below("prefix"); !relative.isEmpty()) return checked({"prefix", relative});
    fail("Choose a path inside this game's folder or Wine prefix.");
}
void beginSaveObservation(Library &lib, const Game &game) {
    discoverSavePaths(lib, game);
}
void finishSaveObservation(Library &lib, const Game &game, qint64 sessionStartMs) {
    discoverSavePaths(lib, game, sessionStartMs);
}
void refreshSaveDiscovery(Library &lib, const Game &game) {
    discoverSavePaths(lib, game);
}
QList<SaveMapping> saveDiscoveryCandidates(const Library &lib, const QString &gameId) {
    const auto config = loadSaveConfig(lib, gameId);
    if (!config.mappings.isEmpty()) return {};
    // Preserve any post-play observed candidates stored in saves.json ahead of live scan results.
    const auto game = lib.game(gameId);
    QList<SaveMapping> merged;
    QSet<QString> targets;
    const auto append = [&](const SaveMapping &m) {
        try {
            const auto target = targetPath(lib, game, m);
            if (!targets.contains(target)) { targets.insert(target); merged.append(m); }
        } catch (const std::exception &) {}
    };
    for (const auto &val : config.candidates) {
        const auto obj = val.toObject();
        SaveMapping m{obj["scope"].toString(), obj["path"].toString()};
        try { if (exists(targetPath(lib, game, m))) append(m); }
        catch (const std::exception &) {}
    }
    for (const auto &m : candidateSaveMappings(lib, game)) append(m);
    return merged;
}
QList<SaveMapping> additionalSaveCandidates(const Library &lib, const QString &gameId,
                                            const QList<SaveMapping> &existingMappings) {
    const auto game = lib.game(gameId);
    QStringList existingTargets;
    for (const auto &m : existingMappings) {
        try { existingTargets.append(targetPath(lib, game, m)); }
        catch (const std::exception &) {}
    }
    const auto overlaps = [&](const QString &path) {
        for (const auto &other : existingTargets)
            if (path == other || path.startsWith(other + '/') || other.startsWith(path + '/')) return true;
        return false;
    };
    QList<SaveMapping> extras;
    QSet<QString> seen;
    for (const auto &m : candidateSaveMappings(lib, game)) {
        try {
            const auto target = targetPath(lib, game, m);
            if (seen.contains(target) || overlaps(target) || !exists(target)) continue;
            seen.insert(target);
            extras.append(m);
        } catch (const std::exception &) {}
    }
    return extras;
}
QStringList unresolvedGameSaveLocations(const Library &lib, const QString &gameId) {
    const auto game = lib.game(gameId);
    if (!loadSaveConfig(lib, gameId).mappings.isEmpty()) return {};
    const auto candidates = candidateSaveMappings(lib, game);
    QStringList paths;
    for (const auto &candidate : candidates)
        if (candidate.scope == "game") paths.append(candidate.path);
    paths.removeDuplicates();
    return paths;
}
QStringList recoverSaveObservations(Library &lib) {
    QStringList messages;
    for (const auto &game : lib.games()) {
        if (!exists(observationPath(lib, game.id)) || lib.supervisorActive(game.id)) continue;
        try {
            SaveLocks locks(lib, game.id);
            discoverSavePaths(lib, game);
            if (!QFile::remove(observationPath(lib, game.id))) fail("Cannot clear obsolete save observation.");
            messages.append("Updated save discovery for " + game.name + ".");
        } catch (const std::exception &e) {
            messages.append("Save discovery for " + game.name + " needs attention: " + QString::fromUtf8(e.what()));
        }
    }
    return messages;
}
void saveSaveConfig(Library &lib, const QString &gameId, const SaveConfig &config) {
    SaveLocks locks(lib, gameId, 2000);
    if (!saveRestoreIssue(lib, gameId).isEmpty()) fail("Recover the interrupted save restore before editing mappings.");
    if (!pendingSaveSnapshotIssue(lib, gameId).isEmpty()) fail("Finish the pending post-play snapshot before editing save mappings.");
    if (exists(lib.gamePath(gameId, "settings-change.json"))) fail("Use Rescan to recover the interrupted settings change.");
    writeJson(configPath(lib, gameId), validatedSaveConfig(lib, lib.game(gameId), config));
}
QJsonObject validatedSaveConfig(const Library &lib, const Game &game, const SaveConfig &config) {
    const auto gameId = game.id;
    auto updated = config;
    if (updated.profileId.isEmpty()) updated.profileId = lib.profileId();
    if (updated.profileGameId.isEmpty()) updated.profileGameId = loadSaveConfig(lib, gameId).profileGameId;
    if (!updated.mappings.isEmpty() && updated.discoveryState == "searching" && updated.discoverySource.isEmpty()) {
        updated.discoveryState = "identified"; updated.discoverySource = "manual";
    }
    if (updated.discoveryState == "identified") updated.candidates = {};
    validate(lib, game, updated);
    return configJson(updated);
}
void linkPeerSaveGame(Library &lib, const QString &gameId, const QString &peerFingerprint,
                      const QString &peerProfileGameId) {
    if (!validFingerprint(peerFingerprint) || !validToken(peerProfileGameId) ||
        !isTrustedPeer(lib, peerFingerprint)) fail("Pair and verify this device before linking its game.");
    auto config = loadSaveConfig(lib, gameId);
    if (config.mappings.isEmpty()) fail("Choose this game's save location before linking peer saves.");
    if (peerProfileGameId == config.profileGameId) return;
    for (const auto &other : lib.games()) {
        if (other.id == gameId) continue;
        const auto otherConfig = loadSaveConfig(lib, other.id);
        for (const auto &link : otherConfig.peerLinks)
            if (link.fingerprint == peerFingerprint && link.profileGameId == peerProfileGameId)
                fail("This peer game is already linked to another local game.");
    }
    bool found = false;
    for (auto &link : config.peerLinks) if (link.fingerprint == peerFingerprint) {
        link.profileGameId = peerProfileGameId; found = true; break;
    }
    if (!found) config.peerLinks.append({peerFingerprint, peerProfileGameId});
    saveSaveConfig(lib, gameId, config);
}
void setSaveDiscoveryState(Library &lib, const QString &gameId, const QString &state) {
    if (state != "searching" && state != "unidentified") fail("Choose Rescan or Stop searching.");
    auto config = loadSaveConfig(lib, gameId);
    config.discoveryState = state;
    if (state == "unidentified") { config.mappings.clear(); config.discoverySource = "user"; }
    else { config.mappings.clear(); config.discoverySource.clear(); config.candidates = {}; }
    saveSaveConfig(lib, gameId, config);
}
} // namespace novelty
