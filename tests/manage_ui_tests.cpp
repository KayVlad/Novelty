#include "window.h"
#include "app_settings.h"
#include "recipes.h"
#include "saves.h"
#include "playtime.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qtoolbutton.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qplaintextedit.h>
#include <QtWidgets/qtabwidget.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qscrollarea.h>
#include <QtWidgets/qscrollbar.h>
#include <QtWidgets/qtableview.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qfile.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qlockfile.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qthread.h>
#include <QtCore/qlocale.h>
#include <QtCore/qdatetime.h>
#include <cstdio>
#include <stdexcept>
#include <exception>
using namespace novelty;
namespace {
void check(bool okay, const char *why) { if (!okay) throw std::runtime_error(why); }
void file(const QString &path, const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath()); QFile output(path);
    check(output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size(), "fixture write");
}
QByteArray bytes(const QString &path) { QFile input(path); check(input.open(QIODevice::ReadOnly), "fixture read"); return input.readAll(); }
template<class T> T *control(QDialog &dialog, const char *name) {
    const auto widget = dialog.findChild<T *>(name); check(widget, name); return widget;
}
QPushButton *save(QDialog &dialog) { return dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save); }
void editPath(QDialog &dialog, const QString &path) {
    auto input = control<QLineEdit>(dialog, "saveLocation"); input->setText(path); input->setModified(true);
}
void inspect(Window &window, const std::function<void(QDialog &)> &work) {
    std::exception_ptr error;
    QTimer::singleShot(0, &window, [&] {
        auto dialog = window.findChild<QDialog *>("manageDialog");
        try { check(dialog, "Manage did not open"); work(*dialog); }
        catch (...) { error = std::current_exception(); }
        if (dialog && dialog->isVisible()) dialog->reject();
    });
    window.manage(); if (error) std::rethrow_exception(error);
}
bool waitFor(const std::function<bool()> &predicate, int limit = 8000) {
    QElapsedTimer timer; timer.start();
    while (timer.elapsed() < limit) { QCoreApplication::processEvents(); if (predicate()) return true; QThread::msleep(10); }
    return false;
}
void preview(QDialog &dialog, int tab, const QString &name) {
    auto directory = qEnvironmentVariable("NOVELTY_UI_PREVIEW_DIR"); if (directory.isEmpty()) return;
    control<QTabWidget>(dialog, "manageTabs")->setCurrentIndex(tab);
    for (const auto size : {QSize(860, 650), QSize(760, 560)}) {
        dialog.resize(size); QCoreApplication::processEvents();
        check(dialog.grab().save(directory + '/' + name + (size.width() == 760 ? "-small" : "") + ".png"), "preview save");
        auto scroll = qobject_cast<QScrollArea *>(control<QTabWidget>(dialog, "manageTabs")->currentWidget());
        if (scroll && scroll->verticalScrollBar()->maximum() > 0) {
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum()); QCoreApplication::processEvents();
            check(dialog.grab().save(directory + '/' + name + (size.width() == 760 ? "-small" : "") + "-bottom.png"), "scrolled preview save");
            scroll->verticalScrollBar()->setValue(0);
        }
    }
}
void confirm(QDialog &dialog, QMessageBox::StandardButton button, const std::function<void()> &action, const QString &title = {}) {
    bool seen = false;
    QTimer::singleShot(0, &dialog, [&] {
        auto prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        seen = prompt && (title.isEmpty() || prompt->windowTitle() == title);
        if (prompt && prompt->button(button)) prompt->button(button)->click();
        else if (prompt) prompt->reject();
    });
    action(); check(seen, "expected confirmation missing");
}
void writeRecipe(const QString &root, const QString &id, const QJsonObject &settings) {
    QJsonObject document{{"schema", 1}, {"id", id}, {"name", id}, {"category", "game"}, {"settings", settings}};
    saveRecipe(root, "games", QJsonDocument(document).toJson());
}
}
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs); QApplication app(argc, argv);
    try {
        check(argc == 2, "launcher argument"); QTemporaryDir temporary;
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temporary.path() + "/app")); setAppSetting("autoGeUpdates", false);
        const auto root = temporary.path() + "/Games", folder = root + "/Story";
        file(folder + "/game.exe", "fixture"); const auto runner = temporary.path() + "/runner"; file(runner + "/proton", "fixture");
        Library library(root); library.setSettings({{"runner", runner}});
        writeRecipe(root, "recipe-a", {{"locale", "ja_JP.UTF-8"}, {"environment", QJsonObject{{"TZ", "Asia/Tokyo"}}}});
        writeRecipe(root, "recipe-b", {{"locale", "en_US.UTF-8"}, {"winetricks", QJsonArray{"corefonts"}}});
        library.import(discover(root), runner); auto game = library.games().first();
        library.applyRecipe(game.id, "recipe-a"); game = library.game(game.id);
        check(game.recipeId == "recipe-a" && game.locale == "ja_JP.UTF-8", "manual recipe application fixture");
        const auto recipeAPath = recipePath(root, "games", "recipe-a"), recipeBPath = recipePath(root, "games", "recipe-b");
        const auto recipeA = bytes(recipeAPath), recipeB = bytes(recipeBPath);
        const auto appData = library.prefix(game.id) + "/drive_c/users/steamuser/AppData/Roaming/Novel";
        file(folder + "/UserData/slot", "old root"); file(folder + "/OtherData/slot", "game save"); file(appData + "/slot", "prefix save");
        auto config = loadSaveConfig(library, game.id); config.mappings = {{"game", "UserData"}, {"appdata", "Novel"}};
        config.discoveryState = "identified"; config.discoverySource = "manual"; saveSaveConfig(library, game.id, config);
        Window window(root, argv[1], QUrl("http://127.0.0.1:1/kana/")); window.show();
        const auto initial = library.game(game.id).json(); const auto initialSaves = bytes(library.gamePath(game.id, "saves.json"));
        inspect(window, [&](QDialog &dialog) {
            auto zone = control<QComboBox>(dialog, "gameTimeZone");
            auto env = control<QPlainTextEdit>(dialog, "gameEnvironment");
            check(zone->currentText() == "Asia/Tokyo", "show inherited time zone");
            zone->setCurrentText("");
            check(!env->toPlainText().contains("TZ=") && control<QComboBox>(dialog, "gameLocale")->currentText() == "ja_JP.UTF-8",
                  "using system time must keep Japanese locale");
            env->setPlainText("TZ=Europe/Dublin");
            check(zone->currentText() == "Europe/Dublin" && control<QLabel>(dialog, "effectiveSetup")->text().contains("Europe/Dublin"),
                  "editing TZ in Advanced updates Compatibility");
            env->setPlainText("TZ=Europe/Dublin\nPROTON_LOG=1");
            control<QToolButton>(dialog, "reset_timeZone")->click();
            check(zone->currentText() == "Asia/Tokyo" && env->toPlainText().contains("PROTON_LOG=1") &&
                  control<QLabel>(dialog, "timeZoneOrigin")->text() == "Recipe", "zone reset touched other environment settings");
            auto fonts = control<QPushButton>(dialog, "requestJapaneseFonts");
            fonts->click();
            check(!fonts->isEnabled() && control<QLineEdit>(dialog, "requestedWinetricks")->text() == "fakejapanese",
                  "font request stages a single approved component");
            check(control<QListWidget>(dialog, "confirmedSaveLocations")->count() == 2, "all confirmed roots visible");
            editPath(dialog, "OtherData"); control<QLineEdit>(dialog, "gameName")->clear();
            confirm(dialog, QMessageBox::Ok, [&] { save(dialog)->click(); }, "Cannot save");
            check(dialog.isVisible() && control<QLineEdit>(dialog, "gameName")->text().isEmpty(), "failed Save lost pending edits or closed dialog");
        });
        check(library.game(game.id).json() == initial && bytes(library.gamePath(game.id, "saves.json")) == initialSaves, "failed Save and Cancel changed stored game/mappings");
        inspect(window, [&](QDialog &dialog) { editPath(dialog, "OtherData"); save(dialog)->click(); });
        config = loadSaveConfig(library, game.id);
        check(config.mappings.size() == 2 && config.mappings[0].path == "OtherData" && config.mappings[1].scope == "appdata" && config.mappings[1].path == "Novel", "editing one root replaced another");
        const auto snapshot = createSaveSnapshot(library, game.id, "multi-root-test"); check(snapshot.files == 2, "snapshot omitted a mapped root");
        file(folder + "/OtherData/slot", "changed"); file(appData + "/slot", "changed"); restoreSaveSnapshot(library, game.id, snapshot.id);
        check(bytes(folder + "/OtherData/slot") == "game save" && bytes(appData + "/slot") == "prefix save", "restore omitted a mapped root");
        file(folder + "/ExtraData/slot", "extra save");
        inspect(window, [&](QDialog &dialog) { control<QPushButton>(dialog, "addSaveLocation")->click(); editPath(dialog, "ExtraData"); save(dialog)->click(); });
        check(loadSaveConfig(library, game.id).mappings.size() == 3, "Add failed to preserve existing roots");
        inspect(window, [&](QDialog &dialog) {
            preview(dialog, 2, "manage-b-saves");
            const auto row = control<QListWidget>(dialog, "saveSnapshots")->item(0);
            const auto newest = listSaveSnapshots(library, game.id).first();
            check(row && row->text().contains(QLocale().toString(QDateTime::fromString(newest.created, Qt::ISODateWithMs).toLocalTime(), QLocale::ShortFormat)) &&
                row->text().contains(QLocale().formattedDataSize(newest.bytes)) && row->data(Qt::UserRole).toString() == newest.id,
                "snapshot presentation lost local date, readable size or restore identity");
            control<QPushButton>(dialog, "addSaveLocation")->click(); editPath(dialog, "OtherData/nested");
            confirm(dialog, QMessageBox::Ok, [&] { save(dialog)->click(); }, "Cannot save");
            check(dialog.isVisible() && loadSaveConfig(library, game.id).mappings.size() == 3, "overlap failure changed confirmed roots");
        });
        inspect(window, [&](QDialog &dialog) {
            control<QListWidget>(dialog, "confirmedSaveLocations")->setCurrentRow(2);
            confirm(dialog, QMessageBox::No, [&] { control<QPushButton>(dialog, "removeSaveLocation")->click(); }, "Remove save location?");
            check(control<QListWidget>(dialog, "confirmedSaveLocations")->count() == 3, "cancelled removal changed roots");
            confirm(dialog, QMessageBox::Yes, [&] { control<QPushButton>(dialog, "removeSaveLocation")->click(); }, "Remove save location?");
        });
        check(loadSaveConfig(library, game.id).mappings.size() == 3, "Cancel persisted staged root removal");
        inspect(window, [&](QDialog &dialog) {
            control<QListWidget>(dialog, "confirmedSaveLocations")->setCurrentRow(2);
            confirm(dialog, QMessageBox::Yes, [&] { control<QPushButton>(dialog, "removeSaveLocation")->click(); }, "Remove save location?"); save(dialog)->click();
        });
        check(loadSaveConfig(library, game.id).mappings.size() == 2 && bytes(folder + "/ExtraData/slot") == "extra save" &&
            !verifiedSaveSnapshotBundle(library, game.id, snapshot.id).isEmpty(), "removing coverage deleted data/history");
        inspect(window, [&](QDialog &dialog) {
            check(control<QLabel>(dialog, "runnerOrigin")->text() == "Global" && control<QLabel>(dialog, "localeOrigin")->text() == "Recipe", "configuration origin incorrect");
            control<QLineEdit>(dialog, "requestedWinetricks")->setText("quartz"); save(dialog)->click();
        });
        inspect(window, [&](QDialog &dialog) {
            control<QLineEdit>(dialog, "requestedWinetricks")->clear(); control<QComboBox>(dialog, "gameLocale")->setCurrentText(""); save(dialog)->click();
        });
        game = library.game(game.id);
        check(game.recipeOverrides.contains("winetricks") && game.recipeOverrides["winetricks"].toArray().isEmpty() && game.locale.isEmpty(), "intentional empty override lost against an empty base");
        inspect(window, [&](QDialog &dialog) {
            auto recipe = control<QComboBox>(dialog, "matchingRecipes"); recipe->setCurrentIndex(recipe->findData("recipe-b"));
            control<QLineEdit>(dialog, "gameName")->setText("Pending name");
            confirm(dialog, QMessageBox::Cancel, [&] { control<QPushButton>(dialog, "applyMatchedRecipe")->click(); }, "Unsaved changes");
            check(library.game(game.id).name != "Pending name" && dialog.isVisible(), "cancelled apply saved/discarded pending edits");
            bool previewSeen = false, saveSeen = false;
            QTimer::singleShot(0, &dialog, [&] {
                auto prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()); saveSeen = prompt && prompt->objectName() == "manageUnsavedChanges";
                QTimer::singleShot(0, &dialog, [&] {
                    auto previewPrompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()); previewSeen = previewPrompt && previewPrompt->windowTitle() == "Apply recipe?";
                    if (previewPrompt) previewPrompt->button(QMessageBox::No)->click();
                });
                if (prompt) prompt->button(QMessageBox::Save)->click();
            });
            control<QPushButton>(dialog, "applyMatchedRecipe")->click();
            check(saveSeen && previewSeen && library.game(game.id).name == "Pending name" && library.game(game.id).recipeId == "recipe-a", "recipe preview lost explicitly saved pending edits");
            confirm(dialog, QMessageBox::Yes, [&] { control<QPushButton>(dialog, "applyMatchedRecipe")->click(); }, "Apply recipe?");
        });
        game = library.game(game.id);
        check(game.recipeId == "recipe-b" && game.locale.isEmpty() && game.winetricks.isEmpty(), "recipe change replaced intentional empty overrides");
        inspect(window, [&](QDialog &dialog) {
            check(control<QLabel>(dialog, "localeOrigin")->text() == "Custom", "custom locale indicator missing");
            preview(dialog, 3, "manage-b-compatibility-custom"); control<QToolButton>(dialog, "reset_locale")->click();
            check(control<QComboBox>(dialog, "gameLocale")->currentText() == "en_US.UTF-8" && control<QLabel>(dialog, "localeOrigin")->text() == "Recipe", "Reset did not restore inherited locale");
        });
        check(library.game(game.id).locale.isEmpty(), "Cancel persisted Reset");
        inspect(window, [&](QDialog &dialog) {
            control<QToolButton>(dialog, "reset_locale")->click(); control<QToolButton>(dialog, "reset_winetricks")->click(); save(dialog)->click();
        });
        game = library.game(game.id);
        check(game.locale == "en_US.UTF-8" && !game.recipeOverrides.contains("locale") && game.winetricks == QStringList{"corefonts"} && !game.recipeOverrides.contains("winetricks"), "Reset failed to remove overrides");
        check(bytes(recipeAPath) == recipeA && bytes(recipeBPath) == recipeB, "ordinary Manage edits modified a recipe file");
        inspect(window, [&](QDialog &dialog) { preview(dialog, 3, "manage-b-compatibility-inherited"); });
        inspect(window, [&](QDialog &dialog) {
            control<QLineEdit>(dialog, "gameName")->setText("Unsaved export name");
            confirm(dialog, QMessageBox::Cancel, [&] { control<QPushButton>(dialog, "exportGameRecipe")->click(); }, "Unsaved changes");
            check(control<QLineEdit>(dialog, "gameName")->text() == "Unsaved export name" && library.game(game.id).name == "Pending name",
                  "cancelled export saved or discarded pending form changes");
        });
        inspect(window, [&](QDialog &dialog) {
            auto external = library.game(game.id); external.name = "External update"; library.save(external);
            control<QLineEdit>(dialog, "gameName")->setText("Stale dialog name");
            confirm(dialog, QMessageBox::Ok, [&] { save(dialog)->click(); }, "Cannot save");
            check(dialog.isVisible() && library.game(game.id).name == "External update", "stale Save replaced another settings change");
        });
        inspect(window, [&](QDialog &dialog) {
            auto external = loadSaveConfig(library, game.id); external.mappings.append(SaveMapping{"game", "ExtraData"}); saveSaveConfig(library, game.id, external);
            editPath(dialog, "UserData");
            confirm(dialog, QMessageBox::Ok, [&] { save(dialog)->click(); }, "Cannot save");
            check(dialog.isVisible() && loadSaveConfig(library, game.id).mappings.size() == 3, "stale mapping edit discarded an external root");
        });
        QJsonArray tags; for (int i = 1; i <= 18; ++i) tags.append("Tag " + QString::number(i));
        library.setMetadata(game.id, {{"title", "A long visual novel title with cached metadata"}, {"original_title", "原題"},
            {"developers", QJsonArray{"Studio A"}}, {"tags", tags}, {"description", QString("A story about choices and consequences. ").repeated(30)}});
        auto polishedGame = library.game(game.id); polishedGame.selectRunner(runner); library.save(polishedGame);
        Window polished(root, argv[1], QUrl("http://127.0.0.1:1/kana/")); polished.show();
        const auto beforePolish = library.game(game.id).json();
        inspect(polished, [&](QDialog &dialog) {
            auto allTags = control<QToolButton>(dialog, "manageAllTags");
            check(allTags->isVisible() && !control<QLabel>(dialog, "manageTags")->text().contains("Tag 7"), "Overview did not limit tags");
            allTags->click(); check(control<QLabel>(dialog, "manageTags")->text().contains("Tag 18"), "remaining tags unavailable");
            allTags->click(); check(!control<QLabel>(dialog, "manageTags")->text().contains("Tag 7"), "tag collapse failed");
            auto synopsis = control<QLabel>(dialog, "manageDescription");
            auto more = control<QToolButton>(dialog, "manageDescriptionToggle");
            check(synopsis->text().size() <= 321 && more->isVisible() && more->text() == "View more", "Overview description is unbounded");
            more->click();
            check(synopsis->text() == library.game(game.id).metadata["description"].toString().trimmed() &&
                  more->text() == "View less", "Overview did not show the full synopsis");
            preview(dialog, 0, "synopsis-overview-expanded");
            more->click();
            check(synopsis->text().size() <= 321, "Overview did not collapse");
            auto backend = control<QComboBox>(dialog, "gameBackend");
            auto proton = control<QComboBox>(dialog, "gameRunner");
            check(proton->currentText() == QFileInfo(runner).fileName() && proton->currentData().toString() == runner && proton->toolTip() == runner,
                "readable Proton label lost full path");
            preview(dialog, 0, "manage-c-overview-tags");
            backend->setCurrentIndex(backend->findData("native"));
            check(!proton->isEnabled() && !control<QLineEdit>(dialog, "gameUmuLauncher")->isEnabled() &&
                !control<QPushButton>(dialog, "prepareGameButton")->isEnabled() && control<QComboBox>(dialog, "gameLocale")->isEnabled() &&
                control<QPlainTextEdit>(dialog, "gameArguments")->isEnabled(), "native controls are misleading");
            auto components = control<QLineEdit>(dialog, "requestedWinetricks");
            check(components->isEnabled() && control<QLabel>(dialog, "effectiveSetup")->text().contains("Clear Winetricks"),
                "backend switch cannot clear incompatible component requests");
            const auto requested = components->text(); components->clear();
            check(!components->isEnabled(), "irrelevant empty component setting remains enabled");
            preview(dialog, 3, "manage-c-native-compatibility");
            backend->setCurrentIndex(backend->findData("steam"));
            check(!control<QComboBox>(dialog, "gameLocale")->isEnabled() && !control<QPlainTextEdit>(dialog, "gameArguments")->isEnabled() &&
                control<QLineEdit>(dialog, "gameSteamId")->isEnabled(), "Steam controls are misleading");
            backend->setCurrentIndex(backend->findData("umu"));
            components->setText(requested);
            check(proton->isEnabled() && !control<QLineEdit>(dialog, "gameSteamId")->isEnabled(), "Proton controls did not recover");
            auto details = control<QToolButton>(dialog, "diagnosticDetailsToggle");
            control<QTabWidget>(dialog, "manageTabs")->setCurrentIndex(5);
            auto log = control<QPlainTextEdit>(dialog, "launchLog");
            check(log->isVisible() && log->isReadOnly() && log->lineWrapMode() == QPlainTextEdit::NoWrap && !details->isChecked(), "diagnostics logs not readily selectable");
            details->click(); preview(dialog, 5, "manage-c-diagnostics-details");
            const auto path = temporary.path() + '/' + QString("long-path-segment/").repeated(12) + "game.exe";
            control<QLineEdit>(dialog, "gameExecutable")->setText(path);
            preview(dialog, 1, "manage-c-long-setup");
            check(control<QLineEdit>(dialog, "gameExecutable")->toolTip() == path, "long executable path inaccessible");
        });
        check(library.game(game.id).json() == beforePolish, "presentation interaction changed stored settings");
        // Selecting a readable runner name must commit the path, never the label.
        inspect(polished, [&](QDialog &dialog) {
            auto proton = control<QComboBox>(dialog, "gameRunner");
            proton->setCurrentText("ge-proton-latest"); proton->setCurrentIndex(proton->findData(runner)); save(dialog)->click();
        });
        check(library.game(game.id).runner == runner && bytes(recipeAPath) == recipeA && bytes(recipeBPath) == recipeB, "runner display label altered configuration contract");
        // A real supervised native game must remain inspectable in the same window.
        const auto runningRoot = temporary.path() + "/Running", runningFolder = runningRoot + "/Native";
        file(runningFolder + "/play.sh", "#!/bin/sh\necho game-output\nsleep 5\n");
        QFile::setPermissions(runningFolder + "/play.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Library running(runningRoot); running.import(discover(runningRoot), {}); const auto native = running.games().first();
        Window active(runningRoot, argv[1], QUrl("http://127.0.0.1:1/kana/")); active.show(); active.launch();
        check(waitFor([&] { return readPlaytime(runningRoot, native.id).active; }), "native session did not start");
        check(active.findChild<QTableView *>("gameList")->currentIndex().data(ManageableRole).toBool(), "Manage is unavailable during gameplay");
        inspect(active, [&](QDialog &dialog) {
            auto tabs = control<QTabWidget>(dialog, "manageTabs");
            check(!save(dialog)->isEnabled() && !control<QPushButton>(dialog, "removeGameButton")->isEnabled() &&
                !tabs->widget(1)->isEnabled() && !tabs->widget(3)->isEnabled() && !tabs->widget(4)->isEnabled(), "running configuration mutations enabled");
            check(tabs->widget(0)->isEnabled() && tabs->widget(2)->isEnabled() && tabs->widget(5)->isEnabled() &&
                !control<QPushButton>(dialog, "restoreSaveSnapshot")->isEnabled() && control<QLineEdit>(dialog, "saveLocation")->isReadOnly(), "read-only inspection/save guards incorrect");
            check(control<QLabel>(dialog, "manageEditingStatus")->text().contains("inspection only"), "running notice missing");
            preview(dialog, 0, "manage-b-running"); preview(dialog, 5, "manage-b-running-diagnostics");
            QFile log(running.gamePath(native.id, "launch.log")); check(log.open(QIODevice::Append), "open running log"); log.write("live-log-check\n"); log.close();
            check(waitFor([&] { return control<QPlainTextEdit>(dialog, "launchLog")->toPlainText().contains("live-log-check"); }, 2500), "diagnostics did not refresh during gameplay");
        });
        check(waitFor([&] { return !running.busy(native.id); }), "native session did not finish");
        QLockFile preparation(running.gamePath(native.id, "launch.lock")); check(preparation.tryLock(), "preparation lock"); running.recordStatus(native.id, "Preparing");
        inspect(active, [&](QDialog &dialog) { check(!save(dialog)->isEnabled() && control<QLabel>(dialog, "manageEditingStatus")->text().contains("Operation in progress"), "preparation not separately protected"); });
        preparation.unlock(); running.recordStatus(native.id, "Ready");
        std::puts("PASS: multi-root preservation/restore, Save/Cancel, pending recipe edits, explicit empty overrides, provenance/reset, unchanged recipe bytes and live read-only inspection");
        return 0;
    } catch (const std::exception &e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
