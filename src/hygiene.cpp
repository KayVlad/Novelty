#include "hygiene.h"
#include "runner_manager.h"
#include <QtCore/qdatetime.h>
#include <QtCore/qdir.h>
#include <QtCore/qdiriterator.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qlocale.h>
#include <QtCore/qlockfile.h>
#include <QtCore/qset.h>
#include <QtCore/qurl.h>
#include <QtCore/quuid.h>
#include <QtSql/qsqldatabase.h>
#include <QtSql/qsqlerror.h>
#include <QtSql/qsqlquery.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <unistd.h>

namespace novelty {
namespace {

bool within(const QString &path, const QString &directory) {
    if (path.isEmpty() || directory.isEmpty()) return false;
    return path == directory || path.startsWith(directory == "/" ? directory : directory + '/');
}

QString currentBootId() {
    QFile file("/proc/sys/kernel/random/boot_id");
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto boot = QString::fromUtf8(file.readAll()).trimmed();
    return QUuid(boot).isNull() ? QString() : boot;
}

bool sessionOwnerAlive(const QString &boot, qint64 pid, const QString &startTicks, const QString &thisBoot) {
    if (thisBoot.isEmpty() || boot != thisBoot || pid <= 0) return false;
    const auto path = QByteArray("/proc/") + QByteArray::number(pid) + "/stat";
    const int fd = ::open(path.constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return !(errno == ENOENT || errno == ESRCH);
    char buffer[8192];
    const auto count = ::read(fd, buffer, sizeof(buffer));
    ::close(fd);
    if (count <= 0) return true; // Conservative when proc read fails unexpectedly.
    const auto bytes = QByteArray(buffer, count);
    const auto fields = bytes.mid(bytes.lastIndexOf(')') + 2).simplified().split(' ');
    if (fields.size() < 20 || fields[19].isEmpty()) return true;
    const bool dead = fields[0] == "Z" || fields[0] == "X";
    if (dead) return false;
    return startTicks.isEmpty() || QString::fromLatin1(fields[19]) == startTicks;
}

bool hasTableWithColumns(QSqlDatabase &db, const QString &table, const QStringList &required) {
    QSqlQuery exists(db);
    exists.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?");
    exists.addBindValue(table);
    if (!exists.exec() || !exists.next()) return false;
    exists.finish();

    QSqlQuery info(db);
    if (!info.exec("PRAGMA table_info(" + table + ")")) return false;
    QSet<QString> columns;
    while (info.next()) columns.insert(info.value(1).toString());
    for (const auto &col : required)
        if (!columns.contains(col)) return false;
    return true;
}

qint64 pathBytesNoSymLinks(const QString &path) {
    const QFileInfo rootInfo(path);
    if (!rootInfo.exists() || rootInfo.isSymLink()) return 0;
    if (rootInfo.isFile()) return rootInfo.size();
    if (!rootInfo.isDir()) return 0;
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const auto info = it.fileInfo();
        if (!info.isSymLink() && info.isFile()) total += info.size();
    }
    return total;
}

bool isDirectoryReferenced(const Library &lib, const QList<Game> &games, const QString &dirPath) {
    const auto clean = canonicalPath(dirPath);
    for (const auto &g : games) {
        QStringList refs = activeExtraPaths(lib, g);
        refs.append({g.folder, g.executable, g.workingDirectory, g.runner, g.installer});
        for (const auto &ref : refs) {
            if (ref.isEmpty()) continue;
            const auto canonRef = canonicalPath(ref);
            if (within(canonRef, clean) || within(clean, canonRef)) return true;
        }
    }
    return false;
}

bool hasPendingImports(const Library &lib) {
    const QDir imports(lib.dataRoot() + "/imports");
    if (!imports.exists()) return false;
    return !imports.entryList({"*.json"}, QDir::Files | QDir::NoSymLinks).isEmpty();
}

bool canLockDirectoryIfPresent(const QString &installDir) {
    const QString lockPath = installDir + "/launch.lock";
    if (!QFileInfo::exists(lockPath)) return true;
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) return false;
    lock.unlock();
    return true;
}

QSet<QString> protectedRemovalIds(QSqlDatabase &db) {
    QSet<QString> ids;
    if (!hasTableWithColumns(db, "removals", {"game_id"})) return ids;
    QSqlQuery q(db);
    if (!q.exec("SELECT game_id FROM removals")) return ids;
    while (q.next()) ids.insert(q.value(0).toString());
    return ids;
}

class HygieneDatabase {
public:
    HygieneDatabase(const QString &root, bool writable)
        : name_("hygiene-" + QUuid::createUuid().toString()) {
        auto url = QUrl::fromLocalFile(root + "/.novelty/library.sqlite");
        url.setQuery(writable ? "mode=rw" : "mode=ro");
        db = QSqlDatabase::addDatabase("QSQLITE", name_);
        db.setDatabaseName(QString::fromUtf8(url.toEncoded()));
        db.setConnectOptions("QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=1000");
        if (!db.open()) {
            const auto err = db.lastError().text();
            close();
            throw std::runtime_error(("Database hygiene: " + err).toStdString());
        }
        if (writable) {
            QSqlQuery q(db);
            q.exec("PRAGMA synchronous=FULL");
        }
    }
    ~HygieneDatabase() { close(); }
    QSqlDatabase db;
private:
    void close() { db.close(); db = {}; QSqlDatabase::removeDatabase(name_); }
    QString name_;
};

QStringList findStaleTempPaths(const Library &lib, qint64 minAgeSeconds, qint64 transferMinAgeSeconds) {
    QStringList stale;
    const auto data = lib.dataRoot();
    if (canonicalPath(data) != QDir::cleanPath(data)) return stale;
    const auto now = QDateTime::currentDateTimeUtc();

    if (!geInstallInProgress(lib.root())) {
        QDir dataDir(data);
        for (const auto &info : dataDir.entryInfoList({"ge-request-*.json"}, QDir::Files | QDir::NoSymLinks)) {
            if (info.isSymLink()) continue;
            if (info.lastModified().toUTC().secsTo(now) >= minAgeSeconds) stale.append(info.absoluteFilePath());
        }
    }

    QDir dataDir(data);
    for (const auto &info : dataDir.entryInfoList({"transfer-environment-*"}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        if (info.isSymLink()) continue;
        if (info.lastModified().toUTC().secsTo(now) >= transferMinAgeSeconds) stale.append(info.absoluteFilePath());
    }

    const QDir transfers(data + "/transfers");
    if (transfers.exists() && !QFileInfo(transfers.absolutePath()).isSymLink()) {
        for (const auto &info : transfers.entryInfoList({"in-*"}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
            if (info.isSymLink()) continue;
            if (info.lastModified().toUTC().secsTo(now) >= transferMinAgeSeconds) stale.append(info.absoluteFilePath());
        }
    }
    stale.sort();
    return stale;
}

void collectOrphanedDirectories(const Library &lib, const QList<Game> &games, const QSet<QString> &knownIds,
                                 const QSet<QString> &removalIds, const QString &subDir, bool checkLock,
                                 QStringList &outPaths, qint64 &outBytes) {
    const auto data = lib.dataRoot();
    if (canonicalPath(data) != QDir::cleanPath(data)) return;
    const auto parentPath = data + '/' + subDir;
    const QFileInfo parentInfo(parentPath);
    if (!parentInfo.isDir() || parentInfo.isSymLink() || canonicalPath(parentPath) != QDir::cleanPath(parentPath)) return;

    const QDir dir(parentPath);
    for (const auto &info : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name)) {
        const auto name = info.fileName();
        if (name.startsWith('.')) continue; // Never touch hidden staging dirs like .novelty-removing-*.
        if (info.isSymLink() || knownIds.contains(name) || removalIds.contains(name)) continue;
        const auto fullPath = info.absoluteFilePath();
        if (canonicalPath(fullPath) != QDir::cleanPath(fullPath)) continue;
        if (checkLock && !canLockDirectoryIfPresent(fullPath)) continue;
        if (isDirectoryReferenced(lib, games, fullPath)) continue;
        outPaths.append(fullPath);
        outBytes += pathBytesNoSymLinks(fullPath);
    }
}

void purgeOrphanedDbRows(QSqlDatabase &db, const QSet<QString> &removalIds,
                         int &purgedSessions, int &purgedFocus, int &purgedFocusDays) {
    const bool hasGames = hasTableWithColumns(db, "games", {"id"});
    const bool hasSessions = hasTableWithColumns(db, "play_sessions", {"session_id", "game_id"});
    const bool hasFocus = hasTableWithColumns(db, "play_focus", {"session_id"});
    const bool hasFocusDays = hasTableWithColumns(db, "play_focus_days", {"session_id"});
    if (!hasGames || (!hasSessions && !hasFocus && !hasFocusDays)) return;

    QStringList orphanSessionIds;
    if (hasSessions) {
        const bool hasOwnerCols = hasTableWithColumns(db, "play_sessions",
            {"session_id", "game_id", "state", "boot_id", "owner_pid", "owner_start_ticks"});
        const auto thisBoot = currentBootId();
        QSqlQuery q(db);
        const QString sqlText = hasOwnerCols
            ? QString("SELECT session_id, game_id, state, boot_id, owner_pid, owner_start_ticks "
                      "FROM play_sessions WHERE game_id NOT IN (SELECT id FROM games)")
            : QString("SELECT session_id, game_id FROM play_sessions WHERE game_id NOT IN (SELECT id FROM games)");
        if (q.exec(sqlText)) {
            while (q.next()) {
                const auto sessionId = q.value(0).toString();
                const auto gameId = q.value(1).toString();
                if (removalIds.contains(gameId)) continue;
                if (hasOwnerCols && q.value(2).toString() == "active" &&
                    sessionOwnerAlive(q.value(3).toString(), q.value(4).toLongLong(), q.value(5).toString(), thisBoot))
                    continue;
                orphanSessionIds.append(sessionId);
            }
        }
    }

    QSqlQuery tx(db);
    if (!tx.exec("BEGIN IMMEDIATE")) return;
    try {
        for (const auto &sessionId : orphanSessionIds) {
            if (hasFocus) {
                QSqlQuery d(db);
                d.prepare("DELETE FROM play_focus WHERE session_id=?");
                d.addBindValue(sessionId);
                if (d.exec()) purgedFocus += std::max(0, d.numRowsAffected());
            }
            if (hasFocusDays) {
                QSqlQuery d(db);
                d.prepare("DELETE FROM play_focus_days WHERE session_id=?");
                d.addBindValue(sessionId);
                if (d.exec()) purgedFocusDays += std::max(0, d.numRowsAffected());
            }
            QSqlQuery d(db);
            d.prepare("DELETE FROM play_sessions WHERE session_id=?");
            d.addBindValue(sessionId);
            if (d.exec()) purgedSessions += std::max(0, d.numRowsAffected());
        }
        if (hasSessions && hasFocus) {
            QSqlQuery d(db);
            if (d.exec("DELETE FROM play_focus WHERE session_id NOT IN (SELECT session_id FROM play_sessions)"))
                purgedFocus += std::max(0, d.numRowsAffected());
        }
        if (hasSessions && hasFocusDays) {
            QSqlQuery d(db);
            if (d.exec("DELETE FROM play_focus_days WHERE session_id NOT IN (SELECT session_id FROM play_sessions)"))
                purgedFocusDays += std::max(0, d.numRowsAffected());
        }
        QSqlQuery commit(db);
        if (!commit.exec("COMMIT")) throw std::runtime_error(commit.lastError().text().toStdString());
    } catch (...) {
        QSqlQuery rb(db);
        rb.exec("ROLLBACK");
        throw;
    }
}

QString formatBytes(qint64 bytes) {
    if (bytes <= 0) return {};
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

} // namespace

void purgeGamePlaytime(QSqlDatabase &db, const QString &gameId) {
    if (gameId.isEmpty() || !db.isOpen()) return;
    if (!hasTableWithColumns(db, "play_sessions", {"session_id", "game_id"})) return;

    if (hasTableWithColumns(db, "play_focus", {"session_id"})) {
        QSqlQuery q(db);
        q.prepare("DELETE FROM play_focus WHERE session_id IN (SELECT session_id FROM play_sessions WHERE game_id=?)");
        q.addBindValue(gameId);
        q.exec();
    }
    if (hasTableWithColumns(db, "play_focus_days", {"session_id"})) {
        QSqlQuery q(db);
        q.prepare("DELETE FROM play_focus_days WHERE session_id IN (SELECT session_id FROM play_sessions WHERE game_id=?)");
        q.addBindValue(gameId);
        q.exec();
    }
    QSqlQuery q(db);
    q.prepare("DELETE FROM play_sessions WHERE game_id=?");
    q.addBindValue(gameId);
    q.exec();
}

QString HygieneResult::summary() const {
    QStringList parts;
    const int dbRows = purgedSessions + purgedFocusRows + purgedFocusDayRows;
    if (dbRows > 0) parts.append(QString("%1 orphaned database %2").arg(dbRows).arg(dbRows == 1 ? "row" : "rows"));
    const int dirs = removedInstallations + removedPrefixes + removedTempPaths;
    if (dirs > 0) parts.append(QString("%1 orphaned %2").arg(dirs).arg(dirs == 1 ? "folder/file" : "folders/files"));
    if (!removedMissingGames.isEmpty())
        parts.append(QString("%1 missing-folder %2").arg(removedMissingGames.size()).arg(removedMissingGames.size() == 1 ? "game" : "games"));
    if (!removedProtonVersions.isEmpty())
        parts.append(QString("%1 unused GE-Proton %2").arg(removedProtonVersions.size()).arg(removedProtonVersions.size() == 1 ? "version" : "versions"));
    if (vacuumed) parts.append("compacted database");
    if (parts.isEmpty()) return "Library is already clean.";
    QString out = "Cleaned up " + parts.join(", ");
    if (freedBytes > 0) out += " (" + formatBytes(freedBytes) + " freed)";
    out += ".";
    return out;
}

HygieneReport inspectLibraryHygiene(const Library &library) {
    HygieneReport report;
    const auto dbPath = library.dataRoot() + "/library.sqlite";
    report.databaseBytes = QFileInfo(dbPath).size();

    const auto games = library.games();
    QSet<QString> knownIds;
    for (const auto &g : games) {
        knownIds.insert(g.id);
        if (library.busy(g.id)) report.activeOperations = true;
    }

    QSet<QString> removalIds;
    QHash<QString, int> sessionCounts;
    try {
        HygieneDatabase database(library.root(), false);
        removalIds = protectedRemovalIds(database.db);
        if (!removalIds.isEmpty() || hasPendingImports(library)) report.pendingRecovery = true;

        {
            QSqlQuery pageSize(database.db), freelist(database.db);
            qint64 ps = 0, fl = 0;
            if (pageSize.exec("PRAGMA page_size") && pageSize.next()) ps = pageSize.value(0).toLongLong();
            if (freelist.exec("PRAGMA freelist_count") && freelist.next()) fl = freelist.value(0).toLongLong();
            report.reclaimableDbBytes = ps * fl;
        }

        const bool hasSessions = hasTableWithColumns(database.db, "play_sessions", {"session_id", "game_id"});
        const bool hasFocus = hasTableWithColumns(database.db, "play_focus", {"session_id"});
        const bool hasFocusDays = hasTableWithColumns(database.db, "play_focus_days", {"session_id"});
        if (hasSessions) {
            QSqlQuery counts(database.db);
            if (counts.exec("SELECT game_id, COUNT(*) FROM play_sessions GROUP BY game_id")) {
                while (counts.next()) sessionCounts.insert(counts.value(0).toString(), counts.value(1).toInt());
            }

            const bool hasOwnerCols = hasTableWithColumns(database.db, "play_sessions",
                {"session_id", "game_id", "state", "boot_id", "owner_pid", "owner_start_ticks"});
            const auto thisBoot = currentBootId();
            QSet<QString> orphanIds;
            QSet<QString> orphanSessionSet;
            QSqlQuery q(database.db);
            const QString sqlText = hasOwnerCols
                ? QString("SELECT session_id, game_id, state, boot_id, owner_pid, owner_start_ticks "
                          "FROM play_sessions WHERE game_id NOT IN (SELECT id FROM games)")
                : QString("SELECT session_id, game_id FROM play_sessions WHERE game_id NOT IN (SELECT id FROM games)");
            if (q.exec(sqlText)) {
                while (q.next()) {
                    const auto sessionId = q.value(0).toString();
                    const auto gameId = q.value(1).toString();
                    if (removalIds.contains(gameId)) continue;
                    if (hasOwnerCols && q.value(2).toString() == "active" &&
                        sessionOwnerAlive(q.value(3).toString(), q.value(4).toLongLong(), q.value(5).toString(), thisBoot))
                        continue;
                    ++report.orphanedSessions;
                    orphanIds.insert(gameId);
                    orphanSessionSet.insert(sessionId);
                }
            }
            report.orphanedGameIds = orphanIds.values();
            report.orphanedGameIds.sort();

            if (hasFocus) {
                QSqlQuery fq(database.db);
                if (fq.exec("SELECT session_id FROM play_focus WHERE session_id NOT IN (SELECT session_id FROM play_sessions)")) {
                    while (fq.next()) ++report.orphanedFocusRows;
                }
                for (const auto &sid : orphanSessionSet) {
                    QSqlQuery cf(database.db);
                    cf.prepare("SELECT COUNT(*) FROM play_focus WHERE session_id=?");
                    cf.addBindValue(sid);
                    if (cf.exec() && cf.next()) report.orphanedFocusRows += cf.value(0).toInt();
                }
            }
            if (hasFocusDays) {
                QSqlQuery dq(database.db);
                if (dq.exec("SELECT session_id FROM play_focus_days WHERE session_id NOT IN (SELECT session_id FROM play_sessions)")) {
                    while (dq.next()) ++report.orphanedFocusDayRows;
                }
                for (const auto &sid : orphanSessionSet) {
                    QSqlQuery cd(database.db);
                    cd.prepare("SELECT COUNT(*) FROM play_focus_days WHERE session_id=?");
                    cd.addBindValue(sid);
                    if (cd.exec() && cd.next()) report.orphanedFocusDayRows += cd.value(0).toInt();
                }
            }
        }
    } catch (const std::exception &) {
        // Optional inspection of playtime tables never breaks library maintenance.
    }

    if (!report.pendingRecovery) {
        collectOrphanedDirectories(library, games, knownIds, removalIds, "installations", true,
                                   report.orphanedInstallations, report.orphanedInstallationBytes);
        collectOrphanedDirectories(library, games, knownIds, removalIds, "prefixes", false,
                                   report.orphanedPrefixes, report.orphanedPrefixBytes);
    }

    report.staleTempPaths = findStaleTempPaths(library, 60, 3600);
    for (const auto &path : report.staleTempPaths) report.staleTempBytes += pathBytesNoSymLinks(path);

    try {
        report.unusedProtonVersions = orphanedManagedRunners(library);
        for (const auto &version : report.unusedProtonVersions)
            report.unusedProtonBytes += pathBytesNoSymLinks(library.dataRoot() + "/runners/" + version);
    } catch (const std::exception &) {}

    for (const auto &g : games) {
        if (QFileInfo(g.folder).isDir()) continue;
        MissingGameEntry entry;
        entry.id = g.id;
        entry.name = g.name;
        entry.folder = g.folder;
        entry.sessions = sessionCounts.value(g.id, 0);
        entry.prefixBytes = pathBytesNoSymLinks(library.prefix(g.id));
        entry.stateBytes = pathBytesNoSymLinks(QFileInfo(library.gamePath(g.id, "launch.lock")).absolutePath());
        try {
            library.planRemoval(g.id);
        } catch (const std::exception &e) {
            entry.removalIssue = QString::fromUtf8(e.what());
        }
        report.missingGames.append(entry);
    }
    return report;
}

HygieneResult runAutomaticHygiene(const QString &libraryRoot) {
    HygieneResult result;
    try {
        Library library(libraryRoot);
        // Avoid empty maintenance lock contention on clean libraries (matches recoverRemovals/recoverSettingsChanges).
        const auto precheck = inspectLibraryHygiene(library);
        const bool hasSafeFiles = !precheck.pendingRecovery && !precheck.activeOperations &&
                                  (!precheck.orphanedInstallations.isEmpty() || !precheck.orphanedPrefixes.isEmpty() ||
                                   !findStaleTempPaths(library, 3600, 86400).isEmpty());
        if (precheck.totalOrphanedDbRows() == 0 && !hasSafeFiles) return result;

        QLockFile mutation(library.dataRoot() + "/mutation.lock");
        mutation.setStaleLockTime(0);
        if (!mutation.tryLock()) return result;

        const auto games = library.games();
        QSet<QString> knownIds;
        bool anyBusy = false;
        for (const auto &g : games) {
            knownIds.insert(g.id);
            if (library.busy(g.id)) anyBusy = true;
        }

        QSet<QString> removalIds;
        {
            HygieneDatabase database(library.root(), true);
            removalIds = protectedRemovalIds(database.db);
            purgeOrphanedDbRows(database.db, removalIds,
                                result.purgedSessions, result.purgedFocusRows, result.purgedFocusDayRows);
            if (result.purgedSessions > 0 || result.purgedFocusRows > 0 || result.purgedFocusDayRows > 0) {
                QSqlQuery opt(database.db);
                opt.exec("PRAGMA optimize");
            }
        }

        if (removalIds.isEmpty() && !hasPendingImports(library) && !anyBusy) {
            QStringList orphanInst, orphanPref;
            qint64 instBytes = 0, prefBytes = 0;
            collectOrphanedDirectories(library, games, knownIds, removalIds, "installations", true, orphanInst, instBytes);
            collectOrphanedDirectories(library, games, knownIds, removalIds, "prefixes", false, orphanPref, prefBytes);

            for (const auto &path : orphanInst) {
                const auto bytes = pathBytesNoSymLinks(path);
                if (QDir(path).removeRecursively()) { ++result.removedInstallations; result.freedBytes += bytes; }
            }
            for (const auto &path : orphanPref) {
                const auto bytes = pathBytesNoSymLinks(path);
                if (QDir(path).removeRecursively()) { ++result.removedPrefixes; result.freedBytes += bytes; }
            }
        }

        if (!anyBusy) {
            for (const auto &path : findStaleTempPaths(library, 3600, 86400)) {
                const QFileInfo info(path);
                if (info.isSymLink()) continue;
                const auto bytes = pathBytesNoSymLinks(path);
                const bool ok = info.isDir() ? QDir(path).removeRecursively() : QFile::remove(path);
                if (ok) { ++result.removedTempPaths; result.freedBytes += bytes; }
            }
        }
    } catch (const std::exception &) {
        // Automatic hygiene is strictly best-effort and never blocks scanning or startup.
    }
    return result;
}

HygieneResult runManualHygiene(const QString &libraryRoot, const HygieneOptions &options) {
    HygieneResult result;
    Library library(libraryRoot);

    // 1. Remove user-selected missing-folder games first (uses Library::remove's own durable lock & transaction).
    for (const auto &id : options.removeMissingGameIds) {
        try {
            const auto g = library.game(id);
            if (QFileInfo(g.folder).isDir()) {
                result.warnings.append("Skipped “" + g.name + "”: its folder exists again.");
                continue;
            }
            const auto bytes = pathBytesNoSymLinks(library.prefix(g.id)) +
                               pathBytesNoSymLinks(QFileInfo(library.gamePath(g.id, "launch.lock")).absolutePath());
            const auto plan = library.planRemoval(g.id);
            const auto rem = library.remove(plan);
            result.removedMissingGames.append(g.name);
            result.freedBytes += bytes;
            if (!rem.recoveryMessage.isEmpty()) result.warnings.append(g.name + ": " + rem.recoveryMessage);
        } catch (const std::exception &e) {
            result.warnings.append(QString::fromUtf8(e.what()));
        }
    }

    // 2. Purge unused managed GE-Proton versions if requested (uses its own mutation lock).
    if (options.cleanUnusedProton) {
        try {
            const auto candidates = orphanedManagedRunners(library);
            QHash<QString, qint64> sizes;
            for (const auto &v : candidates)
                sizes.insert(v, pathBytesNoSymLinks(library.dataRoot() + "/runners/" + v));
            result.removedProtonVersions = purgeOrphanedManagedRunners(library);
            for (const auto &v : result.removedProtonVersions) result.freedBytes += sizes.value(v, 0);
        } catch (const std::exception &e) {
            result.warnings.append("Proton cleanup: " + QString::fromUtf8(e.what()));
        }
    }

    // 3. DB row cleanup, orphaned internal directories, stale temp files, and SQLite VACUUM.
    QLockFile mutation(library.dataRoot() + "/mutation.lock");
    mutation.setStaleLockTime(0);
    if (!mutation.tryLock(1000)) {
        result.warnings.append("Library maintenance is active elsewhere. Retry shortly.");
        return result;
    }

    const auto games = library.games();
    QSet<QString> knownIds;
    bool anyBusy = false;
    for (const auto &g : games) {
        knownIds.insert(g.id);
        if (library.busy(g.id)) anyBusy = true;
    }

    QSet<QString> removalIds;
    {
        HygieneDatabase database(library.root(), true);
        removalIds = protectedRemovalIds(database.db);
        if (options.cleanOrphanedDb) {
            try {
                purgeOrphanedDbRows(database.db, removalIds,
                                    result.purgedSessions, result.purgedFocusRows, result.purgedFocusDayRows);
            } catch (const std::exception &e) {
                result.warnings.append("Database cleanup: " + QString::fromUtf8(e.what()));
            }
        }
        if (options.vacuumDatabase) {
            if (anyBusy) {
                result.warnings.append("Skipped database compaction while a game is running or recovering.");
            } else {
                QSqlQuery check(database.db);
                if (check.exec("PRAGMA quick_check") && check.next()) {
                    const auto status = check.value(0).toString();
                    if (status.compare("ok", Qt::CaseInsensitive) != 0) {
                        result.integrityOk = false;
                        result.warnings.append("Database integrity check reported: " + status);
                    }
                }
                check.finish();
                if (result.integrityOk) {
                    const auto dbPath = library.dataRoot() + "/library.sqlite";
                    const qint64 before = QFileInfo(dbPath).size();
                    QSqlQuery vacuum(database.db);
                    if (vacuum.exec("VACUUM")) {
                        result.vacuumed = true;
                        const qint64 after = QFileInfo(dbPath).size();
                        if (before > after) result.freedBytes += (before - after);
                        QSqlQuery opt(database.db);
                        opt.exec("PRAGMA optimize");
                    } else {
                        result.warnings.append("Database compaction failed: " + vacuum.lastError().text());
                    }
                }
            }
        }
    }

    if (options.cleanOrphanedFiles) {
        if (!removalIds.isEmpty() || hasPendingImports(library) || anyBusy) {
            result.warnings.append("Skipped orphaned folder cleanup while games or recovery tasks are active.");
        } else {
            QStringList orphanInst, orphanPref;
            qint64 instBytes = 0, prefBytes = 0;
            collectOrphanedDirectories(library, games, knownIds, removalIds, "installations", true, orphanInst, instBytes);
            collectOrphanedDirectories(library, games, knownIds, removalIds, "prefixes", false, orphanPref, prefBytes);

            for (const auto &path : orphanInst) {
                const auto bytes = pathBytesNoSymLinks(path);
                if (QDir(path).removeRecursively()) { ++result.removedInstallations; result.freedBytes += bytes; }
                else result.warnings.append("Could not remove orphaned state folder: " + path);
            }
            for (const auto &path : orphanPref) {
                const auto bytes = pathBytesNoSymLinks(path);
                if (QDir(path).removeRecursively()) { ++result.removedPrefixes; result.freedBytes += bytes; }
                else result.warnings.append("Could not remove orphaned prefix folder: " + path);
            }
            for (const auto &path : findStaleTempPaths(library, 60, 3600)) {
                const QFileInfo info(path);
                if (info.isSymLink()) continue;
                const auto bytes = pathBytesNoSymLinks(path);
                const bool ok = info.isDir() ? QDir(path).removeRecursively() : QFile::remove(path);
                if (ok) { ++result.removedTempPaths; result.freedBytes += bytes; }
                else result.warnings.append("Could not remove temporary item: " + path);
            }
        }
    }

    return result;
}

} // namespace novelty
