#pragma once
#include "core.h"
#include "presentation.h"
#include "devices.h"
#include <QtWidgets/qmainwindow.h>
#include <QtCore/qabstractitemmodel.h>
#include <QtCore/qsortfilterproxymodel.h>
#include <QtCore/qfilesystemwatcher.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qtimer.h>
#include <QtCore/qurl.h>
#include <QtCore/qlist.h>
#include <QtCore/qpointer.h>
#include <QtCore/qset.h>
#include <functional>
#include <future>

class QTableView;
class QButtonGroup;
class QLabel;
class QPushButton;
class QToolButton;
class QLineEdit;
class QStackedWidget;
class QScrollArea;
class QDialog;
class QAction;
class QProcess;
class QVBoxLayout;

namespace novelty {
class GeUpdateManager;
class DownloadProgress;
class VndbClient;
class PeerService;
class GameDownload;
class LanConnection;
class LanDiscovery;
struct PeerGame {
    TrustedPeer peer;
    QJsonObject descriptor;
    QImage cover;
    bool online = true;
    qint64 previewFetched = 0;
    QString syncedHistory, localId;
    QString id() const { return "peer:" + peer.fingerprint + ':' + descriptor["profile_game_id"].toString(); }
};
class GameModel : public QAbstractTableModel {
public:
    explicit GameModel(QObject *parent) : QAbstractTableModel(parent) {}
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : games.size(); }
    int columnCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : 3; }
    QVariant data(const QModelIndex &, int role) const override;
    QVariant headerData(int, Qt::Orientation, int role) const override;
    void load(const Library &, const QList<PeerGame> &peers = {});
    bool updateState(const Library &, const QString &id);
    void unavailable();
    QList<Game> games;
    QStringList states;
    QList<bool> launchable, manageable, setupPending;
    QString coverDataRoot;
    bool actionsAllowed = true;
    QString preparingGame, peerDownload;
    QHash<int, QString> activity;
    qreal heartbeat = 0;
    bool inspectionAllowed = true;
    QHash<QString, PeerGame> remoteGames;
};

