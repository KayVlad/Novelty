#pragma once
#include "core.h"
#include <stop_token>

namespace novelty {
inline constexpr auto environmentArchiveName = ".novelty-environment.nve";
// Source is locked by the caller throughout capture and transfer.
void writeGameEnvironment(const Library &, const Game &, const QString &archive, std::stop_token = {});
// Restores an owned, resumable environment and returns the source's materialized settings.
// The caller keeps the game transfer marker until these settings have committed.
Game restoreGameEnvironment(const Library &, const Game &local, const QString &archive, const QString &sha256);
QString gameEnvironmentRuntime(const Library &, const Game &);
}
