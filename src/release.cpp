#include "release.h"
#include "release_version.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qdir.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>

namespace novelty {
QString releaseVersion() { return QStringLiteral(NOVELTY_VERSION); }

QString managedInstallRoot() {
    if (qEnvironmentVariableIsSet("NOVELTY_TEST_APP_DATA_DIR")) return {};
    const auto bin = QCoreApplication::applicationDirPath();
    const auto root = QDir::cleanPath(bin + "/../../..");
    if (bin != root + "/releases/v" + releaseVersion() + "/bin" ||
        !QFileInfo(root + "/.novelty-managed").isFile()) return {};
    return root;
}

void holdReleaseLock() {
    const auto root = managedInstallRoot();
    if (root.isEmpty()) return;
    // Detached monitors also take this lock. It lasts until exit or exec.
    const int fd = ::open(QFile::encodeName(root + "/.use.lock").constData(),
                          O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0 || ::flock(fd, LOCK_SH) != 0 ||
        QFileInfo(root + "/current/bin/novelty").canonicalFilePath() != QCoreApplication::applicationFilePath()) {
        if (fd >= 0) ::close(fd);
        throw std::runtime_error("Novelty was updated. Start it again from the applications menu.");
    }
}
}