class HookInspector;
class ManageDialog;
class SynopsisView;
class LibraryPicker;
class StatusPill;
class Window : public QMainWindow {
    friend class ManageDialog;
    friend class LibraryPicker;
public:
    explicit Window(const QString &root = {}, const QString &launcherExecutable = {},
                    QUrl metadataApiBase = QUrl("https://api.vndb.org/kana/"));
    ~Window() override;
    void scan();
    void chooseRoot();
    void firstRunSetup();
    void manage();
    void stats(const QString &gameId = {}, bool allGames = false);
    void relinkGame();
    void settings();
    void recipes();
    void devices();
    void choosePeerDetails();
    void applyPeerDetails(const PeerGame &, bool manual);
    bool syncSavesFromPeer(const QString &gameId, QWidget *parent, const QString &fingerprint = {});
    void addToSteam(const QString &gameId, QWidget *parent = nullptr);
    void installFromPeer();
    void refreshPeerGames();
    void addGame();
    void launch(bool prepareOnly = false, const QString &tool = {}, const std::optional<ExtraLaunch> &extra = {}, bool installing = false, bool debugWine = false);
private:
    void openRoot(const QString &, bool allowCreation = true, const QString &initialRecipe = {});
    void runHookManager(const QString &action, const QString &id = {});
    void playWithHook();
    void finishHook();
    bool rootAvailable() const;
    void refresh();
    void revealGame(const QString &id);
    void startScan(bool background);
    void selectGame();
    void updateActivity(bool accessible);
    void updatePlaytime();
    enum class Notice { General, Scanning, Copying, Starting };
    void message(const QString &, Notice kind = Notice::General);
    void updateRootLink();
    void removeGame(const QString &id, QDialog *manageDialog);
    void runExecutable(QDialog *manageDialog);
    void manageTab(const QString &tab, const QString &component = {});
    QPushButton *launchFix_;
    void forceCloseSelectedGame();
    void openGameDirectory(bool prefix);
    bool chooseExecutable(const QString &id);
    bool prepareLaunchRuntime(Game &game, std::function<void()> resume);
    void launchGame(const QString &id, bool prepareOnly, const QString &tool = {}, const std::optional<ExtraLaunch> &extra = {}, bool installing = false, bool debugWine = false, bool withHook = false, const QString &retryFingerprint = {});
    QVBoxLayout *downloads_;
    GameDownload *download_ = nullptr;
    DownloadProgress *geProgress_ = nullptr;
    QDialog *runtimeJob_ = nullptr;
    QDialog *umuJob_ = nullptr;
    void queueAutomaticMetadata(const QString &id);
    void startNextAutomaticMetadata();
    bool canSyncSavesWithPeer(const QString &id) const;
    void syncSavesAction(const QString &id);
    void retryPendingServerSaves();
    Game selected() const;
    void queryPeerGames(const TrustedPeer &);
    std::unique_ptr<Library> library_;
    std::unique_ptr<GeUpdateManager> geUpdates_;
    std::unique_ptr<PeerService> saveListener_;
    std::unique_ptr<LanDiscovery> peerDiscovery_;
    QSet<LanConnection *> catalogueConnections_;
    QSet<QString> cataloguePeers_;
    QSet<QString> onlinePeers_;
    QHash<QString, QString> peerVersions_;
    QHash<QString, QString> peerVersionIssues_;
    void checkAppUpdate(bool manual = false);
    void showAppUpdate(const QString &version);
    void restartForUpdate();
    QProcess *updateCheck_ = nullptr;
    QWidget *updateRow_ = nullptr;
    QString updateStatus_, pendingUpdate_;
    QHash<QString, QList<PeerGame>> peerGames_;
    QHash<QString, qint64> peerLastAttempt_;
    QString lanListenIssue_;
    GameModel *model_;
    QSortFilterProxyModel *proxy_;
    QButtonGroup *filterGroup_;
    LibraryPicker *libraryPicker_;
    QTableView *table_;
    GameGrid *grid_;
    QStackedWidget *views_;
    QWidget *emptyLibrary_, *detailPanel_, *expectedTimeRow_, *lastPlayedRow_, *metaCard_;
    QLabel *emptyTitle_, *emptyHint_;
    QPushButton *emptyAction_;
    QScrollArea *detailScroll_;
    QString detailGameId_;
    Cover *cover_;
    QWidget *playedTimeRow_, *developerRow_, *vndbRow_, *detailActionBar_;
    SynopsisView *synopsis_;
    StatusPill *status_;
    QLabel *setupState_, *syncState_, *playtimeValue_, *tags_;
    QLabel *timePlayed_, *lastPlayed_, *detailDeveloper_, *detailVndbLink_;
    QLabel *rootLabel_, *title_, *originalTitle_, *detail_, *notice_, *libraryCount_;
    Notice noticeKind_ = Notice::General;
    QLabel *synopsisHeading_, *tagsHeading_;
    QPushButton *scanButton_, *detailPrimaryAction_, *detailManageAction_;
    QToolButton *detailMoreAction_;
    QAction *peerDetails_;
    QAction *listHook_, *listPlay_, *listManage_, *listStats_, *listSyncSaves_, *listAddToSteam_, *listInstall_, *listForceClose_, *listOpenDirectory_, *listOpenPrefix_;
    QLineEdit *search_;
    QFileSystemWatcher watcher_;
    QTimer scanDelay_, scanPoll_, launchPoll_, syncTimer_, playtimeTimer_;
    QTimer heartbeatTimer_;
    QElapsedTimer heartbeatClock_;
    QProcess *serverRetryProcess_ = nullptr;
    QHash<QString, qint64> serverNextRetry_;
    QHash<QString, int> serverRetryFailures_;
    std::future<DiscoverySnapshot> pendingScan_;
    CopyTracker copyTracker_;
    QElapsedTimer discoveryClock_;
    QString rootPath_, scanRoot_, pendingLaunch_;
    QString hookRequest_;
    QPointer<HookInspector> hookInspector_;
    bool hookRunning_ = false;
    bool pendingInstaller_ = false;
    bool pendingPrepare_ = false;
    bool rootRequiresDatabase_ = false;
    bool removing_ = false;
    bool importing_ = false;
    int scanGeneration_ = 0, pendingScanGeneration_ = 0;
    qint64 launchStarted_ = 0;
    QString launcherExecutable_;
    QUrl metadataApiBase_;
    VndbClient *autoMetadataClient_ = nullptr;
    QList<QString> autoMetadataQueue_;
    QSet<QString> autoMetadataQueued_;
    bool autoMetadataActive_ = false;
    int autoMetadataGeneration_ = 0;
};
} // namespace novelty
