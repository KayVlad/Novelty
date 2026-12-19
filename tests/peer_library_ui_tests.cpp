#include "window.h"
#include "runner_fixture.h"
#include "app_settings.h"
#include "lan_connection.h"
#include "lan_workers.h"
#include "metadata.h"
#include "saves.h"
#include "playtime.h"
#include <QtCore/quuid.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qcombobox.h>
#include "setup.h"
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qtableview.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qlabel.h>
#include <QtGui/qaction.h>
#include <QtGui/qpainter.h>
#include <QtGui/qevent.h>
#include <QtCore/qdir.h>
#include <QtCore/qfile.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qsettings.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qthread.h>
#include <QtNetwork/qhostaddress.h>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace novelty;
static void require(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
static void file(const QString &path, const QByteArray &bytes = {}) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "fixture directory");
    QFile f(path); require(f.open(QIODevice::WriteOnly), "fixture file"); f.write(bytes);
}
static bool waitFor(const std::function<bool()> &test, int limit = 10000) {
    QElapsedTimer clock; clock.start();
    while (clock.elapsed() < limit) { QCoreApplication::processEvents(); if (test()) return true; QThread::msleep(10); }
    return false;
}
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc < 2) return 1;
    QTemporaryDir temp;
    if (!temp.isValid()) return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path() + "/settings");
    QCoreApplication::setOrganizationName("NoveltyPeerTests"); QCoreApplication::setApplicationName("NoveltyPeerTests");
    qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temp.path()));
    setAppSetting("autoGeUpdates", false);
    QTimer watchdog; watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &app, [&] {
        for (auto widget : QApplication::topLevelWidgets()) if (widget->isVisible())
            for (auto label : widget->findChildren<QLabel *>()) std::fprintf(stderr, "%s\n", qPrintable(label->text()));
        std::fprintf(stderr, "FAIL: peer library fixture timed out\n"); std::_Exit(2);
    });
    watchdog.start(25000);
    try {
        const auto sourceRoot = temp.path() + "/source", targetRoot = temp.path() + "/target";
        QDir().mkpath(sourceRoot); QDir().mkpath(targetRoot);
        Library source(sourceRoot), target(targetRoot);
        // The source environment overrides the receiver default and completes
        // local preparation automatically without starting the game.
        const auto runner = target.dataRoot() + "/runners/GE-Proton11-7";
        file(runner + "/proton");
        managedRunnerFixture(runner);
        file(runner + "/toolmanifest.vdf", "\"require_tool_appid\" \"4183110\"");
        const auto umu = temp.path() + "/umu";
        file(umu, "#!/bin/sh\n"
             "case \"$WINEPREFIX\" in *runtime-probe-*)\n"
             "  [ -z \"$UMU_ZENITY\" ] || exit 1\n"
             "  mkdir -p \"$UMU_FOLDERS_PATH/umu/steamrt4\"\n"
             "  touch \"$UMU_FOLDERS_PATH/umu/steamrt4/.installed.ok\" \"$UMU_FOLDERS_PATH/umu/steamrt4/_v2-entry-point\";;\n"
             "esac\nmkdir -p \"$WINEPREFIX\"\ntouch \"$WINEPREFIX/system.reg\"\n"
             "if [ \"$2\" != \"/c\" ]; then touch \"$WINEPREFIX/played\"; fi\n");
        QFile::setPermissions(umu, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        target.setSettings({{"umu", umu}, {"runner", runner}});
        const auto sourceRunner = source.dataRoot() + "/runners/GE-Proton11-6";
        managedRunnerFixture(sourceRunner);
        file(sourceRunner + "/toolmanifest.vdf", "\"require_tool_appid\" \"4183110\"");
        source.setSettings({{"umu", umu}, {"runner", sourceRunner}, {"default_recipe", "general-vn"}});
        file(source.dataRoot() + "/runtime/umu/steamrt4/.installed.ok", "ready");
        file(source.dataRoot() + "/runtime/umu/steamrt4/_v2-entry-point", "runtime");

        for (const auto &name : {"First", "Second"}) {
            const auto folder = sourceRoot + '/' + name;
            file(folder + "/game.exe", "game asset"); file(folder + "/save/slot.dat", "private progress");
            source.import({inspect(folder)}, sourceRunner);
        }
        QImage artwork(120, 168, QImage::Format_RGB32); artwork.fill(QColor("#e04020"));
        for (const auto &game : source.games()) {
            source.setMetadata(game.id, {{"title", game.name}, {"description", "Peer preview description"}});
            const auto cover = metadataCoverPath(source.dataRoot(), game.id);
            QDir().mkpath(QFileInfo(cover).absolutePath()); require(artwork.save(cover), "fixture artwork");
            auto config = loadSaveConfig(source, game.id); config.mappings = {{"game", "save"}};
            saveSaveConfig(source, game.id, config); createSaveSnapshot(source, game.id);
        }
        const auto sourceIdentity = ensureDeviceIdentity(source), targetIdentity = ensureDeviceIdentity(target);
        approvePairedPeer(source, targetIdentity.fingerprint, "Receiver");
        approvePairedPeer(target, sourceIdentity.fingerprint, "Source");
        // Existing pairing with a dead temporary port must recover through discovery.
        QTcpServer closed; require(closed.listen(QHostAddress::LocalHost, 0), "fixture listener");
        const auto deadPort = closed.serverPort(); closed.close();
        rememberPeerEndpoint(target, sourceIdentity.fingerprint, "127.0.0.1", deadPort);
        Window sender(sourceRoot); sender.show();
        auto service = dynamic_cast<PeerService *>(sender.findChild<QThread *>("peerService"));
        require(service && service->serverPort() && service->serverPort() != deadPort, "source listener");
        Window receiver(targetRoot, argv[1]); receiver.show();
        const auto prepared = [&] {
            for (const auto &game : target.games())
                if (game.runner == runner || runnerVersion(game.runner) != "GE-Proton11-6" || game.locale != "ja_JP.UTF-8" ||
                    !setupComplete(target, game) || target.busy(game.id) ||
                    target.status(game) != "Ready" ||
                    appliedSaveSnapshotId(target, game.id).isEmpty() ||
                    QFileInfo::exists(target.prefix(game.id) + "/played")) return false;
            auto play = receiver.findChild<QAction *>("listPlayAction");
            return play && play->isEnabled(); // The UI has observed the supervisor finishing.
        };
        auto table = receiver.findChild<QTableView *>("gameList");
        auto grid = dynamic_cast<GameGrid *>(receiver.findChild<QListView *>("gameGrid"));
        require(table && grid, "library views");
        require(waitFor([&] {
            return table->model()->rowCount() == 2 &&
                !table->model()->index(0, 0).data(CoverRole).value<QImage>().isNull();
        }), "paired games and covers must appear automatically after a stale endpoint");
        require(trustedPeers(target).first().port == service->serverPort(), "verified discovery must replace the dead port");
        require(target.games().isEmpty(), "remote cards must not create installed game records");
        const auto first = table->model()->index(0, 0);
        table->setCurrentIndex(first);
        require(first.data(RemoteRole).toBool() && !first.data(ManageableRole).toBool(), "remote actions differ from local actions");
        require(receiver.findChild<QLabel *>("gameStatus")->text().contains("Not installed"), "remote detail state");
        QImage painted(220, 300, QImage::Format_RGB32); painted.fill(Qt::black);
        QPainter painter(&painted); QStyleOptionViewItem option; option.rect = painted.rect();
        CardDelegate delegate(nullptr); delegate.paint(&painter, option, first); painter.end();
        const auto color = painted.pixelColor(100, 40);
        require(qAbs(color.red() - color.green()) <= 1 && qAbs(color.green() - color.blue()) <= 1,
                "remote artwork must be desaturated");
        grid->contextAction(first, QPoint(30, 30));
        auto menu = receiver.findChild<QMenu *>("cardMenu");
        require(menu && menu->actions().size() == 1 && menu->actions().first()->text() == "Install",
                "remote context menu must offer Install only");
        auto install = menu->actions().first(); menu->hide(); install->trigger();
        QPointer<QPushButton> cancel = receiver.findChild<QPushButton *>("cancelPeerDownload");
        require(cancel && cancel->isEnabled(), "preparation must be cancellable");
        cancel->click();
        require(waitFor([&] { return !cancel || !cancel->isVisible(); }) && target.games().isEmpty(),
                "cancel during preparation must leave the library unchanged");
        require(waitFor([&] {
            for (const auto &game : source.games()) if (source.busy(game.id)) return false;
            return true;
        }), "cancelling must release the source lock");
        const auto retry = table->model()->index(0, 0);
        table->setCurrentIndex(retry);
        grid->contextAction(retry, QPoint(30, 30));
        menu = receiver.findChild<QMenu *>("cardMenu");
        require(menu && menu->actions().size() == 1, "cancelled transfers must be retryable");
        install = menu->actions().first(); menu->hide(); install->trigger();
        require(waitFor([&] { return target.games().size() == 1 && QFileInfo::exists(metadataCoverPath(target.dataRoot(), target.games().first().id)); }), "context Install must transfer one game");
        require(table->model()->rowCount() == 2, "installation must replace its remote card, not duplicate it");
        require(QFileInfo::exists(metadataCoverPath(target.dataRoot(), target.games().first().id)), "installed cover persists");
        require(waitFor(prepared), "context Install must reproduce the source runner and complete setup without playing");
        require(QFileInfo::exists(target.games().first().folder + "/save/slot.dat"), "fresh install applies peer progress after setup");
        require(!appliedSaveSnapshotId(target, target.games().first().id).isEmpty() &&
                importedSaveCandidates(target, target.games().first().id).isEmpty(),
                "installed peer progress is current without a manual sync choice");
        auto installedFilter = receiver.findChild<QPushButton *>("libraryFilter1");
        auto remoteFilter = receiver.findChild<QPushButton *>("libraryFilter2");
        auto resetFilter = receiver.findChild<QPushButton *>("libraryFilter0");
        require(installedFilter && remoteFilter && resetFilter, "library filter pills");
        installedFilter->click();
        require(table->model()->rowCount() == 1 && !table->model()->index(0, 0).data(RemoteRole).toBool(), "local filter");
        remoteFilter->click();
        require(table->model()->rowCount() == 1 && table->model()->index(0, 0).data(RemoteRole).toBool(), "LAN filter");
        QModelIndex second;
        for (int row = 0; row < table->model()->rowCount(); ++row) {
            const auto index = table->model()->index(row, 0);
            if (index.data(RemoteRole).toBool()) second = index;
        }
        require(second.isValid(), "second remote game remains"); table->setCurrentIndex(second);
        const auto secondName = second.data().toString();
        // QListView emits activated for both double-click and keyboard activation.
        require(QMetaObject::invokeMethod(grid, "activated", Qt::DirectConnection, Q_ARG(QModelIndex, second)), "activate remote card");
        require(waitFor([&] { return target.games().size() == 2 && table->model()->rowCount() == 2; }), "activation must install once and replace the card");
        require(waitFor(prepared), "activation must also prepare the installed game without playing");
        require(resetFilter->isChecked() && grid->currentIndex().data().toString() == secondName,
                "LAN filter hid the newly installed game");
        for (int row = 0; row < 2; ++row) require(!table->model()->index(row, 0).data(RemoteRole).toBool(), "installed cards are local");
        const auto localId = target.games().first().id;
        auto original = source.games().first();
        const auto stamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        QJsonObject row{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"state", "completed"},
                        {"elapsed", 10000}, {"foreground", 9500}, {"observed", 9500},
                        {"start", stamp}, {"checkpoint", stamp}, {"end", stamp},
                        {"days", QJsonObject{{QDate::currentDate().toString(Qt::ISODate), 9500}}}};
        require(mergePlaytime(sourceRoot, original.id, {row}) == 1, "source history");
        original.name = "Z Updated title";
        original.metadata["id"] = "v4";
        source.save(original);
        artwork.fill(QColor("#20a040"));
        require(artwork.save(metadataCoverPath(source.dataRoot(), original.id)), "changed source cover");
        // A newly opened window should converge on its first catalogue exchange.
        Window reopened(targetRoot, argv[1]); reopened.show();
        require(waitFor([&] {
            auto g = target.game(localId);
            return g.name == original.name && g.metadata["id"] == "v4" &&
                playtimeSummaries(targetRoot, localId).value(localId).foregroundMs == 9500;
        }), "post-install title, metadata and finalized history sync");
        const auto cover = QImage(metadataCoverPath(target.dataRoot(), localId)).pixelColor(20, 20);
        require(cover.green() > cover.red(), "post-install artwork revision");
        auto sort = reopened.findChild<QComboBox *>("librarySort");
        require(sort, "sort control"); sort->setCurrentIndex(2);
        require(reopened.findChild<QTableView *>("gameList")->model()->index(0, 0).data().toString() == original.name,
                "most played sort uses synced foreground time");
        // Closing windows during a new background lookup must release connections before libraries.
        receiver.refreshPeerGames();
        std::puts("PASS: automatic trusted endpoint recovery, peer covers, grayscale cards, context Install, activation, save separation and card replacement");
    } catch (const std::exception &e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
    return 0;
}
