#include "hook_inspector.h"
#include "hook_session.h"
#include "download_progress.h"
#include "playtime.h"
#include "hygiene.h"
#include "runtime.h"
#include "library_setup.h"
#include "library_picker.h"
#include "window_internal.h"
#include "launch_recovery.h"
#include <QtGui/qpainter.h>
#include <QtGui/qshortcut.h>
#include <QtWidgets/qscrollbar.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qbuttongroup.h>

namespace novelty {
namespace {
class LibraryProxy final : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    int filter = 0, order = 0;
    QHash<QString, GamePlaytimeSummary> stats;
    bool matchesSearch(int row) const { return QSortFilterProxyModel::filterAcceptsRow(row, {}); }
    void readStats(const QString &root) {
        stats.clear();
        if (order != 1 && order != 2) return;
        try { stats = playtimeSummaries(root); }
        catch (const std::exception &) { /* Sort by title while statistics are unavailable. */ }
    }
protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override {
        if (!QSortFilterProxyModel::filterAcceptsRow(row, parent)) return false;
        const auto model = static_cast<GameModel *>(sourceModel());
        const auto &game = model->games.at(row);
        const bool remote = model->remoteGames.contains(game.id);
        switch (filter) {
        case 1: return !remote && !game.uninstalled && !game.installPending && QFileInfo(game.folder).isDir();
        case 2: return remote;
        case 3: return !remote && !game.uninstalled && model->setupPending.value(row);
        case 4: return game.uninstalled;
        default: return true;
        }
    }
    bool lessThan(const QModelIndex &a, const QModelIndex &b) const override {
        const auto model = static_cast<GameModel *>(sourceModel());
        const auto &left = model->games.at(a.row()), &right = model->games.at(b.row());
        if (order == 1 || order == 2) {
            const auto x = stats.value(left.id), y = stats.value(right.id);
            if (order == 1 && x.lastPlayed != y.lastPlayed) return x.lastPlayed > y.lastPlayed;
            if (order == 2 && x.foregroundMs != y.foregroundMs) return x.foregroundMs > y.foregroundMs;
        }
        if (order == 3) {
            const int developer = a.data(DeveloperRole).toString().compare(b.data(DeveloperRole).toString(), Qt::CaseInsensitive);
            if (developer) return developer < 0;
        }
        return left.name.compare(right.name, Qt::CaseInsensitive) < 0;
    }
};
enum class Fix { Diagnostics, Reinstall, Executable, Setup, Compatibility, Advanced, Saves, Settings, Relink, Retry, Component };
struct SetupHint {
    QString message, button;
    Fix action = Fix::Diagnostics;
    QString value = {};
    bool pending() const { return !message.isEmpty(); }
};
QString statusPillStyle(const QColor &accent) {
    return QString("QLabel#gameStatus { background: rgba(%1,%2,%3,28); border: 1px solid rgba(%1,%2,%3,92); "
                   "border-radius: 11px; padding: 3px 10px; color: %4; font-size: 12px; font-weight: 600; }")
        .arg(accent.red()).arg(accent.green()).arg(accent.blue()).arg(accent.name());
}
SetupHint setupHint(const Library &lib, const Game &game, const QString &status) {
    if (game.uninstalled || QStringList{"Starting", "Preparing", "Configuring", "Running"}.contains(status)) return {};
    if (status == "Recovery required") return {"Review recovery details before playing.", "View diagnostics", Fix::Diagnostics};
    if (status == "Folder changed" || (status == "Unavailable" && !QFileInfo(game.folder).isDir()))
        return {"Reconnect the original game folder or relink it.", "Relink game folder…", Fix::Relink};
    if (status == "Path needs rename") return {launchPathIssue(game), "Review setup", Fix::Setup};
    if (game.installPending || status == "Installation pending")
        return {"Finish installing this game before playing.", "Review setup", Fix::Setup};
    const bool missing = game.backend != "steam" && !QFileInfo(game.executable).isFile();
    const bool runner = status == "Runner unavailable" || status == "Runner changed";
    if (missing || runner || status == "Working folder unavailable" || status == "umu missing" ||
        status == "Needs attention" || status == "Executable not runnable") {
        try {
            const auto failure = readJson(lib.gamePath(game.id, "status.json"))["launch_failure"].toObject();
            const auto current = launchFingerprint(launchSettings(lib, game));
            const bool failed = status == "Needs attention" && failure["fingerprint"] == current;
            if (failed || status != "Needs attention") {
                if (const auto saved = lastWorkingLaunch(lib, game); saved && saved->fingerprint != current) {
                    const auto runtime = saved->game.backend == "umu" ? QFileInfo(saved->game.runner).fileName() :
                        QFileInfo(saved->game.executable).fileName();
                    return {"Last worked with " + runtime + ". Retry once without changing your settings.",
                            "Retry last working setup", Fix::Retry, saved->fingerprint};
                }
                const auto verb = failure["component"].toString();
                if (failed && (verb == "quartz" || verb == "qasf")) {
                    auto check = game;
                    check.winetricks = {verb};
                    if (pendingWinetricks(lib, check).contains(verb))
                        return {"Wine couldn’t load " + verb + ".dll. Review the component before installing it.",
                                "Review " + verb + "…", Fix::Component, verb};
                }
            }
        } catch (const std::exception &) { /* Keep the original issue and diagnostics available. */ }
    }
    if (missing)
        return {game.executable.isEmpty() ? QString("No executable selected yet.") :
                QFileInfo(game.executable).fileName() + " is missing.", "Choose executable…", Fix::Executable};
    if (status == "Executable not runnable" || status == "Working folder unavailable")
        return {"Check the executable and working directory.", "Review setup", Fix::Setup};
    if (status == "Runner unavailable" && !game.runner.isEmpty() && !QFileInfo::exists(game.runner)) {
        const auto version = QFileInfo(game.runner).fileName();
        if (game.runner == lib.dataRoot() + "/runners/" + version && resolveRunnerSelector(lib.root(), version).isEmpty()) {
            try {
                for (const auto &release : cachedGeCatalog(lib.root()))
                    if (release.version == version)
                        return {version + " is missing from this library.", "Reinstall " + version, Fix::Reinstall, version};
            } catch (const std::exception &) { /* Still offer an installed runner if the catalog is unavailable. */ }
        }
    }
    if (runner || status == "Choose runner")
        return {status == "Runner changed" ? "The selected Proton build changed. Review it before playing." :
                status == "Choose runner" ? "Choose which installed Proton to use." : "The selected Proton build is missing or unverified.",
                "Choose Proton…", Fix::Compatibility};
    if (status == "umu missing")
        return {"The selected umu launcher is unavailable.", "Review launcher…", game.umuLauncher.isEmpty() ? Fix::Settings : Fix::Advanced};
    if (status == "Settings invalid") return {"Check the library settings.", "Open settings", Fix::Settings};
    if (status == "Needs Steam shortcut") return {"Enter the Steam shortcut ID.", "Review shortcut", Fix::Advanced};
    if (status == "Save conflict") return {"Choose which saves to keep.", "Review saves", Fix::Saves};
    try { loadSaveConfig(lib, game.id); }
    catch (const std::exception &) { return {"Save settings need review.", "Review saves", Fix::Saves}; }
    return {};
}
}
class StatusPill final : public QLabel {
public:
    using QLabel::QLabel;
    void setHeartbeat(qreal beat) {
        if (beat_ == beat) return;
        beat_ = beat;
        update();
    }
protected:
    void paintEvent(QPaintEvent *event) override {
        QLabel::paintEvent(event);
        if (!beat_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        auto accent = palette().color(foregroundRole());
        accent.setAlpha(qRound(145 * beat_));
        p.setPen(accent);
        accent.setAlpha(qRound(42 * beat_));
        p.setBrush(accent);
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 11, 11);
    }
private:
    qreal beat_ = 0;
};

