#pragma once
#include "core.h"
#include <QtCore/qfile.h>

namespace novelty {
QString runtimeRecoveryIssue(const Library &, const QString &id);
bool canForceCloseGame(const Library &, const QString &id);
void forceCloseGame(const Library &, const QString &id);
// Headless supervisor only: adopts/waits for descendants, never runs on the UI thread.
int executeTracked(const Library &, const QString &id, const Command &, QFile &log, bool trackPlaytime = false,
                   const QString &hookSession = {}, bool *forced = nullptr);
int runMonitorFromSpec(const QString &specPath);
}
