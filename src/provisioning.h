#pragma once
#include "compatibility.h"
class QWidget;
class QDialog;
class QVBoxLayout;
class QProcess;
namespace novelty {
class Library;
struct Game;
void configureLunaHookManager(QProcess &process, const QString &action);
// The caller owns the dialog. A successful installation returns its installedPath property.
QDialog *beginUmuDownload(QWidget *parent, const QString &libraryRoot, QVBoxLayout *footer, const QString &helper = {}, bool startImmediately = false);
// Refreshes an installed, library-owned runtime in a disposable prefix. Caller owns the dialog.
QDialog *beginRuntimeRefresh(QWidget *parent, Library &library, Game &game);
// A null result means the runtime is ready. Keep library and game alive until the returned job finishes.
QDialog *beginFirstPlay(QWidget *parent, Library &library, Game &game, QVBoxLayout *footer, const QString &geVersion = {},
                        const QString &geHelper = {}, const QString &umuHelper = {});
}
