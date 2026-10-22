#include "window.h"
#include "library_setup.h"
#include "app_settings.h"
#include "recipes.h"
#include "saves.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qpushbutton.h>
#include <QtCore/qdir.h>
#include <QtCore/qdiriterator.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qlockfile.h>
#include <QtCore/qprocess.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qthread.h>
#include <QtCore/qtimer.h>
#include <QtGui/qimage.h>
#include <functional>
#include <cstdio>
#include <stdexcept>

using namespace novelty;
namespace {
int checks = 0;
void require(bool condition, const char *message) { ++checks; if (!condition) throw std::runtime_error(message); }
void write(const QString &path, const QByteArray &bytes = {}) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "fixture directory");
    QFile file(path); require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "fixture file");
}
QByteArray read(const QString &path) {
    QFile file(path); require(file.open(QIODevice::ReadOnly), "read fixture"); return file.readAll();
}
bool waitFor(const std::function<bool()> &condition, int timeout = 7000) {
    QElapsedTimer clock; clock.start();
    while (clock.elapsed() < timeout) { QCoreApplication::processEvents(); if (condition()) return true; QThread::msleep(10); }
    return condition();
}
void rejects(const std::function<void()> &work) {
    bool failed = false; try { work(); } catch (const std::exception &) { failed = true; }
    require(failed, "invalid setup was accepted");
}
void freshApp(const QString &path) {
    qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(path));
    setAppSetting("autoGeUpdates", false);
}
void welcome(Window &window, const std::function<void(QDialog *)> &action, bool automatic = true) {
    bool handled = false; std::exception_ptr failure;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &window, [&] {
        auto dialog = window.findChild<QDialog *>("welcomeDialog");
        if (handled || !dialog || !dialog->isVisible()) return;
        handled = true; timer.stop();
        try { action(dialog); }
        catch (...) { failure = std::current_exception(); dialog->reject(); }
    });
    timer.start(10);
    if (automatic) require(waitFor([&] { return handled; }), "welcome did not open on first launch");
    else window.firstRunSetup();
    if (failure) std::rethrow_exception(failure);
    require(handled, "welcome action was not handled");
}
QLineEdit *folder(QDialog *dialog) { return dialog->findChild<QLineEdit *>("welcomeGamesFolder"); }
QComboBox *recipe(QDialog *dialog) { return dialog->findChild<QComboBox *>("welcomeDefaultRecipe"); }
void start(QDialog *dialog) { dialog->findChild<QPushButton *>("welcomeGetStarted")->click(); }
void screenshot(QWidget *widget, const QString &directory, const QString &name) {
    if (directory.isEmpty()) return;
    require(QDir().mkpath(directory), "screenshot directory");
    require(widget->grab().save(directory + '/' + name + ".png"), "save screenshot");
}
void assertStructure(const Library &library, const QString &chosen) {
    for (const auto &name : {"library.sqlite", "settings.json", "recipes/catalog-v2", "runtime-appids.json",
                            "recipes/general/general-game.json", "recipes/general/general-vn.json"})
        require(QFileInfo::exists(library.dataRoot() + '/' + name), "normal library structure missing");
    require(readJson(library.dataRoot() + "/settings.json")["default_recipe"] == chosen, "selected recipe missing from authoritative JSON");
    require(loadAppSettings()["gamesRoot"] == library.root(), "application JSON did not remember Games folder");
}
void freshAndCancel(const QString &base, const QString &launcher, const QString &shots) {
    freshApp(base + "/app");
    Window window({}, launcher, QUrl("http://127.0.0.1:1/kana/")); window.show();
    const auto cancelled = base + "/Cancelled";
    welcome(window, [&](QDialog *dialog) {
        require(dialog->windowTitle() == "Welcome to Novelty", "welcome title");
        require(folder(dialog)->text() == QDir::homePath() + "/Games", "Games suggestion");
        require(recipe(dialog)->count() == 2 && recipe(dialog)->currentText() == "Visual Novel" &&
                recipe(dialog)->currentData() == "general-vn", "Visual Novel must be selected by default");
        require(dialog->findChild<QLabel *>("welcomeSubtitle")->text() == "Choose where to keep your games.", "welcome subtitle");
        screenshot(dialog, shots, "welcome");
        dialog->resize(480, dialog->height()); screenshot(dialog, shots, "welcome-compact");
        folder(dialog)->setText(cancelled); dialog->reject();
    });
    require(!QFileInfo::exists(cancelled) && loadAppSettings()["gamesRoot"] == "", "cancel created a folder or remembered a root");
    require(window.findChild<QLabel *>("gamesFolderLink")->text().contains("Get started"), "cancel must leave a visible setup entry point");
    const auto root = base + "/New folder 日本語/Nested Games";
    // Re-enter through the same Settings action users have in the empty window.
    QTimer action;
    bool retried = false;
    QObject::connect(&action, &QTimer::timeout, &window, [&] {
        auto dialog = window.findChild<QDialog *>("welcomeDialog");
        if (!dialog || !dialog->isVisible()) return;
        action.stop(); retried = true; folder(dialog)->setText(root); start(dialog);
    });
    action.start(10); window.settings();
    require(retried && !window.findChild<QDialog *>("welcomeDialog"), "Settings did not restart setup after cancellation");
    Library library(root); assertStructure(library, "general-vn");
    bool addGamesGuidance = false;
    for (const auto label : window.findChildren<QLabel *>())
        if (label->text() == "Use Add game to select a folder or run an installer.") addGamesGuidance = true;
    require(addGamesGuidance, "configured empty library must point to Add game");
    if (!shots.isEmpty()) {
        write(shots + "/verified-structure/application-settings.json", read(appSettingsPath()));
        write(shots + "/verified-structure/library-settings.json", read(library.dataRoot() + "/settings.json"));
        QStringList paths;
        QDirIterator files(library.dataRoot(), QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (files.hasNext()) paths.append(QDir(root).relativeFilePath(files.next()));
        paths.sort(); write(shots + "/verified-structure/library-tree.txt", (paths.join('\n') + '\n').toUtf8());
        write(shots + "/verified-structure/general-vn.json", read(library.dataRoot() + "/recipes/general/general-vn.json"));
        write(shots + "/verified-structure/general-game.json", read(library.dataRoot() + "/recipes/general/general-game.json"));
    }
    require(defaultLibrarySettings()["default_recipe"] == "general-game", "bundled fallback configuration changed");
    screenshot(&window, shots, "ready");
    Window reopened({}, launcher); reopened.show(); QCoreApplication::processEvents();
    require(!reopened.findChild<QDialog *>("welcomeDialog"), "restart repeated onboarding");
}
void newLibraries(const QString &base, const QString &launcher) {
    for (const bool withGames : {false, true}) for (const auto &choice : {QString("general-vn"), QString("general-game")}) {
        const auto path = base + '/' + choice + (withGames ? "-populated" : "-empty");
        freshApp(path + "-app"); require(QDir().mkpath(path), "existing empty folder fixture");
        if (withGames) write(path + "/Ordinary game/game.exe", "fixture");
        Window window({}, launcher, QUrl("http://127.0.0.1:1/kana/")); window.show();
        welcome(window, [&](QDialog *dialog) {
            folder(dialog)->setText(path); recipe(dialog)->setCurrentIndex(recipe(dialog)->findData(choice)); start(dialog);
            require(!dialog->isVisible(), "successful setup must close welcome");
            require(readJson(path + "/.novelty/settings.json")["default_recipe"] == choice,
                    "chosen default must be durable before the first scan event");
        });
        Library library(path); assertStructure(library, choice);
        if (withGames) {
            require(waitFor([&] { return library.games().size() == 1; }), "normal discovery did not import existing game folders");
            const auto game = library.games().first();
            require(game.recipeId == choice && game.locale == (choice == "general-vn" ? "ja_JP.UTF-8" : ""),
                    "first discovery imported using the wrong recipe");
        }
    }
}
void existingLibrary(const QString &base, const QString &launcher, const QString &shots) {
    const auto root = base + "/Library";
    write(root + "/Existing game/game.exe", "fixture");
    QString id, profile;
    QByteArray settings, savedRecipe, saveSettings, gameData;
    {
        Library library(root); auto config = library.settings();
        config["default_recipe"] = "general-game"; config["runner"] = "custom-proton"; config["umu"] = "/custom/umu"; library.setSettings(config);
        library.import(discover(root), {}); auto game = library.games().first(); id = game.id; profile = library.profileId();
        game.locale = "en_US.UTF-8"; game.recipeOverrides["locale"] = "en_US.UTF-8"; library.save(game);
        auto saves = loadSaveConfig(library, id); saves.mappings = {{"game", "saves"}}; saveSaveConfig(library, id, saves);
        write(library.dataRoot() + "/recipes/games/manual.json", R"({"schema":1,"id":"manual","name":"My recipe","settings":{"locale":"de_DE.UTF-8"}})");
        settings = read(library.dataRoot() + "/settings.json"); savedRecipe = read(library.dataRoot() + "/recipes/games/manual.json");
        saveSettings = read(library.gamePath(id, "saves.json"));
        gameData = QJsonDocument(library.game(id).json()).toJson();
    }
    freshApp(base + "/new-app");
    Window window({}, launcher, QUrl("http://127.0.0.1:1/kana/")); window.show();
    welcome(window, [&](QDialog *dialog) {
        folder(dialog)->setText(root);
        require(!recipe(dialog)->isEnabled() && dialog->findChild<QLabel *>("welcomeExisting")->isVisible(), "existing library settings retention must be visible");
        require(recipe(dialog)->currentData() == "general-vn", "fixture should attempt to open with the different wizard default");
        screenshot(dialog, shots, "existing-library"); start(dialog);
        require(!dialog->isVisible(), "existing library did not open");
    });
    Library library(root);
    require(library.profileId() == profile && library.games().size() == 1 && library.game(id).id == id, "existing database identity or games changed");
    require(read(library.dataRoot() + "/settings.json") == settings && read(library.dataRoot() + "/recipes/games/manual.json") == savedRecipe,
            "onboarding overwrote existing library settings or recipes");
    require(read(library.gamePath(id, "saves.json")) == saveSettings &&
            QJsonDocument(library.game(id).json()).toJson() == gameData, "existing save configuration or game overrides changed");
    require(loadAppSettings()["gamesRoot"] == canonicalPath(root), "existing library root not remembered");
}
void invalidAndRetry(const QString &base, const QString &launcher, const QString &shots) {
    freshApp(base + "/app");
    const auto invalid = base + "/Not a directory"; write(invalid, "keep me");
    const auto partial = base + "/Incomplete"; write(partial + "/.novelty/personal.txt", "keep this too");
    const auto readonly = base + "/Read only"; require(QDir().mkpath(readonly), "readonly directory");
    require(QFile::setPermissions(readonly, QFile::ReadOwner | QFile::ExeOwner), "readonly permissions");
    Window window({}, launcher); window.show();
    welcome(window, [&](QDialog *dialog) {
        for (const auto &path : {invalid, partial, readonly, QString("relative/path"), QString()}) {
            folder(dialog)->setText(path); start(dialog);
            require(dialog->isVisible() && dialog->findChild<QLabel *>("welcomeError")->isVisible() &&
                    !dialog->findChild<QLabel *>("welcomeError")->text().isEmpty(), "failed setup must stay open with an inline error");
            require(loadAppSettings()["gamesRoot"] == "", "failed setup remembered its Games folder");
            if (path == partial) screenshot(dialog, shots, "invalid-library");
        }
        require(read(invalid) == "keep me" && read(partial + "/.novelty/personal.txt") == "keep this too" &&
                !QFileInfo::exists(partial + "/.novelty/library.sqlite"), "invalid existing content was changed");
        folder(dialog)->setText(base + "/Corrected"); start(dialog); require(!dialog->isVisible(), "corrected path could not retry");
    });
    require(QFile::setPermissions(readonly, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner), "restore permissions");
    const auto broken = base + "/Corrupt";
    { require(QDir().mkpath(broken), "corrupt fixture root"); Library library(broken); }
    write(broken + "/.novelty/library.sqlite", "not SQLite");
    rejects([&] { prepareSetupLibrary(broken, "general-vn"); });
    require(read(broken + "/.novelty/library.sqlite") == "not SQLite", "corrupt database overwritten");
    const auto linked = base + "/Linked"; require(QDir().mkpath(linked), "symlink fixture root");
    require(QFile::link(partial + "/.novelty", linked + "/.novelty"), "symlink fixture");
    rejects([&] { prepareSetupLibrary(linked, "general-vn"); });
    require(!QFileInfo::exists(partial + "/.novelty/library.sqlite"), "setup followed a metadata symlink");
}
void persistenceFailure(const QString &base, const QString &launcher) {
    freshApp(base + "/app");
    Window window({}, launcher); window.show();
    welcome(window, [&](QDialog *dialog) {
        const auto root = base + "/Games"; folder(dialog)->setText(root);
        QLockFile lock(appSettingsPath() + ".lock"); require(lock.tryLock(), "app settings contention fixture");
        start(dialog);
        require(dialog->isVisible() && dialog->findChild<QLabel *>("welcomeError")->isVisible() && loadAppSettings()["gamesRoot"] == "",
                "failed settings persistence must not complete setup");
        require(readJson(root + "/.novelty/settings.json")["default_recipe"] == "general-vn", "failed app save lost initialized library settings");
        lock.unlock(); start(dialog);
        require(!dialog->isVisible() && loadAppSettings()["gamesRoot"] == canonicalPath(root), "retry after persistence failure");
    });
}
void unavailable(const QString &base, const QString &launcher) {
    freshApp(base + "/app");
    const auto root = base + "/Unavailable"; setAppSetting("gamesRoot", root);
    {
        Window window({}, launcher); window.show(); QCoreApplication::processEvents();
        require(!window.findChild<QDialog *>("welcomeDialog") && loadAppSettings()["gamesRoot"] == root && !QFileInfo::exists(root),
                "missing remembered library triggered onboarding or was recreated");
        require(window.findChild<QLabel *>("libraryNotice")->text().contains("Reconnect"), "missing remembered library needs a reconnection error");
        require(QDir().mkpath(root), "empty mountpoint fixture"); window.scan(); QCoreApplication::processEvents();
        require(!QFileInfo::exists(root + "/.novelty") && !window.findChild<QDialog *>("welcomeDialog"), "empty remembered mountpoint was reinitialized");
        { Library restored(root); }
        window.scan(); require(waitFor([&] { return window.findChild<QLabel *>("libraryNotice")->text().contains("0 games"); }), "reconnected library did not reopen");
    }
}
void launchProcess(const QString &launcher, const QString &appData, const QStringList &arguments, bool success = true) {
    QProcess process; auto env = QProcessEnvironment::systemEnvironment();
    env.insert("NOVELTY_TEST_APP_DATA_DIR", appData); env.insert("XDG_CONFIG_HOME", appData + "/legacy-config");
    env.insert("QT_QPA_PLATFORM", "offscreen"); process.setProcessEnvironment(env);
    process.start(launcher, arguments); require(process.waitForStarted() && process.waitForFinished(8000), "startup process timed out");
    if ((process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) != success)
        throw std::runtime_error(("startup process failed: " + process.readAllStandardError()).constData());
}
void startupProcesses(const QString &base, const QString &launcher) {
    const auto clean = base + "/clean-app"; freshApp(clean);
    launchProcess(launcher, clean, {"--screenshot", base + "/first.png"});
    require(QImage(base + "/first.png").width() < 800 && loadAppSettings()["gamesRoot"] == "", "real clean startup did not show welcome");
    const auto explicitRoot = base + "/Explicit"; require(QDir().mkpath(explicitRoot), "explicit root fixture");
    launchProcess(launcher, clean, {"--root", explicitRoot, "--screenshot", base + "/explicit.png"});
    require(QImage(base + "/explicit.png").width() >= 900 && loadAppSettings()["gamesRoot"] == canonicalPath(explicitRoot), "explicit --root unexpectedly showed onboarding");
    require(readJson(explicitRoot + "/.novelty/settings.json")["default_recipe"] == "general-game", "explicit CLI root changed its bundled fallback");
    launchProcess(launcher, clean, {"--screenshot", base + "/restart.png"});
    require(QImage(base + "/restart.png").width() >= 900, "real configured restart repeated onboarding");
    const auto missing = base + "/Missing"; setAppSetting("gamesRoot", missing);
    launchProcess(launcher, clean, {"--screenshot", base + "/missing.png"});
    require(QImage(base + "/missing.png").width() >= 900 && loadAppSettings()["gamesRoot"] == missing && !QFileInfo::exists(missing),
            "real unavailable-library restart reset configuration");
    launchProcess(launcher, clean, {"--root", explicitRoot, "--screenshot", base + "/saved-root.png"});
    require(loadAppSettings()["gamesRoot"] == missing, "explicit GUI root overrode an authoritative remembered root");
    const auto headlessApp = base + "/headless-app"; freshApp(headlessApp);
    launchProcess(launcher, headlessApp, {"--root", explicitRoot, "--list"});
    require(loadAppSettings()["gamesRoot"] == "", "headless command configured GUI onboarding");
    launchProcess(launcher, headlessApp, {"--list"}, false);
}
}
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("NoveltyOnboardingTests"); QCoreApplication::setApplicationName("NoveltyOnboardingTests");
    if (argc != 2) return 2;
    QTemporaryDir temporary;
    try {
        const auto base = temporary.path(); const auto launcher = QString::fromLocal8Bit(argv[1]);
        const auto shots = qEnvironmentVariable("NOVELTY_ONBOARDING_SCREENSHOTS");
        freshAndCancel(base + "/Fresh", launcher, shots);
        newLibraries(base + "/Choices", launcher);
        existingLibrary(base + "/Existing", launcher, shots);
        invalidAndRetry(base + "/Errors", launcher, shots);
        persistenceFailure(base + "/Persistence", launcher);
        unavailable(base + "/Remembered", launcher);
        startupProcesses(base + "/Startup", launcher);
        std::printf("PASS: %d first-run, discovery, preservation, failure/retry and real startup checks\n", checks); return 0;
    } catch (const std::exception &error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
