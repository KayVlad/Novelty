#include "release.h"
#include "hook_session.h"
#include "hygiene.h"
#include "window_internal.h"
#include "library_setup.h"
#include "library_picker.h"
#include <QtCore/qlocale.h>
#include <QtGui/qfontdatabase.h>

namespace novelty {
namespace {
struct SettingsFlagGuard {
    bool &flag;
    explicit SettingsFlagGuard(bool &value) : flag(value) { flag = true; }
    ~SettingsFlagGuard() { flag = false; }
};
QString formatDiskSize(qint64 bytes) {
    if (bytes <= 0) return "0 B";
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}
bool openLibraryHygieneDialog(QWidget *parent, Library &library) {
    QDialog dialog(parent);
    dialog.setObjectName("libraryHygieneDialog");
    dialog.setWindowTitle("Library maintenance & cleanup");
    dialog.resize(680, 560);
    dialog.setMinimumSize(560, 440);
    dialog.setStyleSheet(R"(
        QLabel#hygieneSummary { background: #10243b; border: 1px solid #26486d; border-left: 3px solid #62a4dc; border-radius: 6px; padding: 9px 12px; color: #c9def3; font-size: 12.5px; }
        QLabel#hygieneStatus { background: #0c1829; border: 1px solid #213652; border-radius: 6px; padding: 8px 11px; color: #b7cce3; font-size: 12.5px; }
    )");
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);

    auto *scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *scrollContent = new QWidget(scroll);
    auto *body = new QVBoxLayout(scrollContent);
    body->setContentsMargins(0, 0, 2, 0);
    body->setSpacing(12);

    auto *summary = new QLabel(scrollContent);
    summary->setObjectName("hygieneSummary");
    summary->setTextFormat(Qt::PlainText);
    summary->setWordWrap(true);
    body->addWidget(summary);

    QVBoxLayout *safeCardBody = nullptr;
    body->addWidget(sectionCard("Database & internal storage", scrollContent, &safeCardBody));
    auto *cleanDb = new QCheckBox(scrollContent); cleanDb->setObjectName("hygieneCleanDb");
    auto *cleanFiles = new QCheckBox(scrollContent); cleanFiles->setObjectName("hygieneCleanFiles");
    auto *cleanProton = new QCheckBox(scrollContent); cleanProton->setObjectName("hygieneCleanProton");
    auto *vacuumDb = new QCheckBox(scrollContent); vacuumDb->setObjectName("hygieneVacuumDb");
    safeCardBody->addWidget(cleanDb);
    safeCardBody->addWidget(cleanFiles);
    safeCardBody->addWidget(cleanProton);
    safeCardBody->addWidget(vacuumDb);

    QVBoxLayout *missingCardBody = nullptr;
    body->addWidget(sectionCard("Missing game folders", scrollContent, &missingCardBody), 1);
    auto *missingNote = new QLabel(
        "Games whose folder no longer exists on disk are kept in case a drive is disconnected or a folder was renamed. "
        "Check any game you deleted externally to remove its library entry, playtime history, prefix, and local saves.", scrollContent);
    missingNote->setProperty("muted", true);
    missingNote->setWordWrap(true);
    missingNote->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    missingCardBody->addWidget(missingNote);

    auto *missingList = new QListWidget(scrollContent);
    missingList->setObjectName("hygieneMissingList");
    missingList->setMinimumHeight(88);
    missingCardBody->addWidget(missingList, 1);

    auto *missingEmpty = new QLabel("All registered game folders are present on disk.", scrollContent);
    missingEmpty->setObjectName("hygieneMissingEmpty");
    missingEmpty->setProperty("muted", true);
    missingCardBody->addWidget(missingEmpty);

    scroll->setWidget(scrollContent);
    layout->addWidget(scroll, 1);

