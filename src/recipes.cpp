#include "game_environment.h"
#include "recipes.h"
#include "runner_manager.h"
#include "setup.h"
#include "default_config.h"
#include <QtCore/qcryptographichash.h>
#include <QtCore/qdir.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsonarray.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qlockfile.h>
#include <QtCore/qmap.h>
#include <QtCore/qregularexpression.h>
#include <QtCore/qsavefile.h>
#include <QtCore/qset.h>
#include <algorithm>
#include <functional>
#include <stdexcept>

namespace novelty {
namespace {
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }
bool validId(const QString &id) {
    static const QRegularExpression pattern("^[a-z0-9][a-z0-9._-]{0,79}$");
    return pattern.match(id).hasMatch();
}
bool validRelative(const QString &path) {
    if (path.isEmpty() || path.size() > 1024 || QDir::isAbsolutePath(path) || path.contains(':') ||
        path.contains('\\') || path.contains(QChar::Null)) return false;
    for (const auto &part : path.split('/')) if (part.isEmpty() || part == "." || part == "..") return false;
    return true;
}
QString normalizedTier(const QString &tier) { return tier == "default" ? "general" : tier; }
bool validTier(const QString &tier) { return tier == "general" || tier == "default" || tier == "games"; }
QString checkedPath(const QString &root, const QString &relative) {
    if (!validRelative(relative)) fail("Recipe paths must be relative to the game folder.");
    const auto path = QDir(root).filePath(relative);
    const auto canonicalRoot = canonicalPath(root);
    auto cursor = root;
    for (const auto &part : relative.split('/')) {
        cursor = QDir(cursor).filePath(part);
        const QFileInfo item(cursor);
        if (item.isSymLink()) fail("A recipe path cannot pass through a symbolic link.");
        if (item.exists()) {
            const auto actual = canonicalPath(cursor);
            if (actual != canonicalRoot && !actual.startsWith(canonicalRoot + '/'))
                fail("A recipe path resolves outside the game folder.");
        }
    }
    return path;
}
bool globMatch(const QString &pattern, const QString &relative) {
    const auto matches = [&](const QString &candidatePattern) {
        const QRegularExpression expression(QRegularExpression::wildcardToRegularExpression(candidatePattern),
                                             QRegularExpression::CaseInsensitiveOption);
        return expression.match(relative).hasMatch() ||
            expression.match(QFileInfo(relative).fileName()).hasMatch();
    };
    return matches(pattern) || (pattern.startsWith("*/") && matches(pattern.mid(2)));
}
QList<int> versionParts(const QString &text) {
    QList<int> parts;
    for (const auto &piece : text.split('.')) {
        bool okay = false; const int number = piece.toInt(&okay);
        if (!okay || number < 0) return {};
        parts.append(number);
    }
    return parts;
}
bool newer(const QList<int> &candidate, const QList<int> &current) {
    if (candidate.isEmpty()) return false;
    for (qsizetype i = 0; i < std::max(candidate.size(), current.size()); ++i) {
        const int left = i < candidate.size() ? candidate[i] : 0;
        const int right = i < current.size() ? current[i] : 0;
        if (left != right) return left > right;
    }
    return false;
}
bool conditionMatches(const QJsonObject &condition, const QString &base, const QStringList &executables) {
    if (condition.contains("type")) {
        const auto path = checkedPath(base, condition["path"].toString());
        return condition["type"] == "file" ? QFileInfo(path).isFile() : QFileInfo(path).isDir();
    }
    if (condition.size() != 1) return false;
    if (condition.contains("file")) return QFileInfo(checkedPath(base, condition["file"].toString())).isFile();
    if (condition.contains("directory")) return QFileInfo(checkedPath(base, condition["directory"].toString())).isDir();
    if (condition.contains("file_glob")) {
        const auto pattern = condition["file_glob"].toString();
        if (!validRelative(pattern)) return false;
        const auto slash = pattern.lastIndexOf('/');
        const auto parent = slash < 0 ? base : checkedPath(base, pattern.left(slash));
        const auto name = pattern.mid(slash + 1);
        if (parent.contains('*') || parent.contains('?') || !QFileInfo(parent).isDir()) return false;
        for (const auto &file : QDir(parent).entryList(QDir::Files | QDir::NoSymLinks))
            if (globMatch(name, file)) return true;
        return false;
    }
    if (condition.contains("native_executable")) {
        if (condition["native_executable"] != true) return false;
        bool native = false, windows = false;
        for (const auto &path : executables) {
            if (QFileInfo(path).suffix().compare("exe", Qt::CaseInsensitive) == 0) windows = true;
            else if (nativeExecutable(path)) native = true;
        }
        return native && !windows;
    }
    return false;
}
void writeNew(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(bytes) != bytes.size())
        fail("Cannot create recipe " + path);
}
}

