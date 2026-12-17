#pragma once
#include <QtCore/qstring.h>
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
QString requiredSteamRuntime(const QString &runner, const QString &libraryRoot);
// A null result means the runtime is ready. Keep library and game alive until the returned job finishes.
QDialog *beginFirstPlay(QWidget *parent, Library &library, Game &game, QVBoxLayout *footer, const QString &geVersion = {},
                        const QString &geHelper = {}, const QString &umuHelper = {});
}
