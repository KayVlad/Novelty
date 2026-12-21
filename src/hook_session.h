#pragma once
#include "core.h"
#include <QtCore/qelapsedtimer.h>

namespace novelty {
void claimHookRequest(const Library &, const Game &, const QString &id);
bool hookSessionInUse();
bool hookToolsAvailable(const QString &tool);
bool hookGameEligible(const Game &);
bool validHookId(const QString &);
QString hookDirectory(const QString &id);

// Owned by the detached runtime monitor so the lease survives a UI or supervisor exit.
class HookSession {
public:
    HookSession() = default;
    ~HookSession();
    void prepare(const QString &libraryRoot, const QString &gameId, const QString &gameExecutable,
                 const QString &gameRunner, const QString &session, Command &cmd,
                 const QString &managerBinary = {});
    bool poll(); // True once the positively identified game process has exited.
private:
    void report(const QString &);
    void discover();
    QString directory_, image_, companion_;
    int lease_ = -1, gameFd_ = -1, helperFd_ = -1;
    bool active_ = false, ended_ = false, signalled_ = false;
    QElapsedTimer elapsed_, sinceExit_, sinceHelper_;
};
}
