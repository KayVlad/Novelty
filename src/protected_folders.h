#pragma once

#include "core.h"
#include <QtCore/qdir.h>
#include <QtCore/qstandardpaths.h>

namespace novelty {
// Reject a protected location and its ancestors. Dedicated game subfolders remain valid.
inline bool containsProtectedFolder(const QString &folder) {
    if (folder.isEmpty() || folder == "/") return true;
    QStringList protectedFolders{QDir::homePath(), "/tmp", "/var", "/usr", "/etc", "/opt", "/home", "/run", "/media", "/mnt"};
    for (auto location : {QStandardPaths::DesktopLocation, QStandardPaths::DocumentsLocation, QStandardPaths::DownloadLocation,
                          QStandardPaths::PicturesLocation, QStandardPaths::MusicLocation, QStandardPaths::MoviesLocation,
                          QStandardPaths::GenericConfigLocation, QStandardPaths::GenericDataLocation, QStandardPaths::GenericCacheLocation})
        protectedFolders.append(QStandardPaths::standardLocations(location));
    for (const auto &path : protectedFolders) {
        if (path.isEmpty()) continue;
        const auto root = canonicalPath(path);
        if (root == folder || root.startsWith(folder + '/')) return true;
    }
    return false;
}
} // namespace novelty
