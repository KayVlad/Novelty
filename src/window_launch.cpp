#include "hook_inspector.h"
#include "hook_session.h"
#include "window_internal.h"
#include "launch_recovery.h"

namespace novelty {
void Window::runExecutable(QDialog *manageDialog) {
    const auto g = selected(); if (!library_ || g.id.isEmpty() || model_->remoteGames.contains(g.id)) return;
    QDialog dialog(manageDialog); dialog.setObjectName("extraLaunchDialog"); dialog.setWindowTitle("Apply patch — " + g.name); dialog.resize(720, 490);
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
    auto note = new QLabel("Run a patch or installer with this game's saved settings. Changes made by the program persist.", &dialog);
    note->setProperty("muted", true); note->setWordWrap(true); layout->addWidget(note);
    QVBoxLayout *patchCardBody = nullptr;
    layout->addWidget(sectionCard("Patch configuration", &dialog, &patchCardBody));
    auto form = new QFormLayout;
    form->setFormAlignment(Qt::AlignTop); form->setHorizontalSpacing(16); form->setVerticalSpacing(11);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto executable = new QLineEdit(&dialog); executable->setObjectName("extraExecutable");
    auto cwd = new QLineEdit(&dialog); cwd->setObjectName("extraCwd"); cwd->setPlaceholderText("Blank = executable's folder");
    auto arguments = new QPlainTextEdit(&dialog); arguments->setObjectName("extraArguments");
    arguments->setPlaceholderText("One argument per line. Spaces within each line are preserved."); arguments->setMaximumHeight(110);
    auto locale = new QComboBox(&dialog); locale->setObjectName("extraLocale");
    locale->addItem("Game default (" + (g.locale.isEmpty() ? QString("System default") : g.locale) + ')');
    locale->addItem("System default", QString()); locale->addItem("ja_JP.UTF-8", "ja_JP.UTF-8"); locale->addItem("en_US.UTF-8", "en_US.UTF-8");
    locale->setToolTip("Applies only to this patch. Game default uses the saved game locale.");
    form->addRow("Patch", pathField(executable, &dialog, false, "Choose a patch or installer .exe"));
    form->addRow("Locale", locale);
    form->addRow("Working directory", pathField(cwd, &dialog, true, "Choose working directory"));
    form->addRow("Arguments", arguments); patchCardBody->addLayout(form);
    auto status = new QLabel(&dialog); status->setObjectName("extraLaunchStatus"); status->setTextFormat(Qt::PlainText); status->setWordWrap(true);
    status->setStyleSheet("background: #0f1e33; border: 1px solid #203550; border-radius: 6px; padding: 8px 10px; color: #b7cce3;");
    layout->addWidget(status); layout->addStretch();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto run = buttons->addButton("Apply patch", QDialogButtonBox::AcceptRole); run->setObjectName("confirmExtraLaunch"); markPrimary(run); layout->addWidget(buttons);
    auto request = [&] {
        ExtraLaunch extra{executable->text().trimmed(), cwd->text().trimmed(), arguments->toPlainText().split('\n', Qt::SkipEmptyParts)};
        if (locale->currentIndex() > 0) extra.locale = locale->currentData().toString();
        return extra;
    };
    auto validate = [&] {
        try {
            if (library_->busy(g.id)) throw std::runtime_error("This game's prefix is in use. Wait until it is free.");
            const auto command = extraLaunchCommand(*library_, library_->game(g.id), request());
            status->setText("Ready to apply patch."); status->setToolTip("Working directory: " + command.cwd + "\nPrefix: " + library_->prefix(g.id)); run->setEnabled(true);
        } catch (const std::exception &e) { status->setText(QString::fromUtf8(e.what())); status->setToolTip({}); run->setEnabled(false); }
    };
    connect(executable, &QLineEdit::textChanged, &dialog, validate); connect(cwd, &QLineEdit::textChanged, &dialog, validate);
    connect(arguments, &QPlainTextEdit::textChanged, &dialog, validate);
    connect(locale, &QComboBox::currentIndexChanged, &dialog, validate);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] { validate(); if (run->isEnabled()) dialog.accept(); });
    validate(); if (dialog.exec() != QDialog::Accepted) return;
    const auto extra = request(); manageDialog->reject(); launch(false, {}, extra);
}
bool Window::prepareLaunchRuntime(Game &g, std::function<void()> resume) {
    if (g.backend != "umu") return true;
    const auto originalRunner = g.runner;
    const auto originalSelector = g.runnerSelector;
    const auto originalUmu = g.umuResolved;
    if (!g.umuLauncher.isEmpty() && g.umuResolved.isEmpty())
        g.umuResolved = resolveUmuSelector(library_->root(), g.umuLauncher);
    QString geVersionToInstall;
    if (g.runner.isEmpty() && ((geUpdates_ && !geUpdates_->installingVersion().isEmpty()) || geInstallInProgress(library_->root()))) {
        auto selector = g.runnerSelector.isEmpty() ? library_->settings()["runner"].toString() : g.runnerSelector;
        const bool unspecified = selector.isEmpty();
        if (unspecified) selector = "ge-proton-latest";
        g.runner = resolveRunnerSelector(library_->root(), selector);
        if (g.runner.isEmpty() && unspecified) {
            for (const auto &fallback : {"proton-latest", "proton-experimental"}) {
                g.runner = resolveRunnerSelector(library_->root(), QString::fromLatin1(fallback));
                if (!g.runner.isEmpty()) break;
            }
            if (g.runner.isEmpty()) {
                const auto available = installedRunners(library_->root());
                if (!available.isEmpty()) g.runner = available.first();
            }
        }
        if (g.runner.isEmpty()) {
            message("No fully installed matching Proton is available. Choose an installed runner in Manage; Play does not wait for background updates.");
            return false;
        }
        if (isRunnerAlias(selector) && (!unspecified || g.runner == resolveRunnerSelector(library_->root(), selector))) g.runnerSelector = selector;
        g.runnerRevision = runnerVersion(g.runner);
    }
    if (!g.runner.isEmpty() && !runnerInstallationReady(library_->root(), g.runner)) {
        message("The selected Proton installation is missing or unverified: " + g.runner + ". Reconnect it or select another runner in Manage.");
        return false;
    }
    if (g.runner.isEmpty()) {
        QString chosen;
        if (!g.runnerSelector.isEmpty()) {
            chosen = resolveRunnerSelector(library_->root(), g.runnerSelector);
            if (chosen.isEmpty() && (g.runnerSelector == "ge-proton-latest" || g.runnerSelector.startsWith("GE-Proton"))) {
                geVersionToInstall = g.runnerSelector;
                if (g.runnerSelector != "ge-proton-latest")
                    chosen = library_->dataRoot() + "/runners/" + g.runnerSelector;
            } else if (chosen.isEmpty()) {
                message("The recipe's Proton selector has no installed match: " + g.runnerSelector); return false;
            }
        }
        if (!g.runnerSelector.isEmpty()) {
            g.runner = chosen;
        } else {
            const auto preferred = library_->settings()["runner"].toString();
            const auto available = installedRunners(library_->root());
            chosen = resolveRunnerSelector(library_->root(), preferred.isEmpty() ? "ge-proton-latest" : preferred);
            if (!preferred.isEmpty() && QDir::isAbsolutePath(preferred) && chosen.isEmpty()) {
                message("The default Proton path is unavailable: " + preferred + ". Reconnect it or change the default in Settings."); return false;
            }
            if (chosen.isEmpty() && !preferred.isEmpty() && !QDir::isAbsolutePath(preferred)) {
                if (preferred == "ge-proton-latest" || preferred.startsWith("GE-Proton")) geVersionToInstall = preferred;
                else { message("The default Proton selector has no installed match: " + preferred); return false; }
                chosen = preferred;
            }
            if (chosen.isEmpty() && available.size() == 1) chosen = available.first();
            else if (chosen.isEmpty() && available.size() > 1) {
                QDialog choice(this); choice.setObjectName("firstPlayRunnerDialog"); choice.setWindowTitle("Choose Proton for first Play");
                auto layout = new QVBoxLayout(&choice);
                layout->addWidget(new QLabel("Select an installed Proton version for this game. You can change it later in Manage.", &choice));
                auto runner = new QComboBox(&choice); runner->setObjectName("firstPlayRunner"); runner->addItems(available); layout->addWidget(runner);
                auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &choice); layout->addWidget(buttons);
                connect(buttons, &QDialogButtonBox::accepted, &choice, &QDialog::accept);
                connect(buttons, &QDialogButtonBox::rejected, &choice, &QDialog::reject);
                if (choice.exec() != QDialog::Accepted) { message("Play preparation was cancelled."); return false; }
                chosen = runner->currentText();
            } else if (chosen.isEmpty()) {
                message("Preparing Proton for first Play…");
                geVersionToInstall = "ge-proton-latest";
                chosen = "ge-proton-latest"; // Resolved by the first-install setup step, never by a background-update wait.
            }
            if (chosen.isEmpty()) return false;
            g.runner = chosen;
            if (isRunnerAlias(preferred)) g.runnerSelector = preferred;
            else if (preferred.isEmpty() &&
                     (geVersionToInstall == "ge-proton-latest" || chosen == resolveRunnerSelector(library_->root(), "ge-proton-latest")))
                g.runnerSelector = "ge-proton-latest";
        }
    }
    auto prepared = std::make_shared<Game>(g);
    // A ready game takes the fast path even while another game is fetching tools.
    auto job = beginFirstPlay(this, *library_, *prepared, runtimeJob_ ? nullptr : downloads_, geVersionToInstall);
    if (job) {
        if (runtimeJob_) {
            delete job;
            message("Another game is preparing its runtime. Try again when its download finishes.");
            return false;
        }
        runtimeJob_ = job;
        model_->preparingGame = g.id;
        selectGame();
        connect(job, &QDialog::finished, this, [this, job, prepared, resume, originalRunner, originalSelector, originalUmu, geVersionToInstall](int result) {
            job->deleteLater();
            runtimeJob_ = nullptr;
            model_->preparingGame.clear();
            selectGame();
            if (result != QDialog::Accepted) { message("Game preparation cancelled."); return; }
            try {
                auto current = library_->game(prepared->id);
                if ((current.runner != originalRunner && current.runner != prepared->runner) ||
                    current.runnerSelector != originalSelector || current.backend != prepared->backend ||
                    current.umuLauncher != prepared->umuLauncher || current.umuResolved != originalUmu || library_->busy(current.id)) {
                    message("Game settings changed during preparation. Start the game again to use its current settings.");
                    return;
                }
                current.runner = prepared->runner;
                current.runnerSelector = prepared->runnerSelector;
                current.runnerRevision = runnerVersion(current.runner);
                current.umuResolved = prepared->umuResolved;
                library_->save(current);
                if (!geVersionToInstall.isEmpty()) {
                    try { purgeOrphanedManagedRunners(*library_, QFileInfo(current.runner).fileName()); }
                    catch (const std::exception &) {}
                }
                refresh();
                if (pendingLaunch_.isEmpty()) resume();
                else message(current.name + (current.installPending ? " is ready. Run the installer from Manage → Setup." :
                                                                      " is ready to play."));
            } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
        });
        return false;
    }
    g = *prepared;
    if (g.runner != originalRunner || g.umuResolved != originalUmu) {
        library_->save(g);
        g = library_->game(g.id);
        refresh();
    }
    return true;
}
void Window::launch(bool prepareOnly, const QString &tool, const std::optional<ExtraLaunch> &extra, bool installing, bool debugWine) {
    const auto id = selected().id;
    if (model_->remoteGames.contains(id)) {
        if (!prepareOnly && tool.isEmpty() && !extra && !installing) installFromPeer();
        return;
    }
    launchGame(id, prepareOnly, tool, extra, installing, debugWine);
}
void Window::launchGame(const QString &id, bool prepareOnly, const QString &tool, const std::optional<ExtraLaunch> &extra, bool installing, bool debugWine, bool withHook, const QString &retryFingerprint) {
    if (!library_ || id.isEmpty() || !pendingLaunch_.isEmpty() || importing_ || id == model_->preparingGame || id == model_->peerDownload) return;
    try {
        if (!rootAvailable()) throw std::runtime_error("Games library unavailable. Reconnect it and press Rescan.");
        auto g = library_->game(id);
        if (!retryFingerprint.isEmpty()) g = checkedWorkingLaunch(*library_, g, retryFingerprint);
        if (withHook && !hookGameEligible(g)) throw std::runtime_error("Choose a locally installed Windows game.");
        if (!library_->recoveryIssue(g.id).isEmpty()) throw std::runtime_error(library_->recoveryIssue(g.id).toStdString());
        if (library_->busy(g.id)) throw std::runtime_error("This game is already running or preparing.");
        if (!installing && g.installPending) throw std::runtime_error("Finish or detect the installation before playing.");
        if (!installing && !prepareOnly && tool.isEmpty() && !extra && g.executable.isEmpty()) {
            if (!QFileInfo(g.folder).isDir()) throw std::runtime_error("Game folder unavailable. Relink it in Manage.");
            if (!chooseExecutable(g.id)) return;
            g = library_->game(g.id);
        }
        if (retryFingerprint.isEmpty() && !prepareLaunchRuntime(g, [=, this] { launchGame(id, prepareOnly, tool, extra, installing, debugWine, withHook); })) return;
        if (!installing && !prepareOnly && tool.isEmpty() && !extra) {
            QStringList differences;
            QList<TrustedPeer> peers;
            try {
                if (!loadSaveServerConfig(*library_).enabled) differences = differingPeerSaves(*library_, id);
                if (!differences.isEmpty()) peers = trustedPeers(*library_);
            }
            catch (const std::exception &) { /* Offline play remains available. */ }
            for (const auto &peer : peers) {
                if (!differences.contains(peer.fingerprint)) continue;
                QMessageBox box(QMessageBox::Question, "Check saves before playing",
                    peer.name + " has a save snapshot outside this device’s history.", QMessageBox::Cancel, this);
                box.setTextFormat(Qt::PlainText);
                auto review = box.addButton("Review saves", QMessageBox::AcceptRole);
                auto local = box.addButton("Play local", QMessageBox::ActionRole);
                box.setDefaultButton(review);
                box.exec();
                if (box.clickedButton() == local) continue;
                if (box.clickedButton() != review || !syncSavesFromPeer(id, this, peer.fingerprint)) return;
                break;
            }
        }
        QString approvedWinetricks;
        const auto pendingComponents = pendingWinetricks(*library_, g);
        if (!pendingComponents.isEmpty()) {
            const auto details = "Install these Winetricks components into this game's existing prefix?\n\n" +
                pendingComponents.join(", ") + "\n\nRunner: " + g.runner +
                "\nPrefix: " + library_->prefix(g.id) +
                "\n\nThe installation may download files or show prompts. It changes the prefix and cannot be undone by removing a recipe entry. Saves will be kept.";
            if (QMessageBox::question(this, "Prepare game components", details,
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            approvedWinetricks = winetricksApproval(*library_, g);
        }
        if (installing) extraLaunchCommand(*library_, g, {g.installer, {}, {}});
        else if (extra) extraLaunchCommand(*library_, g, *extra);
        else if (tool.isEmpty()) launchCommand(*library_, g, prepareOnly); else prefixToolCommand(*library_, g, tool);

        QProcess p; p.setProgram(launcherExecutable_);
        QStringList arguments{"--root", library_->root(), installing ? "--install" : prepareOnly ? "--prepare" : "--run", g.id};
        if (!installing && !prepareOnly && tool.isEmpty() && !extra) arguments.append("--peer-checked");
        if (!tool.isEmpty()) arguments.append({"--prefix-tool", tool});
        if (!retryFingerprint.isEmpty()) arguments.append("--retry-launch=" + retryFingerprint);
        if (debugWine) arguments.append("--debug-wine");
        if (!approvedWinetricks.isEmpty()) arguments.append("--approve-winetricks=" + approvedWinetricks);
        if (extra) {
            arguments.append("--extra-exe=" + extra->executable); arguments.append("--extra-cwd=" + extra->workingDirectory);
            for (const auto &argument : extra->arguments) arguments.append("--extra-arg=" + argument);
            if (extra->locale) arguments.append("--extra-locale=" + *extra->locale);
        }
        if (withHook) {
            hookInspector_ = new HookInspector(library_->root(), g.id, g.name, this);
            arguments.append({"--hook", hookInspector_->session()});
            hookInspector_->show();
        }
        library_->recordStatus(g.id, "Starting");
        p.setArguments(arguments);
        p.setWorkingDirectory(g.workingDirectory);
        if (!p.startDetached()) {
            throw std::runtime_error("Could not start the launch supervisor.");
        }
        hookRunning_ = withHook;
        pendingLaunch_ = g.id; pendingInstaller_ = installing; pendingPrepare_ = prepareOnly; launchStarted_ = QDateTime::currentMSecsSinceEpoch();
        launchPoll_.start();
        selectGame();
        if (debugWine) message("Launching once with Wine debug…");
        else if (installing) message("Opening installer… Choose C:\\NoveltyGames\\" + QFileInfo(g.folder).fileName() + " as the destination.");
        else if (extra) message("Starting executable…");
        else if (!tool.isEmpty()) message("Opening " + tool + "…");
        else if (prepareOnly) message("Preparing game…");
        else message("Starting game…", Notice::Starting);
    } catch (const std::exception &e) {
        if (withHook && hookInspector_ && !hookRunning_) {
            hookInspector_->finish();
            hookInspector_->deleteLater();
            hookInspector_.clear();
        }
        message(QString::fromUtf8(e.what()));
    }
}
} // namespace novelty