    auto *status = new QLabel(&dialog);
    status->setObjectName("hygieneStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->hide();
    layout->addWidget(status);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto *rescanBtn = new QPushButton("Re-check", &dialog); rescanBtn->setObjectName("hygieneRefresh");
    auto *runBtn = new QPushButton("Clean up selected", &dialog); runBtn->setObjectName("hygieneRun"); markPrimary(runBtn);
    auto *closeBtn = new QPushButton("Close", &dialog); closeBtn->setObjectName("hygieneClose");
    actions->addWidget(rescanBtn);
    actions->addStretch();
    actions->addWidget(runBtn);
    actions->addWidget(closeBtn);
    layout->addLayout(actions);

    bool anyChanged = false;
    HygieneReport current;

    auto updateRunEnabled = [&] {
        bool missingSelected = false;
        for (int i = 0; i < missingList->count(); ++i)
            if (missingList->item(i)->checkState() == Qt::Checked) { missingSelected = true; break; }
        const bool anything =
            (cleanDb->isEnabled() && cleanDb->isChecked()) ||
            (cleanFiles->isEnabled() && cleanFiles->isChecked()) ||
            (cleanProton->isEnabled() && cleanProton->isChecked()) ||
            (vacuumDb->isEnabled() && vacuumDb->isChecked()) ||
            missingSelected;
        runBtn->setEnabled(anything);
    };

    auto reload = [&] {
        current = inspectLibraryHygiene(library);
        QString summaryText = QString("Library database: %1").arg(formatDiskSize(current.databaseBytes));
        if (current.reclaimableDbBytes > 0)
            summaryText += QString(" (%1 reclaimable)").arg(formatDiskSize(current.reclaimableDbBytes));
        if (current.hasSafeTrash())
            summaryText += QString(" · %1 orphaned DB %2, %3 leftover %4.")
                .arg(current.totalOrphanedDbRows()).arg(current.totalOrphanedDbRows() == 1 ? "row" : "rows")
                .arg(current.totalOrphanedPaths()).arg(current.totalOrphanedPaths() == 1 ? "folder/file" : "folders/files");
        else
            summaryText += " · No orphaned database rows or leftover internal folders detected.";
        if (current.pendingRecovery)
            summaryText += "\nPending recovery tasks exist — use Rescan first before cleaning orphaned folders.";
        if (current.activeOperations)
            summaryText += "\nA game is currently active — folder cleanup and database compaction are paused.";
        summary->setText(summaryText);

        const int dbRows = current.totalOrphanedDbRows();
        cleanDb->setText(dbRows > 0
            ? QString("Orphaned playtime records — %1 %2 across %3 removed %4")
                .arg(dbRows).arg(dbRows == 1 ? "row" : "rows")
                .arg(std::max<int>(1, current.orphanedGameIds.size()))
                .arg(current.orphanedGameIds.size() == 1 ? "ID" : "IDs")
            : "Orphaned playtime records — none found");
        cleanDb->setEnabled(dbRows > 0);
        cleanDb->setChecked(dbRows > 0);

        const int fileCount = current.totalOrphanedPaths();
        const bool filesSafe = !current.pendingRecovery && !current.activeOperations;
        cleanFiles->setText(fileCount > 0
            ? QString("Orphaned internal folders && temp files — %1 %2 (%3)")
                .arg(fileCount).arg(fileCount == 1 ? "item" : "items")
                .arg(formatDiskSize(current.totalOrphanedBytes()))
            : "Orphaned internal folders && temp files — none found");
        cleanFiles->setEnabled(fileCount > 0 && filesSafe);
        cleanFiles->setChecked(fileCount > 0 && filesSafe && current.orphanedInstallations.isEmpty() && current.orphanedPrefixes.isEmpty());
        cleanFiles->setToolTip((current.orphanedInstallations + current.orphanedPrefixes + current.staleTempPaths).join('\n'));

        const int protonCount = current.unusedProtonVersions.size();
        cleanProton->setText(protonCount > 0
            ? QString("Unused managed GE-Proton — %1 (%2)")
                .arg(current.unusedProtonVersions.join(", "), formatDiskSize(current.unusedProtonBytes))
            : "Unused managed GE-Proton — none found");
        cleanProton->setEnabled(protonCount > 0 && !current.activeOperations);
        cleanProton->setChecked(protonCount > 0 && !current.activeOperations);

        vacuumDb->setText(current.reclaimableDbBytes > 0
            ? QString("Verify integrity && compact database (VACUUM, ~%1 reclaimable)").arg(formatDiskSize(current.reclaimableDbBytes))
            : "Verify integrity && compact database (VACUUM)");
        vacuumDb->setEnabled(!current.activeOperations);
        vacuumDb->setChecked(!current.activeOperations);

        missingList->clear();
        for (const auto &entry : current.missingGames) {
            const qint64 localBytes = entry.prefixBytes + entry.stateBytes;
            QString detail = entry.name + "  —  ";
            QStringList bits;
            if (entry.sessions > 0) bits.append(QString("%1 %2").arg(entry.sessions).arg(entry.sessions == 1 ? "session" : "sessions"));
            if (localBytes > 0) bits.append(formatDiskSize(localBytes) + " local data");
            if (bits.isEmpty()) bits.append("entry only");
            detail += bits.join(" · ");
            if (!entry.removalIssue.isEmpty()) detail += " (blocked)";
            auto *item = new QListWidgetItem(detail, missingList);
            item->setData(Qt::UserRole, entry.id);
            item->setData(Qt::UserRole + 1, entry.name);
            item->setToolTip(entry.removalIssue.isEmpty() ? ("Missing folder:\n" + entry.folder) : entry.removalIssue);
            if (entry.removalIssue.isEmpty()) {
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState(Qt::Unchecked);
            } else {
                item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
            }
        }
        missingList->setVisible(!current.missingGames.isEmpty());
        missingEmpty->setVisible(current.missingGames.isEmpty());
        updateRunEnabled();
    };

    for (auto *box : {cleanDb, cleanFiles, cleanProton, vacuumDb})
        QObject::connect(box, &QCheckBox::toggled, &dialog, updateRunEnabled);
    QObject::connect(missingList, &QListWidget::itemChanged, &dialog, updateRunEnabled);
    QObject::connect(rescanBtn, &QPushButton::clicked, &dialog, [&] { status->hide(); reload(); });
    QObject::connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(runBtn, &QPushButton::clicked, &dialog, [&] {
        HygieneOptions opts;
        opts.cleanOrphanedDb = cleanDb->isEnabled() && cleanDb->isChecked();
        opts.cleanOrphanedFiles = cleanFiles->isEnabled() && cleanFiles->isChecked();
        opts.cleanUnusedProton = cleanProton->isEnabled() && cleanProton->isChecked();
        opts.vacuumDatabase = vacuumDb->isEnabled() && vacuumDb->isChecked();
        QStringList missingNames;
        for (int i = 0; i < missingList->count(); ++i) {
            auto *item = missingList->item(i);
            if (item->checkState() == Qt::Checked) {
                opts.removeMissingGameIds.append(item->data(Qt::UserRole).toString());
                missingNames.append(item->data(Qt::UserRole + 1).toString());
            }
        }
        if (!opts.removeMissingGameIds.isEmpty()) {
            QMessageBox confirm(&dialog);
            confirm.setObjectName("hygieneConfirmMissing");
            confirm.setWindowTitle("Remove missing-folder games?");
            confirm.setIcon(QMessageBox::Warning);
            confirm.setTextFormat(Qt::PlainText);
            confirm.setText(QString("Permanently remove %1 missing-folder %2?")
                .arg(missingNames.size()).arg(missingNames.size() == 1 ? "game" : "games"));
            confirm.setInformativeText("This removes the library entry, Novelty prefix (including local saves), playtime history, settings and logs for:\n\n• " +
                missingNames.join("\n• "));
            confirm.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
            confirm.setDefaultButton(QMessageBox::Cancel);
            if (confirm.exec() != QMessageBox::Yes) return;
        }
        runBtn->setEnabled(false);
        const auto res = runManualHygiene(library.root(), opts);
        for (const auto &id : opts.removeMissingGameIds) invalidateCover(metadataCoverPath(library.dataRoot(), id));
        if (res.changed()) anyChanged = true;
        QString msg = res.summary();
        if (!res.warnings.isEmpty()) msg += "\n" + res.warnings.join("\n");
        status->setText(msg);
        status->show();
        reload();
    });

    reload();
    dialog.exec();
    return anyChanged;
}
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
    dialog.resize(780, 520); dialog.setMinimumSize(700, 420);
    dialog.setStyleSheet(R"(
        QLabel#settingsError { background: #2c1922; border: 1px solid #7d424d; border-left: 3px solid #e99494; border-radius: 6px; padding: 7px 10px; color: #f6b8bc; font-size: 12.5px; }
        QLabel#settingsLibraryHint { background: #122841; border: 1px solid #274d73; border-left: 3px solid #8dcfff; border-radius: 6px; padding: 7px 10px; color: #bfe4ff; font-size: 12.5px; }
        QLabel#settingsHookStatus { background: #0c1829; border: 1px solid #213652; border-radius: 6px; padding: 7px 10px; color: #b7cce3; font-size: 12.5px; }
    )");
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
    auto tabs = new QTabWidget(&dialog); tabs->setObjectName("settingsTabs"); layout->addWidget(tabs, 1);
    const auto page = [&](const QString &title) {
        auto scroll = new QScrollArea(tabs); scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto content = new QWidget(scroll); auto column = new QVBoxLayout(content);
        column->setContentsMargins(14, 14, 14, 14); column->setSpacing(12);
        scroll->setWidget(content); tabs->addTab(scroll, title); return column;
    };
    const auto form = [](QVBoxLayout *column) {
        auto result = new QFormLayout; result->setFormAlignment(Qt::AlignTop);
        result->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter); result->setHorizontalSpacing(16); result->setVerticalSpacing(11);
        result->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow); column->addLayout(result); return result;
    };

    auto libraryPage = page("Library");
    QVBoxLayout *libraryCardBody = nullptr;
    libraryPage->addWidget(sectionCard("Library location & defaults", &dialog, &libraryCardBody));
    auto libraryForm = form(libraryCardBody);
    auto folderField = new QLineEdit(rootPath_, &dialog); folderField->setObjectName("settingsGamesFolder");
    auto folderRow = pathField(folderField, &dialog, true, "Choose your Games folder");
    libraryForm->addRow("Games folder", folderRow);
    auto defaultRecipe = new QComboBox(&dialog); defaultRecipe->setObjectName("defaultRecipe");
    defaultRecipe->setToolTip("Applied automatically to newly added games."); libraryForm->addRow("Default recipe", defaultRecipe);
    auto recipeHint = new QLabel(&dialog);
    recipeHint->setObjectName("defaultRecipeSummary"); recipeHint->setTextFormat(Qt::PlainText);
    recipeHint->setWordWrap(true); recipeHint->setProperty("muted", true);
    libraryForm->addRow("", recipeHint);
    const auto showRecipe = [=] {
        recipeHint->setText(defaultRecipe->currentData(Qt::ToolTipRole).toString());
        recipeHint->setVisible(!recipeHint->text().isEmpty());
    };
    const auto addRecipe = [=](const Recipe &item) {
        defaultRecipe->addItem(item.name, item.id);
        const auto &s = item.settings;
        QStringList summary;
        if (!item.parent.isEmpty()) summary.append("Inherits " + item.parent);
        if (s["backend"] == "umu") {
            const auto runner = s["runner"].toString();
            summary.append(runner.isEmpty() ? "Library Proton" : runner);
        } else summary.append(s["backend"].toString());
        summary.append(s["locale"] == "system" ? "System locale" : s["locale"].toString());
        summary.append(s["environment"].toObject()["TZ"].toString("System time"));
        const auto scope = s["backend"] == "umu" ? "New Windows games · " : "New games · ";
        defaultRecipe->setItemData(defaultRecipe->count() - 1, scope + summary.join(" · "), Qt::ToolTipRole);
    };
    connect(defaultRecipe, &QComboBox::currentIndexChanged, recipeHint, showRecipe);
    auto libraryActions = new QHBoxLayout; libraryActions->setSpacing(8);
    auto editRecipes = new QPushButton("Edit recipes…", &dialog); editRecipes->setObjectName("editRecipes");
    editRecipes->setToolTip("Recipe edits are saved separately from Settings.");
    auto cleanLibrary = new QPushButton("Clean up library…", &dialog); cleanLibrary->setObjectName("libraryHygieneButton");
    cleanLibrary->setToolTip("Inspect and remove orphaned database rows, leftover folders, unused GE-Proton builds, or missing-folder games, and compact library.sqlite.");
    libraryActions->addWidget(editRecipes); libraryActions->addWidget(cleanLibrary); libraryActions->addStretch();
    libraryForm->addRow(QString(), libraryActions);
    auto libraryHint = new QLabel(&dialog); libraryHint->setObjectName("settingsLibraryHint"); libraryHint->setWordWrap(true);
    libraryPage->addWidget(libraryHint); libraryPage->addStretch();

    auto savesPage = page("Saves && Devices");
    QVBoxLayout *syncCardBody = nullptr;
    savesPage->addWidget(sectionCard("Save server sync", &dialog, &syncCardBody));
    auto serverEnabled = new QCheckBox("Automatic save sync", &dialog); serverEnabled->setObjectName("saveServerEnabled");
    serverEnabled->setToolTip("Check the server before Play and upload changed saves after exit. Offline Play remains available.");
    syncCardBody->addWidget(serverEnabled);
    auto serverFields = new QWidget(&dialog); serverFields->setObjectName("saveServerFields");
    auto serverForm = new QFormLayout(serverFields); serverForm->setContentsMargins(0, 4, 0, 0);
    serverForm->setHorizontalSpacing(16); serverForm->setVerticalSpacing(11);
    serverForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto serverUrl = new QLineEdit(&dialog); serverUrl->setObjectName("saveServerUrl"); serverUrl->setPlaceholderText("https://my-save-server.example");
    auto serverToken = new QLineEdit(&dialog); serverToken->setObjectName("saveServerToken"); serverToken->setEchoMode(QLineEdit::Password);
    serverForm->addRow("Server address", serverUrl); serverForm->addRow("Access token", serverToken); syncCardBody->addWidget(serverFields);
    connect(serverEnabled, &QCheckBox::toggled, serverFields, &QWidget::setVisible);
    QVBoxLayout *lanCardBody = nullptr;
    savesPage->addWidget(sectionCard("Local network devices", &dialog, &lanCardBody));
    auto lanNote = new QLabel("Pair nearby devices on your LAN to transfer visual novels and saves directly.", &dialog);
    lanNote->setProperty("muted", true); lanNote->setWordWrap(true); lanCardBody->addWidget(lanNote);
    auto devicesButton = new QPushButton("Devices && pairing…", &dialog); devicesButton->setObjectName("devicesSettings");
    lanCardBody->addWidget(devicesButton, 0, Qt::AlignLeft); savesPage->addStretch();

    auto compatibilityPage = page("Compatibility");
    QVBoxLayout *protonCardBody = nullptr;
    compatibilityPage->addWidget(sectionCard("Proton & runtime defaults", &dialog, &protonCardBody));
    auto compatibilityForm = form(protonCardBody);
    auto backend = backendBox(&dialog, {}, false); backend->setObjectName("settingsBackend");
    backend->setItemText(0, "Proton (umu)"); backend->setItemText(1, "Steam");
    backend->setToolTip("Recipes with an explicit backend keep their choice."); compatibilityForm->addRow("Fallback backend", backend);
    auto runner = runnerBox(&dialog, {}, {}); runner->setObjectName("settingsRunner");
    compatibilityForm->addRow("Proton version", runner);
    auto compatibilityActions = new QHBoxLayout; compatibilityActions->setSpacing(8);
    auto protonManager = new QPushButton("Proton Manager…", &dialog); protonManager->setObjectName("protonManager");
    protonManager->setToolTip("Downloads, registrations and automatic updates apply separately from Settings.");
    auto getUmu = new QPushButton("Get umu…", &dialog); getUmu->setObjectName("getUmuSettings");
    getUmu->setToolTip("Installing umu is separate from saving its launcher selection.");
    compatibilityActions->addWidget(protonManager); compatibilityActions->addWidget(getUmu); compatibilityActions->addStretch();
    compatibilityForm->addRow(QString(), compatibilityActions);

    QVBoxLayout *hookCardBody = nullptr;
    compatibilityPage->addWidget(sectionCard("Text Hook (LunaHook)", &dialog, &hookCardBody));
    auto hookStatusLabel = new QLabel("Checking LunaHook status…", &dialog);
    hookStatusLabel->setObjectName("settingsHookStatus"); hookStatusLabel->setTextFormat(Qt::PlainText); hookStatusLabel->setWordWrap(true);
    hookCardBody->addWidget(hookStatusLabel);
    auto hookActions = new QHBoxLayout; hookActions->setSpacing(8);
    auto hookInstallBtn = new QPushButton("Install / Repair", &dialog); hookInstallBtn->setObjectName("settingsHookInstall");
    auto hookUpdateBtn = new QPushButton("Update", &dialog); hookUpdateBtn->setObjectName("settingsHookUpdate");
    auto hookRollbackBtn = new QPushButton("Rollback", &dialog); hookRollbackBtn->setObjectName("settingsHookRollback");
    auto hookRemoveBtn = new QPushButton("Remove", &dialog); hookRemoveBtn->setObjectName("settingsHookRemove");
    markDanger(hookRemoveBtn);
    for (auto *btn : {hookInstallBtn, hookUpdateBtn, hookRollbackBtn, hookRemoveBtn}) { btn->setEnabled(false); hookActions->addWidget(btn); }
    hookActions->addStretch();
    hookCardBody->addLayout(hookActions);

    auto hookForm = form(hookCardBody);
    auto hookWsEnabled = new QCheckBox("Enable local WebSocket && browser texthooker", &dialog);
    hookWsEnabled->setObjectName("settingsHookWsEnabled");
    auto hookWsPort = new QLineEdit(&dialog); hookWsPort->setObjectName("settingsHookWsPort");
    hookWsPort->setValidator(new QIntValidator(1024, 65535, hookWsPort));
    hookWsPort->setMaximumWidth(96);
    auto hookAutoCopy = new QCheckBox("Auto-copy selected stream to clipboard", &dialog);
    hookAutoCopy->setObjectName("settingsHookAutoCopy");
    auto hookFlushMs = new QComboBox(&dialog); hookFlushMs->setObjectName("settingsHookFlushMs");
    for (int ms : {0, 50, 100, 150, 200, 300, 500, 1000})
        hookFlushMs->addItem(ms == 0 ? "0 ms (instant)" : QString::number(ms) + " ms", ms);
    hookFlushMs->setMaximumWidth(155);
    auto hookDedupe = new QCheckBox("Ignore consecutive duplicate lines", &dialog);
    hookDedupe->setObjectName("settingsHookDedupe");
    auto hookCleanRepeats = new QCheckBox("Remove repeated characters and phrases", &dialog);
    hookCleanRepeats->setObjectName("settingsHookCleanRepeats");
    auto hookWsRow = new QWidget(&dialog); auto hookWsLayout = new QHBoxLayout(hookWsRow);
    hookWsLayout->setContentsMargins(0, 0, 0, 0); hookWsLayout->setSpacing(10);
    hookWsLayout->addWidget(hookWsEnabled); hookWsLayout->addWidget(new QLabel("Port", hookWsRow));
    hookWsLayout->addWidget(hookWsPort); hookWsLayout->addStretch();
    hookForm->addRow("WebSocket", hookWsRow);
    hookForm->addRow("Clipboard", hookAutoCopy);
    hookForm->addRow("Flush delay", hookFlushMs);
    hookForm->addRow("Filtering", hookDedupe);
    hookForm->addRow(QString(), hookCleanRepeats);
    compatibilityPage->addStretch();

    auto advancedPage = page("Advanced");
    QVBoxLayout *updateBody = nullptr;
    advancedPage->addWidget(sectionCard("Novelty " + releaseVersion(), &dialog, &updateBody));
    const bool managed = !managedInstallRoot().isEmpty();
    auto autoUpdates = new QCheckBox("Automatically update Novelty", &dialog);
    autoUpdates->setObjectName("autoAppUpdates");
    autoUpdates->setToolTip("Check once a day on startup and apply signed releases on the next idle launch.");
    autoUpdates->setVisible(managed);
    auto checkUpdates = new QPushButton(managed ? "Check for updates" : "View releases", &dialog);
    checkUpdates->setObjectName("appUpdateCheck");
    checkUpdates->setEnabled(!updateCheck_);
    auto updatesRow = new QHBoxLayout;
    updatesRow->addWidget(autoUpdates); updatesRow->addStretch(); updatesRow->addWidget(checkUpdates);
    updateBody->addLayout(updatesRow);
    auto updateInfo = new QLabel(managed ? updateStatus_ : "This build is managed outside the Novelty installer.", &dialog);
    updateInfo->setObjectName("appUpdateStatus");
    updateInfo->setWordWrap(true);
    updateInfo->setTextFormat(Qt::PlainText);
    updateBody->addWidget(updateInfo);
    connect(checkUpdates, &QPushButton::clicked, &dialog, [this, managed] {
        if (managed) checkAppUpdate(true);
        else QDesktopServices::openUrl(QUrl("https://github.com/KayVlad/Novelty/releases/latest"));
    });
    QVBoxLayout *launcherCardBody = nullptr;
    advancedPage->addWidget(sectionCard("Custom launchers", &dialog, &launcherCardBody));
    auto advancedForm = form(launcherCardBody);
    auto umu = new QLineEdit(&dialog); umu->setObjectName("settingsUmu");
    auto steam = new QLineEdit(&dialog); steam->setObjectName("settingsSteam");
    advancedForm->addRow("umu launcher", pathField(umu, &dialog, false, "Select umu-run"));
    advancedForm->addRow("Steam executable", pathField(steam, &dialog, false, "Select Steam"));

    QVBoxLayout *presetCardBody = nullptr;
    advancedPage->addWidget(sectionCard("Library presets", &dialog, &presetCardBody));
    auto presetActions = new QHBoxLayout; presetActions->setSpacing(8);
    auto exportLibrary = new QPushButton("Export library preset…", &dialog); exportLibrary->setObjectName("exportLibraryPreset");
    exportLibrary->setToolTip("Export saved library defaults. Pending edits are not exported.");
    auto importLibrary = new QPushButton("Import library preset…", &dialog); importLibrary->setObjectName("importLibraryPreset");
    importLibrary->setToolTip("Load a preset into this form. Save Settings to keep it.");
    presetActions->addWidget(exportLibrary); presetActions->addWidget(importLibrary); presetActions->addStretch(); presetCardBody->addLayout(presetActions);
    auto migrate = new QPushButton("Migrate legacy runtime…", &dialog); migrate->setObjectName("migrateLegacyRuntime");
    migrate->setToolTip("Copy and verify the legacy umu runtime inside Games, keeping the original.");
    advancedPage->addWidget(migrate, 0, Qt::AlignLeft); advancedPage->addStretch();

    auto error = new QLabel(&dialog); error->setObjectName("settingsError"); error->setTextFormat(Qt::PlainText); error->setWordWrap(true); error->hide(); layout->addWidget(error);
    const auto showError = [&](const QString &text) { error->setText(text); error->show(); };
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); buttons->setObjectName("settingsButtons");
    auto saveBtn = buttons->button(QDialogButtonBox::Save);
    saveBtn->setObjectName("settingsSave"); markPrimary(saveBtn);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    QString selectedRoot = rootPath_;
    std::unique_ptr<Library> selectedOwner;
    Library *selected = rootAvailable() ? library_.get() : nullptr;
    QJsonObject baseline; SaveServerConfig existingServer;
    QJsonObject initialApp;
    try { initialApp = loadAppSettings(); } catch (...) { initialApp = defaultAppSettings(); }
    autoUpdates->setChecked(initialApp["autoAppUpdates"].toBool(true));
    hookWsEnabled->setChecked(initialApp["hookWebSocketEnabled"].toBool(true));
    hookWsPort->setText(QString::number(initialApp["hookWebSocketPort"].toInt(6677)));
    hookWsPort->setEnabled(hookWsEnabled->isChecked());
    connect(hookWsEnabled, &QCheckBox::toggled, hookWsPort, &QWidget::setEnabled);
    hookAutoCopy->setChecked(initialApp["hookAutoCopy"].toBool(false));
    const int initialFlush = std::clamp(initialApp["hookFlushMs"].toInt(150), 0, 1500);
    int initialFlushIdx = hookFlushMs->findData(initialFlush);
    if (initialFlushIdx < 0) {
        hookFlushMs->addItem(QString::number(initialFlush) + " ms", initialFlush);
        initialFlushIdx = hookFlushMs->count() - 1;
    }
    hookFlushMs->setCurrentIndex(initialFlushIdx);
    hookDedupe->setChecked(initialApp["hookDedupe"].toBool(true));
    hookCleanRepeats->setChecked(initialApp["hookCleanRepeats"].toBool(false));

    QPointer<QProcess> hookTask;
    std::function<void(const QString &)> runSettingsHookAction = [&](const QString &action) {
        if (hookTask) return;
        if (action == "remove" &&
            QMessageBox::question(&dialog, "Remove LunaHook?",
                                  "Remove the shared LunaHook text tools? Games and saves will not be affected.",
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        auto *proc = new QProcess(&dialog);
        hookTask = proc;
        for (auto *btn : {hookInstallBtn, hookUpdateBtn, hookRollbackBtn, hookRemoveBtn}) btn->setEnabled(false);
        if (action != "status") hookStatusLabel->setText("LunaHook: " + action + " in progress…");
        try {
            configureLunaHookManager(*proc, action);
        } catch (const std::exception &failure) {
            hookStatusLabel->setText(QString::fromUtf8(failure.what()));
            hookTask = nullptr; proc->deleteLater();
            return;
        }
        connect(proc, &QProcess::readyReadStandardError, &dialog, [proc, hookStatusLabel, action] {
            const auto bytes = proc->readAllStandardError();
            proc->setProperty("diagnostic", (proc->property("diagnostic").toByteArray() + bytes).right(4096));
            if (action == "install" || action == "update") {
                for (const auto &line : bytes.split('\n')) {
                    if (line.startsWith("NOVELTY_PROGRESS "))
                        hookStatusLabel->setText("Downloading and verifying LunaHook… " + QString::fromLatin1(line.mid(17).trimmed()) + "%");
                }
            }
        });
        connect(proc, &QProcess::finished, &dialog, [&, proc, action](int code, QProcess::ExitStatus exit) {
            const auto result = QJsonDocument::fromJson(proc->readAllStandardOutput()).object();
            const auto diagnostic = QString::fromUtf8(proc->property("diagnostic").toByteArray()).trimmed().section('\n', -1);
            hookTask = nullptr; proc->deleteLater();
            if (exit != QProcess::NormalExit) { hookStatusLabel->setText("LunaHook operation stopped."); return; }
            if (action != "status") {
                if (code != 0) hookStatusLabel->setText(diagnostic.isEmpty() ? "LunaHook operation failed." : diagnostic);
                runSettingsHookAction("status");
                return;
            }
            const bool busy = hookSessionInUse();
            const auto version = result["version"].toString();
            const auto recommended = result["recommended"].toString();
            const bool installed = code == 0 && !version.isEmpty();
            const bool hasPrev = !result["previous"].toString().isEmpty();
            if (installed) {
                QString summary = "Installed: " + version;
                if (!recommended.isEmpty() && recommended != version) summary += " (update available: " + recommended + ")";
                if (!result["staged"].toString().isEmpty()) summary += " · update staged for next session";
                if (busy) summary += " · in use by an active game";
                hookStatusLabel->setText(summary);
            } else if (code != 0 && !diagnostic.isEmpty()) {
                hookStatusLabel->setText("Needs repair: " + diagnostic);
            } else {
                hookStatusLabel->setText("Not installed" + (recommended.isEmpty() ? QString() : " (recommended: " + recommended + ")"));
            }
            hookInstallBtn->setEnabled(!busy);
            hookUpdateBtn->setEnabled(installed && !busy);
            hookRollbackBtn->setEnabled(hasPrev && !busy);
            hookRemoveBtn->setEnabled(installed && !busy);
        });
        proc->start();
    };
    connect(&dialog, &QDialog::finished, &dialog, [&] {
        if (hookTask) {
            QObject::disconnect(hookTask, nullptr, nullptr, nullptr);
            if (hookTask->state() != QProcess::NotRunning) {
                hookTask->kill();
                hookTask->waitForFinished(500);
            }
            hookTask->deleteLater();
            hookTask = nullptr;
        }
    });
    connect(hookInstallBtn, &QPushButton::clicked, &dialog, [&] { runSettingsHookAction("install"); });
    connect(hookUpdateBtn, &QPushButton::clicked, &dialog, [&] { runSettingsHookAction("update"); });
    connect(hookRollbackBtn, &QPushButton::clicked, &dialog, [&] { runSettingsHookAction("rollback"); });
    connect(hookRemoveBtn, &QPushButton::clicked, &dialog, [&] { runSettingsHookAction("remove"); });
    QTimer::singleShot(0, &dialog, [&] { if (dialog.isVisible()) runSettingsHookAction("status"); });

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
        for (auto button : {editRecipes, cleanLibrary, devicesButton, protonManager, getUmu, migrate}) button->setEnabled(active);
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
            for (const auto &item : loadRecipes(selectedRoot)) if (item.tier == "general") addRecipe(item);
        } else { defaultRecipe->addItem("Visual Novel", "general-vn"); defaultRecipe->addItem("Game", "general-game"); }
        defaultRecipe->setCurrentIndex(defaultRecipe->findData(settings["default_recipe"].toString()));
        showRecipe();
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
        bool portOk = false;
        const int parsedPort = hookWsPort->text().trimmed().toInt(&portOk);
        if (!portOk || parsedPort < 1024 || parsedPort > 65535) {
            tabs->setCurrentIndex(2);
            throw std::runtime_error("Choose a Text Hook WebSocket port between 1024 and 65535.");
        }
        const QJsonObject desiredHook{
            {"hookWebSocketEnabled", hookWsEnabled->isChecked()},
            {"hookWebSocketPort", parsedPort},
            {"hookAutoCopy", hookAutoCopy->isChecked()},
            {"hookFlushMs", hookFlushMs->currentData().toInt()},
            {"hookDedupe", hookDedupe->isChecked()},
            {"hookCleanRepeats", hookCleanRepeats->isChecked()}
        };
        bool hookPrefsChanged = false;
        for (auto it = desiredHook.begin(); it != desiredHook.end(); ++it)
            if (initialApp[it.key()] != it.value()) { hookPrefsChanged = true; break; }
        if (hookPrefsChanged) {
            for (auto it = desiredHook.begin(); it != desiredHook.end(); ++it) {
                setAppSetting(it.key(), it.value());
                initialApp[it.key()] = it.value();
            }
        }
        try { if (serverChanged) saveSaveServerConfig(*selected, configured); }
        catch (...) {
            if (desired != before && selected->settings() == desired) selected->setSettings(before);
            throw;
        }
        if (managed && autoUpdates->isChecked() != initialApp["autoAppUpdates"].toBool(true)) {
            const bool enabled = autoUpdates->isChecked();
            setAppSetting("autoAppUpdates", enabled);
            initialApp["autoAppUpdates"] = enabled;
            if (enabled) checkAppUpdate();
            else {
                if (updateRow_) updateRow_->hide();
                updateStatus_.clear();
                updateInfo->clear();
            }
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
        libraryPicker_->validateRoot(path);
        if (hookRunning_ || !hookRequest_.isEmpty() || (library_ && hookSessionInUse()))
            throw std::runtime_error("Finish the active hook session before switching Games folders.");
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
        try { for (const auto &item : loadRecipes(selectedRoot)) if (item.tier == "general") addRecipe(item); }
        catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); }
        defaultRecipe->setCurrentIndex(defaultRecipe->findData(chosen)); showRecipe();
    });
    connect(cleanLibrary, &QPushButton::clicked, &dialog, [&] {
        try { if (!activeOperation()) return; } catch (const std::exception &failure) { showError(QString::fromUtf8(failure.what())); return; }
        if (openLibraryHygieneDialog(&dialog, *library_)) refresh();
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
    QDialog dialog(this); dialog.setObjectName("recipesDialog"); dialog.setWindowTitle("Recipes"); dialog.resize(820, 600);
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
    auto note = new QLabel("Settings chooses the default General recipe for newly added games. Import, create or edit standalone recipes here, and apply or export them per game in Manage. Paths are relative to the game folder.", &dialog);
    note->setProperty("muted", true); note->setWordWrap(true); layout->addWidget(note);
    auto row = new QHBoxLayout; row->setSpacing(12); layout->addLayout(row, 1);
    auto list = new QListWidget(&dialog); list->setObjectName("recipeList"); list->setMinimumWidth(220); row->addWidget(list, 1);
    auto right = new QVBoxLayout; right->setSpacing(10); row->addLayout(right, 3);
    auto tier = new QComboBox(&dialog); tier->setObjectName("recipeTier");
    tier->addItem("General", "general"); tier->addItem("Games", "games"); right->addWidget(tier);
    auto editor = new QPlainTextEdit(&dialog); editor->setObjectName("recipeJson");
    editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    right->addWidget(editor, 1);
    auto error = new QLabel(&dialog); error->setProperty("muted", true); error->setTextFormat(Qt::PlainText); error->setWordWrap(true); right->addWidget(error);
    auto actions = new QHBoxLayout; actions->setSpacing(8); right->addLayout(actions);
    auto add = new QPushButton("New", &dialog); add->setObjectName("newRecipe"); actions->addWidget(add);
    auto importButton = new QPushButton("Import…", &dialog); importButton->setObjectName("importRecipe"); actions->addWidget(importButton);
    auto save = new QPushButton("Save", &dialog); save->setObjectName("saveRecipe"); markPrimary(save); actions->addWidget(save);
    auto remove = new QPushButton("Delete", &dialog); remove->setObjectName("deleteRecipe"); markDanger(remove); actions->addWidget(remove);
    actions->addStretch();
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
        const QJsonObject settings = selectedTier == "general" ? QJsonObject{{"backend", "umu"}, {"locale", "system"}} :
            QJsonObject{{"backend", "umu"}, {"executable", "MyGame.exe"}};
        editor->setPlainText(QString::fromUtf8(QJsonDocument(QJsonObject{{"schema", 1}, {"id", id},
            {"name", "New recipe"}, {"category", "game"}, {"settings", settings}}).toJson(QJsonDocument::Indented)));
        remove->setEnabled(false); error->clear();
    });
    connect(importButton, &QPushButton::clicked, &dialog, [&] {
        try {
            const auto path = QFileDialog::getOpenFileName(&dialog, "Import recipe", {}, "JSON files (*.json)");
            if (path.isEmpty()) return;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not read recipe.");
            const auto bytes = file.read(256 * 1024 + 1);
            const auto selectedTier = tier->isEnabled() ? tier->currentData().toString() : QString("games");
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
    remove->setEnabled(false); reload();
    if (list->count() > 0) list->setCurrentRow(0);
    dialog.exec();
}
} // namespace novelty