QString recipeRoot(const QString &libraryRoot) { return libraryRoot + "/.novelty/recipes"; }
QString recipePath(const QString &libraryRoot, const QString &tier, const QString &id) {
    if (!validTier(tier) || !validId(id)) fail("Invalid recipe location or ID.");
    return recipeRoot(libraryRoot) + '/' + normalizedTier(tier) + '/' + id + ".json";
}
void ensureRecipeCatalog(const QString &libraryRoot) {
    const auto root = recipeRoot(libraryRoot);
    for (const auto &tier : {"general", "games"})
        if (!QDir().mkpath(root + '/' + tier)) fail("Cannot create recipe directory.");
    // Migrate the old directory without overwriting either user's version of a recipe.
    const auto old = root + "/default";
    if (QFileInfo(old).isDir()) {
        for (const auto &name : QDir(old).entryList({"*.json"}, QDir::Files | QDir::NoSymLinks)) {
            const auto target = root + "/general/" + name;
            if (QFileInfo::exists(target)) {
                QFile previous(old + '/' + name), current(target);
                if (!previous.open(QIODevice::ReadOnly) || !current.open(QIODevice::ReadOnly) ||
                    previous.readAll() != current.readAll()) fail("Recipe migration collision: " + target);
                if (!QFile::remove(old + '/' + name)) fail("Cannot finish recipe migration: " + name);
                continue;
            }
            if (!QFile::rename(old + '/' + name, target)) fail("Cannot migrate recipe: " + name);
        }
        QDir().rmdir(old);
    }
    const auto marker = root + "/catalog-v2";
    const auto runtimeMap = libraryRoot + "/.novelty/runtime-appids.json";
    if (!QFileInfo::exists(runtimeMap))
        writeNew(runtimeMap, QJsonDocument(QJsonObject{{"1391110", "steamrt2"}, {"1628350", "steamrt3"},
            {"4183110", "steamrt4"}, {"4185400", "steamrt4-arm64"}}).toJson(QJsonDocument::Indented));
    if (QFileInfo::exists(marker)) return;
    for (const auto *json : {defaults::game, defaults::vn}) {
        const auto object = QJsonDocument::fromJson(json).object();
        const auto path = recipePath(libraryRoot, "general", object["id"].toString());
        if (!QFileInfo::exists(path)) writeNew(path, QJsonDocument(object).toJson(QJsonDocument::Indented));
    }
    writeNew(marker, "Recipe catalog initialized. User edits are preserved.\n");
}
Recipe parseRecipe(const QByteArray &json, const QString &path, const QString &tier) {
    if ((!validTier(tier) && tier != "engines") || json.size() > 256 * 1024) fail("Invalid or oversized recipe: " + path);
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) fail("Invalid recipe JSON: " + path);
    const auto object = document.object();
    const QSet<QString> topLevel{"schema", "id", "name", "inherits", "category", "match", "metadata", "evidence", "settings"};
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!topLevel.contains(it.key())) fail("Unknown recipe field: " + it.key());
    const auto id = object["id"].toString(), name = object["name"].toString().trimmed();
    if (object["schema"].toInt(-1) != 1 || !validId(id) || name.size() > 120 ||
        (object.contains("name") && (!object["name"].isString() || name.isEmpty())) ||
        !object["settings"].isObject() || (object.contains("match") && !object["match"].isObject()))
        fail("Unsupported or incomplete recipe: " + path);
    if (object.contains("category") && (!object["category"].isString() ||
        !QStringList{"game", "visual_novel"}.contains(object["category"].toString())))
        fail("Invalid recipe category: " + path);
    if (object.contains("metadata") && !object["metadata"].isObject()) fail("Invalid recipe metadata: " + path);
    if (object.contains("evidence") && !object["evidence"].isObject()) fail("Invalid recipe evidence: " + path);
    const auto metadata = object["metadata"].toObject(), evidence = object["evidence"].toObject();
    for (auto it = metadata.begin(); it != metadata.end(); ++it)
        if (!QStringList{"vndb_id", "release_id"}.contains(it.key()) || !it.value().isString() ||
            it.value().toString().size() > 80) fail("Invalid recipe metadata: " + it.key());
    for (auto it = evidence.begin(); it != evidence.end(); ++it)
        if (it.key() != "notes" || !it.value().isString() || it.value().toString().size() > 4096)
            fail("Invalid recipe evidence: " + it.key());
    if (object.contains("inherits") && (!object["inherits"].isString() || !validId(object["inherits"].toString()) ||
        object["inherits"].toString() == id)) fail("Invalid recipe parent: " + path);
    const auto match = object["match"].toObject();
    auto settings = object["settings"].toObject();
    if (settings.contains("setup_profile")) {
        if (!settings["setup_profile"].isString()) fail("Invalid legacy setup profile: " + path);
        settings.remove("setup_profile"); // Read existing recipes without carrying this obsolete setting forward.
    }
    if (settings.contains("save_strategy")) {
        if (!settings["save_strategy"].isString()) fail("Invalid legacy save strategy: " + path);
        settings.remove("save_strategy"); // Existing recipes retain their explicit paths only.
    }
    for (auto it = match.begin(); it != match.end(); ++it)
        if (it.key() != "root" && it.key() != "all" && it.key() != "any") fail("Unknown recipe match field: " + it.key());
    if ((match.contains("all") && !match["all"].isArray()) || (match.contains("any") && !match["any"].isArray()))
        fail("Invalid recipe match list: " + path);
    if (normalizedTier(tier) == "engines" && match["all"].toArray().isEmpty() && match["any"].toArray().isEmpty())
        fail("An engine recipe needs match conditions: " + path);
    if (normalizedTier(tier) == "general" && (!match["all"].toArray().isEmpty() || !match["any"].toArray().isEmpty()))
        fail("A general recipe cannot have match conditions: " + path);
    if (match.contains("root") && match["root"] != "game" && match["root"] != "executable_ancestor")
        fail("Invalid recipe match root: " + path);
    QJsonArray conditions = match["all"].toArray();
    for (const auto &value : match["any"].toArray()) conditions.append(value);
    for (const auto &value : conditions) {
        const auto condition = value.toObject();
        if (!value.isObject() || condition.isEmpty()) fail("Invalid recipe match condition: " + path);
        if (condition.contains("type")) {
            if (condition.size() != 2 || !QStringList{"file", "directory"}.contains(condition["type"].toString()) ||
                !condition["path"].isString() || !validRelative(condition["path"].toString()))
                fail("Invalid recipe match condition: " + path);
            continue;
        }
        if (condition.size() != 1) fail("Invalid recipe match condition: " + path);
        const auto key = condition.begin().key();
        if (key == "native_executable") { if (condition[key] != true) fail("Invalid native match condition: " + path); }
        else if ((key != "file" && key != "directory" && key != "file_glob") ||
                 !condition[key].isString() || !validRelative(condition[key].toString()))
            fail("Invalid recipe match path: " + path);
    }
    const QSet<QString> allowedSettings{"engine", "executable", "working_directory", "runner", "umu_launcher", "umu_game_id",
        "store", "steam_id", "backend", "ignore_executables", "saves", "save_candidates", "arguments", "environment", "locale", "winetricks"};
    for (auto it = settings.begin(); it != settings.end(); ++it)
        if (!allowedSettings.contains(it.key())) fail("Unknown recipe setting: " + it.key());
    for (const auto &key : {"engine", "executable", "working_directory", "runner", "umu_launcher", "umu_game_id", "store", "steam_id", "backend", "locale"})
        if (settings.contains(key) && !settings[key].isString()) fail("Invalid recipe setting: " + path);
    if (settings.contains("umu_launcher") && !settings["umu_launcher"].toString().isEmpty() &&
        !QRegularExpression("^umu-(latest|[0-9]+(?:[.][0-9]+)*)$").match(settings["umu_launcher"].toString()).hasMatch())
        fail("A recipe may select only a managed umu version or umu-latest: " + path);
    if (settings.contains("arguments")) {
        if (!settings["arguments"].isArray()) fail("Invalid recipe arguments: " + path);
        for (const auto &value : settings["arguments"].toArray()) if (!value.isString() || value.toString().contains(QChar::Null))
            fail("Invalid recipe argument: " + path);
    }
    if (settings.contains("environment")) {
        if (!settings["environment"].isObject()) fail("Invalid recipe environment: " + path);
        const auto environment = settings["environment"].toObject();
        for (auto it = environment.begin(); it != environment.end(); ++it)
            if (!it.value().isString() || !supportedGameEnvironment(it.key(), it.value().toString()))
                fail("Unsupported recipe environment variable " + it.key() + ": " + path);
    }
    static const QRegularExpression umuId("^[A-Za-z0-9_-]{1,80}$");
    if (settings.contains("umu_game_id") && !settings["umu_game_id"].toString().isEmpty() &&
        !umuId.match(settings["umu_game_id"].toString()).hasMatch()) fail("Invalid umu game ID: " + path);
    for (const auto &key : {"executable", "working_directory"})
        if (settings.contains(key) && !(key == QString("working_directory") && settings[key] == ".") &&
            !validRelative(settings[key].toString())) fail("Invalid relative recipe path: " + path);
    if (settings.contains("runner") && !settings["runner"].toString().isEmpty() &&
        !QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._-]{0,79}$").match(settings["runner"].toString()).hasMatch())
        fail("A recipe runner must be a version or supported alias: " + path);
    if (settings.contains("backend") && !QStringList{"umu", "native", "steam"}.contains(settings["backend"].toString()))
        fail("Invalid recipe backend: " + path);
    if (settings.contains("steam_id") && !settings["steam_id"].toString().isEmpty() &&
        !QRegularExpression("^[0-9]+$").match(settings["steam_id"].toString()).hasMatch())
        fail("A Steam launch ID must contain only digits: " + path);
    if (settings.contains("winetricks")) {
        if (!settings["winetricks"].isArray()) fail("Winetricks must be an array: " + path);
        QStringList verbs;
        for (const auto &value : settings["winetricks"].toArray()) {
            if (!value.isString()) fail("Winetricks verbs must be strings: " + path);
            verbs.append(value.toString());
        }
        validateWinetricks(verbs);
    }
    if (settings.contains("ignore_executables")) {
        if (!settings["ignore_executables"].isArray()) fail("Invalid executable exclusions: " + path);
        for (const auto &value : settings["ignore_executables"].toArray())
            if (!value.isString() || value.toString().isEmpty() || value.toString().contains(".."))
                fail("Invalid executable exclusion: " + path);
    }
    for (const auto &key : {"saves", "save_candidates"}) if (settings.contains(key)) {
        if (!settings[key].isArray()) fail("Invalid recipe save paths: " + path);
        for (const auto &value : settings[key].toArray()) {
            const auto item = value.toObject();
            if (!value.isObject() || item.size() != 2 ||
                !QStringList{"game", "appdata", "documents", "prefix"}.contains(item["scope"].toString()) ||
                !validRelative(item["path"].toString())) fail("Invalid recipe save path: " + path);
        }
    }
    return {id, name.isEmpty() ? id : name, normalizedTier(tier), path, object["category"].toString(),
        match, settings, metadata, evidence, {},
        QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex(),
        object["inherits"].toString(), settings.contains("runner")};
}
QList<Recipe> loadRecipes(const QString &libraryRoot, bool initializeCatalog) {
    if (initializeCatalog) ensureRecipeCatalog(libraryRoot);
    QList<Recipe> recipes;
    for (const auto &tier : {"general", "games"}) {
        const auto directory = recipeRoot(libraryRoot) + '/' + tier;
        for (const auto &name : QDir(directory).entryList({"*.json"}, QDir::Files | QDir::NoSymLinks, QDir::Name)) {
            const auto path = directory + '/' + name;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) fail("Cannot read recipe " + path);
            auto recipe = parseRecipe(file.read(256 * 1024 + 1), path, tier);
            if (name != recipe.id + ".json") fail("Recipe filename and ID differ: " + path);
            for (const auto &other : recipes) if (other.id == recipe.id) fail("Duplicate recipe ID: " + recipe.id);
            recipes.append(recipe);
        }
    }
    // Read an old engine file only when a current recipe inherits it. Engine
    // files otherwise have no effect, including when they contain old JSON.
    QSet<QString> known;
    for (const auto &recipe : recipes) known.insert(recipe.id);
    for (qsizetype i = 0; i < recipes.size(); ++i) {
        const auto parentId = recipes[i].inherits;
        if (parentId.isEmpty() || known.contains(parentId)) continue;
        const auto path = recipeRoot(libraryRoot) + "/engines/" + parentId + ".json";
        if (!QFileInfo(path).isFile() || QFileInfo(path).isSymbolicLink()) continue;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) fail("Cannot read recipe " + path);
        auto parent = parseRecipe(file.read(256 * 1024 + 1), path, "engines");
        if (parent.id != parentId) fail("Recipe filename and ID differ: " + path);
        known.insert(parentId); recipes.append(parent);
    }
    QMap<QString, int> index;
    for (int i = 0; i < recipes.size(); ++i) index.insert(recipes[i].id, i);
    QSet<QString> resolving, resolved;
    std::function<void(int, int)> resolve = [&](int i, int depth) {
        auto &recipe = recipes[i];
        if (resolved.contains(recipe.id)) return;
        if (depth > 16 || resolving.contains(recipe.id)) fail("Recipe inheritance has a cycle or exceeds 16 levels: " + recipe.id);
        resolving.insert(recipe.id);
        if (!recipe.inherits.isEmpty()) {
            if (!index.contains(recipe.inherits)) fail("Missing recipe parent: " + recipe.inherits);
            const auto parentIndex = index.value(recipe.inherits);
            resolve(parentIndex, depth + 1);
            const auto &parent = recipes[parentIndex];
            if (recipe.category.isEmpty()) recipe.category = parent.category;
            auto inheritedMetadata = parent.metadata;
            for (auto it = recipe.metadata.begin(); it != recipe.metadata.end(); ++it)
                inheritedMetadata[it.key()] = it.value();
            recipe.metadata = inheritedMetadata;
            auto merged = parent.settings;
            recipe.sources = parent.sources;
            for (auto it = recipe.settings.begin(); it != recipe.settings.end(); ++it) {
                recipe.sources[it.key()] = recipe.id;
                if (it.key() == "environment") {
                    auto environment = merged["environment"].toObject();
                    const auto child = it.value().toObject();
                    for (auto item = child.begin(); item != child.end(); ++item) environment[item.key()] = item.value();
                    merged["environment"] = environment;
                } else if (it.key() == "winetricks") {
                    QJsonArray verbs; QSet<QString> seen;
                    for (const auto &source : {merged["winetricks"].toArray(), it.value().toArray()})
                        for (const auto &value : source) if (!seen.contains(value.toString())) {
                            seen.insert(value.toString()); verbs.append(value);
                        }
                    merged["winetricks"] = verbs;
                } else merged[it.key()] = it.value();
            }
            recipe.settings = merged;
            recipe.revision = QCryptographicHash::hash(parent.revision + ':' + recipe.revision,
                QCryptographicHash::Sha256).toHex();
        }
        if (recipe.inherits.isEmpty()) {
            for (auto it = recipe.settings.begin(); it != recipe.settings.end(); ++it)
                recipe.sources[it.key()] = recipe.id;
        }
        if (recipe.inherits.isEmpty() && recipe.settings.contains("winetricks")) {
            QJsonArray unique; QSet<QString> seen;
            for (const auto &value : recipe.settings["winetricks"].toArray()) if (!seen.contains(value.toString())) {
                seen.insert(value.toString()); unique.append(value);
            }
            recipe.settings["winetricks"] = unique;
        }
        if (!recipe.settings["winetricks"].toArray().isEmpty() &&
            recipe.settings["backend"].toString("umu") != "umu")
            fail("Winetricks requires the umu backend: " + recipe.id);
        // Pre-category v1 recipes were all game-scoped. Keep them readable without
        // guessing that a title or engine name makes a visual novel.
        if (recipe.category.isEmpty() && recipe.inherits.isEmpty()) recipe.category = "game";
        if (recipe.category.isEmpty()) fail("Recipe has no declared or inherited category: " + recipe.id);
        resolving.remove(recipe.id); resolved.insert(recipe.id);
    };
    for (int i = 0; i < recipes.size(); ++i) resolve(i, 0);
    // Old engine files may still be parents of game recipes. Keep them readable
    // for inheritance, but never offer or match them as presets.
    QList<Recipe> available;
    for (const auto &recipe : recipes) if (recipe.tier != "engines") available.append(recipe);
    return available;
}
bool recipeMatches(const Recipe &recipe, const QString &gameFolder, const QStringList &executables) {
    const auto all = recipe.match["all"].toArray();
    const auto any = recipe.match["any"].toArray();
    if (all.isEmpty() && any.isEmpty()) return recipe.tier == "general";
    const auto relevantExecutables = recipeExecutables(recipe, gameFolder, executables);
    QStringList roots{gameFolder};
    if (recipe.match["root"] == "executable_ancestor") {
        roots.clear();
        for (const auto &executable : executables) {
            auto path = QFileInfo(executable).absolutePath();
            while (path == gameFolder || path.startsWith(gameFolder + '/')) {
                if (!roots.contains(path)) roots.append(path);
                if (path == gameFolder) break;
                path = QFileInfo(path).absolutePath();
            }
        }
    }
    for (const auto &root : roots) {
        bool complete = true;
        for (const auto &value : all) if (!conditionMatches(value.toObject(), root, relevantExecutables)) {
            complete = false; break;
        }
        if (complete && !any.isEmpty()) {
            complete = false;
            for (const auto &value : any) if (conditionMatches(value.toObject(), root, relevantExecutables))
                { complete = true; break; }
        }
        if (complete) return true;
    }
    return false;
}
RecipeSelection selectRecipe(const QString &libraryRoot, const QString &gameFolder,
                             const QStringList &executables, const QString &defaultId) {
    const auto recipes = loadRecipes(libraryRoot);
    RecipeSelection gameSelection; gameSelection.tier = "games";
    for (const auto &recipe : recipes) if (recipe.tier == "games" && recipeMatches(recipe, gameFolder, executables))
        gameSelection.matches.append(recipe);
    if (!gameSelection.empty()) return gameSelection;
    RecipeSelection selection; selection.tier = "general";
    for (const auto &recipe : recipes) if (recipe.tier == "general" && recipe.id == defaultId)
        selection.matches.append(recipe);
    if (selection.empty()) fail("The selected default recipe is missing: " + defaultId);
    return selection;
}
QStringList recipeExecutables(const Recipe &recipe, const QString &gameFolder, const QStringList &found) {
    const auto explicitPath = recipe.settings["executable"].toString();
    if (!explicitPath.isEmpty()) {
        const auto path = checkedPath(gameFolder, explicitPath);
        return QFileInfo(path).isFile() ? QStringList{canonicalPath(path)} : QStringList{};
    }
    QStringList filtered;
    for (const auto &path : found) {
        const auto relative = QDir(gameFolder).relativeFilePath(path);
        bool ignored = false;
        for (const auto &value : recipe.settings["ignore_executables"].toArray())
            if (globMatch(value.toString(), relative)) { ignored = true; break; }
        if (!ignored) filtered.append(path);
    }
    QStringList windows, native;
    for (const auto &path : filtered)
        (QFileInfo(path).suffix().compare("exe", Qt::CaseInsensitive) == 0 ? windows : native).append(path);
    return windows.isEmpty() ? native : windows;
}
void applyRecipeToGame(Game &game, const Recipe &recipe, const QString &libraryRoot) {
    // Missing fields have neutral defaults from the bundled base recipe. Always
    // assign them so applying a different recipe cannot retain old launch values.
    auto settings = QJsonDocument::fromJson(defaults::game).object()["settings"].toObject();
    for (auto it = recipe.settings.begin(); it != recipe.settings.end(); ++it) settings[it.key()] = it.value();
    const auto root = libraryRoot.isEmpty() ? QFileInfo(game.folder).absolutePath() : libraryRoot;
    game.recipeId = recipe.id; game.recipeRevision = QString::fromLatin1(recipe.revision);
    game.recipeOverrides = {};
    game.recipeCandidates.clear(); game.category = recipe.category;
    game.engine = settings["engine"].toString();
    game.evidence = "Recipe: " + recipe.name;
    game.backend = settings["backend"].toString();
    game.runnerSelector = settings["runner"].toString();
    if (!game.runnerSelector.isEmpty()) { game.runner.clear(); game.runnerRevision.clear(); }
    game.umuLauncher = settings["umu_launcher"].toString();
    game.umuResolved = game.umuLauncher.isEmpty() ? QString() :
        resolveUmuSelector(root, game.umuLauncher);
    game.umuGameId = settings["umu_game_id"].toString();
    game.store = settings["store"].toString();
    game.steamId = settings["steam_id"].toString();
    game.recipeSaves = recipe.settings.contains("saves") && !recipe.settings.contains("save_candidates") ?
        recipe.settings["saves"].toArray() : settings["save_candidates"].toArray();
    game.winetricks.clear();
    for (const auto &value : settings["winetricks"].toArray()) game.winetricks.append(value.toString());
    if (settings.contains("locale")) game.locale = settings["locale"] == "system" ? QString() : settings["locale"].toString();
    if (settings.contains("arguments")) {
        game.arguments.clear();
        for (const auto &value : settings["arguments"].toArray()) game.arguments.append(value.toString());
    }
    if (settings.contains("environment")) {
        game.environment.clear();
        const auto environment = settings["environment"].toObject();
        for (auto it = environment.begin(); it != environment.end(); ++it)
            game.environment.insert(it.key(), it.value().toString());
    }
    if (const auto relative = settings["executable"].toString(); !relative.isEmpty())
        game.executable = canonicalPath(checkedPath(game.folder, relative));
    if (const auto relative = settings["working_directory"].toString(); !relative.isEmpty())
        game.workingDirectory = relative == "." ? game.folder : canonicalPath(checkedPath(game.folder, relative));
    game.recipeBase = recipeSettingsSnapshot(game);
}
void replayRecipeOverrides(const QString &libraryRoot, Game &updated, const QJsonObject &overrides) {
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        const auto key = it.key();
        const auto value = it.value();
        if (key == "engine") updated.engine = value.toString();
        else if (key == "backend") updated.backend = value.toString();
        else if (key == "executable") {
            const auto rel = value.toString();
            updated.executable = (value.isNull() || rel.isEmpty()) ? QString() : canonicalPath(QDir(updated.folder).filePath(rel));
        } else if (key == "working_directory") {
            const auto rel = value.toString();
            updated.workingDirectory = rel == "." ? updated.folder :
                (value.isNull() || rel.isEmpty()) ? QString() : canonicalPath(QDir(updated.folder).filePath(rel));
        } else if (key == "runner") {
            const auto selector = value.toString();
            if (selector.isEmpty()) { updated.runner.clear(); updated.runnerSelector.clear(); updated.runnerRevision.clear(); }
            else if (QDir::isAbsolutePath(selector)) { updated.runner = selector; updated.runnerSelector.clear(); updated.runnerRevision = runnerVersion(selector); }
            else if (isRunnerAlias(selector)) { updated.runner.clear(); updated.runnerSelector = selector; updated.runnerRevision.clear(); }
            else { updated.runnerSelector = selector; updated.runner = resolveRunnerSelector(libraryRoot, selector); updated.runnerRevision = runnerVersion(updated.runner); }
        } else if (key == "umu_launcher") {
            updated.umuLauncher = value.toString();
            updated.umuResolved = updated.umuLauncher.isEmpty() ? QString() : resolveUmuSelector(libraryRoot, updated.umuLauncher);
        } else if (key == "umu_game_id") updated.umuGameId = value.toString();
        else if (key == "store") updated.store = value.toString();
        else if (key == "steam_id") updated.steamId = value.toString();
        else if (key == "locale") updated.locale = value == "system" ? QString() : value.toString();
        else if (key == "arguments") {
            updated.arguments.clear();
            for (const auto &argument : value.toArray()) updated.arguments.append(argument.toString());
        } else if (key == "environment") {
            updated.environment.clear();
            const auto environment = value.toObject();
            for (auto env = environment.begin(); env != environment.end(); ++env)
                updated.environment[env.key()] = env.value().toString();
        } else if (key == "winetricks") {
            updated.winetricks.clear();
            for (const auto &verb : value.toArray()) updated.winetricks.append(verb.toString());
        } else if (key == "save_candidates") updated.recipeSaves = value.toArray();
    }
    updated.recipeOverrides = overrides;
}
QJsonObject recipeSettingsSnapshot(const Game &game) {
    QJsonObject settings{{"backend", game.backend}, {"engine", game.engine},
                         {"umu_launcher", game.umuLauncher}, {"umu_game_id", game.umuGameId},
                         {"store", game.store}, {"steam_id", game.steamId},
                         {"locale", game.locale.isEmpty() ? "system" : game.locale},
                         {"arguments", QJsonArray::fromStringList(game.arguments)},
                         {"winetricks", QJsonArray::fromStringList(game.winetricks)},
                         {"save_candidates", game.recipeSaves}};
    QJsonObject environment;
    for (auto it = game.environment.begin(); it != game.environment.end(); ++it)
        environment[it.key()] = it.value();
    settings["environment"] = environment;
    const auto relative = [&](const QString &absolute, const QString &key) {
        if (absolute.isEmpty()) return;
        const auto path = QDir(game.folder).relativeFilePath(absolute);
        if (absolute == game.folder && key == "working_directory") settings[key] = ".";
        else if (validRelative(path) && canonicalPath(absolute).startsWith(canonicalPath(game.folder) + '/'))
            settings[key] = path;
    };
    relative(game.executable, "executable");
    relative(game.workingDirectory, "working_directory");
    if (!game.runnerSelector.isEmpty()) settings["runner"] = game.runnerSelector;
    return settings;
}
QJsonObject portableGameSettings(const Game &game, QStringList *omissions) {
    auto settings = recipeSettingsSnapshot(game);
    if (QDir::isAbsolutePath(settings["umu_launcher"].toString())) {
        settings.remove("umu_launcher");
        if (omissions) omissions->append("custom umu launcher path was omitted");
    }
    QJsonObject environment;
    static const QRegularExpression secretName(
        "(?:TOKEN|PASSWORD|PASSWD|SECRET|CREDENTIAL|API[_-]?KEY|PRIVATE[_-]?KEY|ACCESS[_-]?KEY|COOKIE|"
        "AUTHORIZATION|AUTHENTICATION|(?:^|[_-])AUTH(?:$|[_-])|SESSION[_-]?(?:TOKEN|KEY|SECRET))",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression secretValue(
        "(?:AUTHORIZATION\\s*[:=]|BEARER\\s+|PASSWORD\\s*=|TOKEN\\s*=|API[_-]?KEY\\s*=|"
        "://[^/@\\s]+:[^/@\\s]+@)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression absolutePath(
        "(?:^|[=;:,\\s])/(?!/)|(?:^|[=;:,\\s])[A-Za-z]:[\\\\/]|(?:^|[=;:,\\s])\\\\\\\\");
    for (auto it = game.environment.begin(); it != game.environment.end(); ++it) {
        QString reason;
        if (secretName.match(it.key()).hasMatch() || secretValue.match(it.value()).hasMatch())
            reason = "may contain credentials";
        else if (absolutePath.match(it.value()).hasMatch()) reason = "contains an absolute path";
        if (reason.isEmpty()) environment[it.key()] = it.value();
        else if (omissions) omissions->append("environment " + it.key() + " was omitted: " + reason);
    }
    settings["environment"] = environment;
    const auto relative = [&](const QString &absolute, const QString &key) {
        if (absolute.isEmpty()) return;
        const auto path = QDir(game.folder).relativeFilePath(absolute);
        if (absolute == game.folder && key == "working_directory") return;
        if (!validRelative(path) || !canonicalPath(absolute).startsWith(canonicalPath(game.folder) + '/')) {
            settings.remove(key);
            if (omissions) omissions->append(key + " is outside the game folder and was omitted");
        }
    };
    relative(game.executable, "executable");
    relative(game.workingDirectory, "working_directory");
    // Host-specific tool paths and confirmed save mappings stay local.
    return settings;
}
QJsonObject gameRecipeDocument(const Game &game, const QString &id, const QString &libraryRoot,
                               const Recipe *parent, QStringList *omissions) {
    if (!validId(id)) fail("Choose a recipe ID using lowercase letters, digits, dots, dashes or underscores.");
    auto settings = portableGameSettings(game, omissions);
    const auto runnerOverride = game.recipeOverrides["runner"].toString();
    if (isRunnerAlias(runnerOverride) || (!runnerOverride.isEmpty() && game.runnerSelector == runnerOverride))
        settings["runner"] = runnerOverride;
    else if (!runnerOverride.isEmpty() || (game.recipeBase.isEmpty() && !game.runner.isEmpty())) {
        const auto selected = runnerOverride.isEmpty() ? game.runner : runnerOverride;
        const auto name = QFileInfo(selected).fileName();
        if (resolveRunnerSelector(libraryRoot, name) == canonicalPath(selected)) settings["runner"] = name;
        else {
            settings.remove("runner");
            if (omissions) omissions->append("custom Proton path was omitted; select an installed version before sharing");
        }
    }
    QJsonObject document{{"schema", 1}, {"id", id}, {"name", game.name}, {"category", game.category}};
    if (parent && parent->id == id) {
        // Explicitly replacing the source recipe exports a complete snapshot,
        // retaining its matching rules without creating self-inheritance.
        document["match"] = parent->match;
        if (!parent->metadata.isEmpty()) document["metadata"] = parent->metadata;
        if (!parent->evidence.isEmpty()) document["evidence"] = parent->evidence;
        parent = nullptr;
    }
    if (parent) {
        bool canInherit = true;
        const auto inheritedEnvironment = parent->settings["environment"].toObject();
        const auto currentEnvironment = settings["environment"].toObject();
        for (auto it = inheritedEnvironment.begin(); it != inheritedEnvironment.end(); ++it)
            if (!currentEnvironment.contains(it.key())) canInherit = false;
        const auto inheritedVerbs = parent->settings["winetricks"].toArray();
        for (const auto &verb : inheritedVerbs)
            if (!settings["winetricks"].toArray().contains(verb)) canInherit = false;
        if (canInherit) {
            document["inherits"] = parent->id;
            for (auto it = settings.begin(); it != settings.end();) {
                if (it.key() == "environment") {
                    auto delta = it.value().toObject();
                    for (auto inherited = inheritedEnvironment.begin(); inherited != inheritedEnvironment.end(); ++inherited)
                        if (delta[inherited.key()] == inherited.value()) delta.remove(inherited.key());
                    if (delta.isEmpty()) it = settings.erase(it);
                    else { it.value() = delta; ++it; }
                } else if (it.key() == "winetricks") {
                    QJsonArray added;
                    for (const auto &verb : it.value().toArray()) if (!inheritedVerbs.contains(verb)) added.append(verb);
                    if (added.isEmpty()) it = settings.erase(it);
                    else { it.value() = added; ++it; }
                } else if (parent->settings[it.key()] == it.value()) it = settings.erase(it);
                else ++it;
            }
        } else if (omissions) omissions->append("parent has removed environment or Winetricks values; exported standalone recipe");
    }
    const auto vndb = game.metadata["id"].toString();
    if (QRegularExpression("^v[0-9]+$").match(vndb).hasMatch())
        document["metadata"] = QJsonObject{{"vndb_id", vndb}};
    document["settings"] = settings;
    // An exported local configuration is intentionally manual until its release markers are reviewed.
    parseRecipe(QJsonDocument(document).toJson(), {}, "games");
    return document;
}
QJsonObject libraryPresetDocument(const QJsonObject &current, const QString &id, const QString &libraryRoot,
                                  QStringList *omissions) {
    if (!validId(id)) fail("Invalid library preset ID.");
    QJsonObject settings{{"default_game_preset", current["default_recipe"].toString("general-game")},
                         {"default_backend", current["backend"].toString("umu")}};
    const auto runner = current["runner"].toString();
    if (!runner.isEmpty()) {
        if (QDir::isAbsolutePath(runner)) {
            const auto name = QFileInfo(runner).fileName();
            if (resolveRunnerSelector(libraryRoot, name) == canonicalPath(runner)) settings["default_runner"] = name;
            else if (omissions) omissions->append("machine-specific default Proton path was omitted");
        } else settings["default_runner"] = runner;
    }
    return {{"schema", 1}, {"id", id}, {"settings", settings}};
}
QJsonObject parseLibraryPreset(const QByteArray &bytes) {
    if (bytes.size() > 64 * 1024) fail("Library preset is too large.");
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) fail("Invalid library preset JSON.");
    const auto object = document.object();
    if (object["schema"].toInt(-1) != 1 || !validId(object["id"].toString()) || !object["settings"].isObject() ||
        object.size() != 3) fail("Unsupported library preset.");
    const auto settings = object["settings"].toObject();
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        if (!QStringList{"default_game_preset", "default_backend", "default_runner"}.contains(it.key()) ||
            !it.value().isString()) fail("Unsupported library setting: " + it.key());
        if (it.key() == "default_backend" && !QStringList{"umu", "steam"}.contains(it.value().toString()))
            fail("Invalid default backend.");
        if (it.key() != "default_backend" && !validId(it.value().toString()))
            fail("Invalid library preset reference or runner version.");
    }
    return object;
}
QJsonObject applyLibraryPreset(const QJsonObject &current, const QJsonObject &document,
                               const QString &libraryRoot) {
    const auto parsed = parseLibraryPreset(QJsonDocument(document).toJson());
    const auto settings = parsed["settings"].toObject();
    auto result = current;
    if (settings.contains("default_game_preset")) {
        bool found = false;
        for (const auto &recipe : loadRecipes(libraryRoot))
            if (recipe.tier == "general" && recipe.id == settings["default_game_preset"].toString()) found = true;
        if (!found) fail("Library preset references an unavailable general game recipe.");
        result["default_recipe"] = settings["default_game_preset"];
    }
    if (settings.contains("default_backend")) result["backend"] = settings["default_backend"];
    if (settings.contains("default_runner")) {
        const auto runner = resolveRunnerSelector(libraryRoot, settings["default_runner"].toString());
        if (runner.isEmpty()) fail("Library preset runner is not installed: " + settings["default_runner"].toString());
        result["runner"] = isRunnerAlias(settings["default_runner"].toString()) ? settings["default_runner"] : QJsonValue(runner);
    }
    return result;
}
void saveRecipe(const QString &libraryRoot, const QString &tier, const QByteArray &json) {
    if (QJsonDocument::fromJson(json).object()["settings"].toObject().contains("save_strategy"))
        fail("save_strategy is obsolete; remove it and declare save paths directly.");
    if (QJsonDocument::fromJson(json).object()["settings"].toObject().contains("setup_profile"))
        fail("setup_profile is obsolete; remove it and use the recipe settings directly.");
    const auto recipe = parseRecipe(json, {}, tier);
    QLockFile mutation(libraryRoot + "/.novelty/mutation.lock"); mutation.setStaleLockTime(0);
    if (!mutation.tryLock()) fail("Library maintenance is in progress. Retry saving the recipe shortly.");
    const auto path = recipePath(libraryRoot, tier, recipe.id);
    if (QFileInfo(path).isSymbolicLink()) fail("A recipe cannot be a symbolic link.");
    const bool existed = QFileInfo::exists(path);
    QByteArray previous;
    if (existed) {
        QFile old(path);
        if (!old.open(QIODevice::ReadOnly)) fail("Cannot back up recipe " + path);
        previous = old.readAll();
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.commit())
        fail("Cannot save recipe " + path);
    try { loadRecipes(libraryRoot); }
    catch (...) {
        if (existed) {
            QSaveFile restore(path);
            if (!restore.open(QIODevice::WriteOnly) || restore.write(previous) != previous.size() || !restore.commit())
                fail("Recipe validation failed and the previous file could not be restored: " + path);
        } else if (!QFile::remove(path)) fail("Recipe validation failed and the new file could not be removed: " + path);
        throw;
    }
}
void removeRecipe(const QString &libraryRoot, const QString &tier, const QString &id) {
    QLockFile mutation(libraryRoot + "/.novelty/mutation.lock"); mutation.setStaleLockTime(0);
    if (!mutation.tryLock()) fail("Library maintenance is in progress. Retry removing the recipe shortly.");
    const auto path = recipePath(libraryRoot, tier, id);
    for (const auto &recipe : loadRecipes(libraryRoot))
        if (recipe.inherits == id) fail("Recipe " + recipe.id + " inherits this preset. Change it first.");
    if (!QFileInfo(path).isFile() || QFileInfo(path).isSymbolicLink() || !QFile::remove(path))
        fail("Cannot remove recipe " + path);
}
QString resolveRunnerSelector(const QString &libraryRoot, const QString &selector, const QStringList *cachedInventory) {
    if (selector.isEmpty()) return {};
    if (QDir::isAbsolutePath(selector))
        return runnerInstallationReady(libraryRoot, selector) ? canonicalPath(selector) : QString();
    const auto owned = cachedInventory ? QStringList{} : installedRunners(libraryRoot);
    const auto &runners = cachedInventory ? *cachedInventory : owned;
    QString winner; QList<int> best;
    for (const auto &runner : runners) {
        const auto name = QFileInfo(runner).fileName();
        if (selector == "proton-experimental") {
            if (name.contains("Experimental", Qt::CaseInsensitive)) return runner;
        } else if (selector == "proton-latest") {
            static const QRegularExpression stable("^Proton[ -]([0-9]+(?:[.][0-9]+)*)", QRegularExpression::CaseInsensitiveOption);
            const auto match = stable.match(name);
            if (match.hasMatch()) {
                const auto version = versionParts(match.captured(1));
                if (!version.isEmpty() && (winner.isEmpty() || newer(version, best))) { winner = runner; best = version; }
            }
        } else if (selector == "ge-proton-latest") {
            static const QRegularExpression ge("^GE-Proton([0-9]+)-([0-9]+)$", QRegularExpression::CaseInsensitiveOption);
            const auto match = ge.match(name);
            if (match.hasMatch()) {
                const QList<int> version{match.captured(1).toInt(), match.captured(2).toInt()};
                if (winner.isEmpty() || newer(version, best)) { winner = runner; best = version; }
            }
        } else if (name == selector) return runner;
    }
    return winner;
}
QString resolveUmuSelector(const QString &libraryRoot, const QString &selector) {
    if (selector.isEmpty()) return {};
    if (QDir::isAbsolutePath(selector)) return resolveProgram(selector);
    const auto tools = libraryRoot + "/.novelty/tools";
    QString winner; QList<int> best;
    for (const auto &entry : QDir(tools).entryInfoList({"umu-*"}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        const auto name = entry.fileName();
        const auto path = resolveProgram(entry.filePath() + "/umu-run");
        if (path.isEmpty()) continue;
        if (selector == name) return path;
        if (selector == "umu-latest") {
            const auto version = versionParts(name.mid(4));
            if (!version.isEmpty() && (winner.isEmpty() || newer(version, best)))
                { winner = path; best = version; }
        }
    }
    return winner;
}
} // namespace novelty
