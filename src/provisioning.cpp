#include "provisioning.h"
#include "download_progress.h"
#include "app_settings.h"
#include <QtCore/qpointer.h>
#include <QtCore/qlockfile.h>
#include <fcntl.h>
#include <cstdio>
#include <vector>
#include "game_environment_bundle.h"
#include "recipes.h"
#include "runner_manager.h"
#include "core.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qdir.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qfile.h>
#include <QtCore/quuid.h>
#include <QtCore/qregularexpression.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qtimer.h>
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qplaintextedit.h>
#include <QtGui/qtextdocument.h>
#include <memory>
#include <stdexcept>
#ifdef __linux__
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#endif

namespace novelty {
namespace {
class InstallerDialog : public QDialog {
public:
    explicit InstallerDialog(QWidget *parent) : QDialog(parent), process(this) {}
    ~InstallerDialog() override {
        QObject::disconnect(&process, nullptr, this, nullptr);
        if (process.state() != QProcess::NotRunning) { process.kill(); process.waitForFinished(); }
        if (!requestConfig.isEmpty()) QFile::remove(requestConfig);
        delete progress.data();
    }
    void background(QVBoxLayout *footer, const QString &title, const QString &phase) {
        if (!footer) return;
        if (!progress) {
            progress = new DownloadProgress(footer, title, "Details");
            connect(progress->button, &QPushButton::clicked, this, [this] { show(); raise(); });
        }
        progress->updateProgress(phase);
        hide();
        setWindowModality(Qt::NonModal);
    }
    void attention() {
        if (progress) progress->updateProgress("Needs attention");
    }
    QPointer<DownloadProgress> progress;
    QString requestConfig, variant;
    QByteArray output, errors;
    std::unique_ptr<QTemporaryDir> probe;
    QProcess process;
    bool cancelled = false;
    void reject() override {
        if (process.state() != QProcess::NotRunning) {
            if (cancelled) return;
            cancelled = true; process.terminate();
            QTimer::singleShot(2000, this, [this] { if (process.state() != QProcess::NotRunning) process.kill(); });
        }
        else QDialog::reject();
    }
};
QString installerHelper(const QString &name, const QString &overridePath) {
    if (!overridePath.isEmpty()) return overridePath;
    for (const auto &directory : {"/../share/novelty/", "/../scripts/"}) {
        const auto candidate = QCoreApplication::applicationDirPath() + directory + name;
        if (QFileInfo(candidate).isFile()) return canonicalPath(candidate);
    }
    throw std::runtime_error("The bundled installer helper is missing. Reinstall Novelty or select an existing tool path.");
}
QString installerPython() {
    const auto bundled = QCoreApplication::applicationDirPath() + "/../python/bin/python3";
    const auto portable = resolveProgram(bundled);
    return portable.isEmpty() ? resolveProgram("python3") : portable;
}
}
void configureLunaHookManager(QProcess &process, const QString &action) {
    const auto python = installerPython();
    if (python.isEmpty()) throw std::runtime_error("Python 3 is required to manage LunaHook.");
    process.setProcessEnvironment(externalToolEnvironment());
    process.setProgram(python);
    process.setArguments({installerHelper("install-lunahook.py", {}), appDataDirectory(), action});
#ifdef __linux__
    const auto owner = getpid();
    process.setChildProcessModifier([owner] {
        // A terminated GUI or CLI must not leave an installer publishing in the background.
        if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != owner) _exit(1);
    });
#endif
}
QDialog *beginUmuDownload(QWidget *parent, const QString &libraryRoot, QVBoxLayout *footer, const QString &helper, bool startImmediately) {
    try {
        const auto root = canonicalPath(libraryRoot);
        if (libraryRoot.isEmpty() || !QFileInfo(root).isDir()) throw std::runtime_error("Choose an existing Games folder first.");
        const auto expected = managedUmuPath(root);
        if (canonicalPath(root + "/.novelty/tools") != root + "/.novelty/tools")
            throw std::runtime_error("Managed tools must not be linked to another location.");
        auto dialog = new InstallerDialog(parent); dialog->setObjectName("umuInstallerDialog"); dialog->setWindowTitle("Get umu"); dialog->resize(580, 310);
        auto layout = new QVBoxLayout(dialog);
        auto description = new QLabel(startImmediately ?
            "Prepare the pinned umu launcher for this library. Novelty will use it for the current game after installation.\n\nThe first game setup may also need to download the Steam Linux Runtime." :
            "Install the pinned umu launcher for this library. Existing versions are kept. Save Settings afterward to select it.\n\nThe first game setup may also need to download the Steam Linux Runtime.", dialog);
        description->setWordWrap(true); layout->addWidget(description);
        auto destination = new QLabel(expected, dialog); destination->setWordWrap(true); destination->setTextFormat(Qt::PlainText); layout->addWidget(destination);
        auto status = new QLabel("The download and installed launcher are checked against pinned SHA-256 checksums.", dialog);
        status->setObjectName("umuInstallStatus"); status->setWordWrap(true); status->setTextFormat(Qt::PlainText); layout->addWidget(status, 1);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
        auto install = buttons->addButton("Install / use umu", QDialogButtonBox::ActionRole); install->setObjectName("installUmuButton"); layout->addWidget(buttons);

        auto drain = [=] {
            dialog->output = (dialog->output + dialog->process.readAllStandardOutput()).right(64 * 1024);
            dialog->errors = (dialog->errors + dialog->process.readAllStandardError()).right(64 * 1024);
        };
        QObject::connect(&dialog->process, &QProcess::readyReadStandardOutput, dialog, drain);
        QObject::connect(&dialog->process, &QProcess::readyReadStandardError, dialog, drain);
        QObject::connect(&dialog->process, &QProcess::errorOccurred, dialog, [=](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            if (dialog->cancelled) { dialog->done(QDialog::Rejected); return; }
            dialog->attention(); install->setEnabled(true); status->setText("Could not start the umu installer: " + dialog->process.errorString());
        });
        QObject::connect(&dialog->process, &QProcess::finished, dialog, [=](int code, QProcess::ExitStatus exit) {
            drain();
            if (dialog->cancelled) { dialog->done(QDialog::Rejected); return; }
            install->setEnabled(true);
            if (code == 0 && exit == QProcess::NormalExit && QString::fromUtf8(dialog->output).trimmed() == expected &&
                canonicalPath(expected) == expected && !resolveProgram(expected).isEmpty()) {
                dialog->setProperty("installedPath", expected); dialog->accept();
            } else { dialog->attention(); status->setText(dialog->errors.isEmpty() ? "Installation did not complete. Retry or choose an existing umu executable." : QString::fromUtf8(dialog->errors)); }
        });
        QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        QObject::connect(install, &QPushButton::clicked, dialog, [=] {
            try {
                const auto script = installerHelper("install-umu.py", helper), python = installerPython();
                if (python.isEmpty()) throw std::runtime_error("umu installation requires Python 3.");
                dialog->output.clear(); dialog->errors.clear(); dialog->cancelled = false; install->setEnabled(false);
                status->setText("Downloading, checking and installing umu…");
                dialog->process.setProcessEnvironment(externalToolEnvironment());
                dialog->background(footer, "umu launcher", "Downloading and verifying");
                dialog->process.start(python, {script, root});
            } catch (const std::exception &e) { status->setText(QString::fromUtf8(e.what())); }
        });
        if (startImmediately) QTimer::singleShot(0, install, &QPushButton::click);
        return dialog;
    } catch (const std::exception &e) {
        QMessageBox::warning(parent, "Cannot get umu", QString::fromUtf8(e.what())); return nullptr;
    }
}
namespace {
void publishRuntime(Library &library, const QString &probe, const QString &variant, const QString &previous) {
    const auto target = library.dataRoot() + "/runtime/umu/" + variant;
    const auto staged = probe + "/umu/" + variant;
    QLockFile mutation(library.dataRoot() + "/mutation.lock");
    mutation.setStaleLockTime(0);
    if (!mutation.tryLock()) throw std::runtime_error("Library maintenance is in progress.");
    for (const auto &path : {target, staged}) {
        if (canonicalPath(path) != path || !QFileInfo(path).isDir() ||
            !QFileInfo(path + "/.installed.ok").isFile() || QFileInfo(path + "/.installed.ok").isSymLink() ||
            !QFileInfo(path + "/_v2-entry-point").isFile() || steamRuntimeVersion(path).isEmpty())
            throw std::runtime_error("Runtime verification failed. The installed runtime is unchanged.");
    }
    if (steamRuntimeVersion(target) != previous || !QFileInfo(staged + "/_v2-entry-point").isExecutable() ||
        QFileInfo(staged + "/_v2-entry-point").isSymLink())
        throw std::runtime_error("The installed runtime changed or the new entry point is not executable.");
    std::vector<std::unique_ptr<QLockFile>> locks;
    for (const auto &game : library.games()) {
        auto lock = std::make_unique<QLockFile>(library.gamePath(game.id, "launch.lock"));
        lock->setStaleLockTime(0);
        if (!QDir().mkpath(QFileInfo(lock->fileName()).absolutePath()) || !lock->tryLock() ||
            !library.recoveryIssue(game.id).isEmpty())
            throw std::runtime_error("Close active games and finish any pending recovery before refreshing.");
        locks.push_back(std::move(lock));
    }
    // Never leave an interval with no usable runtime. The old copy becomes part of the disposable probe.
    if (::renameat2(AT_FDCWD, QFile::encodeName(staged).constData(), AT_FDCWD,
                    QFile::encodeName(target).constData(), RENAME_EXCHANGE) != 0)
        throw std::runtime_error("Cannot exchange the runtime directories on this drive. The installed runtime is unchanged.");
}
class FirstPlayDialog : public InstallerDialog {
public:
    using InstallerDialog::InstallerDialog;
    enum class Step { Ge, Umu, Runtime };
    QList<Step> steps;
    Step current = Step::Ge;
    qsizetype next = 0;
    bool checkedRuntime = false;
    QElapsedTimer timer;
};
}
static QDialog *beginPreparation(QWidget *parent, Library &library, Game &game, QVBoxLayout *footer, const QString &geVersion,
                                 const QString &geHelper, const QString &umuHelper, bool refresh) {
    if (game.backend != "umu") return nullptr;
    if (!geVersion.isEmpty() && (geVersion.contains('/') || geVersion.contains('\\') || geVersion == "." || geVersion == "..")) {
        throw std::runtime_error("The pinned GE-Proton version is invalid.");
    }
    const auto data = library.dataRoot();
    const bool latestGe = geVersion == "ge-proton-latest";
    const auto installedGe = geVersion.isEmpty() ? QString() : resolveRunnerSelector(library.root(), geVersion);
    if (!installedGe.isEmpty()) { game.runner = installedGe; game.runnerRevision = runnerVersion(installedGe); }
    const auto gePath = geVersion.isEmpty() || latestGe ? QString() : data + "/runners/" + geVersion;
    const bool needGe = !geVersion.isEmpty() && installedGe.isEmpty();
    const auto selectedUmu = game.umuLauncher.isEmpty() ? library.settings()["umu"].toString() :
                             game.umuResolved;
    const bool needUmu = game.umuLauncher.isEmpty() ?
        selectedUmu == "umu-run" && resolveProgram(selectedUmu).isEmpty() &&
        resolveProgram(data + "/tools/umu-run").isEmpty() &&
        resolveProgram(managedUmuPath(library.root())).isEmpty() : resolveProgram(selectedUmu).isEmpty();
    const auto transferredRuntime = gameEnvironmentRuntime(library, game);
    const bool managedRuntime = library.managedRuntimeStorage() || QFileInfo(transferredRuntime + "/umu").isDir();
    const auto runtimeVariant = [managedRuntime, &game, &library] { return managedRuntime ? requiredSteamRuntime(game.runner, library.root()) : QString(); };
    const auto runtimeRoot = QFileInfo(transferredRuntime + "/umu").isDir() ? transferredRuntime : data + "/runtime";
    const auto runtimePath = [runtimeRoot](const QString &variant) { return runtimeRoot + "/umu/" + variant; };
    const auto runtimeReady = [runtimePath](const QString &variant) {
        const auto path = runtimePath(variant);
        return QFileInfo(path + "/.installed.ok").isFile() && QFileInfo(path + "/_v2-entry-point").isFile();
    };
    QStringList guarded{data};
    if (needGe) guarded.append(data + "/runners");
    if (needUmu) guarded.append(data + "/tools");
    if (managedRuntime && !runtimeVariant().isEmpty())
        guarded.append({runtimeRoot, runtimeRoot + "/umu", runtimePath(runtimeVariant()), data + "/cache"});
    for (const auto &path : guarded)
        if (QFileInfo(path).isSymbolicLink() || canonicalPath(path) != path)
            throw std::runtime_error("Managed tool/runtime paths must stay inside Games.");
    QString previous;
    if (refresh) {
        if (needUmu || !library.managedRuntimeStorage() || runtimeRoot != data + "/runtime" ||
            runtimeVariant().isEmpty() || !runtimeReady(runtimeVariant()) ||
            (previous = steamRuntimeVersion(runtimePath(runtimeVariant()))).isEmpty())
            throw std::runtime_error("Refresh requires a library-managed Steam Linux Runtime and an installed umu launcher.");
        for (const auto &other : library.games()) if (library.busy(other.id))
            throw std::runtime_error("Close active games and finish recovery before refreshing the runtime.");
    } else if (!needGe && !needUmu && (runtimeVariant().isEmpty() || runtimeReady(runtimeVariant()))) return nullptr;

    const bool needsConsent = needGe && !readJson(data + "/ge-proton.json").value("auto_download").toBool(true);
    auto dialog = new FirstPlayDialog(parent); dialog->setObjectName("firstPlayPreparationDialog");
    dialog->setWindowTitle(refresh ? "Refresh Steam Linux Runtime" : "Prepare game for Play"); dialog->resize(620, 410);
    auto layout = new QVBoxLayout(dialog);
    auto intro = new QLabel(refresh ?
        "Downloading a fresh runtime into temporary storage. The current version stays in place until verification succeeds." :
        "Novelty is preparing this game's missing components. Completed downloads stay in Games and are reused on later Plays.", dialog);
    intro->setWordWrap(true); layout->addWidget(intro);
    auto phase = new QLabel(dialog); phase->setObjectName("firstPlayPreparationStatus");
    phase->setTextFormat(Qt::PlainText); phase->setWordWrap(true); layout->addWidget(phase);
    auto activity = new QLabel("Working…", dialog); layout->addWidget(activity);
    auto elapsed = new QLabel("Elapsed: 0 s", dialog); layout->addWidget(elapsed);
    auto details = new QPlainTextEdit(dialog); details->setObjectName("firstPlayPreparationDetails");
    details->setReadOnly(true); details->document()->setMaximumBlockCount(160); layout->addWidget(details, 1);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
    auto start = buttons->addButton("Start setup", QDialogButtonBox::ActionRole);
    start->setObjectName("firstPlayPreparationStart"); layout->addWidget(buttons);
    using Step = FirstPlayDialog::Step;
    if (needGe) dialog->steps.append(Step::Ge);
    if (needUmu) dialog->steps.append(Step::Umu);
    auto clock = new QTimer(dialog); clock->setInterval(1000);
    QObject::connect(clock, &QTimer::timeout, dialog, [=] {
        const auto seconds = dialog->timer.elapsed() / 1000;
        elapsed->setText(QString("Elapsed: %1 s").arg(seconds));
        activity->setText(QString("Working%1").arg(QString(seconds % 4, '.')));
    });
    auto drain = [dialog, details] {
        const auto newOutput = dialog->process.readAllStandardOutput();
        const auto newErrors = dialog->process.readAllStandardError();
        if (dialog->progress) dialog->progress->readInstallerOutput(newErrors);
        dialog->output = (dialog->output + newOutput).right(64 * 1024);
        dialog->errors = (dialog->errors + newErrors).right(64 * 1024);
        const auto chunk = (newOutput + newErrors).right(16 * 1024);
        if (!chunk.isEmpty()) {
            const auto lines = QString::fromUtf8(chunk).remove('\r').split('\n', Qt::SkipEmptyParts);
            for (const auto &line : lines) details->appendPlainText(line.left(500));
        }
    };
    QObject::connect(&dialog->process, &QProcess::readyReadStandardOutput, dialog, drain);
    QObject::connect(&dialog->process, &QProcess::readyReadStandardError, dialog, drain);
    const auto advance = [=] {
        if (dialog->next == dialog->steps.size() && !dialog->checkedRuntime) {
            dialog->checkedRuntime = true;
            dialog->variant = runtimeVariant();
            if (!dialog->variant.isEmpty()) {
                for (const auto &path : {runtimeRoot, runtimeRoot + "/umu", runtimePath(dialog->variant), data + "/cache"})
                    if (QFileInfo(path).isSymbolicLink() || canonicalPath(path) != path) {
                        phase->setText("Managed runtime/cache paths must stay inside Games.");
                        dialog->attention();
                        if (!dialog->progress) dialog->show();
                        start->setEnabled(false); return;
                    }
                if (refresh || !runtimeReady(dialog->variant)) dialog->steps.append(Step::Runtime);
            }
        }
        if (dialog->next == dialog->steps.size()) { dialog->accept(); return; }
        dialog->current = dialog->steps[dialog->next];
        const auto label = dialog->current == Step::Ge ? "GE-Proton " + geVersion :
                           dialog->current == Step::Umu ? "umu launcher" : "Steam Linux Runtime " + dialog->variant;
        phase->setText("Preparing " + label + "…");
        activity->setText("Ready"); start->setText("Start setup"); start->setEnabled(true);
        QTimer::singleShot(0, start, &QPushButton::click);
    };
    QObject::connect(&dialog->process, &QProcess::errorOccurred, dialog, [=](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        QFile::remove(dialog->requestConfig); dialog->requestConfig.clear();
        clock->stop(); dialog->attention(); activity->setText("Stopped"); start->setText("Retry"); start->setEnabled(true);
        phase->setText("Could not start preparation: " + dialog->process.errorString());
    });
    QObject::connect(&dialog->process, &QProcess::finished, dialog, [=, &library, &game](int code, QProcess::ExitStatus exit) {
        drain(); clock->stop(); QFile::remove(dialog->requestConfig); dialog->requestConfig.clear();
        if (dialog->cancelled) { dialog->done(QDialog::Rejected); return; }
        bool complete = code == 0 && exit == QProcess::NormalExit;
        try {
            if (dialog->current == Step::Ge) {
                const auto installed = QString::fromUtf8(dialog->output).trimmed();
                complete = complete && (latestGe ?
                    installed.startsWith(data + "/runners/GE-Proton") : installed == gePath) &&
                    runnerInstallationReady(library.root(), installed);
                if (complete) game.runner = installed;
            } else if (dialog->current == Step::Umu) {
                const auto installed = QString::fromUtf8(dialog->output).trimmed();
                complete = complete && !resolveProgram(installed).isEmpty() &&
                    (game.umuLauncher.isEmpty() ? installed == managedUmuPath(library.root()) :
                     installed == resolveUmuSelector(library.root(), game.umuLauncher));
                if (complete && !game.umuLauncher.isEmpty()) game.umuResolved = installed;
                if (complete && game.umuLauncher.isEmpty()) {
                    auto settings = library.settings();
                    if (settings["umu"] == selectedUmu) { settings["umu"] = installed; library.setSettings(settings); }
                }
            } else if (refresh) {
                if (complete) publishRuntime(library, dialog->probe->path(), dialog->variant, previous);
            } else complete = runtimeReady(dialog->variant); // umu may complete the runtime before a disposable prefix fails.
        } catch (const std::exception &error) {
            details->appendPlainText(QString::fromUtf8(error.what())); complete = false;
        }
        if (complete) {
            details->appendPlainText("Completed."); ++dialog->next;
            QTimer::singleShot(0, dialog, advance);
        } else {
            dialog->attention(); activity->setText("Stopped"); start->setText("Retry"); start->setEnabled(true);
            phase->setText("Preparation did not complete. Review the details and Retry, or Cancel to try again later.");
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(start, &QPushButton::clicked, dialog, [=, &library, &game] {
        if (dialog->process.state() != QProcess::NotRunning) return;
        try {
            dialog->output.clear(); dialog->errors.clear(); dialog->cancelled = false;
            QString program; QStringList arguments;
            auto environment = externalToolEnvironment();
            if (dialog->current == Step::Ge) {
                environment.insert("NOVELTY_DOWNLOAD_PROGRESS", "1");
                const auto saved = readJson(data + "/ge-proton.json");
                QJsonObject config{{"schema", 1}, {"version", geVersion}, {"architecture", "x86_64"}, {"auto_download", true}};
                if (saved["version"] == geVersion && saved.contains("sha512")) config["sha512"] = saved["sha512"];
                dialog->requestConfig = data + "/ge-request-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json";
                writeJson(dialog->requestConfig, config);
                program = installerPython(); arguments = {installerHelper("install-ge.py", geHelper), library.root(), "--config", dialog->requestConfig};
            } else if (dialog->current == Step::Umu) {
                program = installerPython(); arguments = {installerHelper("install-umu.py", umuHelper), library.root()};
                if (!game.umuLauncher.isEmpty()) arguments.append({"--version", game.umuLauncher});
            } else {
                dialog->probe = std::make_unique<QTemporaryDir>(data + "/runtime-probe-XXXXXX");
                if (!dialog->probe->isValid()) throw std::runtime_error("Cannot create temporary runtime setup data inside Games.");
                auto command = launchCommand(library, game, true);
                program = command.program; arguments = command.arguments; environment = command.environment;
                environment.insert("WINEPREFIX", dialog->probe->path() + "/prefix");
                if (refresh) {
                    environment.insert("UMU_FOLDERS_PATH", dialog->probe->path());
                    environment.insert("UMU_RUNTIME_UPDATE", "1");
                    environment.insert("GAMEID", "umu-default");
                    environment.insert("STORE", "none");
                }
                environment.insert("UMU_NO_PROTON", "0");
                environment.remove("UMU_ZENITY"); // Nonempty "0" disables both umu 1.4.4 download paths.
                environment.insert("UMU_LOG", "1");
            }
            if (program.isEmpty()) throw std::runtime_error("Required launcher or Python 3 was not found.");
            dialog->process.setProcessEnvironment(environment); dialog->process.setWorkingDirectory(data);
            dialog->process.setProgram(program); dialog->process.setArguments(arguments);
            phase->setText(dialog->current == Step::Ge ? "Downloading and verifying GE-Proton " + geVersion + "…" :
                           dialog->current == Step::Umu ? "Downloading and verifying umu…" : "Preparing Steam Linux Runtime " + dialog->variant + "…");
            activity->setText("Working…"); start->setEnabled(false);
            dialog->background(footer, game.name, phase->text());
            dialog->timer.start(); elapsed->setText("Elapsed: 0 s"); clock->start(); dialog->process.start();
        } catch (const std::exception &error) {
            QFile::remove(dialog->requestConfig); dialog->requestConfig.clear();
            dialog->attention();
            if (!dialog->progress) dialog->show();
            phase->setText(QString::fromUtf8(error.what())); start->setText("Retry"); start->setEnabled(true);
        }
    });
    if (needsConsent) {
        dialog->current = Step::Ge;
        activity->setText("Ready");
        phase->setText("Automatic GE downloads are disabled for this library. Start setup to allow this installation.");
        if (footer) dialog->show();
    } else QTimer::singleShot(0, dialog, advance);
    return dialog;
}
QDialog *beginFirstPlay(QWidget *parent, Library &library, Game &game, QVBoxLayout *footer, const QString &geVersion,
                        const QString &geHelper, const QString &umuHelper) {
    return beginPreparation(parent, library, game, footer, geVersion, geHelper, umuHelper, false);
}
QDialog *beginRuntimeRefresh(QWidget *parent, Library &library, Game &game) {
    if (game.backend != "umu") throw std::runtime_error("Only Windows games use the managed Steam Linux Runtime.");
    game.runner = launchRunner(library, game);
    return beginPreparation(parent, library, game, nullptr, {}, {}, {}, true);
}
}
