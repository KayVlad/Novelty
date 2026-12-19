#pragma once
#include "core.h"
#include <stop_token>
#include <atomic>

namespace novelty {
inline constexpr auto environmentArchiveName = ".novelty-environment.nve";
inline constexpr auto environmentPartsName = ".novelty-parts";
struct EnvironmentPart {
    QString source, reusePath, sha256;
    qint64 size;
    QByteArray checkpoints;
};
// With parts, only metadata is written. File ordinals follow the validated header.
// Source is locked by the caller throughout capture and transfer.
void writeGameEnvironment(const Library &, const Game &, const QString &archive, std::stop_token = {},
                          QList<EnvironmentPart> *parts = nullptr, std::atomic<qint64> *progress = nullptr);
// Restores an owned, resumable environment and returns the source's materialized settings.
// The caller keeps the game transfer marker until these settings have committed.
Game restoreGameEnvironment(const Library &, const Game &local, const QString &archive, const QString &sha256,
                            int stagedParts = -1);
QString gameEnvironmentRuntime(const Library &, const Game &);
}
