#include "window.h"
#include "window_internal.h"
#include "app_settings.h"
#include "library_setup.h"
#include "recipes.h"
#include "runner_manager.h"
#include "save_server_config.h"
#include "save_server_client.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qtabwidget.h>
#include <QtCore/qdir.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qlockfile.h>
#include <QtCore/qprocess.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qthread.h>
#include <QtCore/qtimer.h>
#include <QtCore/quuid.h>
#include <QtGui/qfontmetrics.h>
#include <QtNetwork/qtcpserver.h>
#include <QtNetwork/qtcpsocket.h>
#include <QtSql/qsqldatabase.h>
#include <QtSql/qsqlquery.h>
#include <functional>
#include <stdexcept>
#include <cstdio>
#include <cstdlib>

using namespace novelty;
namespace {
int checks = 0;
void require(bool value, const char *why) { ++checks; if (!value) throw std::runtime_error(why); }
void write(const QString &path, const QByteArray &bytes = {}) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "fixture directory");
    QFile file(path); require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "fixture write");
}
QByteArray read(const QString &path) {
    QFile file(path); if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(("Cannot read fixture: " + path).toStdString());
    ++checks; return file.readAll();
}
bool waitFor(const std::function<bool()> &condition, int timeout = 4000) {
    QElapsedTimer clock; clock.start();
    while (clock.elapsed() < timeout) { QCoreApplication::processEvents(); if (condition()) return true; QThread::msleep(10); }
    return condition();
}
template<class T> T *control(QDialog *dialog, const char *name) {
    auto result = dialog->findChild<T *>(name); require(result != nullptr, name); return result;
}
QComboBox *defaultRecipe(QDialog *d) { return control<QComboBox>(d, "defaultRecipe"); }
QComboBox *runner(QDialog *d) { return control<QComboBox>(d, "settingsRunner"); }
QTabWidget *tabs(QDialog *d) { return control<QTabWidget>(d, "settingsTabs"); }
void save(QDialog *d) { control<QDialogButtonBox>(d, "settingsButtons")->button(QDialogButtonBox::Save)->click(); }
void libraries(const QString &base, const QString &launcher, const QString &shots) {
    const auto a = base + "/A", b = base + "/B";
    write(a + "/First/game.exe");
    write(b + "/Second/game.exe");
    QString firstProfile;
    {
        Library first(a), second(b);
        first.import(discover(a), {}); second.import(discover(b), {});
        firstProfile = first.profileId();
    }
    const auto select = [](Window &win, const QString &key) {
        auto picker = win.findChild<QPushButton *>("libraryPicker");
        require(picker && picker->isVisible(), "library picker missing");
        auto menu = picker->menu();
        menu->popup(picker->mapToGlobal(QPoint(0, picker->height())));
        QCoreApplication::processEvents();
        menu->hide();
        for (auto action : menu->actions())
            if (action->data().toString() == key || action->objectName() == key) return action;
        throw std::runtime_error("Missing library action");
    };
    const auto inspect = [&](Window &win, const char *name, const std::function<void()> &trigger,
                             const std::function<void(QDialog *)> &test) {
        std::exception_ptr failure;
        bool handled = false;
        QTimer::singleShot(0, &win, [&] {
            auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            try {
                require(dialog && dialog->objectName() == name, "wrong library or Settings dialog");
                handled = true;
                test(dialog);
            } catch (...) { failure = std::current_exception(); }
            if (dialog && dialog->isVisible()) dialog->reject();
        });
        trigger();
        if (failure) std::rethrow_exception(failure);
        require(handled, "no dialog opened");
    };
    {
        Window win(a, launcher); win.show();
        auto add = select(win, "addLibraryAction");
        const auto clone = base + "/Clone";
        require(QDir().mkpath(clone + "/.novelty") &&
                QFile::copy(a + "/.novelty/library.sqlite", clone + "/.novelty/library.sqlite"), "copy fixture identity");
        inspect(win, "addLibraryDialog", [&] { add->trigger(); }, [&](QDialog *dialog) {
            auto preset = control<QComboBox>(dialog, "addLibraryRecipe");
            auto hint = control<QLabel>(dialog, "presetHint");
            require(preset->currentData() == "general-vn" && hint->text().contains("Tokyo"), "Add library should explain the VN default");
            control<QLineEdit>(dialog, "addLibraryPath")->setText(clone);
            require(!preset->isEnabled() && hint->isHidden(), "existing library should retain its own default");
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            require(dialog->isVisible() && loadAppSettings()["gamesRoot"] == a &&
                    !QFileInfo::exists(clone + "/.novelty/devices"), "duplicate profile activated");
        });
        inspect(win, "addLibraryDialog", [&] { add->trigger(); }, [&](QDialog *dialog) {
            control<QLineEdit>(dialog, "addLibraryPath")->setText(b);
            control<QLineEdit>(dialog, "addLibraryName")->setText("Japanese");
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            require(!dialog->isVisible(), "library add was rejected");
        });
        require(loadAppSettings()["gamesRoot"] == b && win.findChild<QPushButton *>("libraryPicker")->text() == "Japanese",
                "library registration or selection did not persist");
        inspect(win, "settingsDialog", [&] { win.findChild<QPushButton *>("settingsButton")->click(); }, [&](QDialog *dialog) {
            require(control<QLineEdit>(dialog, "settingsGamesFolder")->text() == b, "Settings did not use active library");
        });
        auto all = select(win, "allLibrariesAction");
        inspect(win, "allLibrariesDialog", [&] { all->trigger(); }, [&](QDialog *dialog) {
            auto grid = control<QListView>(dialog, "allLibrariesGrid");
            require(grid->model()->rowCount() == 2, "All libraries omitted a library");
            if (!shots.isEmpty()) dialog->grab().save(shots + "/libraries-all.png");
            control<QLineEdit>(dialog, "allLibrariesSearch")->setText("First");
            require(grid->model()->rowCount() == 1, "combined search");
            control<QPushButton>(dialog, "showInLibrary")->click();
        });
        require(loadAppSettings()["gamesRoot"] == a && win.findChild<QListView *>("gameGrid")->currentIndex().data() == "First",
                "wrong game or library after combined search");
    }
    require(QDir().rename(b, b + "-offline"), "simulate disconnected drive");
    {
        Window win({}, launcher); win.show();
        auto item = select(win, b);
        require(!item->isEnabled() && item->text().contains("Disconnected") && !QFileInfo::exists(b), "offline folder recreated");
        require(QDir().rename(b + "-offline", b), "simulate reconnect");
        auto back = select(win, b);
        if (!shots.isEmpty()) {
            win.resize(900, 620);
            QCoreApplication::processEvents();
            win.grab().save(shots + "/libraries-compact.png");
            win.resize(1280, 800);
            QCoreApplication::processEvents();
            win.grab().save(shots + "/libraries-wide.png");
        }
        require(back->isEnabled() && back->text().contains("Japanese"), "library did not reconnect");
        back->trigger();
        require(loadAppSettings()["gamesRoot"] == b, "hot switching after reconnect failed");
        auto manage = select(win, "manageLibrariesAction");
        inspect(win, "manageLibrariesDialog", [&] { manage->trigger(); }, [&](QDialog *dialog) {
            auto list = control<QListWidget>(dialog, "registeredLibraries");
            require(list->count() == 2 && !control<QPushButton>(dialog, "forgetLibrary")->isEnabled(), "active library removable");
            list->setCurrentRow(0);
            if (!shots.isEmpty()) dialog->grab().save(shots + "/libraries-manage.png");
            control<QPushButton>(dialog, "forgetLibrary")->click();
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        });
        require(readJson(appDataDirectory() + "/libraries.json")["libraries"].toArray().size() == 1 &&
                Library(a).profileId() == firstProfile && QFileInfo::exists(a + "/First/game.exe"), "forget modified library");
    }
}
void edit(Window &window, const std::function<void(QDialog *)> &action) {
    bool handled = false; std::exception_ptr failure;
    QTimer::singleShot(0, &window, [&] {
        auto dialog = window.findChild<QDialog *>("settingsDialog");
        handled = dialog != nullptr;
        if (!dialog) return;
        try { action(dialog); }
        catch (...) { failure = std::current_exception(); dialog->reject(); }
    });
    window.settings();
    if (failure) std::rethrow_exception(failure);
    require(handled, "Settings did not open");
}
void switchTo(QDialog *dialog, const QString &path, QMessageBox::StandardButton answer = QMessageBox::NoButton, bool throughSave = false) {
    bool answered = false;
    QTimer responder;
    QObject::connect(&responder, &QTimer::timeout, dialog, [&] {
        auto prompt = dialog->findChild<QMessageBox *>("settingsSwitchPrompt");
        if (!prompt || !prompt->isVisible()) return;
        const auto shots = qEnvironmentVariable("NOVELTY_SETTINGS_SCREENSHOTS");
        if (!shots.isEmpty()) prompt->grab().save(shots + "/switch-confirmation.png");
        responder.stop(); answered = true; prompt->button(answer == QMessageBox::NoButton ? QMessageBox::Cancel : answer)->click();
    });
    responder.start(10);
    control<QLineEdit>(dialog, "settingsGamesFolder")->setText(path);
    if (throughSave) save(dialog);
    else {
        QMetaObject::invokeMethod(control<QLineEdit>(dialog, "settingsGamesFolder"), "editingFinished", Qt::DirectConnection);
        QCoreApplication::processEvents();
    }
    responder.stop();
    require(answered == (answer != QMessageBox::NoButton), "unexpected save/discard prompt while switching libraries");
}
void capture(QDialog *dialog, const QString &directory, const QString &name) {
    if (directory.isEmpty()) return;
    require(QDir().mkpath(directory), "screenshot directory");
    QCoreApplication::processEvents(); require(dialog->grab().save(directory + '/' + name + ".png"), "screenshot save");
    const auto area = dialog->rect();
    for (auto button : dialog->findChildren<QPushButton *>()) if (button->isVisible()) {
        const auto bounds = QRect(button->mapTo(dialog, QPoint()), button->size());
        require(area.contains(bounds), "visible Settings button clipped outside dialog");
        auto text = button->text(); text.replace("&&", "&");
        require(button->width() >= QFontMetrics(button->font()).horizontalAdvance(text) + 12, "Settings button text clipped");
    }
}
void assertError(QDialog *dialog) {
    auto error = control<QLabel>(dialog, "settingsError");
    require(dialog->isVisible() && error->isVisible() && !error->text().isEmpty(), "failed Save must stay open with a visible error");
}
void uiAndPersistence(const QString &base, const QString &launcher, const QString &shots) {
    const auto root = base + "/Library"; require(QDir().mkpath(root), "library folder");
    Library library(root); auto initial = library.settings(); initial["umu"] = "/custom/umu"; initial["steam"] = "/custom/steam"; library.setSettings(initial);
    auto config = readJson(library.dataRoot() + "/settings.json"); config["default_recipe"] = "general-vn"; writeJson(library.dataRoot() + "/settings.json", config);
    loadLocalSettings(); const auto localBefore = read(appDataDirectory() + "/local-settings.json");
    Window window(root, launcher, QUrl("http://127.0.0.1:1/kana/")); window.show();
    edit(window, [&](QDialog *d) {
        require(tabs(d)->count() == 4 && tabs(d)->tabText(0) == "Library" && tabs(d)->tabText(1) == "Saves && Devices" &&
                tabs(d)->tabText(2) == "Compatibility" && tabs(d)->tabText(3) == "Advanced", "four Settings tabs/order");
        require(defaultRecipe(d)->currentData() == "general-vn", "manual library JSON not reflected in Settings");
        require(runner(d)->currentText() == "Automatic" && runnerChoice(runner(d)).isEmpty(), "unset Proton must display Automatic with empty semantics");
        require(control<QLineEdit>(d, "settingsUmu")->text() == "/custom/umu", "custom tool path missing");
        require(!control<QPushButton>(d, "migrateLegacyRuntime")->isVisible(), "managed library must hide legacy migration");
        const std::pair<int, const char *> placements[]{{0, "settingsGamesFolder"}, {0, "defaultRecipe"}, {0, "editRecipes"}, {0, "libraryHygieneButton"},
            {1, "saveServerEnabled"}, {1, "devicesSettings"}, {2, "settingsBackend"}, {2, "settingsRunner"},
            {2, "protonManager"}, {2, "getUmuSettings"}, {3, "settingsUmu"}, {3, "settingsSteam"}, {3, "exportLibraryPreset"}, {3, "importLibraryPreset"}};
        for (auto [index, name] : placements) require(tabs(d)->widget(index)->isAncestorOf(control<QWidget>(d, name)), "control is on the wrong Settings tab");
        const QStringList names{"library", "saves-devices", "compatibility", "advanced"};
        for (int i = 0; i < 4; ++i) { tabs(d)->setCurrentIndex(i); capture(d, shots, names[i]); }
        if (!shots.isEmpty()) {
            write(shots + "/verified-config/application-settings.json", read(appSettingsPath()));
            write(shots + "/verified-config/library-settings.json", read(library.dataRoot() + "/settings.json"));
        }
        tabs(d)->setCurrentIndex(1);
        require(!control<QWidget>(d, "saveServerFields")->isVisible(), "disabled sync fields must collapse");
        control<QCheckBox>(d, "saveServerEnabled")->setChecked(true);
        control<QLineEdit>(d, "saveServerUrl")->setText("https://saves.example.test");
        control<QLineEdit>(d, "saveServerToken")->setText("illustrative-token");
        capture(d, shots, "saves-devices-enabled");
        require(control<QLineEdit>(d, "saveServerToken")->echoMode() == QLineEdit::Password, "token is not masked");
        d->resize(740, 440);
        for (int i = 0; i < 4; ++i) { tabs(d)->setCurrentIndex(i); capture(d, shots, names[i] + "-compact"); }
        d->reject();
    });
    require(library.settings()["default_recipe"] == "general-vn" && !loadSaveServerConfig(library).enabled, "Cancel persisted pending fields");
    edit(window, [&](QDialog *d) {
        defaultRecipe(d)->setCurrentIndex(defaultRecipe(d)->findData("general-game"));
        auto external = readJson(library.dataRoot() + "/settings.json"); external["steam"] = "/changed/outside/Settings"; writeJson(library.dataRoot() + "/settings.json", external);
        save(d); require(!d->isVisible(), "valid Save did not close Settings");
    });
    const auto saved = library.settings();
    require(saved["default_recipe"] == "general-game" && saved["umu"] == "/custom/umu" && saved["steam"] == "/changed/outside/Settings" && saved["runner"] == "",
            "normal edit lost unrelated or externally updated JSON settings");
    require(read(appDataDirectory() + "/local-settings.json") == localBefore && !loadAppSettings()["autoGeUpdates"].toBool(), "normal Settings Save changed machine registrations or app update policy");
    edit(window, [&](QDialog *d) {
        require(control<QLineEdit>(d, "settingsSteam")->text() == "/changed/outside/Settings", "reopen did not reload authoritative JSON");
        defaultRecipe(d)->setCurrentIndex(-1); save(d); assertError(d); capture(d, shots, "validation-error");
        require(library.settings() == saved, "failed validation wrote settings");
        defaultRecipe(d)->setCurrentIndex(defaultRecipe(d)->findData("general-vn"));
        QLockFile lock(library.dataRoot() + "/mutation.lock"); require(lock.tryLock(), "settings lock fixture");
        save(d); assertError(d); require(library.settings() == saved, "failed settings write changed library JSON");
        lock.unlock(); save(d); require(!d->isVisible() && library.settings()["default_recipe"] == "general-vn", "Save retry did not recover");
    });
    const auto globalRunner = base + "/Global Proton"; write(globalRunner + "/proton", "fixture");
    edit(window, [&](QDialog *d) {
        control<QComboBox>(d, "settingsBackend")->setCurrentIndex(1); setRunnerChoice(runner(d), globalRunner); save(d);
    });
    const auto explicitRecipe = QJsonDocument(QJsonObject{{"schema", 1}, {"id", "specific"}, {"category", "visual_novel"},
        {"settings", QJsonObject{{"runner", "proton-experimental"}, {"backend", "umu"}, {"locale", "ja_JP.UTF-8"},
            {"environment", QJsonObject{{"TZ", "Asia/Tokyo"}, {"DXVK_HUD", "0"}}}}}}).toJson();
    saveRecipe(root, "games", explicitRecipe);
    write(root + "/Specific/game.exe"); write(root + "/Fallback/game.exe");
    library.import(discover(root), library.settings()["runner"].toString());
    Game specific, fallback;
    for (const auto &game : library.games()) {
        if (game.name == "Specific") { library.applyRecipe(game.id, "specific"); specific = library.game(game.id); }
        else fallback = game;
    }
    require(specific.recipeId == "specific" && specific.runnerSelector == "proton-experimental" && specific.backend == "umu" &&
            specific.locale == "ja_JP.UTF-8" && specific.environment.value("TZ") == "Asia/Tokyo" && specific.environment.value("DXVK_HUD") == "0",
            "manual game recipe application failed to apply standalone settings");
    require(fallback.recipeId == "general-vn" && fallback.runner == canonicalPath(globalRunner), "unset recipe Proton did not inherit the saved library default");
    specific.locale = "en_US.UTF-8"; specific.recipeOverrides["locale"] = specific.locale; library.save(specific);
    const auto gameBefore = library.game(specific.id).json(); const auto recipeBefore = read(recipePath(root, "games", "specific"));
    edit(window, [&](QDialog *d) { defaultRecipe(d)->setCurrentIndex(defaultRecipe(d)->findData("general-game")); save(d); });
    require(library.game(specific.id).json() == gameBefore && read(recipePath(root, "games", "specific")) == recipeBefore,
            "global Settings rewrote a game override or recipe JSON");
}
void switching(const QString &base, const QString &launcher, const QString &shots) {
    const auto a = base + "/First", b = base + "/Second"; require(QDir().mkpath(a) && QDir().mkpath(b), "switch folders");
    Library first(a), second(b);
    auto sa = first.settings(); sa["umu"] = "/first/umu"; sa["runner"] = "ge-proton-latest"; first.setSettings(sa);
    auto sb = second.settings(); sb["umu"] = "/second/umu"; sb["runner"] = "proton-experimental"; sb["default_recipe"] = "general-vn"; second.setSettings(sb);
    SaveServerConfig firstServer{false, QUrl("https://first.example.test"), "first-token", QUuid::createUuid().toString(QUuid::WithoutBraces)};
    SaveServerConfig secondServer{false, QUrl("https://second.example.test"), "second-token", QUuid::createUuid().toString(QUuid::WithoutBraces)};
    saveSaveServerConfig(first, firstServer); saveSaveServerConfig(second, secondServer);
    const auto secondBefore = read(second.dataRoot() + "/settings.json");
    Window window(a, launcher); window.show();
    const auto assertSecond = [&](QDialog *d) {
        require(defaultRecipe(d)->currentData() == "general-vn" && runnerChoice(runner(d)) == "proton-experimental" &&
                control<QLineEdit>(d, "settingsUmu")->text() == "/second/umu" && control<QLineEdit>(d, "saveServerToken")->text() == "second-token",
                "switch did not load target-owned defaults and private server settings");
    };
    edit(window, [&](QDialog *d) {
        switchTo(d, b); assertSecond(d); capture(d, shots, "pending-library-switch");
        require(loadAppSettings()["gamesRoot"] == a, "editing a Games folder persisted the app root before Save"); d->reject();
    });
    require(loadAppSettings()["gamesRoot"] == a && read(second.dataRoot() + "/settings.json") == secondBefore, "Cancel persisted a library switch");
    edit(window, [&](QDialog *d) {
        control<QLineEdit>(d, "settingsUmu")->setText("/pending/first");
        switchTo(d, b, QMessageBox::Cancel);
        require(control<QLineEdit>(d, "settingsGamesFolder")->text() == a && control<QLineEdit>(d, "settingsUmu")->text() == "/pending/first",
                "canceling a switch lost pending edits"); d->reject();
    });
    edit(window, [&](QDialog *d) {
        control<QLineEdit>(d, "settingsUmu")->setText("/discard/first"); switchTo(d, b, QMessageBox::Discard); assertSecond(d);
        require(first.settings()["umu"] == "/first/umu", "Discard saved the source library"); save(d);
    });
    require(loadAppSettings()["gamesRoot"] == b && read(second.dataRoot() + "/settings.json") == secondBefore && loadSaveServerConfig(second).token == "second-token",
            "saving a switch copied source settings into target");
    Window back(a, launcher); back.show();
    edit(back, [&](QDialog *d) {
        control<QLineEdit>(d, "settingsUmu")->setText("/saved/first"); switchTo(d, b, QMessageBox::Save); assertSecond(d);
        require(first.settings()["umu"] == "/saved/first" && loadAppSettings()["gamesRoot"] == a, "Save before switch did not target the source library");
        d->reject();
    });
    require(loadAppSettings()["gamesRoot"] == a && read(second.dataRoot() + "/settings.json") == secondBefore, "Cancel after explicit source save changed target/root");
    edit(back, [&](QDialog *d) {
        control<QLineEdit>(d, "settingsUmu")->setText("/discard/on-save"); switchTo(d, b, QMessageBox::Discard, true);
        require(!d->isVisible(), "Save with a changed folder did not complete");
    });
    require(loadAppSettings()["gamesRoot"] == b && first.settings()["umu"] == "/saved/first" && read(second.dataRoot() + "/settings.json") == secondBefore,
            "folder plus other edits were silently lost or leaked across libraries");
    Window newFolder(a, launcher); newFolder.show(); const auto fresh = base + "/New Games";
    edit(newFolder, [&](QDialog *d) { switchTo(d, fresh); require(defaultRecipe(d)->currentData() == "general-game", "new folder changed bundled fallback"); d->reject(); });
    require(!QFileInfo::exists(fresh), "Cancel initialized a new selected folder");
    edit(newFolder, [&](QDialog *d) { switchTo(d, fresh); defaultRecipe(d)->setCurrentIndex(defaultRecipe(d)->findData("general-vn")); save(d); });
    Library initialized(fresh); require(initialized.settings()["default_recipe"] == "general-vn" && loadAppSettings()["gamesRoot"] == canonicalPath(fresh), "new library settings were not committed");
    const auto broken = base + "/Incomplete"; write(broken + "/.novelty/keep.txt", "keep");
    edit(newFolder, [&](QDialog *d) {
        switchTo(d, broken); assertError(d); require(read(broken + "/.novelty/keep.txt") == "keep" && !QFileInfo::exists(broken + "/.novelty/library.sqlite"), "invalid library was initialized");
        control<QLineEdit>(d, "settingsGamesFolder")->setText(fresh); save(d);
    });
    Window persistence(a, launcher); persistence.show();
    edit(persistence, [&](QDialog *d) {
        switchTo(d, b); QLockFile lock(appSettingsPath() + ".lock"); require(lock.tryLock(), "app root lock fixture");
        save(d); assertError(d); require(loadAppSettings()["gamesRoot"] == a, "failed root persistence changed the active root");
        lock.unlock(); save(d); require(!d->isVisible() && loadAppSettings()["gamesRoot"] == b, "library switch persistence retry failed");
    });
    const auto missing = base + "/Unavailable"; setAppSetting("gamesRoot", missing);
    Window unavailable({}, launcher); unavailable.show();
    edit(unavailable, [&](QDialog *d) {
        save(d); assertError(d); require(!QFileInfo::exists(missing), "Settings recreated a missing remembered library");
        switchTo(d, a); save(d); require(!d->isVisible(), "unavailable-library Settings could not select an available library");
    });
}
struct Server {
    QTemporaryDir directory; QProcess process; SaveServerConfig config; quint16 port = 0;
    explicit Server(const QString &binary) {
        QTcpServer reservation; require(reservation.listen(QHostAddress::LocalHost), "server fixture cannot reserve localhost port");
        port = reservation.serverPort(); reservation.close(); process.start(binary, {"--data", directory.path(), "--port", QString::number(port)});
        require(process.waitForStarted(), "server start");
        require(waitFor([&] { QTcpSocket probe; probe.connectToHost(QHostAddress::LocalHost, port); return probe.waitForConnected(25); }), "server listen");
        config.enabled = true; config.url = QUrl("http://127.0.0.1:" + QString::number(port));
        config.token = read(directory.path() + "/access.token").trimmed(); config.serverId = SaveServerClient(config.url, config.token).identity();
    }
    ~Server() { process.kill(); process.waitForFinished(1000); }
};
void serverSettings(const QString &base, const QString &launcher, const QString &serverBinary) {
    const auto root = base + "/Library"; require(QDir().mkpath(root), "server library"); Library library(root);
    Server server(serverBinary); auto disabled = server.config; disabled.enabled = false; saveSaveServerConfig(library, disabled);
    Window window(root, launcher); window.show();
    edit(window, [&](QDialog *d) {
        tabs(d)->setCurrentIndex(1); require(!control<QWidget>(d, "saveServerFields")->isVisible(), "saved disabled server fields not collapsed");
        require(control<QLineEdit>(d, "saveServerToken")->text().toLatin1() == server.config.token, "disabled server credentials lost on load");
        control<QCheckBox>(d, "saveServerEnabled")->setChecked(true); save(d); require(!d->isVisible(), "valid server enable failed");
    });
    auto enabled = loadSaveServerConfig(library);
    require(enabled.enabled && enabled.token == server.config.token && enabled.serverId == server.config.serverId, "server enabling did not verify/persist identity");
    edit(window, [&](QDialog *d) { control<QCheckBox>(d, "saveServerEnabled")->setChecked(false); save(d); });
    auto off = loadSaveServerConfig(library); require(!off.enabled && off.url == enabled.url && off.token == enabled.token && off.serverId == enabled.serverId, "disabling sync cleared server configuration");
    edit(window, [&](QDialog *d) {
        control<QCheckBox>(d, "saveServerEnabled")->setChecked(true); control<QLineEdit>(d, "saveServerToken")->setText("wrong-token");
        defaultRecipe(d)->setCurrentIndex(defaultRecipe(d)->findData("general-vn")); save(d); assertError(d);
        require(!loadSaveServerConfig(library).enabled && library.settings()["default_recipe"] == "general-game", "failed authentication partially saved form values"); d->reject();
    });
    auto unexpected = off; unexpected.serverId = QUuid::createUuid().toString(QUuid::WithoutBraces); saveSaveServerConfig(library, unexpected);
    edit(window, [&](QDialog *d) {
        control<QCheckBox>(d, "saveServerEnabled")->setChecked(true); save(d); assertError(d);
        require(control<QLabel>(d, "settingsError")->text().contains("identity changed") && !loadSaveServerConfig(library).enabled,
                "changed server identity was silently trusted"); d->reject();
    });
    saveSaveServerConfig(library, off);
    edit(window, [&](QDialog *d) {
        control<QCheckBox>(d, "saveServerEnabled")->setChecked(true); d->reject();
    });
    require(!loadSaveServerConfig(library).enabled, "Cancel enabled sync");
    const auto credentials = QDir(appDataDirectory() + "/server-profiles").entryList({"*.json"}, QDir::Files);
    require(!credentials.isEmpty(), "private profile file missing");
    for (const auto &name : credentials) require(!(QFileInfo(appDataDirectory() + "/server-profiles/" + name).permissions() &
        (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)), "credential permissions are not private");
}
void operationsAndPresets(const QString &base, const QString &launcher, const QString &shots) {
    const auto root = base + "/Library"; require(QDir().mkpath(root), "operations library"); Library library(root);
    cacheGeCatalog(root, {{"GE-Proton11-7", "2026-01-01", 1234}});
    Window window(root, launcher); window.show();
    edit(window, [&](QDialog *d) {
        for (const auto &pair : {std::pair{"editRecipes", "recipesDialog"}, {"libraryHygieneButton", "libraryHygieneDialog"},
                                 {"devicesSettings", "devicesDialog"},
                                 {"protonManager", "protonManagerDialog"}, {"getUmuSettings", "umuInstallerDialog"}}) {
            bool opened = false;
            QTimer::singleShot(0, d, [&] { auto child = window.findChild<QDialog *>(pair.second); opened = child != nullptr; if (child) child->reject(); });
            control<QPushButton>(d, pair.first)->click(); QCoreApplication::processEvents(); require(opened, "independent management action did not open");
        }
        d->reject();
    });
    const auto presetPath = base + "/preset.json";
    write(presetPath, QJsonDocument(QJsonObject{{"schema", 1}, {"id", "test-library"},
        {"settings", QJsonObject{{"default_game_preset", "general-vn"}, {"default_runner", "proton-experimental"}}}}).toJson());
    edit(window, [&](QDialog *d) {
        bool fileChosen = false, confirmed = false;
        QTimer responder;
        QObject::connect(&responder, &QTimer::timeout, d, [&] {
            if (auto picker = d->findChild<QFileDialog *>(); picker && picker->isVisible()) { fileChosen = true; picker->selectFile(presetPath); static_cast<QDialog *>(picker)->accept(); }
            else if (auto prompt = d->findChild<QMessageBox *>(); prompt && prompt->isVisible()) { confirmed = true; prompt->button(QMessageBox::Yes)->click(); }
        });
        responder.start(10); control<QPushButton>(d, "importLibraryPreset")->click(); responder.stop();
        require(fileChosen, "library preset file picker did not open");
        require(confirmed, "library preset was rejected before confirmation");
        require(defaultRecipe(d)->currentData() == "general-vn", "preset did not load the pending recipe");
        require(runnerChoice(runner(d)) == "proton-experimental", "preset did not preserve the pending runner alias");
        require(library.settings()["default_recipe"] == "general-game", "import persisted without Save"); d->reject();
    });
    require(library.settings()["default_recipe"] == "general-game", "Cancel after import persisted preset");
    const auto exported = base + "/exported.json";
    edit(window, [&](QDialog *d) {
        defaultRecipe(d)->setCurrentIndex(defaultRecipe(d)->findData("general-vn"));
        bool idChosen = false, fileChosen = false, acknowledged = false;
        QTimer responder;
        QObject::connect(&responder, &QTimer::timeout, d, [&] {
            if (auto picker = d->findChild<QFileDialog *>(); picker && picker->isVisible()) { fileChosen = true; picker->selectFile(exported); static_cast<QDialog *>(picker)->accept(); }
            else if (auto prompt = d->findChild<QMessageBox *>(); prompt && prompt->isVisible()) { acknowledged = true; prompt->button(QMessageBox::Ok)->click(); }
            else for (auto child : d->findChildren<QDialog *>()) if (child->isVisible() && child->windowTitle() == "Export library preset") { idChosen = true; child->findChild<QLineEdit *>()->setText("my-library"); child->accept(); break; }
        });
        responder.start(10); control<QPushButton>(d, "exportLibraryPreset")->click(); responder.stop();
        require(idChosen && fileChosen && acknowledged && parseLibraryPreset(read(exported))["settings"].toObject()["default_game_preset"] == "general-game", "export did not use saved, sanitized defaults"); d->reject();
    });
    const auto connection = QUuid::createUuid().toString();
    { auto db = QSqlDatabase::addDatabase("QSQLITE", connection); db.setDatabaseName(library.dataRoot() + "/library.sqlite"); require(db.open(), "legacy fixture db");
      QSqlQuery query(db); require(query.exec("DELETE FROM settings WHERE key='runtime_storage'"), "legacy fixture update"); db.close(); }
    QSqlDatabase::removeDatabase(connection);
    edit(window, [&](QDialog *d) { tabs(d)->setCurrentIndex(3); require(control<QPushButton>(d, "migrateLegacyRuntime")->isVisible(), "legacy migration not shown when applicable"); capture(d, shots, "advanced-legacy"); d->reject(); });
}
}
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs); QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("NoveltySettingsTests"); QCoreApplication::setApplicationName("NoveltySettingsTests");
    if (argc != 3) return 2;
    QTemporaryDir temporary;
    QTimer watchdog; watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &app, [&] {
        const auto modal = QApplication::activeModalWidget();
        std::fprintf(stderr, "FAIL: Settings fixture stalled in %s\n", modal ? qPrintable(modal->windowTitle()) : "no dialog");
        std::_Exit(2);
    });
    watchdog.start(45000);
    try {
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temporary.path() + "/app")); setAppSetting("autoGeUpdates", false);
        const auto base = temporary.path(), launcher = QString::fromLocal8Bit(argv[1]), server = QString::fromLocal8Bit(argv[2]);
        const auto shots = qEnvironmentVariable("NOVELTY_SETTINGS_SCREENSHOTS");
        uiAndPersistence(base + "/Persistence", launcher, shots);
        switching(base + "/Switching", launcher, shots);
        operationsAndPresets(base + "/Operations", launcher, shots);
        serverSettings(base + "/Server", launcher, server);
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(base + "/picker-config"));
        setAppSetting("autoGeUpdates", false);
        libraries(base + "/Libraries", launcher, shots);
        std::printf("PASS: %d Settings layout, JSON, switching, cancel/retry, presets, tools and authenticated-server checks\n", checks); return 0;
    } catch (const std::exception &failure) { std::fprintf(stderr, "FAIL: %s\n", failure.what()); return 1; }
}