QVariant GameModel::data(const QModelIndex &i, int role) const {
    if (!i.isValid() || i.row() < 0 || i.row() >= games.size() || i.column() < 0 || i.column() >= 3) return {};
    const auto &g = games[i.row()];
    if (role == HeartbeatRole) return activity.contains(i.row()) ? QVariant(heartbeat) : QVariant();
    const auto state = activity.value(i.row(), states.value(i.row()));
    const auto developerText = metadataStrings(g.metadata["developers"]).join(" · ");
    if (role == Qt::DisplayRole) {
        switch (i.column()) { case 0: return g.name; case 1: return developerText.isEmpty() ? QStringLiteral("—") : developerText; default: return state; }
    }
    if (role == Qt::TextAlignmentRole) return int(Qt::AlignLeft | Qt::AlignVCenter);
    if (role == Qt::ForegroundRole && i.column() == 2)
        return statusColor(state, setupPending.value(i.row()));
    if (role == DeveloperRole) return developerText;
    if (role == StatusRole) return state;
    if (role == SetupPendingRole) return setupPending.value(i.row());
    const bool preparing = g.id == peerDownload || g.id == preparingGame;
    if (role == LaunchableRole) {
        if (remoteGames.contains(g.id)) return inspectionAllowed && peerDownload.isEmpty() && launchable.value(i.row());
        return actionsAllowed && !preparing && launchable.value(i.row());
    }
    if (role == ManageableRole) return inspectionAllowed && !preparing && manageable.value(i.row());
    if (role == RemoteRole) return remoteGames.contains(g.id);
    if (role == CoverRole && remoteGames.contains(g.id)) return remoteGames.value(g.id).cover;
    if (role == CoverRole) return games[i.row()].metadata.isEmpty() ? QString() :
        metadataCoverPath(coverDataRoot, games[i.row()].id);
    if (role == Qt::ToolTipRole) {
        QStringList lines{g.name, developerText, state, g.folder};
        lines.removeAll(QString());
        return "<qt>" + lines.join("\n").toHtmlEscaped().replace("\n", "<br>") + "</qt>";
    }
    return {};
}
QVariant GameModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o == Qt::Horizontal && role == Qt::DisplayRole) return QStringList{"Game", "Developer", "Status"}.value(section);
    return {};
}
void GameModel::load(const Library &lib, const QList<PeerGame> &peers) {
    beginResetModel(); games = lib.games(); coverDataRoot = lib.dataRoot(); states.clear(); launchable.clear(); manageable.clear(); setupPending.clear(); remoteGames.clear();
    QSet<QString> installed, linked;
    for (const auto &g : games) {
        try {
            const auto config = loadSaveConfig(lib, g.id);
            installed.insert(config.profileGameId);
            for (const auto &link : config.peerLinks) linked.insert(link.fingerprint + ':' + link.profileGameId);
        } catch (const std::exception &) { /* The local status already indicates settings recovery. */ }
        const auto state = lib.status(g);
        states.append(state); setupPending.append(setupHint(lib, g, state).pending());
        const bool available = !lib.busy(g.id);
        manageable.append(true);
        launchable.append(available && !g.uninstalled && !g.installPending && !QFileInfo::exists(g.folder + "/.novelty-transfer.json") && QFileInfo(g.folder).isDir() &&
                          (g.executable.isEmpty() || QFileInfo(g.executable).isFile()));
    }
    // Deduplicate remote games offered by 3+ peers by profile_game_id, preferring an
    // actively-downloading peer, then an online peer, then one with cover artwork.
    QHash<QString, int> seenRemote;
    QList<PeerGame> uniquePeers;
    for (const auto &peer : peers) {
        const auto remoteId = peer.descriptor["profile_game_id"].toString();
        if (installed.contains(remoteId) || linked.contains(peer.peer.fingerprint + ':' + remoteId)) continue;
        const auto it = seenRemote.constFind(remoteId);
        if (it == seenRemote.cend()) {
            seenRemote.insert(remoteId, uniquePeers.size());
            uniquePeers.append(peer);
        } else {
            auto &chosen = uniquePeers[*it];
            const bool activeMatch = !peerDownload.isEmpty() && peer.id() == peerDownload;
            const bool chosenActive = !peerDownload.isEmpty() && chosen.id() == peerDownload;
            const bool better = activeMatch || (!chosenActive && ((peer.online && !chosen.online) ||
                                (peer.online == chosen.online && !peer.cover.isNull() && chosen.cover.isNull())));
            if (better) {
                const auto fallbackCover = chosen.cover;
                chosen = peer;
                if (chosen.cover.isNull() && !fallbackCover.isNull()) chosen.cover = fallbackCover;
            } else if (chosen.cover.isNull() && !peer.cover.isNull()) {
                chosen.cover = peer.cover;
            }
        }
    }
    for (const auto &peer : uniquePeers) {
        Game game; game.id = peer.id(); game.name = peer.descriptor["name"].toString();
        game.engine = peer.descriptor["engine"].toString(); game.metadata = peer.descriptor["metadata"].toObject();
        game.folder = "On " + peer.peer.name;
        remoteGames.insert(game.id, peer); games.append(game);
        states.append(peer.online ? "Not installed" : "Device offline");
        launchable.append(peer.online); manageable.append(false); setupPending.append(false);
    }
    endResetModel();
}
void GameModel::unavailable() {
    beginResetModel(); states.clear(); launchable.clear(); manageable.clear(); setupPending.clear();
    for (qsizetype row = 0; row < games.size(); ++row) { states.append("Unavailable"); setupPending.append(false); }
    endResetModel();
}
bool GameModel::updateState(const Library &lib, const QString &id) {
    if (launchable.size() != games.size() || manageable.size() != games.size()) return false;
    for (int row = 0; row < games.size(); ++row) if (games[row].id == id) {
        const auto state = lib.status(games[row]);
        const bool pendingSetup = setupHint(lib, games[row], state).pending();
        const bool canManage = true;
        const bool canLaunch = !lib.busy(id) && !games[row].uninstalled && !games[row].installPending && !QFileInfo::exists(games[row].folder + "/.novelty-transfer.json") && QFileInfo(games[row].folder).isDir() &&
                               (games[row].executable.isEmpty() || QFileInfo(games[row].executable).isFile());
        if (states.value(row) == state && setupPending.value(row) == pendingSetup &&
            manageable.value(row) == canManage && launchable.value(row) == canLaunch) return false;
        states[row] = state; setupPending[row] = pendingSetup; manageable[row] = canManage; launchable[row] = canLaunch;
        emit dataChanged(index(row, 0), index(row, 2), {Qt::DisplayRole, Qt::ForegroundRole,
                         StatusRole, SetupPendingRole, LaunchableRole, ManageableRole});
        return true;
    }
    return false;
}
Window::Window(const QString &root, const QString &launcherExecutable, QUrl metadataApiBase)
    : launcherExecutable_(launcherExecutable.isEmpty() ? QCoreApplication::applicationFilePath() : launcherExecutable),
      metadataApiBase_(std::move(metadataApiBase)) {
    installComboWheelGuard();
    discoveryClock_.start();
    autoMetadataClient_ = new VndbClient(this, metadataApiBase_);
    setWindowTitle("Novelty"); resize(1280, 800); setMinimumSize(900, 620);
    auto central = new QWidget(this); setCentralWidget(central);
    auto rootLayout = new QVBoxLayout(central); rootLayout->setContentsMargins(0, 0, 0, 0); rootLayout->setSpacing(0);

    // Global actions stay separate from library filters and view options.
    auto headerBar = new QFrame(central); headerBar->setObjectName("topHeader");
    auto top = new QHBoxLayout(headerBar); top->setContentsMargins(18, 11, 18, 11); top->setSpacing(10);
    auto mark = new QLabel(headerBar);
    mark->setPixmap(uiIcon("book").pixmap(32, 32));
    top->addWidget(mark);
    auto brand = new QLabel("Novelty", headerBar); brand->setObjectName("brand");
    libraryCount_ = new QLabel("0 titles", headerBar); libraryCount_->setObjectName("libraryCountBadge");
    libraryCount_->setTextFormat(Qt::PlainText);
    libraryCount_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    top->addWidget(brand);
    libraryPicker_ = new LibraryPicker(*this, headerBar);
    top->addWidget(libraryPicker_);
    top->addWidget(libraryCount_);
    top->addSpacing(2);

    search_ = new QLineEdit(headerBar); search_->setObjectName("librarySearch"); search_->setPlaceholderText("Search library");
    search_->setAccessibleName("Search library");
    search_->setToolTip("Search by title, developer or status (Ctrl+F)");
    new QShortcut(QKeySequence::Find, this, [this] { search_->setFocus(); search_->selectAll(); });
    new QShortcut(QKeySequence(Qt::Key_Escape), search_, [this] { search_->clear(); }, Qt::WidgetShortcut);
    search_->addAction(uiIcon("search"), QLineEdit::LeadingPosition);
    search_->setClearButtonEnabled(true);
    top->addWidget(search_, 1);

    auto modes = new QFrame; modes->setObjectName("viewSwitcher");
    auto modeLayout = new QHBoxLayout(modes); modeLayout->setContentsMargins(2, 2, 2, 2); modeLayout->setSpacing(2);
    auto gridButton = new QToolButton(modes); auto listButton = new QToolButton(modes);
    gridButton->setObjectName("gridViewButton"); listButton->setObjectName("listViewButton");
    gridButton->setIcon(uiIcon("grid")); listButton->setIcon(uiIcon("list"));
    gridButton->setIconSize(QSize(18, 18)); listButton->setIconSize(QSize(18, 18));
    gridButton->setToolTip("Cover grid"); listButton->setToolTip("List view");
    gridButton->setAccessibleName("Cover grid"); listButton->setAccessibleName("List view");
    auto group = new QButtonGroup(this); group->setExclusive(true);
    for (auto button : {gridButton, listButton}) {
        button->setCheckable(true); button->setFixedSize(34, 34);
        group->addButton(button); modeLayout->addWidget(button);
    }


    scanButton_ = new QPushButton(uiIcon("rescan"), "Rescan", headerBar); scanButton_->setObjectName("rescanButton");
    scanButton_->setIconSize(QSize(19, 19));
    scanButton_->setProperty("quiet", true);
    top->addWidget(scanButton_);

    auto headerSep = new QFrame(headerBar); headerSep->setObjectName("headerSeparator");
    headerSep->setFixedSize(1, 24);
    top->addWidget(headerSep);

    auto add = new QPushButton(uiIcon("plus"), "Add game…", headerBar); add->setObjectName("addGameButton");
    add->setIconSize(QSize(18, 18));
    auto statsBtn = new QPushButton(uiIcon("stats"), "Stats", headerBar); statsBtn->setObjectName("statsButton");
    statsBtn->setIconSize(QSize(19, 19));
    statsBtn->setToolTip("Playtime statistics for this game and your entire library");
    auto config = new QPushButton(uiIcon("gear"), "Settings", headerBar); config->setObjectName("settingsButton");
    config->setIconSize(QSize(19, 19));
    statsBtn->setProperty("quiet", true); config->setProperty("quiet", true);
    top->addWidget(add); top->addWidget(statsBtn); top->addWidget(config);
    rootLayout->addWidget(headerBar);

    auto workspace = new QWidget(central);
    auto workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(16, 14, 16, 12); workspaceLayout->setSpacing(10);
    auto body = new QHBoxLayout; body->setSpacing(16);
    model_ = new GameModel(this);
    auto libraryProxy = new LibraryProxy(this);
    proxy_ = libraryProxy;
    auto filters = new QHBoxLayout;
    filters->setSpacing(6);
    filterGroup_ = new QButtonGroup(this);
    const QStringList labels{"All", "Installed", "LAN", "Needs setup", "Uninstalled"};
    for (int i = 0; i < labels.size(); ++i) {
        auto pill = new QPushButton(labels[i], workspace);
        pill->setObjectName("libraryFilter" + QString::number(i));
        pill->setCheckable(true); pill->setChecked(i == 0);
        pill->setProperty("filter", true);
        filterGroup_->addButton(pill, i); filters->addWidget(pill);
    }
    filters->addStretch();
    auto sort = new QComboBox(workspace); sort->setObjectName("librarySort");
    sort->addItems({"Title", "Recently played", "Most played", "Developer"});
    sort->setAccessibleName("Sort library by");
    auto sortLabel = new QLabel("Sort by", workspace);
    sortLabel->setProperty("muted", true); sortLabel->setBuddy(sort);
    filters->addWidget(sortLabel); filters->addWidget(sort);
    filters->addSpacing(6); filters->addWidget(modes);
    workspaceLayout->addLayout(filters);
    connect(filterGroup_, &QButtonGroup::idClicked, this, [this, libraryProxy](int index) {
        libraryProxy->filter = index;
        libraryProxy->invalidate();
        if (!table_->currentIndex().isValid() && proxy_->rowCount()) table_->selectRow(0);
        selectGame();
    });
    connect(sort, &QComboBox::currentIndexChanged, this, [this, libraryProxy](int index) {
        libraryProxy->order = index;
        if (rootAvailable()) libraryProxy->readStats(library_->root());
        libraryProxy->invalidate();
        selectGame();
    });
    proxy_->setSourceModel(model_); proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive); proxy_->setFilterKeyColumn(-1);
    proxy_->sort(0);
    table_ = new QTableView(this); table_->setObjectName("gameList"); table_->setModel(proxy_); table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection); table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide(); table_->verticalHeader()->setDefaultSectionSize(46);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setHighlightSections(false);
    table_->setShowGrid(false); table_->setAlternatingRowColors(true);
    table_->setMouseTracking(true); table_->viewport()->setMouseTracking(true);
    table_->setItemDelegate(new LibraryRowDelegate(table_));
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    listPlay_ = new QAction(uiIcon("play"), "Play", table_); listPlay_->setObjectName("listPlayAction");
    listManage_ = new QAction(uiIcon("manage"), "Manage…", table_); listManage_->setObjectName("listManageAction");
    listStats_ = new QAction(uiIcon("stats"), "Stats…", table_); listStats_->setObjectName("listStatsAction");
    listSyncSaves_ = new QAction(uiIcon("rescan"), "Sync saves…", table_); listSyncSaves_->setObjectName("listSyncSavesAction");
    listSyncSaves_->setVisible(false);
    peerDetails_ = new QAction("Sync title, VNDB and cover…", table_);
    peerDetails_->setObjectName("peerDetailsAction");
    peerDetails_->setVisible(false);
    connect(peerDetails_, &QAction::triggered, this, &Window::choosePeerDetails);
    listAddToSteam_ = new QAction(uiIcon("plus"), "Add to Steam…", table_); listAddToSteam_->setObjectName("listAddToSteamAction");
    listInstall_ = new QAction(uiIcon("plus"), "Install", table_); listInstall_->setObjectName("listInstallAction");
    listInstall_->setVisible(false);
    connect(listInstall_, &QAction::triggered, this, [this] { installFromPeer(); });
    listManage_->setShortcut(QKeySequence("Ctrl+M")); listManage_->setShortcutContext(Qt::WindowShortcut);
    addAction(listManage_);
    listHook_ = new QAction(uiIcon("hook"), "Play with hook", table_); listHook_->setObjectName("listHookAction");
    listHook_->setShortcut(QKeySequence("Ctrl+Shift+P")); listHook_->setShortcutContext(Qt::WindowShortcut);
    addAction(listHook_); // Keep the shortcut active when the grid hides the table.
    connect(listHook_, &QAction::triggered, this, &Window::playWithHook);
    listForceClose_ = new QAction("Force close", table_); listForceClose_->setObjectName("listForceCloseAction");
    listOpenDirectory_ = new QAction(uiIcon("folder"), "Open game folder", table_); listOpenDirectory_->setObjectName("listOpenDirectoryAction");
    listOpenPrefix_ = new QAction(uiIcon("folder"), "Open prefix folder", table_); listOpenPrefix_->setObjectName("listOpenPrefixAction");
    connect(listForceClose_, &QAction::triggered, this, &Window::forceCloseSelectedGame);
    connect(listOpenDirectory_, &QAction::triggered, this, [this] { openGameDirectory(false); });
    connect(listOpenPrefix_, &QAction::triggered, this, [this] { openGameDirectory(true); });
    table_->setAccessibleName("Library list");
    connect(listPlay_, &QAction::triggered, this, [this] {
        if (selected().uninstalled) relinkGame();
        else launch();
    });
    connect(listSyncSaves_, &QAction::triggered, this, [this] { syncSavesAction(selected().id); });
    connect(listAddToSteam_, &QAction::triggered, this, [this] { addToSteam(selected().id, this); });
    connect(listStats_, &QAction::triggered, this, [this] { stats(selected().id, false); });
    connect(listManage_, &QAction::triggered, this, [this] { manage(); });
    grid_ = new GameGrid(this); grid_->setAccessibleName("Library covers"); grid_->setModel(proxy_); grid_->setSelectionModel(table_->selectionModel());
    // Use the same actions, permissions and ordering on both views and the sidebar.
    const auto showActions = [this](const QPoint &position, bool more) {
        const auto game = selected();
        if (!library_ || game.id.isEmpty()) return;
        auto menu = new QMenu(this);
        menu->setObjectName(more ? "detailMenu" : "cardMenu");
        menu->setAttribute(Qt::WA_DeleteOnClose);
        if (model_->remoteGames.contains(game.id)) {
            menu->addAction(listInstall_);
        } else {
            if (!more) menu->addAction(listPlay_);
            if (listHook_->isVisible()) menu->addAction(listHook_);
            if (!more) menu->addAction(listManage_);
            menu->addAction(listStats_);
            menu->addSeparator();
            for (auto action : {listSyncSaves_, peerDetails_, listAddToSteam_})
                if (action->isVisible()) menu->addAction(action);
            menu->addSeparator();
            menu->addAction(listOpenDirectory_);
            if (game.backend == "umu") menu->addAction(listOpenPrefix_);
            menu->addSeparator();
            menu->addAction(listForceClose_);
            auto remove = menu->addAction(uiIcon("trash"), "Remove game…");
            remove->setObjectName("cardDeleteAction");
            remove->setEnabled(rootAvailable() && library_->removalIssue(game).isEmpty());
            connect(remove, &QAction::triggered, this, [this, id = game.id] { removeGame(id, nullptr); });
        }
        // Never let an open menu operate on a different game after a rescan.
        connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, menu, &QMenu::close);
        connect(proxy_, &QAbstractItemModel::modelAboutToBeReset, menu, &QMenu::close);
        menu->popup(position);
    };
    grid_->contextAction = [this, showActions](const QModelIndex &index, const QPoint &position) {
        table_->setCurrentIndex(index);
        showActions(position, false);
    };
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QTableView::customContextMenuRequested, this, [this, showActions](const QPoint &point) {
        const auto index = table_->indexAt(point);
        if (!index.isValid()) return;
        table_->setCurrentIndex(index);
        showActions(table_->viewport()->mapToGlobal(point), false);
    });
    views_ = new QStackedWidget(this); views_->addWidget(grid_); views_->addWidget(table_); body->addWidget(views_, 1);
    const bool useList = loadAppSettings()["libraryView"].toString("grid") == "list";
    views_->setCurrentIndex(useList ? 1 : 0); (useList ? listButton : gridButton)->setChecked(true);
    connect(gridButton, &QToolButton::clicked, this, [this] {
        // Cards use the title column even when a developer or status cell is selected.
        const auto index = table_->currentIndex();
        if (index.isValid()) table_->setCurrentIndex(index.siblingAtColumn(0));
        views_->setCurrentIndex(0);
        try { setAppSetting("libraryView", "grid"); } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
    });
    connect(listButton, &QToolButton::clicked, this, [this] {
        views_->setCurrentIndex(1);
        if (table_->currentIndex().isValid()) table_->selectRow(table_->currentIndex().row());
        try { setAppSetting("libraryView", "list"); } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
    });

    emptyLibrary_ = new QWidget(workspace); emptyLibrary_->setObjectName("emptyLibrary");
    auto emptyLayout = new QVBoxLayout(emptyLibrary_); emptyLayout->setSpacing(12);
    auto emptyIcon = new QLabel(emptyLibrary_); emptyIcon->setPixmap(uiIcon("book").pixmap(64, 64));
    emptyTitle_ = new QLabel(emptyLibrary_); emptyTitle_->setObjectName("emptyTitle");
    emptyHint_ = new QLabel(emptyLibrary_); emptyHint_->setProperty("muted", true);
    emptyAction_ = new QPushButton(emptyLibrary_); emptyAction_->setObjectName("emptyAction"); markPrimary(emptyAction_);
    emptyLayout->addStretch();
    for (auto label : {emptyIcon, emptyTitle_, emptyHint_}) emptyLayout->addWidget(label, 0, Qt::AlignHCenter);
    emptyLayout->addSpacing(6); emptyLayout->addWidget(emptyAction_, 0, Qt::AlignHCenter);
    emptyLayout->addStretch();
    connect(emptyAction_, &QPushButton::clicked, this, [this, libraryProxy, add] {
        if (libraryProxy->filter || !search_->text().isEmpty()) {
            filterGroup_->button(0)->click();
            search_->clear();
            search_->setFocus();
        } else if (rootPath_.isEmpty()) firstRunSetup();
        else if (!rootAvailable()) scanButton_->click();
        else add->click();
    });
    body->addWidget(emptyLibrary_, 1);

    // Keep launch controls accessible even with tall covers and long descriptions.
    auto panel = new QFrame(this); panel->setObjectName("detailPanel"); panel->setFixedWidth(340);
    detailPanel_ = panel;
    auto p = new QVBoxLayout(panel); p->setContentsMargins(14, 14, 10, 14); p->setSpacing(10);
    auto scroll = new QScrollArea(panel); scroll->setObjectName("detailScroll"); scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame); scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    detailScroll_ = scroll;
    // Reserve scrollbar width: aspect-ratio cover height otherwise toggles the bar,
    // recursively alternating the content width when a peer cover arrives.
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    scroll->viewport()->setObjectName("detailViewport");
    auto content = new QWidget(scroll); content->setObjectName("detailContent");
    auto info = new QVBoxLayout(content); info->setContentsMargins(0, 0, 6, 4); info->setSpacing(11);

    auto titleBlock = new QVBoxLayout; titleBlock->setSpacing(3);
    title_ = new QLabel("-", content); title_->setObjectName("gameTitle"); title_->setWordWrap(true); title_->setTextFormat(Qt::PlainText);
    titleBlock->addWidget(title_);
    originalTitle_ = new QLabel(content); originalTitle_->setObjectName("gameOriginalTitle"); originalTitle_->setWordWrap(true);
    originalTitle_->setTextFormat(Qt::PlainText); originalTitle_->setProperty("muted", true); originalTitle_->hide();
    titleBlock->addWidget(originalTitle_);
    info->addLayout(titleBlock);

    status_ = new StatusPill(content); status_->setObjectName("gameStatus");
    status_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    info->addWidget(status_, 0, Qt::AlignLeft);

    setupState_ = new QLabel(content); setupState_->setObjectName("gameSetupStatus");
    setupState_->setWordWrap(true); setupState_->setTextFormat(Qt::PlainText); setupState_->hide(); info->addWidget(setupState_);
    launchFix_ = new QPushButton(content);
    launchFix_->setObjectName("launchFix");
    launchFix_->hide();
    info->addWidget(launchFix_);
    auto logButton = new QPushButton("View launch log", content);
    logButton->setObjectName("viewLaunchLog");
    logButton->hide();
    info->addWidget(logButton);
    connect(logButton, &QPushButton::clicked, this, [this] { manageTab("Diagnostics"); });
    connect(launchFix_, &QPushButton::clicked, this, [this] {
        try {
            if (!library_ || !rootAvailable() || !model_->actionsAllowed) return;
            const auto g = library_->game(selected().id);
            if (library_->supervisorActive(g.id)) return;
            const auto hint = setupHint(*library_, g, library_->status(g));
            if (hint.button != launchFix_->text() || hint.value != launchFix_->property("value").toString()) {
                refresh(); return;
            }
            switch (hint.action) {
            case Fix::Reinstall:
                if (geUpdates_ && !geUpdates_->checking() && geUpdates_->installingVersion().isEmpty()) {
                    geUpdates_->install(hint.value);
                    message(geUpdates_->status());
                } else message("Another Proton operation is in progress. Try again when it finishes.");
                break;
            case Fix::Retry: launchGame(g.id, false, {}, {}, false, false, false, hint.value); break;
            case Fix::Executable: chooseExecutable(g.id); break;
            case Fix::Setup: manageTab("Setup"); break;
            case Fix::Compatibility: manageTab("Compatibility"); break;
            case Fix::Advanced: manageTab("Advanced"); break;
            case Fix::Settings: settings(); break;
            case Fix::Saves: manageTab("Saves"); break;
            case Fix::Relink: relinkGame(); break;
            case Fix::Component: manageTab("Compatibility", hint.value); break;
            case Fix::Diagnostics: manageTab("Diagnostics"); break;
            }
        } catch (const std::exception &error) { message(QString::fromUtf8(error.what())); }
    });

    cover_ = new Cover(content); info->addWidget(cover_);

    detailActionBar_ = new QWidget(panel); detailActionBar_->setObjectName("detailActionBar");
    auto actionRow = new QHBoxLayout(detailActionBar_); actionRow->setContentsMargins(0, 2, 0, 2); actionRow->setSpacing(6);
    detailPrimaryAction_ = new QPushButton(uiIcon("play"), "Play", detailActionBar_);
    detailPrimaryAction_->setObjectName("detailPrimaryAction"); detailPrimaryAction_->setIconSize(QSize(19, 19));
    markPrimary(detailPrimaryAction_);
    detailManageAction_ = new QPushButton(uiIcon("manage"), "Manage", detailActionBar_);
    detailManageAction_->setObjectName("detailManageAction"); detailManageAction_->setIconSize(QSize(19, 19));
    detailMoreAction_ = new QToolButton(detailActionBar_);
    detailMoreAction_->setObjectName("detailMoreAction");
    detailMoreAction_->setIcon(uiIcon("more")); detailMoreAction_->setIconSize(QSize(18, 18));
    detailMoreAction_->setToolTip("More actions"); detailMoreAction_->setAccessibleName("More actions");
    detailMoreAction_->setFixedSize(38, 38);
    detailPrimaryAction_->setMinimumHeight(22); detailManageAction_->setMinimumHeight(22);
    actionRow->addWidget(detailPrimaryAction_, 1);
    actionRow->addWidget(detailManageAction_);
    actionRow->addWidget(detailMoreAction_);


    connect(detailPrimaryAction_, &QPushButton::clicked, this, [this] {
        (table_->currentIndex().data(RemoteRole).toBool() ? listInstall_ : listPlay_)->trigger();
    });
    connect(detailManageAction_, &QPushButton::clicked, this, [this] { manage(); });
    connect(detailMoreAction_, &QToolButton::clicked, this, [this, showActions] {
        showActions(detailMoreAction_->mapToGlobal(QPoint(0, detailMoreAction_->height() + 4)), true);
    });

    auto metaCard = new QFrame(content); metaCard->setObjectName("detailMetaCard");
    auto metaLayout = new QVBoxLayout(metaCard); metaLayout->setContentsMargins(11, 9, 11, 9); metaLayout->setSpacing(6);
    const auto makeMetaRow = [&](const QString &captionText, const QString &valueName, QLabel **valueOut, bool richText = false) {
        auto rowWidget = new QWidget(metaCard); rowWidget->setProperty("metaRow", true);
        auto row = new QHBoxLayout(rowWidget); row->setContentsMargins(0, 1, 0, 1); row->setSpacing(8);
        auto caption = new QLabel(captionText, rowWidget); caption->setProperty("metaCaption", true);
        caption->setMinimumWidth(114);
        auto value = new QLabel("—", rowWidget); value->setObjectName(valueName);
        value->setTextFormat(richText ? Qt::RichText : Qt::PlainText);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setWordWrap(true);
        if (richText) {
            value->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            value->setCursor(Qt::PointingHandCursor);
        }
        row->addWidget(caption); row->addWidget(value, 1);
        metaLayout->addWidget(rowWidget);
        *valueOut = value;
        return rowWidget;
    };
    playedTimeRow_ = makeMetaRow("Time played", "gameTimePlayed", &timePlayed_);
    playedTimeRow_->setObjectName("gamePlayedTimeRow");
    playedTimeRow_->hide();
    expectedTimeRow_ = makeMetaRow("Expected play time", "metadataPlaytime", &playtimeValue_);
    lastPlayedRow_ = makeMetaRow("Last played", "gameLastPlayed", &lastPlayed_);
    developerRow_ = makeMetaRow("Developer", "detailDeveloper", &detailDeveloper_);
    developerRow_->hide();
    vndbRow_ = makeMetaRow("VNDB", "detailVndbLink", &detailVndbLink_, true);
    vndbRow_->hide();
    connect(detailVndbLink_, &QLabel::linkActivated, this, [](const QString &link) {
        const QUrl url(link);
        if (url.scheme() == "https" && url.host() == "vndb.org" && validVndbId(url.path().mid(1))) QDesktopServices::openUrl(url);
    });
    metaCard_ = metaCard;
    info->addWidget(metaCard);

    detail_ = new QLabel(content); detail_->setObjectName("gameDetailNote"); detail_->setWordWrap(true); detail_->setTextFormat(Qt::PlainText); detail_->setProperty("muted", true); info->addWidget(detail_);
    syncState_ = new QLabel(content); syncState_->setObjectName("gameSyncStatus");
    syncState_->setWordWrap(true); syncState_->setTextFormat(Qt::PlainText); syncState_->hide(); info->addWidget(syncState_);

    synopsisHeading_ = new QLabel("SYNOPSIS", content); synopsisHeading_->setProperty("microHeading", true);
    info->addWidget(synopsisHeading_);
    synopsis_ = new SynopsisView("gameDescription", content);
    info->addWidget(synopsis_);

    tagsHeading_ = new QLabel("TAGS", content); tagsHeading_->setProperty("microHeading", true);
    info->addWidget(tagsHeading_);
    tags_ = new QLabel("No tags", content); tags_->setObjectName("metadataTags"); tags_->setTextFormat(Qt::PlainText); tags_->setWordWrap(true); info->addWidget(tags_);

    info->addStretch();
    scroll->setWidget(content); p->addWidget(scroll, 1); p->addWidget(detailActionBar_); body->addWidget(panel);
    workspaceLayout->addLayout(body, 1);
    downloads_ = new QVBoxLayout; downloads_->setSpacing(6); workspaceLayout->addLayout(downloads_);
    rootLayout->addWidget(workspace, 1);

    auto statusBar = new QFrame(central); statusBar->setObjectName("statusBar");
    auto footer = new QHBoxLayout(statusBar); footer->setContentsMargins(18, 7, 18, 7); footer->setSpacing(12);
    notice_ = new QLabel("", statusBar); notice_->setObjectName("libraryNotice"); notice_->setTextFormat(Qt::PlainText); notice_->setWordWrap(true);
    footer->addWidget(notice_, 1);
    rootLabel_ = new QLabel("Choose a Games folder.", statusBar); rootLabel_->setProperty("muted", true); rootLabel_->setTextFormat(Qt::RichText);
    rootLabel_->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    rootLabel_->setMaximumWidth(380); rootLabel_->setObjectName("gamesFolderLink"); rootLabel_->setCursor(Qt::PointingHandCursor);
    footer->addWidget(rootLabel_);
    rootLayout->addWidget(statusBar);

    if (QFileInfo::exists(appDataDirectory() + "/tools/lunahook/active.json"))
        QTimer::singleShot(0, this, [this] { runHookManager("update"); });

    const auto checkAsset = uiAssetPath("check");
    const auto checkDisabledAsset = uiAssetPath("check-disabled");
    const auto chevronAsset = uiAssetPath("chevron-down");
    const auto chevronDisabledAsset = uiAssetPath("chevron-down-disabled");
    setStyleSheet(QString(R"(
        QWidget { background: #091321; color: #e4ecf6; font-size: 13.5px; }
        QLabel { background: transparent; }
        QLabel[muted="true"], QLabel#libraryNotice { color: #95abc4; font-size: 12.5px; }
        QWidget[synopsisView="true"] { background: transparent; }
        QToolButton[synopsisToggle="true"] {
            background: transparent; color: #87c6ff; border: 1px solid transparent;
            padding: 4px 6px; min-height: 22px; border-radius: 6px; font-size: 13px;
        }
        QToolButton[synopsisToggle="true"]:hover { background: #193553; color: #c8e5ff; }
        QToolButton[synopsisToggle="true"]:focus { border-color: #69b4ff; }
        QLabel#gameDescription { color: #b7c8dd; font-size: 13px; }
        QLabel#gameOriginalTitle { color: #8ea6c2; font-size: 12px; }
        QLabel[microHeading="true"] { color: #9ab4d1; font-size: 11px; font-weight: 700; letter-spacing: 0.7px; margin-top: 2px; }
        QLabel[sectionHeading="true"] { color: #84a5c7; font-size: 11px; font-weight: 700; letter-spacing: 0.7px; }
        QLabel[metaCaption="true"] { color: #a1b7cf; font-size: 12.5px; }
        QLabel#brand { font-size: 22px; font-weight: 700; color: #f0f6ff; letter-spacing: -0.3px; }
        QLabel#libraryCountBadge { color: #a7bdd6; font-size: 13px; }
        QLabel#emptyTitle { color: #eef6ff; font-weight: 600; font-size: 22px; }
        QPushButton[quiet="true"] { background: transparent; border-color: transparent; padding: 7px 9px; }
        QPushButton[quiet="true"]:hover { background: #192f4a; border-color: #2d4868; }
        QPushButton[quiet="true"]:pressed { background: #0a1626; }
        QPushButton[quiet="true"]:disabled { color: #788da6; background: transparent; }
        QPushButton#addGameButton { background: #183958; border-color: #37658e; color: #d3ecff; font-weight: 600; }
        QPushButton#addGameButton:hover { background: #224e76; border-color: #5b97c9; }
        QPushButton#addGameButton:pressed { background: #122a42; }
        QPushButton[filter="true"] { background: transparent; border: 1px solid #293d57; border-radius: 16px; padding: 5px 13px; min-height: 20px; color: #b6c8dd; }
        QPushButton[filter="true"]:hover { background: #162a43; border-color: #43658c; color: #f0f7ff; }
        QPushButton[filter="true"]:checked { background: #214766; border-color: #528fc2; color: #ebf7ff; }
        QComboBox#librarySort { padding: 7px 28px 7px 11px; min-height: 20px; }
        QLabel#gameTitle { font-size: 20px; font-weight: 700; color: #f2f7ff; }

        QFrame#topHeader { background: #0e1c2f; border-bottom: 1px solid #1e334e; }
        QFrame#headerSeparator { background: #223854; border: none; }
        QFrame#viewSwitcher { background: #0b1626; border: 1px solid #243955; border-radius: 7px; }
        QFrame#statusBar { background: #0d192b; border-top: 1px solid #1d314b; }

        QFrame#detailPanel { background: #112136; border: 1px solid #223753; border-radius: 10px; }
        QWidget#detailContent, QWidget#detailActionBar, QWidget#detailViewport, QScrollArea { background: transparent; }
        QFrame#detailMetaCard { background: #0d1a2c; border: 1px solid #1e324d; border-radius: 7px; }
        QWidget[metaRow="true"] { background: transparent; }

        QLabel#gameSetupStatus { background: #122841; border: 1px solid #274d73; border-left: 3px solid #8dcfff; border-radius: 6px; padding: 8px 10px; color: #bfe4ff; font-size: 12.5px; }
        QLabel#gameSyncStatus { background: #262118; border: 1px solid #59492a; border-left: 3px solid #dfb676; border-radius: 6px; padding: 8px 10px; color: #ebd09d; font-size: 12.5px; }
        QLabel#gameDetailNote { background: #0e1c2f; border: 1px solid #20344e; border-radius: 6px; padding: 8px 10px; color: #9db3cc; font-size: 12.5px; }
        QLabel#metadataTags { background: #162942; border: 1px solid #253d5c; border-radius: 6px; padding: 7px 10px; color: #bfd2e6; font-size: 12px; }

        QFrame[sectionCard="true"] { background: #0f1e33; border: 1px solid #203550; border-radius: 8px; }
        QFrame[sectionCard="true"] > .QWidget { background: transparent; }

        QLineEdit, QPlainTextEdit, QComboBox { background: #13243a; border: 1px solid #2a415e; border-radius: 6px; padding: 7px 10px; color: #e6eef8; selection-background-color: #2f608c; }
        QLineEdit#librarySearch { background: #0c1829; border: 1px solid #243955; border-radius: 7px; padding: 7px 10px; min-height: 22px; }
        QLineEdit#librarySearch:focus { background: #0e1c30; border: 1px solid #62a4dc; }
        QLineEdit:hover, QPlainTextEdit:hover, QComboBox:hover { border-color: #3e5e85; }
        QLineEdit:focus, QPlainTextEdit:focus, QComboBox:focus { border: 1px solid #62a4dc; }
        QLineEdit:disabled, QPlainTextEdit:disabled, QComboBox:disabled { color: #6e839c; background: #0e1b2d; border-color: #1e3047; }

        QComboBox { padding-right: 28px; combobox-popup: 0; }
        QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: top right; width: 26px; border: none; background: transparent; }
        QComboBox::down-arrow { image: url("%3"); width: 13px; height: 13px; }
        QComboBox::down-arrow:disabled { image: url("%4"); }
        QComboBox QFrame { background-color: #122339; border: 1px solid #355174; }
        QComboBox QAbstractItemView, QComboBox QListView, QFrame[sectionCard="true"] QComboBox QAbstractItemView, QFrame[sectionCard="true"] QComboBox QAbstractItemView QWidget { background-color: #122339; color: #e6eef8; }
        QComboBox QAbstractItemView, QComboBox QListView { border: none; selection-background-color: #2d5e8a; selection-color: #f2f7ff; outline: none; padding: 4px; }
        QComboBox QAbstractItemView::item { background-color: #122339; color: #e6eef8; padding: 6px 10px; border-radius: 4px; }
        QComboBox QAbstractItemView::item:hover { background-color: #1c3554; }
        QComboBox QAbstractItemView::item:selected { background-color: #2d5e8a; color: #f2f7ff; }

        QPushButton, QToolButton { background: #172b45; border: 1px solid #2f4969; border-radius: 6px; padding: 7px 13px; min-height: 20px; color: #e2ebf6; font-weight: 500; }
        QDialog QLineEdit, QDialog QPlainTextEdit, QDialog QComboBox { padding: 6px 9px; }
        QDialog QComboBox { padding-right: 28px; }
        QDialog QPushButton, QDialog QToolButton { padding: 6px 12px; min-height: 19px; }
        QToolButton { padding: 4px 8px; }
        QFrame#viewSwitcher QToolButton { background: transparent; border: 1px solid transparent; border-radius: 5px; padding: 0; min-height: 0; }
        QFrame#viewSwitcher QToolButton:hover { background: #182d47; border-color: #2b4566; }
        QFrame#viewSwitcher QToolButton:checked { background: #2d5e8a; border-color: #4c86b8; }
        QToolButton#detailMoreAction { padding: 0; min-height: 0; }
        QLineEdit QToolButton { padding: 0; border: none; background: transparent; min-height: 0; }
        QDialog#hookInspector QPushButton { padding: 6px 8px; }
        QPushButton#hookAdvanced:checked { background: #254d73; border-color: #6094be; }
        QDialog#hookInspector QPushButton#hookFontLarger, QDialog#hookInspector QPushButton#hookFontSmaller { padding: 6px 2px; }

        QPushButton:hover, QToolButton:hover { background: #213a5a; border-color: #446892; }
        QPushButton:pressed, QToolButton:pressed { background: #14253b; }
        QPushButton:focus, QToolButton:focus { border: 1px solid #6fb0e3; }
        QPushButton:disabled, QToolButton:disabled { color: #687d96; background: #112034; border-color: #203249; }

        QPushButton[primary="true"] { background: #1868a8; border: 1px solid #549ad2; color: #ffffff; font-weight: 600; }
        QPushButton[primary="true"]:hover { background: #2175b4; border-color: #80bdf0; }
        QPushButton[primary="true"]:pressed { background: #254f75; }
        QPushButton[primary="true"]:disabled { background: #162940; border-color: #243954; color: #6c829c; }

        QPushButton[danger="true"] { background: #281923; border: 1px solid #7a424d; color: #f0b0b5; }
        QPushButton[danger="true"]:hover { background: #3f212e; border-color: #a65764; color: #ffd4d8; }
        QPushButton[danger="true"]:disabled { background: #121f31; border-color: #23344a; color: #687d96; }

        QPushButton[filter="true"]:focus, QPushButton[primary="true"]:focus, QPushButton[danger="true"]:focus,
        QPushButton[quiet="true"]:focus, QPushButton#addGameButton:focus, QFrame#viewSwitcher QToolButton:focus { border-color: #acdfff; }
        QCheckBox::indicator:focus { border-color: #acdfff; }
        QCheckBox { spacing: 8px; color: #dce6f3; background: transparent; }
        QCheckBox:disabled { color: #6c819a; }
        QCheckBox::indicator, QAbstractItemView::indicator { width: 16px; height: 16px; border-radius: 4px; background: #13243a; border: 1px solid #3d5a7c; }
        QCheckBox::indicator:hover, QAbstractItemView::indicator:hover { background: #1c324e; border-color: #62a4dc; }
        QCheckBox::indicator:checked, QAbstractItemView::indicator:checked { background: #2d5e8a; border-color: #5b97cb; image: url("%1"); }
        QCheckBox::indicator:checked:hover, QAbstractItemView::indicator:checked:hover { background: #3971a3; border-color: #71b0e0; }
        QCheckBox::indicator:disabled, QAbstractItemView::indicator:disabled { background: #0e1b2d; border-color: #24364d; }
        QCheckBox::indicator:checked:disabled, QAbstractItemView::indicator:checked:disabled { background: #1a334d; border-color: #2c4a6b; image: url("%2"); }

        QListView#gameGrid { background: transparent; border: none; outline: none; }
        QListWidget { background: #0d1a2c; border: 1px solid #243a56; border-radius: 6px; padding: 3px; outline: none; }
        QListWidget::item { padding: 6px 9px; border-radius: 4px; }
        QListWidget::item:hover { background: #172b45; }
        QListWidget::item:selected { background: #264f75; color: #f2f7ff; }

        QTableView { background: #0f1e33; alternate-background-color: #12233a; border: 1px solid #223854; border-radius: 8px; selection-background-color: #1d3c5e; outline: none; }
        QTableView::item { padding-left: 10px; padding-right: 12px; }
        QHeaderView { background: #13253d; }
        QHeaderView::section { background: #13253d; color: #8da9c7; font-size: 12px; font-weight: 700; padding: 10px 12px; border: none; border-bottom: 1px solid #223854; }

        QMenu { background: #122339; color: #e6eef8; border: 1px solid #355072; border-radius: 7px; padding: 5px; }
        QMenu::item { padding: 7px 22px 7px 11px; border-radius: 4px; }
        QMenu::item:selected { background: #2d5e8a; color: #f2f7ff; }
        QMenu::item:disabled { color: #8398b1; }
        QMenu::separator { height: 1px; background: #233955; margin: 4px 6px; }

        QTabWidget::pane { background: #0b1626; border: 1px solid #223753; border-radius: 8px; top: -1px; }
        QTabBar::tab { background: #13243a; color: #9ab2cc; border: 1px solid #223753; border-bottom: none; border-top-left-radius: 6px; border-top-right-radius: 6px; padding: 8px 13px; margin-right: 3px; font-weight: 500; }
        QTabBar::tab:hover { background: #1b314e; color: #dce7f4; }
        QTabBar::tab:selected { background: #2d5e8a; border-color: #4c86b8; color: #f2f7ff; font-weight: 600; }

        QScrollArea { border: none; }
        QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 2px; }
        QScrollBar::handle:vertical { background: #425f80; border-radius: 3px; min-height: 28px; }
        QScrollBar::handle:vertical:hover { background: #6a90b9; }
        QScrollBar::handle:vertical:disabled { background: transparent; }
        QScrollArea#detailScroll QWidget#qt_scrollarea_vcontainer { background: transparent; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
        QScrollBar:horizontal { background: transparent; height: 7px; margin: 1px 2px; }
        QScrollBar::handle:horizontal { background: #425f80; border-radius: 3px; min-width: 28px; }
        QScrollBar::handle:horizontal:hover { background: #6a90b9; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
        QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }

        QProgressBar { background: #0d1a2c; border: 1px solid #253c59; border-radius: 5px; text-align: center; color: #dce7f4; font-size: 11.5px; min-height: 16px; max-height: 16px; }
        QProgressBar::chunk { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2d5e8a, stop:1 #5ea3db); border-radius: 4px; }

        QToolTip { background: #0e1c2f; color: #e8f0fa; border: 1px solid #3c5d82; border-radius: 5px; padding: 5px 8px; font-size: 12px; }
        QMessageBox { background: #0d1a2c; }
    )").arg(checkAsset, checkDisabledAsset, chevronAsset, chevronDisabledAsset));
    connect(add, &QPushButton::clicked, this, [this] { addGame(); });
    connect(statsBtn, &QPushButton::clicked, this, [this] {
        const auto g = selected();
        const bool hasLocal = library_ && !g.id.isEmpty() && !model_->remoteGames.contains(g.id);
        stats(hasLocal ? g.id : QString(), !hasLocal);
    });
    connect(config, &QPushButton::clicked, this, [this] { settings(); });
    connect(rootLabel_, &QLabel::linkActivated, this, [this] {
        if (rootPath_.isEmpty()) { firstRunSetup(); return; }
        if (!rootPath_.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(rootPath_))) message("Could not open the Games folder in your file explorer.");
    });
    connect(scanButton_, &QPushButton::clicked, this, [this] { scan(); });
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &text) {
        proxy_->setFilterFixedString(text);
        if (!table_->currentIndex().isValid() && proxy_->rowCount() > 0) table_->selectRow(0);
        selectGame();
    });
    connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { selectGame(); });
    // Search hands focus to the results. Playing requires a separate activation.
    connect(search_, &QLineEdit::returnPressed, this, [this] {
        if (proxy_->rowCount()) views_->currentWidget()->setFocus();
    });
    connect(table_, &QTableView::activated, detailPrimaryAction_, &QPushButton::click);
    connect(grid_, &QListView::activated, detailPrimaryAction_, &QPushButton::click);
    scanDelay_.setSingleShot(true); scanDelay_.setInterval(1500);
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { scanDelay_.start(); });
    connect(&scanDelay_, &QTimer::timeout, this, [this] { if (pendingLaunch_.isEmpty()) startScan(true); });
    scanPoll_.setInterval(60);
    connect(&scanPoll_, &QTimer::timeout, this, [this] {
        if (importing_) return;
        if (!pendingScan_.valid() || pendingScan_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        scanPoll_.stop(); scanButton_->setEnabled(true);
        try {
            auto found = pendingScan_.get();
            if (removing_) return;
            if (!library_ || library_->root() != scanRoot_ || pendingScanGeneration_ != scanGeneration_) { scan(); return; }
            const int moved = library_->reconcileFolders(found);
            QStringList known; for (const auto &g : library_->games()) known.append(g.folder);
            found.candidates.removeIf([&](const Candidate &c) { return known.contains(c.folder); });
            const auto ready = copyTracker_.observe(found.candidates, discoveryClock_.elapsed());
            QSet<QString> existing; for (const auto &g : library_->games()) existing.insert(g.id);
            const int added = library_->import(ready, library_->settings()["runner"].toString());
            if (!watcher_.directories().isEmpty()) watcher_.removePaths(watcher_.directories());
            const auto failed = watcher_.addPaths(found.watchDirectories);
            refresh();
            for (const auto &g : library_->games()) if (!existing.contains(g.id)) queueAutomaticMetadata(g.id);
            if (copyTracker_.waiting()) {
                message(QString("%1 new folder(s): waiting for copying to settle… Existing games remain available.").arg(copyTracker_.waiting()), Notice::Copying);
                scanDelay_.start(2000);
            } else if (added || moved || !failed.isEmpty() ||
                       noticeKind_ == Notice::Scanning || noticeKind_ == Notice::Copying) {
                message(QString("%1 %2 · %3 new · %4 relinked").arg(model_->games.size())
                            .arg(model_->games.size() == 1 ? "game" : "games").arg(added).arg(moved) +
                        (failed.isEmpty() ? "" : " · Some folders could not be watched. Rescan after copying."));
                if (moved) scanDelay_.start();
            }
            if (!found.recoveryMessages.isEmpty()) message(found.recoveryMessages.join('\n'));
        } catch (const std::exception &e) { copyTracker_.clear(); refresh(); message(QString::fromUtf8(e.what())); }
    });
    connect(&heartbeatTimer_, &QTimer::timeout, this, [this] {
        if (!isVisible() || isMinimized()) return;
        // Two soft beats and a pause. Both views use the same monotonic clock.
        const auto phase = heartbeatClock_.elapsed() % 1450;
        const auto pulse = [phase](int peak, int width) {
            const qreal t = qMax(0., 1. - qAbs(phase - peak) / qreal(width));
            return t * t * (3 - 2 * t);
        };
        const auto beat = pulse(180, 180) + .65 * pulse(560, 200);
        if (beat == model_->heartbeat) return;
        model_->heartbeat = beat;
        status_->setHeartbeat(table_->currentIndex().data(HeartbeatRole).toReal());
        const bool grid = grid_->isVisible();
        auto view = grid ? static_cast<QAbstractItemView *>(grid_) : table_;
        for (auto it = model_->activity.cbegin(); it != model_->activity.cend(); ++it) {
            const auto index = proxy_->mapFromSource(model_->index(it.key(), grid ? 0 : 2));
            if (index.isValid()) view->update(index);
        }
    });
    launchPoll_.setInterval(500);
    connect(&launchPoll_, &QTimer::timeout, this, [this] {
        try {
            if (!library_) return;
            if (!rootAvailable()) {
                launchPoll_.stop(); finishHook(); pendingLaunch_.clear(); pendingInstaller_ = false; pendingPrepare_ = false; refresh();
                message("Games library unavailable. Reconnect it and press Rescan."); return;
            }
            const auto j = readJson(library_->gamePath(pendingLaunch_, "status.json"));
            const auto state = j["state"].toString();
            if (model_->updateState(*library_, pendingLaunch_)) selectGame();
            const bool active = library_->supervisorActive(pendingLaunch_);
            if (active && state == "Running" && noticeKind_ == Notice::Starting)
                message("Playing " + library_->game(pendingLaunch_).name);
            const auto recovery = active ? QString() : library_->recoveryIssue(pendingLaunch_);
            if (!active && (state != "Starting" || !recovery.isEmpty())) {
                const auto completedId = pendingLaunch_;
                const bool completedInstaller = pendingInstaller_;
                const bool completedPrepare = pendingPrepare_;
                launchPoll_.stop(); finishHook(); pendingLaunch_.clear(); pendingInstaller_ = false; pendingPrepare_ = false;
                const auto result = j["message"].toString();
                refresh();
                message(!recovery.isEmpty() ? recovery : result.isEmpty() ? state : result);
                scanDelay_.start();
                if (completedPrepare && recovery.isEmpty() && state == "Ready" &&
                    !loadSaveServerConfig(*library_).enabled &&
                    !importedSaveCandidates(*library_, completedId).isEmpty()) {
                    try {
                        const auto root = library_->root();
                        const bool adopted = runSaveOperation(this, "Applying peer saves",
                            "Applying verified peer progress…", [root, completedId] {
                                Library worker(root);
                                return adoptInitialPeerSave(worker, completedId);
                            });
                        if (adopted) { refresh(); message("Game ready with peer saves."); }
                    } catch (const std::exception &e) {
                        message("Game prepared. Peer saves still need attention: " + QString::fromUtf8(e.what()));
                    }
                }
                if (completedInstaller && recovery.isEmpty() && (state == "Ready" || state == "Installation pending") &&
                    library_->game(completedId).executable.isEmpty()) chooseExecutable(completedId);
                if (completedInstaller && recovery.isEmpty()) queueAutomaticMetadata(completedId);
            } else if (!active && QDateTime::currentMSecsSinceEpoch() - launchStarted_ > 10000) {
                launchPoll_.stop(); finishHook(); pendingLaunch_.clear(); pendingInstaller_ = false; pendingPrepare_ = false;
                message("The launch supervisor did not start. Check the command-line output."); selectGame();
            }
        } catch (const std::exception &e) {
            launchPoll_.stop(); finishHook(); pendingLaunch_.clear(); pendingInstaller_ = false; pendingPrepare_ = false;
            updateActivity(rootAvailable());
            message(QString::fromUtf8(e.what()));
        }
    });
    syncTimer_.setInterval(30000);
    connect(&syncTimer_, &QTimer::timeout, this, [this] {
        refreshPeerGames(); retryPendingServerSaves(); selectGame();
    });
    playtimeTimer_.setInterval(1000);
    connect(&playtimeTimer_, &QTimer::timeout, this, [this] { if (library_ && isVisible() && !isMinimized()) updatePlaytime(); });
    playtimeTimer_.start();
    selectGame();
    const auto initial = root.isEmpty() ? loadAppSettings()["gamesRoot"].toString() : root;
    if (!initial.isEmpty()) {
        rootPath_ = canonicalPath(initial); updateRootLink(); libraryPicker_->showRoot(rootPath_);
        const auto remembered = loadAppSettings()["gamesRoot"].toString();
        rootRequiresDatabase_ = !remembered.isEmpty() && canonicalPath(remembered) == rootPath_;
        try { openRoot(initial, !rootRequiresDatabase_); } catch (const std::exception &e) { selectGame(); message(QString::fromUtf8(e.what())); }
    } else {
        updateRootLink();
        QTimer::singleShot(0, this, [this] { if (rootPath_.isEmpty()) firstRunSetup(); });
    }
}
void Window::playWithHook() {
    if (hookRunning_ && hookInspector_) {
        hookInspector_->showNormal();
        hookInspector_->raise();
        hookInspector_->activateWindow();
        return;
    }
    const auto g = selected();
    if (!library_ || !rootAvailable() || !pendingLaunch_.isEmpty() || !hookRequest_.isEmpty() ||
        model_->remoteGames.contains(g.id) || !hookGameEligible(g) || library_->busy(g.id)) return;
    hookRequest_ = g.id; selectGame();
    runHookManager("status", g.id);
}
void Window::finishHook() {
    if (!hookRunning_) return;
    hookRunning_ = false;
    if (hookInspector_) {
        hookInspector_->finish();
        if (hookInspector_->isVisible()) hookInspector_->setAttribute(Qt::WA_DeleteOnClose);
        else hookInspector_->deleteLater();
        hookInspector_.clear();
    }
    if (rootAvailable()) runHookManager("update");
}
void Window::runHookManager(const QString &action, const QString &id) {
    auto process = new QProcess(this);
    process->setObjectName("lunaHookManager");
    try {
        configureLunaHookManager(*process, action);
    } catch (const std::exception &e) {
        if (!id.isEmpty()) { hookRequest_.clear(); selectGame(); }
        process->deleteLater(); message(QString::fromUtf8(e.what())); return;
    }
    auto row = new DownloadProgress(downloads_, "LunaHook", "Cancel");
    if (action == "install") row->updateProgress("Installing verified text tools"); else row->hide();
    connect(row->button, &QPushButton::clicked, process, [process] { process->terminate(); });
    connect(process, &QProcess::readyReadStandardError, row, [process, row] {
        const auto bytes = process->readAllStandardError();
        process->setProperty("diagnostic", (process->property("diagnostic").toByteArray() + bytes).right(4096));
        if (bytes.contains("NOVELTY_PROGRESS")) row->show();
        row->readInstallerOutput(bytes);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, row, id](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            if (!id.isEmpty()) { hookRequest_.clear(); selectGame(); }
            message("LunaHook manager could not start: " + process->errorString());
            row->deleteLater(); process->deleteLater();
        }
    });
    connect(process, &QProcess::finished, this, [this, process, row, action, id](int code, QProcess::ExitStatus exit) {
        const auto result = QJsonDocument::fromJson(process->readAllStandardOutput()).object();
        const auto diagnostic = QString::fromUtf8(process->property("diagnostic").toByteArray()).trimmed().section('\n', -1);
        row->deleteLater(); process->deleteLater();
        if (!id.isEmpty()) { hookRequest_.clear(); selectGame(); }
        if (exit != QProcess::NormalExit) { message("LunaHook operation stopped."); return; }
        if (action == "status" && (code || !QFileInfo(result["path"].toString() + "/kimochi-hookd-x64.exe").isFile())) {
            hookRequest_ = id; selectGame();
            if (QMessageBox::question(this, "Install text tools?", "Download and verify the shared LunaHook text tools for this game?",
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes) runHookManager("install", id);
            else { hookRequest_.clear(); selectGame(); }
        } else if (code) message(diagnostic.isEmpty() ? "LunaHook manager failed." : diagnostic);
        else if (result["status"] == "staged") message("LunaHook update will activate between hook sessions.");
        else if (!id.isEmpty() && pendingLaunch_.isEmpty()) launchGame(id, false, {}, {}, false, false, true);
        else if (!id.isEmpty()) message("Text tools are ready. Use Play with hook after the running game closes.");
    });
    process->start();
}
Window::~Window() {
    // QProcess can emit finished while its destructor waits. Disarm callbacks
    // before Qt starts destroying the download row and the rest of the window.
    for (auto manager : findChildren<QProcess *>("lunaHookManager", Qt::FindDirectChildrenOnly)) {
        QObject::disconnect(manager, nullptr, nullptr, nullptr);
        if (manager->state() != QProcess::NotRunning) manager->kill();
        delete manager;
    }
    delete runtimeJob_;
    delete umuJob_;
    delete downloadConnection_;
    playtimeTimer_.stop();
    syncTimer_.stop();
    if (serverRetryProcess_ && serverRetryProcess_->state() != QProcess::NotRunning) {
        serverRetryProcess_->kill(); serverRetryProcess_->waitForFinished(1000);
    }
    peerDiscovery_.reset();
    for (auto connection : catalogueConnections_) { connection->close(); delete connection; }
    catalogueConnections_.clear();
    cataloguePeers_.clear();
    onlinePeers_.clear();
    peerGames_.clear();
    peerLastAttempt_.clear();
    saveListener_.reset();
}
void Window::retryPendingServerSaves() {
    if (!library_ || !rootAvailable() || serverRetryProcess_ || !pendingLaunch_.isEmpty() || importing_ || removing_) return;
    try {
        if (!loadSaveServerConfig(*library_).enabled) return;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (const auto &game : library_->games()) {
            if (library_->status(game) != "Sync pending" || library_->busy(game.id) ||
                serverNextRetry_.value(game.id) > now) continue;
            try { if (loadSaveConfig(*library_, game.id).mappings.isEmpty()) continue; }
            catch (const std::exception &) { continue; }
            const auto root = library_->root(), id = game.id;
            auto process = new QProcess(this);
            serverRetryProcess_ = process;
            const auto complete = [this, process, root, id](bool succeeded) {
                if (serverRetryProcess_ != process) return;
                serverRetryProcess_ = nullptr;
                process->deleteLater();
                if (!library_ || library_->root() != root) return;
                QString state;
                try {
                    if (!rootAvailable()) return;
                    state = library_->status(library_->game(id));
                    if (model_->updateState(*library_, id)) selectGame();
                } catch (const std::exception &) {
                    // The title can disappear between worker exit and delivery of this signal.
                    serverRetryFailures_.remove(id); serverNextRetry_.remove(id);
                    return;
                }
                if (succeeded || state == "Ready" || state == "Save conflict") {
                    serverRetryFailures_.remove(id); serverNextRetry_.remove(id);
                } else {
                    const auto failures = std::min(4, serverRetryFailures_.value(id) + 1);
                    serverRetryFailures_.insert(id, failures);
                    serverNextRetry_.insert(id, QDateTime::currentMSecsSinceEpoch() +
                                               qint64(30000) * (1 << failures));
                }
            };
            connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                    [complete](int code, QProcess::ExitStatus exit) { complete(exit == QProcess::NormalExit && code == 0); });
            connect(process, &QProcess::errorOccurred, this, [complete](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) complete(false);
            });
            process->setProgram(launcherExecutable_);
            process->setArguments({"--root", root, "--sync-server-game", id});
            process->start();
            return;
        }
    } catch (const std::exception &error) { message(QString::fromUtf8(error.what())); }
}
void Window::message(const QString &s, Notice kind) {
    noticeKind_ = kind;
    notice_->setText(s);
}
void Window::updateRootLink() {
    rootLabel_->setToolTip(rootPath_);
    const auto label = QFontMetrics(rootLabel_->font()).elidedText(rootPath_, Qt::ElideMiddle, 375).toHtmlEscaped();
    rootLabel_->setText(rootPath_.isEmpty() ? "<a style='color:#9eafc5' href='setup'>Get started…</a>" : "<a style='color:#9eafc5' href='games-folder'>" + label + "</a>");
}
Game Window::selected() const {
    auto i = proxy_->mapToSource(table_->currentIndex());
    return i.isValid() ? model_->games.value(i.row()) : Game{};
}
bool Window::rootAvailable() const {
    return library_ && QFileInfo(library_->root()).isDir() && QFileInfo(library_->dataRoot() + "/library.sqlite").isFile();
}
void Window::openRoot(const QString &root, bool allowCreation, const QString &initialRecipe) {
    if (!pendingLaunch_.isEmpty() || removing_ || importing_ || serverRetryProcess_)
        throw std::runtime_error("Wait for the current operation to finish before switching libraries.");
    if (hookRunning_ || !hookRequest_.isEmpty() || (library_ && hookSessionInUse()))
        throw std::runtime_error("Finish the active hook session before switching Games folders.");
    if (runtimeJob_ || umuJob_ || !model_->peerDownload.isEmpty() || geProgress_)
        throw std::runtime_error("Finish or cancel the active download before switching Games folders.");
    if (!allowCreation && !QFileInfo(QDir(root).filePath(".novelty/library.sqlite")).isFile())
        throw std::runtime_error("Your Games library is unavailable. Reconnect it and press Rescan, or choose another Games folder.");
    libraryPicker_->validateRoot(canonicalPath(root));
    auto next = initialRecipe.isEmpty() ? std::make_unique<Library>(root) : prepareSetupLibrary(root, initialRecipe);
    auto saveRecovery = next->recoverSettingsChanges();
    saveRecovery.append(recoverSaveRestores(*next));
    saveRecovery.append(recoverPeerSaveTransfers(*next));
    saveRecovery.append(recoverSaveObservations(*next));
    saveRecovery.append(recoverPendingSaveSnapshots(*next));
    setAppSetting("gamesRoot", next->root());
    peerDiscovery_.reset();
    for (auto connection : catalogueConnections_) { connection->close(); delete connection; }
    catalogueConnections_.clear(); cataloguePeers_.clear(); peerGames_.clear(); peerLastAttempt_.clear();
    onlinePeers_.clear(); serverNextRetry_.clear(); serverRetryFailures_.clear();
    saveListener_.reset();
    library_ = std::move(next); rootPath_ = library_->root(); copyTracker_.clear(); scanDelay_.stop();
    libraryPicker_->rememberRoot(rootPath_, library_->profileId());
    geUpdates_ = std::make_unique<GeUpdateManager>(rootPath_, this);
    geUpdates_->installOutput = [this](const QByteArray &bytes) { if (geProgress_) geProgress_->readInstallerOutput(bytes); };
    geUpdates_->installChanged = [this] {
        if (!geUpdates_->installingVersion().isEmpty()) {
            geProgress_ = new DownloadProgress(downloads_, geUpdates_->installingVersion(), "Cancel");
            connect(geProgress_->button, &QPushButton::clicked, geUpdates_.get(), &GeUpdateManager::cancelInstall);
            geProgress_->updateProgress("Downloading and verifying");
        } else if (geProgress_) {
            delete geProgress_; geProgress_ = nullptr;
            message(geUpdates_->status());
            refresh();
        }
    };
    QTimer::singleShot(0, geUpdates_.get(), [updates = geUpdates_.get()] { updates->checkAtStartup(); });
    lanListenIssue_.clear();
    saveListener_ = std::make_unique<LanListener>(*library_, false, this);
    saveListener_->onConnection = [this](LanConnection *connection) {
        connection->onReady = [this, connection](const QString &) {
            auto exchange = new LanSaveExchange(*library_, *connection, connection);
            auto games = new LanGameExchange(*library_, *connection, *exchange, connection);
            games->coverStamp = [this](const QString &id) {
                const QFileInfo file(metadataCoverPath(library_->dataRoot(), id));
                return QString::number(file.lastModified().toMSecsSinceEpoch()) + ':' + QString::number(file.size());
            };
            games->previewData = [this](const QString &id) {
                const auto path = metadataCoverPath(library_->dataRoot(), id);
                invalidateCover(path);
                const auto image = cachedCover(path);
                QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
                if (!image.isNull()) image.scaled(240, 336, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&buffer, "JPEG", 65);
                return QJsonObject{{"cover_absent", !QFileInfo::exists(path)}, {"cover", bytes.size() <= 30 * 1024 ? QString::fromLatin1(bytes.toBase64()) : QString()}};
            };
            // Legacy unsolicited offers are deferred by LanSaveExchange. The listener
            // remains available for game installation and requested manual transfers.
        };
        connection->onError = [connection](const QString &) { connection->deleteLater(); };
        return true;
    };
    if (!saveListener_->listen(QHostAddress::AnyIPv4, 38373) &&
        !saveListener_->listen(QHostAddress::AnyIPv4, 0)) {
        lanListenIssue_ = "LAN save listening is unavailable: " + saveListener_->errorString();
        saveListener_.reset();
    }
    syncTimer_.start();
    if (saveListener_) {
        peerDiscovery_ = std::make_unique<LanDiscovery>(*library_, saveListener_->serverPort());
        peerDiscovery_->onPeer = [this](const TrustedPeer &peer) { queryPeerGames(peer); };
    }
    QTimer::singleShot(1000, this, [this] { refreshPeerGames(); });
    ++autoMetadataGeneration_; autoMetadataQueue_.clear(); autoMetadataQueued_.clear(); autoMetadataActive_ = false;
    rootRequiresDatabase_ = true; ++scanGeneration_;
    if (!watcher_.directories().isEmpty()) watcher_.removePaths(watcher_.directories());
    watcher_.addPath(rootPath_);
    for (auto g : library_->games()) if (library_->supervisorActive(g.id)) {
        pendingLaunch_ = g.id; launchStarted_ = QDateTime::currentMSecsSinceEpoch(); launchPoll_.start(); break;
    }
    detailGameId_.clear();
    updateRootLink(); refresh();
    if (!saveRecovery.isEmpty()) message(saveRecovery.join("\n"));
    QTimer::singleShot(0, this, [this, quiet = !saveRecovery.isEmpty()] { startScan(quiet); });
}
void Window::chooseRoot() {
    if (rootPath_.isEmpty()) { firstRunSetup(); return; }
    if (!pendingLaunch_.isEmpty()) { message("Wait until this launch finishes before switching libraries."); return; }
    const auto path = QFileDialog::getExistingDirectory(this, "Choose your main Games folder", library_ ? library_->root() : QDir::homePath());
    if (path.isEmpty()) return;
    try { openRoot(path); } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
}
void Window::refresh() {
    // Add game publishes the new row after the cover lookup or its deadline.
    if (importing_) return;
    const auto id = selected().id;
    QList<PeerGame> peers;
    for (const auto &catalogue : peerGames_) peers.append(catalogue);
    std::sort(peers.begin(), peers.end(), [](const PeerGame &a, const PeerGame &b) { return a.id() < b.id(); });
    if (rootAvailable()) {
        static_cast<LibraryProxy *>(proxy_)->readStats(library_->root());
        model_->load(*library_, peers);
    }
    else if (library_) model_->unavailable();
    for (int row = 0; row < model_->games.size(); ++row) if (model_->games[row].id == id) {
        table_->setCurrentIndex(proxy_->mapFromSource(model_->index(row, 0))); break;
    }
    if (!table_->currentIndex().isValid() && proxy_->rowCount() > 0) table_->selectRow(0);
    selectGame();
}
void Window::revealGame(const QString &id) {
    for (int row = 0; row < model_->games.size(); ++row) {
        if (model_->games[row].id != id) continue;
        const auto source = model_->index(row, 0);
        if (!search_->text().isEmpty() && !static_cast<LibraryProxy *>(proxy_)->matchesSearch(row)) search_->clear();
        if (!proxy_->mapFromSource(source).isValid()) filterGroup_->button(0)->click();
        const auto index = proxy_->mapFromSource(source);
        table_->setCurrentIndex(index);
        if (grid_->isVisible()) grid_->scrollTo(index);
        else table_->scrollTo(index);
        return;
    }
}
void Window::updatePlaytime() {
    const auto game = selected();
    const bool local = library_ && !game.id.isEmpty() && !model_->remoteGames.contains(game.id) && rootAvailable();
    listForceClose_->setVisible(local && canForceCloseGame(*library_, game.id));
    QString played = "—", last = "—", tip;
    bool showTime = false;
    if (local) try {
        const auto stats = playtimeSummaries(library_->root(), game.id).value(game.id);
        played = formatTrackedTime(stats.foregroundMs);
        showTime = stats.foregroundMs > 0;
        if (stats.incompleteForeground) tip = "Only verified foreground time is included. Some history has no foreground measurements.";
        last = formatLastPlayed(stats.lastPlayed);
    } catch (const std::exception &error) {
        played = "Unavailable";
        tip = QString::fromUtf8(error.what());
    }
    timePlayed_->setText(played);
    timePlayed_->setToolTip(tip);
    lastPlayed_->setText(last);
    playedTimeRow_->setVisible(showTime);
}
void Window::updateActivity(bool accessible) {
    QHash<int, QString> activity;
    if (accessible && (!pendingLaunch_.isEmpty() || !model_->preparingGame.isEmpty() ||
                       !model_->peerDownload.isEmpty() || !hookRequest_.isEmpty())) {
        for (int row = 0; row < model_->games.size(); ++row) {
            const auto &id = model_->games.at(row).id;
            if (id == pendingLaunch_) {
                // The supervisor takes its lock just after startDetached returns.
                const auto state = model_->states.value(row);
                if (state != "Running" && state != "Configuring")
                    activity.insert(row, state == "Preparing" ? "Preparing" : "Starting");
            } else if (id == model_->peerDownload) activity.insert(row, "Downloading");
            else if (id == model_->preparingGame || id == hookRequest_) activity.insert(row, "Preparing");
        }
    }
    if (activity != model_->activity) {
        model_->activity = activity;
        table_->viewport()->update();
        grid_->viewport()->update();
    }
    if (activity.isEmpty()) {
        heartbeatTimer_.stop();
        model_->heartbeat = 0;
    } else if (!heartbeatTimer_.isActive()) {
        heartbeatClock_.start();
        heartbeatTimer_.start(40);
    }
    status_->setHeartbeat(table_->currentIndex().data(HeartbeatRole).toReal());
}
void Window::selectGame() {
    const int totalCount = model_->games.size();
    const int shownCount = proxy_->rowCount();
    const QString noun = totalCount == 1 ? "title" : "titles";
    libraryCount_->setText(shownCount == totalCount && search_->text().isEmpty()
        ? QString("%1 %2").arg(totalCount).arg(noun)
        : QString("%1 of %2").arg(shownCount).arg(totalCount));
    const auto g = selected(); const bool valid = library_ && !g.id.isEmpty();
    const bool accessible = rootAvailable();
    updateActivity(accessible);
    views_->setVisible(shownCount > 0);
    detailPanel_->setVisible(valid);
    emptyLibrary_->setVisible(shownCount == 0);
    if (shownCount == 0) {
        const int filter = static_cast<LibraryProxy *>(proxy_)->filter;
        if (filter || !search_->text().isEmpty()) {
            emptyTitle_->setText("No matching games");
            emptyHint_->setText(filter == 2 && search_->text().isEmpty()
                ? "Open Novelty on a paired device to see games on your network."
                : "Try a different search or show all games.");
            emptyAction_->setText("Clear filters");
        } else if (rootPath_.isEmpty()) {
            emptyTitle_->setText("Welcome to Novelty");
            emptyHint_->setText("Choose a Games folder to start your library.");
            emptyAction_->setText("Get started…");
        } else if (!accessible) {
            emptyTitle_->setText("Games folder unavailable");
            emptyHint_->setText("Reconnect your drive or choose a different folder in Settings.");
            emptyAction_->setText("Rescan");
        } else {
            emptyTitle_->setText("Add your first game");
            emptyHint_->setText("Choose a game folder or run an installer.");
            emptyAction_->setText("Add game…");
        }
    }
    if (detailGameId_ != g.id && (valid || shownCount == 0)) {
        detailGameId_ = g.id;
        detailScroll_->verticalScrollBar()->setValue(0);
    }
    model_->actionsAllowed = accessible && pendingLaunch_.isEmpty() && !removing_ && !importing_; grid_->viewport()->update();
    model_->inspectionAllowed = accessible && !removing_ && !importing_;
    const auto index = table_->currentIndex();
    const bool remote = index.data(RemoteRole).toBool();
    const bool canLaunch = index.data(LaunchableRole).toBool();
    const bool canManage = index.data(ManageableRole).toBool();
    const bool showHook = hookRunning_ && hookInspector_;
    listHook_->setText(showHook ? "Show active LunaHook" : "Play with hook");
    listHook_->setVisible(showHook || (valid && accessible && !remote && hookGameEligible(g)));
    listHook_->setEnabled(showHook || (canLaunch && hookRequest_.isEmpty()));
    listPlay_->setVisible(!remote); listStats_->setVisible(!remote); listManage_->setVisible(!remote); listInstall_->setVisible(remote);
    const bool showPeerSync = valid && canSyncSavesWithPeer(g.id);
    listSyncSaves_->setVisible(showPeerSync);
    bool hasDetails = false;
    if (valid && accessible && !remote && !g.uninstalled) {
        for (const auto &games : std::as_const(peerGames_))
            for (const auto &peer : games)
                if (peer.localId == g.id && peer.previewFetched && peer.online) hasDetails = true;
    }
    peerDetails_->setVisible(hasDetails);
    peerDetails_->setEnabled(hasDetails && model_->actionsAllowed);
    listSyncSaves_->setEnabled(showPeerSync && model_->actionsAllowed && !library_->busy(g.id));
    listAddToSteam_->setVisible(valid && !remote && g.backend != "steam");
    listAddToSteam_->setEnabled(valid && accessible && !remote && g.backend != "steam" && !g.executable.isEmpty() && !g.uninstalled && !g.installPending);
    listStats_->setEnabled(valid && accessible && !remote);
    listOpenDirectory_->setVisible(!remote); listOpenPrefix_->setVisible(!remote);
    listOpenDirectory_->setEnabled(valid && accessible && !remote && QFileInfo(g.folder).isDir());
    listOpenPrefix_->setEnabled(valid && accessible && !remote && g.backend == "umu" && QFileInfo(library_->prefix(g.id)).isDir());
    listInstall_->setEnabled(canLaunch);
    listPlay_->setText(g.uninstalled ? "Relink folder…" : "Play");
    listPlay_->setIcon(uiIcon(g.uninstalled ? "folder" : "play"));
    listPlay_->setEnabled(g.uninstalled ? canManage : canLaunch); listManage_->setEnabled(canManage);

    launchFix_->hide();
    auto logButton = findChild<QPushButton *>("viewLaunchLog");
    logButton->hide();
    detailActionBar_->setVisible(valid);
    const auto primary = remote ? listInstall_ : listPlay_;
    const bool playing = valid && pendingLaunch_ == g.id && index.data(StatusRole).toString() == "Running";
    detailPrimaryAction_->setText(playing ? "Running" : primary->text());
    detailPrimaryAction_->setIcon(primary->icon());
    detailPrimaryAction_->setEnabled(primary->isEnabled());
    detailManageAction_->setVisible(!remote);
    detailManageAction_->setEnabled(canManage);
    detailMoreAction_->setVisible(!remote);
    detailMoreAction_->setEnabled(valid && accessible && !remote);

    GameMetadata metadata;
    QString developersText, vndbId;
    if (valid && !g.metadata.isEmpty()) {
        metadata.cover = remote ? model_->remoteGames.value(g.id).cover : cachedCover(metadataCoverPath(library_->dataRoot(), g.id));
        metadata.description = g.metadata["description"].toString();
        metadata.tags = metadataStrings(g.metadata["tags"]).mid(0, 12);
        metadata.playtime = g.metadata["expected_play_time"].toString();
        developersText = metadataStrings(g.metadata["developers"]).join(" · ");
        vndbId = g.metadata["id"].toString();
    }
    metadata.remote = remote;
    if (remote && !metadata.cover.isNull()) metadata.cover = metadata.cover.convertToFormat(QImage::Format_Grayscale8);
    cover_->setGame(valid ? g.name : QString(), metadata);
    synopsis_->setSynopsis(g.id, metadata.description);
    synopsisHeading_->setVisible(!metadata.description.trimmed().isEmpty());
    updatePlaytime();
    const auto expected = metadata.playtime.value_or(QString()).trimmed();
    playtimeValue_->setText(expected.isEmpty() ? "—" : expected);
    expectedTimeRow_->setVisible(!expected.isEmpty());
    lastPlayedRow_->setVisible(valid && !remote && accessible);
    developerRow_->setVisible(!developersText.isEmpty());
    detailDeveloper_->setText(developersText);
    const bool hasVndb = validVndbId(vndbId);
    vndbRow_->setVisible(hasVndb);
    metaCard_->setVisible((valid && !remote && accessible) || !expected.isEmpty() || !developersText.isEmpty() || hasVndb);
    detailVndbLink_->setText(hasVndb ? "<a style='color:#77bbdd; text-decoration:none;' href='https://vndb.org/" + vndbId + "'>" + vndbId + "</a>" : "—");
    const bool hasTags = !metadata.tags.isEmpty();
    tags_->setText(hasTags ? metadata.tags.join(" · ") : "No tags");
    tagsHeading_->setVisible(hasTags);
    tags_->setVisible(hasTags);
    if (valid) {
        const auto activity = model_->activity.value(proxy_->mapToSource(index).row());
        if (remote) {
            const auto peer = model_->remoteGames.value(g.id);
            title_->setText(g.name); originalTitle_->hide(); setupState_->hide(); syncState_->hide();
            const auto state = index.data(StatusRole).toString();
            status_->setText("●  " + state);
            status_->setStyleSheet(statusPillStyle(statusColor(state)));
            detail_->setText(peer.online ? "Available to install from " + peer.peer.name + "." :
                "Open Novelty on " + peer.peer.name + " to install this game.");
            detail_->show(); return;
        }
        title_->setText(g.name);
        const auto state = !activity.isEmpty() ? activity : accessible ? library_->status(g) : "Unavailable";
        originalTitle_->setText(g.metadata["original_title"].toString());
        originalTitle_->setVisible(!originalTitle_->text().isEmpty() && originalTitle_->text() != g.name);
        const auto setup = accessible ? setupHint(*library_, g, state) : SetupHint{};
        status_->setText("●  " + state);
        status_->setStyleSheet(statusPillStyle(statusColor(state, setup.pending())));
        setupState_->setText(setup.message); setupState_->setVisible(setup.pending());
        launchFix_->setText(setup.button);
        launchFix_->setProperty("value", setup.value);
        launchFix_->setVisible(!setup.button.isEmpty());
        launchFix_->setEnabled(model_->actionsAllowed && g.id != model_->preparingGame && g.id != model_->peerDownload);
        logButton->setVisible(state == "Needs attention");
        syncState_->clear();
        if (accessible && QFileInfo::exists(library_->gamePath(g.id, "save-transfer-undo.json"))) {
            try {
                if (!loadSaveServerConfig(*library_).enabled)
                    syncState_->setText("Last manual save transfer can be undone in Manage → Saves.");
            } catch (const std::exception &) { /* The status gives the settings issue. */ }
        }
        syncState_->setVisible(!syncState_->text().isEmpty());
        detail_->setText(!accessible ? "Reconnect your Games folder and press Rescan." : QString());
        if (accessible && state == "Uninstalled")
            detail_->setText("Playtime and backups kept. Relink a reinstalled folder, then restore a snapshot in Manage → Saves.");
        if (accessible && state == "Recovery required") detail_->setText(library_->recoveryIssue(g.id));
        if (accessible && (state == "Save needs attention" || state == "Needs attention" ||
                           state == "Sync pending" || state == "Save conflict")) {
            const auto last = readJson(library_->gamePath(g.id, "status.json"));
            detail_->setText(last["state"] == state ? last["message"].toString() : pendingSaveSnapshotIssue(*library_, g.id));
        }
        detail_->setVisible(!detail_->text().isEmpty());
    } else {
        title_->setText("-"); status_->setText("No game selected");
        status_->setStyleSheet(statusPillStyle(QColor("#8aa0b8")));
        setupState_->clear(); setupState_->hide();
        syncState_->clear(); syncState_->hide();
        originalTitle_->hide();
        detail_->hide();
    }
}
void Window::scan() { startScan(false); }
void Window::startScan(bool background) {
    refreshPeerGames();
    if (removing_ || importing_ || pendingScan_.valid() || !pendingLaunch_.isEmpty()) return;
    if (!library_) {
        if (!rootPath_.isEmpty()) try { openRoot(rootPath_, !rootRequiresDatabase_); } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
        return;
    }
    if (!rootAvailable()) { copyTracker_.clear(); refresh(); message("Games library unavailable. Reconnect it and press Rescan."); return; }
    scanRoot_ = library_->root(); pendingScanGeneration_ = scanGeneration_; auto root = scanRoot_;
    QStringList known; for (const auto &g : model_->games) if (!model_->remoteGames.contains(g.id)) known.append(g.folder);
    pendingScan_ = std::async(std::launch::async, [root, known] {
        Library worker(root); auto recovered = worker.recoverSettingsChanges();
        recovered.append(worker.recoverRemovals()); recovered.append(worker.recoverFolderImports());
        recovered.append(worker.recoverInstallations());
        recovered.append(recoverSaveRestores(worker)); recovered.append(recoverPeerSaveTransfers(worker));
        recovered.append(recoverSaveObservations(worker));
        recovered.append(recoverPendingSaveSnapshots(worker));
        const auto hygiene = runAutomaticHygiene(root);
        if (hygiene.changed()) recovered.append(hygiene.summary());
        auto found = scanDiscovery(root, known); found.recoveryMessages = recovered; return found;
    });
    scanButton_->setEnabled(false);
    if (!background) message("Checking for new games…", Notice::Scanning);
    scanPoll_.start();
}
void Window::addGame() {
    if (!library_) { chooseRoot(); if (!library_) return; }
    if (!pendingLaunch_.isEmpty() || removing_ || importing_) { message("Wait for the current operation to finish before adding a game."); return; }
    QDialog dialog(this); dialog.setObjectName("addGameDialog"); dialog.setWindowTitle("Add game"); dialog.resize(740, 560);
    dialog.setStyleSheet(R"(
        QLabel#installerDestination { background: #10243b; border: 1px solid #26486d; border-left: 3px solid #62a4dc; border-radius: 6px; padding: 10px 12px; color: #c9def3; font-size: 12.5px; }
        QLabel#addGameError { color: #f2a7a7; }
    )");
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
    auto tabs = new QTabWidget(&dialog); tabs->setObjectName("addGameTabs"); layout->addWidget(tabs, 1);

    auto folderTab = new QWidget(tabs);
    auto folderTabLayout = new QVBoxLayout(folderTab); folderTabLayout->setContentsMargins(14, 14, 14, 14); folderTabLayout->setSpacing(12);
    QVBoxLayout *folderCardBody = nullptr;
    folderTabLayout->addWidget(sectionCard("Import existing folder", folderTab, &folderCardBody));
    auto folderNote = new QLabel("Move a game folder into Games and detect its executable. If it is already directly inside Games, Novelty scans it in place.", &dialog);
    folderNote->setProperty("muted", true); folderNote->setWordWrap(true);
    folderCardBody->addWidget(folderNote);
    auto folderForm = new QFormLayout; folderForm->setHorizontalSpacing(16); folderForm->setVerticalSpacing(12);
    folderForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto folder = new QLineEdit(&dialog); folder->setObjectName("addGameFolder");
    folder->setPlaceholderText("/path/to/visual-novel");
    folderForm->addRow("Game folder", pathField(folder, &dialog, true, "Select game folder"));
    folderCardBody->addLayout(folderForm);
    folderTabLayout->addStretch();
    tabs->addTab(folderTab, "Select folder");

    auto installerTab = new QWidget(tabs);
    auto installerTabLayout = new QVBoxLayout(installerTab); installerTabLayout->setContentsMargins(14, 14, 14, 14); installerTabLayout->setSpacing(12);
    QVBoxLayout *installerCardBody = nullptr;
    installerTabLayout->addWidget(sectionCard("Windows installer setup", installerTab, &installerCardBody));
    auto form = new QFormLayout; form->setHorizontalSpacing(16); form->setVerticalSpacing(12);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto installer = new QLineEdit(&dialog); installer->setObjectName("addGameInstaller");
    installer->setPlaceholderText("/path/to/setup.exe");
    auto name = new QLineEdit(&dialog); name->setObjectName("addGameName");
    name->setPlaceholderText("Title or folder name");
    Game defaults;
    try { defaults = library_->installationDefaults(); }
    catch (const std::exception &error) { message(QString::fromUtf8(error.what())); return; }
    const auto defaultRunner = defaults.runnerSelector.isEmpty() ? defaults.runner : defaults.runnerSelector;
    auto runner = runnerBox(&dialog, defaultRunner, library_->root()); runner->setObjectName("addGameRunner");
    bool runnerEdited = false, localeEdited = false;
    connect(runner, &QComboBox::currentTextChanged, &dialog, [&] { runnerEdited = true; });
    form->addRow("Windows installer (.exe)", pathField(installer, &dialog, false, "Select Windows installer"));
    form->addRow("Game / new folder name", name); form->addRow("Proton version", runner);
    auto installerLanguage = new QComboBox(&dialog); installerLanguage->setObjectName("addGameInstallerLanguage");
    installerLanguage->addItem("System default", QString()); installerLanguage->addItem("ja_JP.UTF-8", "ja_JP.UTF-8"); installerLanguage->addItem("en_US.UTF-8", "en_US.UTF-8");
    installerLanguage->setToolTip("Use ja_JP.UTF-8 for older Japanese installers. The installed game keeps this locale; change it in Manage → Compatibility.");
    if (installerLanguage->findData(defaults.locale) < 0) installerLanguage->addItem(defaults.locale, defaults.locale);
    installerLanguage->setCurrentIndex(installerLanguage->findData(defaults.locale));
    connect(installerLanguage, &QComboBox::currentIndexChanged, &dialog, [&] { localeEdited = true; });
    form->addRow("Locale", installerLanguage);
    auto manageGe = new QPushButton("Open Proton Manager in Settings…", &dialog);
    manageGe->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    form->addRow(QString(), manageGe);
    installerCardBody->addLayout(form);
    connect(manageGe, &QPushButton::clicked, &dialog, [&, runner] {
        settings();
        const QSignalBlocker blockRunner(runner), blockLocale(installerLanguage);
        for (const auto &path : installedRunners(library_->root()))
            if (runner->findData(path) < 0) {
                const auto current = runnerChoice(runner); setRunnerChoice(runner, path); setRunnerChoice(runner, current);
            }
        Game updated;
        try { updated = library_->installationDefaults(); }
        catch (const std::exception &error) {
            QMessageBox::warning(&dialog, "Cannot load recipe", QString::fromUtf8(error.what()));
            return;
        }
        if (!runnerEdited) setRunnerChoice(runner, updated.runnerSelector.isEmpty() ? updated.runner : updated.runnerSelector);
        if (!localeEdited) {
            if (installerLanguage->findData(updated.locale) < 0) installerLanguage->addItem(updated.locale, updated.locale);
            installerLanguage->setCurrentIndex(installerLanguage->findData(updated.locale));
        }
    });
    auto destination = new QLabel(&dialog); destination->setObjectName("installerDestination"); destination->setTextFormat(Qt::PlainText);
    destination->setWordWrap(true); destination->setTextInteractionFlags(Qt::TextSelectableByMouse);
    installerTabLayout->addWidget(destination);
    installerTabLayout->addStretch();
    auto updateDestination = [=, this] { destination->setText("In the installer, choose C:\\NoveltyGames\\" +
        (name->text().trimmed().isEmpty() ? "<game name>" : name->text().trimmed()) + " as the destination. It maps to:\n" +
        library_->root() + '/' + (name->text().trimmed().isEmpty() ? "<game name>" : name->text().trimmed()) +
        "\n\nThe installer runs with umu / Proton in this game's own prefix. After it closes, Novelty scans the folder. If it offers to launch the game, leave that unchecked."); };
    connect(name, &QLineEdit::textChanged, &dialog, updateDestination); updateDestination();
    tabs->addTab(installerTab, "Run installer");
    auto error = new QLabel(&dialog); error->setObjectName("addGameError"); error->setTextFormat(Qt::PlainText); error->setWordWrap(true); layout->addWidget(error);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog); layout->addWidget(buttons);
    auto submit = buttons->button(QDialogButtonBox::Ok); submit->setObjectName("addGameSubmit"); submit->setMinimumWidth(140); submit->setText("Move to Games");
    markPrimary(submit);
    connect(tabs, &QTabWidget::currentChanged, &dialog, [=](int index) { submit->setText(index == 0 ? "Move to Games" : "Run installer"); error->clear(); });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QString addedId, importWarning; bool installing = false, movedFolder = false;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            installing = tabs->currentIndex() == 1;
            if (installing) addedId = library_->createInstallation(name->text(), installer->text(), runnerEdited ? runnerChoice(runner) : QString(),
                localeEdited ? std::optional<QString>(installerLanguage->currentData().toString()) : std::nullopt).id;
            else {
                const auto chosen = folder->text();
                if (chosen.trimmed().isEmpty() || !QFileInfo(chosen).isDir()) throw std::runtime_error("Choose an existing game folder.");
                const auto root = library_->root();
                auto transfer = std::async(std::launch::async, [root, chosen] {
                    Library worker(root); return worker.addFolder(chosen);
                });
                importing_ = true;
                OperationProgress progress(&dialog); progress.setWindowTitle("Moving game into Games");
                auto progressLayout = new QVBoxLayout(&progress);
                auto progressText = new QLabel("Moving game into Games and detecting it…", &progress);
                progressLayout->addWidget(progressText); progress.setWindowModality(Qt::ApplicationModal);
                QEventLoop wait; QTimer poll;
                connect(&poll, &QTimer::timeout, &wait, [&] {
                    if (transfer.wait_for(std::chrono::seconds(0)) == std::future_status::ready) wait.quit();
                });
                poll.start(40); progress.show(); wait.exec(); poll.stop();
                const auto result = transfer.get(); addedId = result.game.id; importWarning = result.warning; movedFolder = result.moved;
                queueAutomaticMetadata(addedId);
                if (autoMetadataQueued_.contains(addedId)) {
                    progressText->setText("Fetching game info and cover…");
                    // Bound the visible wait, but let a slow lookup finish without restarting it.
                    QTimer metadataPoll;
                    connect(&metadataPoll, &QTimer::timeout, &wait, [&] {
                        if (!autoMetadataQueued_.contains(addedId)) wait.quit();
                    });
                    metadataPoll.start(40);
                    QTimer::singleShot(6000, &wait, &QEventLoop::quit);
                    wait.exec();
                }
                progress.close(); importing_ = false;
            }
            dialog.accept();
        } catch (const std::exception &e) { importing_ = false; error->setText(QString::fromUtf8(e.what())); }
    });
    if (dialog.exec() != QDialog::Accepted) return;
    refresh();
    revealGame(addedId);
    if (installing) launchGame(addedId, false, {}, {}, true);
    else {
        message(importWarning.isEmpty() ? (movedFolder ? "Game folder moved into Games and scanned." : "Game folder scanned in Games.") : importWarning);
        scanDelay_.start();
        if (library_->game(addedId).executable.isEmpty()) chooseExecutable(addedId);
    }
}
void Window::queueAutomaticMetadata(const QString &id) {
    if (!rootAvailable() || id.isEmpty() || autoMetadataQueued_.contains(id)) return;
    try {
        const auto g = library_->game(id);
        if (!g.metadata.isEmpty() || g.name.trimmed().isEmpty() || g.installPending) return;
        autoMetadataQueued_.insert(id);
        if (importing_) autoMetadataQueue_.prepend(id);
        else autoMetadataQueue_.append(id);
        startNextAutomaticMetadata();
    } catch (const std::exception &) { /* A removed game needs no metadata. */ }
}
void Window::startNextAutomaticMetadata() {
    if (autoMetadataActive_ || !rootAvailable()) return;
    while (!autoMetadataQueue_.isEmpty()) {
        const auto id = autoMetadataQueue_.takeFirst();
        if (!autoMetadataQueued_.contains(id)) continue;
        Game game;
        try { game = library_->game(id); }
        catch (const std::exception &) { autoMetadataQueued_.remove(id); continue; }
        if (!game.metadata.isEmpty() || game.installPending) { autoMetadataQueued_.remove(id); continue; }
        autoMetadataActive_ = true;
        const int generation = autoMetadataGeneration_;
        const auto finish = [this, generation, id] {
            if (generation != autoMetadataGeneration_) return;
            autoMetadataQueued_.remove(id); autoMetadataActive_ = false;
            QTimer::singleShot(250, this, [this] { startNextAutomaticMetadata(); });
        };
        autoMetadataClient_->search(game.name, [this, generation, id, name = game.name, finish](const QJsonArray &hits, const QString &error) {
            if (generation != autoMetadataGeneration_) return;
            const auto match = error.isEmpty() ? bestVndbMatch(name, hits) : QString();
            if (match.isEmpty()) { finish(); return; }
            autoMetadataClient_->fetch(match, [this, generation, id, finish](const QJsonObject &data, const QByteArray &image, const QString &) {
                if (generation != autoMetadataGeneration_) return;
                if (!data.isEmpty() && rootAvailable()) try {
                    // A manual link or correction made while the request was in flight wins.
                    if (autoMetadataQueued_.contains(id) && library_->game(id).metadata.isEmpty()) {
                        library_->setMetadata(id, data);
                        if (!image.isEmpty()) {
                            const auto path = metadataCoverPath(library_->dataRoot(), id);
                            if (saveMetadataCover(path, image)) invalidateCover(path);
                        }
                        try { if (!library_->busy(id)) refreshSaveDiscovery(*library_, library_->game(id)); }
                        catch (const std::exception &) {}
                        refresh();
                    }
                } catch (const std::exception &) { /* Network and storage failures leave Play usable. */ }
                finish();
            });
        });
        return;
    }
}
bool Window::chooseExecutable(const QString &id) {
    if (!library_ || id.isEmpty()) return false;
    try {
        const auto g = library_->game(id);
        if (QFileInfo(g.executable).isFile() || library_->busy(id)) return false;
        const auto candidates = inspect(g.folder, library_->root()).executables;
        QDialog dialog(this); dialog.setObjectName("selectExecutableDialog");
        dialog.setWindowTitle("Choose game executable — " + g.name); dialog.resize(620, 400);
        auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
        auto note = new QLabel(candidates.isEmpty() ?
            "No game executable was detected. Browse for a Windows .exe or native Linux executable inside this folder, or choose Later." :
            "Choose the game to launch. Setup and uninstall helpers are left out of this list. You can change this later in Manage.", &dialog);
        note->setProperty("muted", true); note->setWordWrap(true); layout->addWidget(note);
        auto choices = new QListWidget(&dialog); choices->setObjectName("executableCandidates");
        for (const auto &candidate : candidates) {
            auto item = new QListWidgetItem(QDir(g.folder).relativeFilePath(candidate), choices);
            item->setData(Qt::UserRole, candidate);
        }
        if (candidates.isEmpty()) choices->hide(); else layout->addWidget(choices, 1);
        auto selected = new QLineEdit(&dialog); selected->setObjectName("selectedExecutable");
        selected->setPlaceholderText("Game executable inside " + g.folder);
        auto form = new QFormLayout; form->setHorizontalSpacing(14); form->addRow("Executable", pathField(selected, &dialog, false, "Choose game executable"));
        layout->addLayout(form);
        connect(choices, &QListWidget::currentItemChanged, &dialog, [selected](QListWidgetItem *item) {
            if (item) selected->setText(item->data(Qt::UserRole).toString());
        });
        auto error = new QLabel(&dialog); error->setObjectName("executableChoiceError");
        error->setStyleSheet("color: #f2a7a7;");
        error->setTextFormat(Qt::PlainText); error->setWordWrap(true); layout->addWidget(error);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
        auto use = buttons->addButton("Use executable", QDialogButtonBox::AcceptRole);
        use->setObjectName("useExecutable"); markPrimary(use); layout->addWidget(buttons);
        buttons->button(QDialogButtonBox::Cancel)->setText("Later");
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(use, &QPushButton::clicked, &dialog, [&] {
            try { library_->selectExecutable(id, selected->text().trimmed()); dialog.accept(); }
            catch (const std::exception &e) { error->setText(QString::fromUtf8(e.what())); }
        });
        if (dialog.exec() == QDialog::Accepted) {
            refresh(); message("Game executable selected. Play is available with the saved settings.");
            return true;
        }
        message("No executable selected.");
    } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
    return false;
}
void Window::forceCloseSelectedGame() {
    try {
        const auto game = selected(); if (!library_ || game.id.isEmpty() || model_->remoteGames.contains(game.id)) return;
        forceCloseGame(*library_, game.id);
        message("Force closing " + game.name + "…");
    } catch (const std::exception &error) { message(QString::fromUtf8(error.what())); }
}
void Window::openGameDirectory(bool prefix) {
    const auto game = selected(); if (!library_ || game.id.isEmpty() || model_->remoteGames.contains(game.id)) return;
    const auto path = prefix ? library_->prefix(game.id) : game.folder;
    if (!QFileInfo(path).isDir()) { message("Directory unavailable: " + path); return; }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) message("Could not open directory: " + path);
}
bool Window::canSyncSavesWithPeer(const QString &id) const {
    if (!library_ || !rootAvailable() || id.isEmpty() || model_->remoteGames.contains(id) || onlinePeers_.isEmpty())
        return false;
    try { return !library_->game(id).uninstalled && !loadSaveServerConfig(*library_).enabled; }
    catch (const std::exception &) { return false; }
}
void Window::syncSavesAction(const QString &id) {
    if (!canSyncSavesWithPeer(id)) return;
    try { syncSavesFromPeer(id, this); refresh(); }
    catch (const std::exception &e) { QMessageBox::information(this, "Sync saves", QString::fromUtf8(e.what())); }
}
namespace {
QImage composeSteamArtwork(const QImage &cover, const QSize &target, bool fillDirectly = false) {
    QImage canvas(target, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(QColor("#0b1626"));
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (fillDirectly) {
        const auto scaled = cover.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        const int x = (target.width() - scaled.width()) / 2;
        const int y = std::min(0, (target.height() - scaled.height()) / 5); // Slight top bias preserves portraits.
        painter.drawImage(x, y, scaled);
        return canvas;
    }
    // Softly darkened zoomed cover backdrop + crisp centered artwork.
    const auto smallBg = cover.scaled(QSize(std::max(32, target.width() / 16), std::max(32, target.height() / 16)),
                                      Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    const auto backdrop = smallBg.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    painter.drawImage((target.width() - backdrop.width()) / 2, (target.height() - backdrop.height()) / 2, backdrop);
    painter.fillRect(canvas.rect(), QColor(10, 20, 36, 155));
    const int margin = std::max(12, target.height() / 16);
    const auto foreground = cover.scaled(target - QSize(margin * 2, margin * 2), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QRect dst((target.width() - foreground.width()) / 2, (target.height() - foreground.height()) / 2,
                    foreground.width(), foreground.height());
    painter.fillRect(dst.adjusted(-4, -4, 4, 4), QColor(0, 0, 0, 95));
    painter.drawImage(dst.topLeft(), foreground);
    return canvas;
}
QString installSteamGridArtwork(const QString &configDir, quint32 appId, const QImage &cover) {
    if (cover.isNull() || appId == 0) return {};
    const auto gridDir = configDir + "/grid";
    if (!QDir().mkpath(gridDir)) return {};
    const auto id = QString::number(appId);
    const bool portraitCover = cover.height() >= cover.width();
    composeSteamArtwork(cover, QSize(600, 900), portraitCover).save(gridDir + '/' + id + "p.png", "PNG");
    composeSteamArtwork(cover, QSize(920, 430), false).save(gridDir + '/' + id + ".png", "PNG");
    composeSteamArtwork(cover, QSize(1920, 620), false).save(gridDir + '/' + id + "_hero.png", "PNG");
    const auto iconPath = gridDir + '/' + id + "_icon.png";
    if (composeSteamArtwork(cover, QSize(256, 256), true).save(iconPath, "PNG")) return iconPath;
    return {};
}
}
void Window::addToSteam(const QString &gameId, QWidget *parent) {
    QWidget *owner = parent ? parent : this;
    if (!library_ || !rootAvailable() || gameId.isEmpty() || model_->remoteGames.contains(gameId)) return;
    try {
        const auto game = library_->game(gameId);
        if (game.backend == "steam" || game.executable.isEmpty() || game.installPending)
            throw std::runtime_error("Choose an executable for this game before adding it to Steam.");
        QString userdata = QDir::homePath() + "/.local/share/Steam/userdata";
        if (!QFileInfo(userdata).isDir()) userdata = QDir::homePath() + "/.steam/steam/userdata";
        QStringList accounts;
        for (const auto &account : QDir(userdata).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
            bool numeric = !account.fileName().isEmpty();
            for (const auto ch : account.fileName()) numeric &= ch.isDigit();
            if (numeric && QFileInfo(account.absoluteFilePath() + "/config").isDir()) accounts.append(account.fileName());
        }
        if (accounts.isEmpty()) throw std::runtime_error("No Steam user profile was found. Sign in to Steam once, then retry.");
        QString account = accounts.first();
        if (accounts.size() > 1) {
            QDialog choose(owner);
            choose.setWindowTitle("Steam account");
            auto *select = new QVBoxLayout(&choose);
            select->addWidget(new QLabel("Add this shortcut to which Steam account?", &choose));
            auto *choices = new QComboBox(&choose);
            choices->addItems(accounts);
            select->addWidget(choices);
            auto *actions = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &choose);
            select->addWidget(actions);
            connect(actions, &QDialogButtonBox::accepted, &choose, &QDialog::accept);
            connect(actions, &QDialogButtonBox::rejected, &choose, &QDialog::reject);
            if (choose.exec() != QDialog::Accepted) return;
            account = choices->currentText();
        }
        const auto configDir = userdata + '/' + account + "/config";
        const auto shortcutPath = configDir + "/shortcuts.vdf";
        const auto packagedLauncher = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../Novelty");
        const auto launcher = QFileInfo(packagedLauncher).isFile() && QFileInfo(packagedLauncher).isExecutable()
            ? canonicalPath(packagedLauncher) : QCoreApplication::applicationFilePath();
        auto result = addSteamShortcut(*library_, game, shortcutPath, launcher);
        const auto cover = cachedCover(metadataCoverPath(library_->dataRoot(), game.id));
        const auto iconPath = installSteamGridArtwork(configDir, result.appId, cover);
        if (!iconPath.isEmpty()) {
            const auto iconUpdate = addSteamShortcut(*library_, game, shortcutPath, launcher, iconPath);
            result.added = result.added || iconUpdate.added;
        }
        const auto title = game.metadata["title"].toString().trimmed().isEmpty()
            ? game.name : game.metadata["title"].toString().trimmed();
        const QString artNote = iconPath.isEmpty() ? QString() : " with cover artwork and metadata";
        QMessageBox::information(owner, "Add to Steam", result.added
            ? ("Added \"" + title + "\" to Steam" + artNote + ". Restart Steam to load the new shortcut.")
            : ("Updated \"" + title + "\" in Steam" + artNote + ". Restart Steam if artwork changed."));
    } catch (const std::exception &e) {
        QMessageBox::warning(owner, "Cannot add to Steam", QString::fromUtf8(e.what()));
    }
}
}
