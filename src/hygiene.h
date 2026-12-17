#pragma once

#include "core.h"
#include <QtCore/qstringlist.h>

namespace novelty {

struct MissingGameEntry {
    QString id;
    QString name;
    QString folder;
    int sessions = 0;
    qint64 prefixBytes = 0;
    qint64 stateBytes = 0;
    QString removalIssue;
};

struct HygieneReport {
    int orphanedSessions = 0;
    int orphanedFocusRows = 0;
    int orphanedFocusDayRows = 0;
    QStringList orphanedGameIds;
    QStringList orphanedInstallations;
    qint64 orphanedInstallationBytes = 0;
    QStringList orphanedPrefixes;
    qint64 orphanedPrefixBytes = 0;
    QStringList staleTempPaths;
    qint64 staleTempBytes = 0;
    QStringList unusedProtonVersions;
    qint64 unusedProtonBytes = 0;
    QList<MissingGameEntry> missingGames;
    qint64 databaseBytes = 0;
    qint64 reclaimableDbBytes = 0;
    bool pendingRecovery = false;
    bool activeOperations = false;

    int totalOrphanedDbRows() const {
        return orphanedSessions + orphanedFocusRows + orphanedFocusDayRows;
    }
    int totalOrphanedPaths() const {
        return orphanedInstallations.size() + orphanedPrefixes.size() + staleTempPaths.size();
    }
    qint64 totalOrphanedBytes() const {
        return orphanedInstallationBytes + orphanedPrefixBytes + staleTempBytes;
    }
    bool hasSafeTrash() const {
        return totalOrphanedDbRows() > 0 || totalOrphanedPaths() > 0;
    }
};

struct HygieneOptions {
    bool cleanOrphanedDb = true;
    bool cleanOrphanedFiles = true;
    bool cleanUnusedProton = false;
    bool vacuumDatabase = true;
    QStringList removeMissingGameIds;
};

struct HygieneResult {
    int purgedSessions = 0;
    int purgedFocusRows = 0;
    int purgedFocusDayRows = 0;
    int removedInstallations = 0;
    int removedPrefixes = 0;
    int removedTempPaths = 0;
    QStringList removedProtonVersions;
    QStringList removedMissingGames;
    qint64 freedBytes = 0;
    bool vacuumed = false;
    bool integrityOk = true;
    QStringList warnings;

    bool changed() const {
        return purgedSessions > 0 || purgedFocusRows > 0 || purgedFocusDayRows > 0 ||
               removedInstallations > 0 || removedPrefixes > 0 || removedTempPaths > 0 ||
               !removedProtonVersions.isEmpty() || !removedMissingGames.isEmpty() || vacuumed;
    }
    QString summary() const;
};

// Safely deletes playtime rows belonging to a single game ID inside an open DB connection.
// Never throws on missing or incompatible optional playtime tables.
void purgeGamePlaytime(QSqlDatabase &db, const QString &gameId);

// Inspects library.sqlite and .novelty/ for orphaned records, directories, stale temp files,
// unused managed GE-Proton builds, and registered games whose folders are missing on disk.
HygieneReport inspectLibraryHygiene(const Library &library);

// Conservative automatic hygiene safe to run on Rescan/startup or post-removal.
// Only removes unambiguously orphaned DB rows, orphaned internal dirs (when idle and recovery-free),
// and stale temporary files. Never removes registered games or missing-folder entries.
HygieneResult runAutomaticHygiene(const QString &libraryRoot);

// User-initiated maintenance running selected cleanups, optional missing-folder game removals,
// optional unused GE-Proton purge, and SQLite integrity check + VACUUM.
HygieneResult runManualHygiene(const QString &libraryRoot, const HygieneOptions &options);

} // namespace novelty
