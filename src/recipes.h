#pragma once

#include "core.h"
#include <QtCore/qjsonobject.h>

namespace novelty {

struct Recipe {
    QString id, name, tier, path;
    QString category;
    QJsonObject settings, metadata, evidence;
    QByteArray revision;
    QString parent;
    // Only the generic VN preset supplies Windows-only presentation defaults.
    bool windowsLocale = false, windowsTimeZone = false;
};

QString recipeRoot(const QString &libraryRoot);
void ensureRecipeCatalog(const QString &libraryRoot);
QList<Recipe> loadRecipes(const QString &libraryRoot, bool initializeCatalog = true);
Recipe parseRecipe(const QByteArray &json, const QString &path, const QString &tier);
Recipe defaultRecipe(const QString &libraryRoot, const QString &defaultId);
QString recipePath(const QString &libraryRoot, const QString &tier, const QString &id);
void saveRecipe(const QString &libraryRoot, const QString &tier, const QByteArray &json);
void removeRecipe(const QString &libraryRoot, const QString &tier, const QString &id);
void applyRecipeToGame(Game &, const Recipe &, const QString &libraryRoot = {});
void replayRecipeOverrides(const QString &libraryRoot, Game &updated, const QJsonObject &overrides);
QJsonObject recipeSettingsSnapshot(const Game &);
QJsonObject portableGameSettings(const Game &, QStringList *omissions = nullptr);
QJsonObject gameRecipeDocument(const Game &, const QString &id, const QString &libraryRoot,
                               QStringList *omissions = nullptr);
QJsonObject libraryPresetDocument(const QJsonObject &, const QString &id, const QString &libraryRoot,
                                  QStringList *omissions = nullptr);
QJsonObject parseLibraryPreset(const QByteArray &);
QJsonObject applyLibraryPreset(const QJsonObject &current, const QJsonObject &document,
                               const QString &libraryRoot);
Candidate inspectWithRecipe(const QString &folder, const Recipe &, bool preferWindows = false);
void applyImportRecipe(Game &, const Recipe &, const Candidate &, const QString &libraryRoot);
QStringList recipeExecutables(const Recipe &, const QString &gameFolder, const QStringList &found, bool preferWindows = false);
QString resolveRunnerSelector(const QString &libraryRoot, const QString &selector, const QStringList *cachedInventory = nullptr);
QString resolveUmuSelector(const QString &libraryRoot, const QString &selector);

} // namespace novelty
