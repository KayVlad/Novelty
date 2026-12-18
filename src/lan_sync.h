#pragma once

#include "core.h"
#include <QtCore/qstringlist.h>

namespace novelty {

// A short, read-only probe. No capture, name matching or download.
QStringList differingPeerSaves(Library &, const QString &gameId, int timeoutMs = 450);
struct PeerRefreshResult {
    int peersChecked = 0;
    int snapshotsImported = 0;
    QString latestSnapshotId; // Set when a single selected peer advertises a complete state.
    QString latestSnapshotCreated; // ISO-8601 UTC timestamp of latestSnapshotId when available.
    QString latestRelation; // "current", "available", "ahead", "behind", or "conflict".
    QStringList issues;
};

// Checks only trusted peers with a remembered endpoint and an explicit or shared
// profile-game link. Offline peers leave the local applied save untouched.
PeerRefreshResult refreshLinkedPeerSaves(Library &, const QString &gameId,
                                         int connectTimeoutMs = 5000,
                                         const QString &selectedFingerprint = {}, bool exactOnly = false);

} // namespace novelty
