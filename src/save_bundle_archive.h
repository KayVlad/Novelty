#pragma once

#include <QtCore/qstring.h>

namespace novelty {

namespace save_limits {
inline constexpr qint64 payload = 512LL * 1024 * 1024;
inline constexpr quint32 manifest = 1024 * 1024;
inline constexpr qint64 archive = payload + manifest + 12; // NVSB header

// A root manifest has its own allowance. A game file named manifest.json
// inside items/ is ordinary payload.
struct CopyBudget {
    qint64 remainingPayload = payload;
    qint64 remainingManifest = manifest;

    bool consume(qint64 bytes, bool rootManifest) {
        auto &remaining = rootManifest ? remainingManifest : remainingPayload;
        if (bytes < 0 || bytes > remaining) return false;
        remaining -= bytes;
        return true;
    }
};
} // namespace save_limits

// Versioned, bounded stream of one verified schema-2 portable save bundle.
// The destination directory for extraction must not already exist.
void writePortableSaveArchive(const QString &bundleDirectory, const QString &archivePath);
void extractPortableSaveArchive(const QString &archivePath, const QString &destinationDirectory);

} // namespace novelty
