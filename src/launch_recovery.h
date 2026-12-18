#pragma once
#include "core.h"

namespace novelty {
struct WorkingLaunch {
    Game game;
    QString fingerprint;
};
QString launchUmu(const Library &, const Game &);
QJsonObject launchSettings(const Library &, const Game &);
QString launchFingerprint(const QJsonObject &settings);
void rememberWorkingLaunch(const Library &, const QJsonObject &settings);
QString lastWorkingRunner(const Library &, const Game &);
std::optional<WorkingLaunch> lastWorkingLaunch(const Library &, const Game &);
Game checkedWorkingLaunch(const Library &, const Game &, const QString &fingerprint);
QString missingComponent(const QString &log, const QString &executable);
}
