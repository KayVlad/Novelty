#include "window_internal.h"
#include "library_setup.h"

namespace novelty {
namespace {
struct SettingsFlagGuard {
    bool &flag;
    explicit SettingsFlagGuard(bool &value) : flag(value) { flag = true; }
    ~SettingsFlagGuard() { flag = false; }
};
}
void Window::settings() {
    if (rootPath_.isEmpty()) { firstRunSetup(); return; }
    QJsonObject initialSettings; SaveServerConfig initialServer;
    try {
        if (library_ && rootAvailable()) {
            existingSetupLibrary(rootPath_);
            initialSettings = library_->settings(); initialServer = loadSaveServerConfig(*library_);
        } else initialSettings = defaultLibrarySettings();
    } catch (const std::exception &error) { message(QString::fromUtf8(error.what())); return; }
    QDialog dialog(this); dialog.setObjectName("settingsDialog"); dialog.setWindowTitle("Settings");
    dialog.resize(780, 490); dialog.setMinimumSize(700, 420);
    dialog.setStyleSheet(R"(
        QTabWidget#settingsTabs::pane { border: 1px solid #263b55; border-radius: 6px; }
        QLabel#settingsError { color: #ffadad; }
        QLabel#settingsLibraryHint { color: #9eafc5; }
        QLabel[settingsHeading="true"] { color: #9eafc5; font-size: 13px; font-weight: bold; }
        QPushButton#settingsSave { background: #315f87; border-color: #4c80aa; color: #eef5ff; }
        QPushButton#settingsSave:hover { background: #3e729e; }
    )");
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 18, 18, 16); layout->setSpacing(12);
    auto tabs = new QTabWidget(&dialog); tabs->setObjectName("settingsTabs"); layout->addWidget(tabs, 1);
    const auto page = [&](const QString &title) {
        auto scroll = new QScrollArea(tabs); scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto content = new QWidget(scroll); auto column = new QVBoxLayout(content);
        column->setContentsMargins(16, 18, 16, 16); column->setSpacing(14);
        scroll->setWidget(content); tabs->addTab(scroll, title); return column;
    };
    const auto form = [](QVBoxLayout *column) {
        auto result = new QFormLayout; result->setFormAlignment(Qt::AlignTop);
        result->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter); result->setHorizontalSpacing(18); result->setVerticalSpacing(14);
        result->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow); column->addLayout(result); return result;
    };
    auto libraryPage = page("Library"); auto libraryForm = form(libraryPage);
    auto folderField = new QLineEdit(rootPath_, &dialog); folderField->setObjectName("settingsGamesFolder");
    auto folderRow = pathField(folderField, &dialog, true, "Choose your Games folder");
    libraryForm->addRow("Games folder", folderRow);
    auto defaultRecipe = new QComboBox(&dialog); defaultRecipe->setObjectName("defaultRecipe");
    defaultRecipe->setToolTip("Used when no matching game recipe is found."); libraryForm->addRow("Default recipe", defaultRecipe);
    auto editRecipes = new QPushButton("Edit recipes…", &dialog); editRecipes->setObjectName("editRecipes");
    libraryForm->addRow(QString(), editRecipes); editRecipes->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    editRecipes->setToolTip("Recipe edits are saved separately from Settings.");
    auto libraryHint = new QLabel(&dialog); libraryHint->setObjectName("settingsLibraryHint"); libraryHint->setWordWrap(true);
    libraryPage->addWidget(libraryHint); libraryPage->addStretch();

    auto savesPage = page("Saves && Devices");
    auto serverEnabled = new QCheckBox("Automatic save sync", &dialog); serverEnabled->setObjectName("saveServerEnabled");
    serverEnabled->setToolTip("Check the server before Play and upload changed saves after exit. Offline Play remains available.");
    savesPage->addWidget(serverEnabled);
    auto serverFields = new QWidget(&dialog); serverFields->setObjectName("saveServerFields");
    auto serverForm = new QFormLayout(serverFields); serverForm->setContentsMargins(0, 0, 0, 0);
    serverForm->setHorizontalSpacing(18); serverForm->setVerticalSpacing(14);
    auto serverUrl = new QLineEdit(&dialog); serverUrl->setObjectName("saveServerUrl"); serverUrl->setPlaceholderText("https://my-save-server.example");
    auto serverToken = new QLineEdit(&dialog); serverToken->setObjectName("saveServerToken"); serverToken->setEchoMode(QLineEdit::Password);
    serverForm->addRow("Server address", serverUrl); serverForm->addRow("Access token", serverToken); savesPage->addWidget(serverFields);
    connect(serverEnabled, &QCheckBox::toggled, serverFields, &QWidget::setVisible);
    auto devicesButton = new QPushButton("Devices && pairing…", &dialog); devicesButton->setObjectName("devicesSettings");
    savesPage->addWidget(devicesButton, 0, Qt::AlignLeft); savesPage->addStretch();

    auto compatibilityPage = page("Compatibility"); auto compatibilityForm = form(compatibilityPage);
    auto backend = backendBox(&dialog, {}, false); backend->setObjectName("settingsBackend");
    backend->setItemText(0, "Proton (umu)"); backend->setItemText(1, "Steam");
    backend->setToolTip("Recipes with an explicit backend keep their choice."); compatibilityForm->addRow("Fallback backend", backend);
    auto runner = runnerBox(&dialog, {}, {}); runner->setObjectName("settingsRunner");
    compatibilityForm->addRow("Proton version", runner);
    auto compatibilityActions = new QHBoxLayout; compatibilityActions->setSpacing(10);
    auto protonManager = new QPushButton("Proton Manager…", &dialog); protonManager->setObjectName("protonManager");
    protonManager->setToolTip("Downloads, registrations and automatic updates apply separately from Settings.");
    auto getUmu = new QPushButton("Get umu…", &dialog); getUmu->setObjectName("getUmuSettings");
    getUmu->setToolTip("Installing umu is separate from saving its launcher selection.");
    compatibilityActions->addWidget(protonManager); compatibilityActions->addWidget(getUmu); compatibilityActions->addStretch();
    compatibilityForm->addRow(QString(), compatibilityActions); compatibilityPage->addStretch();

    auto advancedPage = page("Advanced");
    auto launcherHeading = new QLabel("Launchers", &dialog); launcherHeading->setProperty("settingsHeading", true); advancedPage->addWidget(launcherHeading);
    auto advancedForm = form(advancedPage);
    auto umu = new QLineEdit(&dialog); umu->setObjectName("settingsUmu");
    auto steam = new QLineEdit(&dialog); steam->setObjectName("settingsSteam");
    advancedForm->addRow("umu launcher", pathField(umu, &dialog, false, "Select umu-run"));
    advancedForm->addRow("Steam executable", pathField(steam, &dialog, false, "Select Steam"));
    auto presetsHeading = new QLabel("Library presets", &dialog); presetsHeading->setProperty("settingsHeading", true); advancedPage->addWidget(presetsHeading);
    auto presetActions = new QHBoxLayout; presetActions->setSpacing(10);
    auto exportLibrary = new QPushButton("Export library preset…", &dialog); exportLibrary->setObjectName("exportLibraryPreset");
    exportLibrary->setToolTip("Export saved library defaults. Pending edits are not exported.");
    auto importLibrary = new QPushButton("Import library preset…", &dialog); importLibrary->setObjectName("importLibraryPreset");
    importLibrary->setToolTip("Load a preset into this form. Save Settings to keep it.");
    presetActions->addWidget(exportLibrary); presetActions->addWidget(importLibrary); presetActions->addStretch(); advancedPage->addLayout(presetActions);
    auto migrate = new QPushButton("Migrate legacy runtime…", &dialog); migrate->setObjectName("migrateLegacyRuntime");
    migrate->setToolTip("Copy and verify the legacy umu runtime inside Games, keeping the original.");
    advancedPage->addWidget(migrate, 0, Qt::AlignLeft); advancedPage->addStretch();

    auto error = new QLabel(&dialog); error->setObjectName("settingsError"); error->setTextFormat(Qt::PlainText); error->setWordWrap(true); error->hide(); layout->addWidget(error);
    const auto showError = [&](const QString &text) { error->setText(text); error->show(); };
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); buttons->setObjectName("settingsButtons");
    buttons->button(QDialogButtonBox::Save)->setObjectName("settingsSave"); layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    QString selectedRoot = rootPath_;
    std::unique_ptr<Library> selectedOwner;
    Library *selected = rootAvailable() ? library_.get() : nullptr;
    QJsonObject baseline; SaveServerConfig existingServer;
    bool managerPinChosen = false, changingRoot = false, saving = false;
    const auto runnerValue = [&] { return runner->currentText().trimmed() == "Automatic" ? QString() : runnerChoice(runner); };
    const auto chooseRunner = [&](const QString &value) {
        if (value.isEmpty()) runner->setCurrentIndex(0); else setRunnerChoice(runner, value);
    };
    connect(runner->lineEdit(), &QLineEdit::editingFinished, &dialog, [&] {
        if (runner->currentText().trimmed().isEmpty()) chooseRunner({});
    });
    const auto fields = [&] {
        return QJsonObject{{"backend", backend->currentData().toString()}, {"runner", runnerValue()}, {"umu", umu->text()},
                           {"steam", steam->text()}, {"default_recipe", defaultRecipe->currentData().toString()}};
    };
    const auto serverFieldsValue = [&] {
        return SaveServerConfig{serverEnabled->isChecked(), QUrl(serverUrl->text().trimmed()), serverToken->text().toLatin1(), existingServer.serverId};
    };
    const auto differentServer = [](const SaveServerConfig &a, const SaveServerConfig &b) {
        return a.enabled != b.enabled || a.url != b.url || a.token != b.token;
    };
    const auto dirty = [&] {
        const auto values = fields();
        for (auto it = values.begin(); it != values.end(); ++it) if (baseline[it.key()] != it.value()) return true;
        return managerPinChosen || differentServer(serverFieldsValue(), existingServer);
    };
    const auto updateActions = [&] {
        const bool active = selected && library_ && selectedRoot == library_->root() && rootAvailable();
        for (auto button : {editRecipes, devicesButton, protonManager, getUmu, migrate}) button->setEnabled(active);
        exportLibrary->setEnabled(selected != nullptr); importLibrary->setEnabled(selected != nullptr);
        migrate->setVisible(selected && !selected->managedRuntimeStorage());
        libraryHint->setText(active ? QString() : selectedRoot == rootPath_ && !selected ?
            "Reconnect your Games library or choose another folder." : "Save to open this library before managing recipes, devices or tools.");
        libraryHint->setVisible(!active);
    };
    const auto loadForm = [&](QJsonObject settings, const SaveServerConfig &server) {
        settings.remove("schema"); baseline = settings; existingServer = server;
        const QSignalBlocker blockRunner(runner), blockRecipe(defaultRecipe);
        defaultRecipe->clear();
        if (selected) {
            for (const auto &item : loadRecipes(selectedRoot)) if (item.tier == "general") defaultRecipe->addItem(item.name, item.id);
        } else { defaultRecipe->addItem("Visual Novel", "general-vn"); defaultRecipe->addItem("Game", "general-game"); }
        defaultRecipe->setCurrentIndex(defaultRecipe->findData(settings["default_recipe"].toString()));
        backend->setCurrentIndex(backend->findData(settings["backend"].toString()));
        runner->clear(); runner->addItem("Automatic", QString());
        if (selected) for (const auto &path : installedRunners(selectedRoot)) setRunnerChoice(runner, path);
        runner->addItems({"ge-proton-latest", "proton-latest", "proton-experimental"}); chooseRunner(settings["runner"].toString());
        runner->setToolTip(settings["runner"].toString());
        umu->setText(settings["umu"].toString()); steam->setText(settings["steam"].toString());
        serverEnabled->setChecked(server.enabled); serverFields->setVisible(server.enabled);
        serverUrl->setText(server.url.toString()); serverToken->setText(QString::fromLatin1(server.token));
        managerPinChosen = false; error->hide(); updateActions();
    };
    const auto commitEdits = [&] {
        const SettingsFlagGuard guard(saving);
        if (!selected && selectedRoot == rootPath_)
            throw std::runtime_error("Reconnect your Games library or choose another Games folder.");
        if (selected && !existingSetupLibrary(selectedRoot))
            throw std::runtime_error("Your Games library is unavailable. Reconnect it before saving.");
        const auto values = fields();
        if (defaultRecipe->currentIndex() < 0) { tabs->setCurrentIndex(0); throw std::runtime_error("Choose an available default recipe."); }
        // Keep authoritative JSON changes to fields the user did not edit here.
        auto desired = selected ? selected->settings() : baseline;
        for (auto it = values.begin(); it != values.end(); ++it) if (baseline[it.key()] != it.value()) desired[it.key()] = it.value();
        validateLibrarySettings(desired);
        auto configured = serverFieldsValue();
        const auto latestServer = selected ? loadSaveServerConfig(*selected) : SaveServerConfig{};
        if (!differentServer(configured, existingServer)) configured = latestServer;
        else if (differentServer(latestServer, existingServer) || latestServer.serverId != existingServer.serverId)
            throw std::runtime_error("Save server settings changed outside this window. Reopen Settings before changing them.");
        const bool serverChanged = differentServer(configured, latestServer);
        if (serverChanged && selected) for (const auto &game : selected->games())
            if (selected->busy(game.id)) throw std::runtime_error("Wait until active games close before changing save server settings.");
        if (serverChanged && configured.enabled) {
            tabs->setCurrentIndex(1);
            const auto url = configured.url; const auto token = configured.token;
            const auto identity = runSaveOperation(&dialog, "Checking save server",
                "Checking the server identity and access token…", [url, token] {
                    SaveServerClient client(url, token);
                    return client.identity();
                });
            if (configured.url == latestServer.url && !latestServer.serverId.isEmpty() && latestServer.serverId != identity)
                throw std::runtime_error("The save server identity changed. Check the server before saving.");
            configured.serverId = identity;
        }
        if (!selected) { selectedOwner = prepareSetupLibrary(selectedRoot, desired["default_recipe"].toString()); selected = selectedOwner.get(); }
        const auto before = selected->settings();
        if (desired != before) selected->setSettings(desired);
        try { if (serverChanged) saveSaveServerConfig(*selected, configured); }
        catch (...) {
            if (desired != before && selected->settings() == desired) selected->setSettings(before);
            throw;
        }
        if (managerPinChosen || desired["runner"] != before["runner"]) syncGeProvisioningPolicy(*selected, desired["runner"].toString());
        loadForm(desired, configured);
        if (serverChanged) {
            for (const auto &game : selected->games()) {
                const auto state = selected->status(game);
                if (configured.enabled && state == "Ready") {
                    try { if (!loadSaveConfig(*selected, game.id).mappings.isEmpty()) selected->recordStatus(game.id, "Sync pending", "Checking this game's saves with the server."); }
                    catch (const std::exception &) {}
                } else if (!configured.enabled && (state == "Sync pending" || state == "Save conflict"))
                    selected->recordStatus(game.id, "Ready", "Automatic server sync is off. Local save history remains available.");
            }
            if (library_ && selectedRoot == library_->root()) {
                serverRetryFailures_.clear(); serverNextRetry_.clear();
                if (configured.enabled) QTimer::singleShot(0, this, [this] { retryPendingServerSaves(); });
            }
        }
    };
    const auto selectFolder = [&]() -> bool {
        if (changingRoot || saving) return false;
        const SettingsFlagGuard guard(changingRoot);
        const auto path = setupLibraryPath(folderField->text());
        if (path == selectedRoot) return true;
        if (runtimeJob_ || umuJob_ || !model_->peerDownload.isEmpty() || geProgress_)
            throw std::runtime_error("Finish the active download before switching Games folders.");
        if (!pendingLaunch_.isEmpty()) throw std::runtime_error("Wait until this launch finishes before switching libraries.");
        if ((QFileInfo(path).exists() || QFileInfo(path).isSymLink()) && !QFileInfo(path).isDir()) throw std::runtime_error("Choose a folder for your games.");
        std::unique_ptr<Library> next; Library *target = nullptr;
        if (library_ && path == library_->root()) {
            if (!existingSetupLibrary(path)) throw std::runtime_error("Your Games library is unavailable. Reconnect it before switching back.");
            target = library_.get();
        }
        else if (existingSetupLibrary(path)) { next = std::make_unique<Library>(path); target = next.get(); }
        auto targetSettings = target ? target->settings() : defaultLibrarySettings();
        auto targetServer = target ? loadSaveServerConfig(*target) : SaveServerConfig{};
        if (dirty()) {
            QMessageBox prompt(QMessageBox::Question, "Switch Games folder", "Save changes to “" + QFileInfo(selectedRoot).fileName() + "” before switching libraries?",
                               QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, &dialog);
            prompt.setObjectName("settingsSwitchPrompt"); prompt.setTextFormat(Qt::PlainText); prompt.setDefaultButton(QMessageBox::Cancel);
            const auto answer = prompt.exec();
            if (answer == QMessageBox::Cancel) { folderField->setText(selectedRoot); return false; }
            if (answer == QMessageBox::Save) commitEdits();
        }
        // Form selection is pending until Save opens the selected library.
        selectedOwner = std::move(next); selected = target; selectedRoot = path; folderField->setText(path);
        loadForm(targetSettings, targetServer); return true;
    };
    const auto activeOperation = [&] {
        if (!selectFolder()) return false;
        if (selected && library_ && selectedRoot == library_->root() && rootAvailable()) return true;
        showError("Save the Games folder change before managing this library."); return false;
    };
    try { loadForm(initialSettings, initialServer); }
    catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
    connect(folderField, &QLineEdit::editingFinished, &dialog, [&] {
        QTimer::singleShot(0, &dialog, [&] { if (changingRoot || saving) return; try { selectFolder(); } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); } });
    });
    connect(folderRow->findChild<QPushButton *>(), &QPushButton::clicked, &dialog, [&] {
        try { selectFolder(); } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            if (!selectFolder()) return;
            commitEdits();
            if (!library_ || selectedRoot != library_->root()) openRoot(selectedRoot, false);
            else refresh();
            dialog.accept();
        } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
    });
    connect(editRecipes, &QPushButton::clicked, &dialog, [&] {
        try { if (!activeOperation()) return; } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); return; }
        const auto chosen = defaultRecipe->currentData(); recipes(); defaultRecipe->clear();
        try { for (const auto &item : loadRecipes(selectedRoot)) if (item.tier == "general") defaultRecipe->addItem(item.name, item.id); }
        catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
        defaultRecipe->setCurrentIndex(defaultRecipe->findData(chosen));
    });
    connect(devicesButton, &QPushButton::clicked, &dialog, [&] {
        try { if (activeOperation()) devices(); } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
    });
    connect(protonManager, &QPushButton::clicked, &dialog, [&] {
        try { if (!activeOperation()) return; } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); return; }
        const auto currentSelection = runnerValue();
        const auto choice = manageProton(&dialog, *library_, *geUpdates_, currentSelection);
        const QSignalBlocker blockRunner(runner);
        runner->clear(); runner->addItem("Automatic", QString());
        for (const auto &path : installedRunners(selectedRoot)) setRunnerChoice(runner, path);
        runner->addItems({"ge-proton-latest", "proton-latest", "proton-experimental"});
        if (!choice.isEmpty()) { chooseRunner(choice); managerPinChosen = true; }
        else chooseRunner(currentSelection);
    });
    connect(getUmu, &QPushButton::clicked, &dialog, [&] {
        try { if (!activeOperation()) return; } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); return; }
        if (umuJob_) { umuJob_->show(); umuJob_->raise(); return; }
        auto job = beginUmuDownload(this, selectedRoot, downloads_);
        if (!job) return;
        umuJob_ = job;
        connect(job, &QDialog::finished, &dialog, [&, job, root = selectedRoot, initial = umu->text()](int result) {
            if (result == QDialog::Accepted && selectedRoot == root && umu->text() == initial)
                umu->setText(job->property("installedPath").toString());
        });
        connect(job, &QDialog::finished, this, [this, job](int result) {
            umuJob_ = nullptr; job->deleteLater();
            message(result == QDialog::Accepted ? "umu launcher installed." : "umu installation cancelled.");
        });
        job->setWindowModality(Qt::ApplicationModal);
        job->show();
    });
    connect(exportLibrary, &QPushButton::clicked, &dialog, [&] {
        try {
            if (!selectFolder() || !selected) return;
            const auto id = askPresetId(&dialog, "Export library preset", "my-library-defaults"); if (id.isEmpty()) return;
            QStringList omissions; const auto document = libraryPresetDocument(selected->settings(), id, selectedRoot, &omissions);
            const auto path = QFileDialog::getSaveFileName(&dialog, "Export library preset", id + ".json", "JSON files (*.json)"); if (path.isEmpty()) return;
            QSaveFile file(path); const auto bytes = QJsonDocument(document).toJson(QJsonDocument::Indented);
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) throw std::runtime_error("Could not write library preset.");
            QMessageBox::information(&dialog, "Preset exported", omissions.isEmpty() ? "Library preset exported." : "Library preset exported.\n" + omissions.join('\n'));
        } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
    });
    connect(importLibrary, &QPushButton::clicked, &dialog, [&] {
        try {
            if (!selectFolder() || !selected) return;
            const auto path = QFileDialog::getOpenFileName(&dialog, "Import library preset", {}, "JSON files (*.json)"); if (path.isEmpty()) return;
            QFile file(path); if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not read library preset.");
            const auto proposed = applyLibraryPreset(selected->settings(), parseLibraryPreset(file.read(64 * 1024 + 1)), selectedRoot);
            if (QMessageBox::question(&dialog, "Load library preset?", "Load this preset into Settings? Save to keep the changes.") != QMessageBox::Yes) return;
            backend->setCurrentIndex(backend->findData(proposed["backend"].toString())); chooseRunner(proposed["runner"].toString());
            defaultRecipe->setCurrentIndex(defaultRecipe->findData(proposed["default_recipe"].toString()));
        } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
    });
        connect(migrate, &QPushButton::clicked, &dialog, [&, this] {
            try { if (!activeOperation()) return; } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); return; }
            const auto source = QFileDialog::getExistingDirectory(&dialog, "Choose the existing umu runtime folder",
                                                                   legacyUmuRuntimePath());
            if (source.isEmpty()) return;
            const auto root = library_->root();
            QDialog progress(&dialog); progress.setWindowTitle("Migrate umu runtime"); progress.resize(450, 140); progress.setModal(true);
            auto progressLayout = new QVBoxLayout(&progress);
            auto progressText = new QLabel("Copying and verifying the legacy runtime inside Games…", &progress);
            progressText->setWordWrap(true); progressLayout->addWidget(progressText);
            auto cancel = new QPushButton("Cancel", &progress); progressLayout->addWidget(cancel, 0, Qt::AlignRight);
            connect(cancel, &QPushButton::clicked, &progress, &QDialog::reject);
            std::promise<void> promise; auto result = promise.get_future();
            std::jthread worker([root, source, promise = std::move(promise)](std::stop_token stop) mutable {
                try { Library independent(root); migrateLegacyUmuRuntime(independent, source, stop); promise.set_value(); }
                catch (...) { promise.set_exception(std::current_exception()); }
            });
            QTimer poll(&progress); poll.setInterval(100);
            bool finished = false, succeeded = false; QString issue;
            connect(&poll, &QTimer::timeout, &progress, [&] {
                if (result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
                finished = true; poll.stop();
                try { result.get(); succeeded = true; }
                catch (const std::exception &e) { issue = QString::fromUtf8(e.what()); }
                progress.accept();
            });
            poll.start(); progress.exec();
            if (!finished) {
                poll.stop(); worker.request_stop();
                progressText->setText("Stopping migration and removing the incomplete Games-local copy…");
                cancel->setEnabled(false); progress.show();
                QEventLoop cleanup;
                QTimer cleanupPoll(&cleanup); cleanupPoll.setInterval(100);
                connect(&cleanupPoll, &QTimer::timeout, &cleanup, [&] {
                    if (result.wait_for(std::chrono::seconds(0)) == std::future_status::ready) cleanup.quit();
                });
                cleanupPoll.start(); cleanup.exec(); progress.hide();
                finished = true;
                try { result.get(); succeeded = true; }
                catch (const std::exception &e) { issue = QString::fromUtf8(e.what()); }
            }
            worker.join();
            if (succeeded) { migrate->hide(); message("Legacy umu runtime verified inside Games. The original remains available to other libraries."); }
            else if (finished) QMessageBox::warning(&dialog, "Runtime migration", issue);
        });
    dialog.exec();
}
void Window::recipes() {
    if (!library_) return;
    QDialog dialog(this); dialog.setObjectName("recipesDialog"); dialog.setWindowTitle("Recipes"); dialog.resize(800, 600);
    auto layout = new QVBoxLayout(&dialog);
    auto note = new QLabel("Game recipes match first; Settings chooses the fallback from General. All conditions must pass; any needs one match when present. Paths are relative to the game folder.", &dialog);
    note->setWordWrap(true); layout->addWidget(note);
    auto row = new QHBoxLayout; layout->addLayout(row, 1);
    auto list = new QListWidget(&dialog); list->setObjectName("recipeList"); list->setMinimumWidth(220); row->addWidget(list, 1);
    auto right = new QVBoxLayout; row->addLayout(right, 3);
    auto tier = new QComboBox(&dialog); tier->setObjectName("recipeTier");
    tier->addItem("General", "general"); tier->addItem("Games", "games"); right->addWidget(tier);
    auto editor = new QPlainTextEdit(&dialog); editor->setObjectName("recipeJson"); right->addWidget(editor, 1);
    auto error = new QLabel(&dialog); error->setTextFormat(Qt::PlainText); error->setWordWrap(true); right->addWidget(error);
    auto actions = new QHBoxLayout; right->addLayout(actions);
    auto add = new QPushButton("New", &dialog); add->setObjectName("newRecipe"); actions->addWidget(add);
    auto importButton = new QPushButton("Import…", &dialog); importButton->setObjectName("importRecipe"); actions->addWidget(importButton);
    auto save = new QPushButton("Save", &dialog); save->setObjectName("saveRecipe"); actions->addWidget(save);
    auto remove = new QPushButton("Delete", &dialog); remove->setObjectName("deleteRecipe"); actions->addWidget(remove);
    auto close = new QPushButton("Close", &dialog); actions->addWidget(close);
    QString currentId, currentTier;
    const auto root = library_->root();
    const auto reload = [&] {
        list->clear();
        for (const auto &folder : {"general", "games"}) {
            const auto directory = recipeRoot(root) + '/' + folder;
            for (const auto &file : QDir(directory).entryList({"*.json"}, QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                const auto id = file.left(file.size() - 5), path = directory + '/' + file;
                QString label = id;
                QFile source(path);
                if (source.open(QIODevice::ReadOnly)) try { label = parseRecipe(source.read(256 * 1024 + 1), path, folder).name; }
                    catch (const std::exception &) { label += " (invalid)"; }
                auto item = new QListWidgetItem(QString("%1 / %2").arg(folder, label), list);
                item->setData(Qt::UserRole, QString(folder) + '/' + id);
            }
        }
    };
    connect(list, &QListWidget::currentItemChanged, &dialog, [&](QListWidgetItem *item) {
        if (!item) return;
        const auto key = item->data(Qt::UserRole).toString();
        currentTier = key.section('/', 0, 0); currentId = key.section('/', 1, 1);
        tier->setCurrentIndex(tier->findData(currentTier)); tier->setEnabled(false);
        QFile source(recipePath(root, currentTier, currentId));
        if (source.open(QIODevice::ReadOnly)) editor->setPlainText(QString::fromUtf8(source.readAll()));
        error->clear(); remove->setEnabled(true);
    });
    connect(add, &QPushButton::clicked, &dialog, [&] {
        list->clearSelection(); currentId.clear(); currentTier.clear(); tier->setEnabled(true);
        const auto id = "new-recipe-" + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        const auto selectedTier = tier->currentData().toString();
        const QJsonObject match = selectedTier == "general" ? QJsonObject{} :
            QJsonObject{{"all", QJsonArray{QJsonObject{{"file", "MyGame.exe"}}}}};
        const QJsonObject settings = selectedTier == "general" ? QJsonObject{} :
            QJsonObject{{"executable", "MyGame.exe"}};
        editor->setPlainText(QString::fromUtf8(QJsonDocument(QJsonObject{{"schema", 1}, {"id", id},
            {"name", "New recipe"}, {"inherits", "general-game"}, {"category", "game"}, {"match", match}, {"settings", settings}}).toJson(QJsonDocument::Indented)));
        remove->setEnabled(false); error->clear();
    });
    connect(importButton, &QPushButton::clicked, &dialog, [&] {
        try {
            const auto path = QFileDialog::getOpenFileName(&dialog, "Import recipe", {}, "JSON files (*.json)");
            if (path.isEmpty()) return;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not read recipe.");
            const auto bytes = file.read(256 * 1024 + 1);
            const auto selectedTier = tier->currentData().toString();
            const auto parsed = parseRecipe(bytes, path, selectedTier);
            if (QFileInfo::exists(recipePath(root, selectedTier, parsed.id)) &&
                QMessageBox::question(&dialog, "Replace recipe?", "Replace the existing " + parsed.id + " recipe?") != QMessageBox::Yes) return;
            saveRecipe(root, selectedTier, bytes); reload();
            error->setText("Imported. Existing games retain their saved settings.");
        } catch (const std::exception &e) { error->setText(QString::fromUtf8(e.what())); }
    });
    connect(save, &QPushButton::clicked, &dialog, [&] {
        try {
            const auto selectedTier = tier->currentData().toString();
            const auto bytes = editor->toPlainText().toUtf8();
            const auto parsed = parseRecipe(bytes, {}, selectedTier);
            if (!currentId.isEmpty() && (currentId != parsed.id || currentTier != selectedTier))
                throw std::runtime_error("To change a recipe ID or folder, create a new recipe and delete the old one.");
            saveRecipe(root, selectedTier, bytes);
            currentId = parsed.id; currentTier = selectedTier; reload();
            for (int i = 0; i < list->count(); ++i) if (list->item(i)->data(Qt::UserRole) == currentTier + '/' + currentId)
                { list->setCurrentRow(i); break; }
            error->setText("Saved. Existing games keep their applied settings until you choose this recipe in Manage.");
        } catch (const std::exception &e) { error->setText(QString::fromUtf8(e.what())); }
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (currentId.isEmpty()) return;
        if (currentTier == "general" && library_->settings()["default_recipe"].toString() == currentId) {
            error->setText("Choose another default recipe in Settings before deleting this one."); return;
        }
        if (QMessageBox::question(&dialog, "Delete recipe?", "Delete this recipe file? Existing game settings will be kept.") != QMessageBox::Yes) return;
        try { removeRecipe(root, currentTier, currentId); currentId.clear(); currentTier.clear(); editor->clear(); reload(); remove->setEnabled(false); error->clear(); }
        catch (const std::exception &e) { error->setText(QString::fromUtf8(e.what())); }
    });
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    reload(); remove->setEnabled(false); dialog.exec();
}
} // namespace novelty
