#include "library_setup.h"
#include "app_settings.h"
#include "filesystem_checks.h"
#include "recipes.h"
#include <QtCore/qdir.h>
#include <QtCore/qtemporaryfile.h>
#include <QtCore/quuid.h>
#include <QtSql/qsqldatabase.h>
#include <QtSql/qsqlquery.h>
#include <unistd.h>

namespace novelty {
namespace {
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }
void requireFile(const QString &path) {
    const QFileInfo info(path);
    if (info.isSymLink() || !info.isFile() || !info.isReadable())
        fail("This folder contains an incomplete Novelty library. Its contents have been kept. Choose another folder or repair the existing library.");
}
void writableDirectory(const QString &path) {
    if (::access(QFile::encodeName(path).constData(), R_OK | W_OK | X_OK) != 0)
        fail("This folder is not accessible and writable. Choose another folder or check its permissions.");
    QTemporaryFile probe(path + "/.novelty-write-check-XXXXXX");
    if (!probe.open() || probe.write("Novelty") != 7 || !probe.flush())
        fail("Cannot write to this folder. Choose another folder or check its permissions.");
}
void validateDatabase(const QString &path) {
    const auto connection = QUuid::createUuid().toString();
    QString issue;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(path); db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1000");
        if (!db.open()) issue = "Cannot read this Novelty library. Check its database and permissions.";
        else {
            QSqlQuery query(db);
            if (!query.exec("PRAGMA user_version") || !query.next() || query.value(0).toInt() < 1)
                issue = "This Novelty library database is incomplete or invalid. Its contents have been kept.";
            else if (query.value(0).toInt() > 2)
                issue = "This library needs a newer version of Novelty.";
            else if (!query.exec("SELECT id,folder,config FROM games LIMIT 0") ||
                     !query.exec("SELECT value FROM settings WHERE key='profile_id'") || !query.next() ||
                     QUuid(query.value(0).toString()).isNull() ||
                     !query.exec("PRAGMA quick_check(1)") || !query.next() || query.value(0).toString() != "ok")
                issue = "This Novelty library database is incomplete or invalid. Its contents have been kept.";
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    if (!issue.isEmpty()) fail(issue);
}
}
QString setupLibraryPath(const QString &input) {
    auto path = input.trimmed();
    if (path == "~") path = QDir::homePath();
    else if (path.startsWith("~/")) path = QDir::homePath() + path.mid(1);
    if (path.isEmpty() || path.contains(QChar::Null) || !QDir::isAbsolutePath(path))
        fail("Choose an absolute path for your Games folder.");
    return canonicalPath(path);
}
bool existingSetupLibrary(const QString &root) {
    const auto data = root + "/.novelty";
    if (!checkedExists(data)) return false;
    if (QFileInfo(data).isSymLink() || !QFileInfo(data).isDir())
        fail("This folder contains invalid Novelty data. Its contents have been kept. Choose another folder.");
    requireFile(data + "/library.sqlite"); requireFile(data + "/settings.json");
    requireFile(data + "/recipes/catalog-v2");
    for (const auto &name : {"recipes", "recipes/general", "recipes/games"}) {
        const QFileInfo directory(data + '/' + name);
        if (directory.isSymLink() || !directory.isDir())
            fail("This folder contains an incomplete recipe catalog. Its contents have been kept.");
    }
    validateDatabase(data + "/library.sqlite");
    const auto settings = loadLibrarySettings(root);
    bool foundDefault = false;
    // Read without seeding or migrating the catalog during inspection.
    for (const auto &recipe : loadRecipes(root, false))
        if (recipe.tier == "general" && recipe.id == settings["default_recipe"].toString()) foundDefault = true;
    if (!foundDefault) fail("This library's default recipe is missing. Restore it before opening this folder.");
    return true;
}
std::unique_ptr<Library> prepareSetupLibrary(const QString &input, const QString &defaultRecipe) {
    const auto root = setupLibraryPath(input);
    if ((QFileInfo(root).exists() || QFileInfo(root).isSymLink()) && !QFileInfo(root).isDir())
        fail("Choose a folder for your games.");
    const bool existing = existingSetupLibrary(root);
    if (!existing && defaultRecipe != "general-vn" && defaultRecipe != "general-game")
        fail("Choose Visual Novel or Game as the default recipe.");
    if (!QDir().mkpath(root) || !QFileInfo(root).isDir())
        fail("Cannot create the Games folder. Check the path and its permissions.");
    writableDirectory(root);
    if (existing) writableDirectory(root + "/.novelty");
    // Claim a new metadata directory atomically. Another initializer must never
    // turn this new-library choice into an overwrite of its library settings.
    else if (!QDir(root).mkdir(".novelty"))
        fail("Novelty data appeared in this folder during setup. Retry to open it without changing its settings.");
    auto library = std::make_unique<Library>(root);
    if (!existing) {
        auto settings = library->settings(); settings["default_recipe"] = defaultRecipe;
        library->setSettings(settings); // Must precede openRoot's first discovery/import.
    }
    return library;
}
}
