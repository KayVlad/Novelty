#pragma once
#include "core.h"

namespace novelty {
QString launchRunner(const Library &, const Game &);
QString requiredSteamRuntime(const QString &runner, const QString &libraryRoot);
QString steamRuntimeVersion(const QString &directory);
QJsonObject compatibilityDiagnostics(const Library &, const Game &);
}
