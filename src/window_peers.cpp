#include "window_internal.h"
#include "download_progress.h"

namespace novelty {
void Window::refreshPeerGames() {
    if (!rootAvailable() || importing_ || removing_) return;
    try {
        const auto peers = trustedPeers(*library_);
        QSet<QString> trusted;
        for (const auto &peer : peers) trusted.insert(peer.fingerprint);
        bool changed = false;
        for (const auto &fingerprint : peerGames_.keys()) if (!trusted.contains(fingerprint)) {
            peerGames_.remove(fingerprint); peerLastAttempt_.remove(fingerprint); onlinePeers_.remove(fingerprint); changed = true;
        }
        for (const auto &fingerprint : onlinePeers_.values()) if (!trusted.contains(fingerprint)) {
            onlinePeers_.remove(fingerprint); changed = true;
        }
        if (changed) refresh();
        for (const auto &peer : peers) queryPeerGames(peer);
        if (peerDiscovery_) peerDiscovery_->announce();
    } catch (const std::exception &e) { message("Could not check paired devices: " + QString::fromUtf8(e.what())); }
}
void Window::queryPeerGames(const TrustedPeer &peer) {
    if (!rootAvailable() || importing_ || removing_ || peer.address.isEmpty() || !peer.port ||
        catalogueConnections_.size() >= 4 || cataloguePeers_.contains(peer.fingerprint)) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (now - peerLastAttempt_.value(peer.fingerprint) < 5000) return;
    // Discovery packets cannot change trust or stored addresses. Only the matching
    // authenticated TLS connection below can publish this endpoint and its games.
    peerLastAttempt_[peer.fingerprint] = now;
    auto connection = new LanConnection(*library_, false, this);
    catalogueConnections_.insert(connection); cataloguePeers_.insert(peer.fingerprint);
    const auto finish = [this, connection, peer](const QString &error = {}) {
        if (!catalogueConnections_.remove(connection)) return;
        cataloguePeers_.remove(peer.fingerprint);
        connection->close(); connection->deleteLater();
        if (!error.isEmpty()) {
            bool changed = onlinePeers_.remove(peer.fingerprint);
            for (auto &game : peerGames_[peer.fingerprint]) if (game.online) { game.online = false; changed = true; }
            if (changed) refresh();
            message(peer.name + " is unavailable: " + error + " Retrying automatically.");
        } else {
            peerLastAttempt_[peer.fingerprint] = QDateTime::currentMSecsSinceEpoch() + 25000;
            if (!onlinePeers_.contains(peer.fingerprint)) { onlinePeers_.insert(peer.fingerprint); selectGame(); }
        }
        // Immediately drain any remaining trusted peers that were waiting on the concurrency cap.
        QTimer::singleShot(0, this, [this] {
            if (!rootAvailable() || importing_ || removing_) return;
            try {
                for (const auto &other : trustedPeers(*library_)) queryPeerGames(other);
            } catch (const std::exception &) {}
        });
    };
    connection->onError = finish;
    connection->onReady = [this, connection, peer, finish](const QString &fingerprint) {
        if (fingerprint != peer.fingerprint) { finish("Device identity did not match."); return; }
        try {
            rememberPeerEndpoint(*library_, fingerprint, peer.address, peer.port);
            auto router = new LanSaveExchange(*library_, *connection, connection);
            auto exchange = new LanGameExchange(*library_, *connection, *router, connection);
            auto remaining = std::make_shared<QStringList>();
            const auto next = [exchange, remaining, finish] {
                if (remaining->isEmpty()) { finish(); return; }
                try { exchange->preview(remaining->takeFirst()); }
                catch (const std::exception &e) { finish(QString::fromUtf8(e.what())); }
            };
            exchange->onError = finish;
            exchange->onCatalogue = [this, peer, remaining, next](const QJsonArray &catalogue) {
                auto namedPeer = peer;
                for (const auto &known : trustedPeers(*library_)) if (known.fingerprint == peer.fingerprint) namedPeer.name = known.name;
                QList<PeerGame> games;
                for (const auto &item : catalogue) {
                    PeerGame game; game.peer = namedPeer; game.descriptor = item.toObject();
                    for (const auto &prior : peerGames_.value(peer.fingerprint)) if (prior.id() == game.id()) {
                        game.cover = prior.cover;
                        game.descriptor["metadata"] = prior.descriptor["metadata"];
                        break;
                    }
                    if (game.descriptor["preview_available"].toBool() && game.cover.isNull())
                        remaining->append(game.descriptor["profile_game_id"].toString());
                    games.append(game);
                }
                for (const auto &prior : peerGames_.value(peer.fingerprint)) {
                    if (prior.id() != model_->peerDownload) continue;
                    const bool present = std::any_of(games.cbegin(), games.cend(),
                        [&](const PeerGame &g) { return g.id() == prior.id(); });
                    if (!present) games.append(prior);
                }
                peerGames_[peer.fingerprint] = games;
                if (notice_->text().startsWith(peer.name + " is unavailable:")) message("Connected to " + namedPeer.name + ".");
                refresh(); next();
            };
            exchange->onPreview = [this, peer, next](const QString &id, const QJsonObject &preview) {
                for (auto &game : peerGames_[peer.fingerprint]) if (game.descriptor["profile_game_id"] == id) {
                    game.descriptor["metadata"] = preview["metadata"].toObject();
                    const auto encoded = preview["cover"].toString();
                    if (encoded.size() <= 40 * 1024) {
                        QBuffer buffer; buffer.setData(QByteArray::fromBase64(encoded.toLatin1())); buffer.open(QIODevice::ReadOnly);
                        QImageReader reader(&buffer, "JPEG");
                        const auto size = reader.size();
                        if (size.isValid() && size.width() <= 240 && size.height() <= 336) game.cover = reader.read();
                    }
                }
                refresh(); next();
            };
            exchange->catalogue();
        } catch (const std::exception &e) { finish(QString::fromUtf8(e.what())); }
    };
    // Connection setup and each catalogue/preview request have their own timeout.
    // A whole-library deadline would cut off valid multi-page catalogues/previews.
    connection->connectTo(peer.address, peer.port);
}
void Window::installFromPeer() {
    if (!rootAvailable() || importing_ || removing_ || !model_->peerDownload.isEmpty()) return;
    const auto selectedId = selected().id;
    if (!model_->remoteGames.contains(selectedId)) return;
    auto game = model_->remoteGames.value(selectedId);
    if (!game.online) { message("Open Novelty on " + game.peer.name + " to install this game."); refreshPeerGames(); return; }
    // The discovery catalogue is transient UI state, never an installed game row.
    try {
        bool trusted = false;
        for (const auto &peer : trustedPeers(*library_)) if (peer.fingerprint == game.peer.fingerprint) { game.peer = peer; trusted = true; }
        if (!trusted) { refreshPeerGames(); return; }
    } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); return; }
    const auto title = game.descriptor["name"].toString();
    auto row = new DownloadProgress(downloads_, title, "Cancel");
    row->updateProgress("Connecting to " + game.peer.name);
    auto connection = new LanConnection(*library_, false, this);
    downloadConnection_ = connection;
    model_->peerDownload = selectedId;
    selectGame();
    const auto finish = [this, connection, row](const QString &status) {
        if (downloadConnection_ != connection) return;
        downloadConnection_ = nullptr;
        model_->peerDownload.clear();
        connection->close();
        connection->deleteLater();
        row->hide(); row->deleteLater();
        refresh(); message(status);
    };
    connect(row->button, &QPushButton::clicked, connection, [finish] {
        finish("Download cancelled. Completed files are kept for retry.");
    });
    const auto failed = [finish, title](const QString &error) { finish(title + ": " + error); };
    connection->onError = failed;
    connection->onReady = [=, this](const QString &fingerprint) {
        if (fingerprint != game.peer.fingerprint) { failed("The device identity changed."); return; }
        try {
            auto router = new LanSaveExchange(*library_, *connection, connection);
            auto exchange = new LanGameExchange(*library_, *connection, *router, connection);
            exchange->onError = failed;
            exchange->onStatus = [row](const QString &text) {
                row->updateProgress(text);
                row->button->hide(); // Publishing a verified installation cannot be cancelled.
            };
            exchange->onProgress = [row](qint64 done, qint64 total) {
                row->updateProgress("Downloading game files", done, total);
            };
            exchange->onInstalled = [=, this](const QString &id) {
                model_->peerDownload = id;
                if (!game.cover.isNull()) {
                    QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly); game.cover.save(&buffer, "PNG");
                    saveMetadataCover(metadataCoverPath(library_->dataRoot(), id), bytes);
                }
                const bool viewingTransfer = selected().id == selectedId;
                refresh();
                if (viewingTransfer) for (int i = 0; i < model_->games.size(); ++i) if (model_->games[i].id == id)
                    table_->setCurrentIndex(proxy_->mapFromSource(model_->index(i, 0)));
                row->updateProgress("Checking initial saves");
                auto work = std::async(std::launch::async, [root = library_->root(), id, fingerprint] {
                    Library worker(root);
                    if (loadSaveServerConfig(worker).enabled) return QString();
                    const auto result = refreshLinkedPeerSaves(worker, id, 5000, fingerprint);
                    if (!result.issues.isEmpty()) return result.issues.join(" ");
                    const auto installed = worker.game(id);
                    if (installed.backend != "umu" || setupComplete(worker, installed)) {
                        try { adoptInitialPeerSave(worker, id); }
                        catch (const std::exception &e) { return QString::fromUtf8(e.what()); }
                    }
                    return QString();
                }).share();
                auto poll = new QTimer(connection);
                connect(poll, &QTimer::timeout, connection, [=, this] {
                    if (work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
                    if (!pendingLaunch_.isEmpty() || runtimeJob_ || importing_ || removing_) {
                        row->updateProgress("Installed · waiting to prepare"); return;
                    }
                    poll->stop();
                    try {
                        const auto issue = work.get();
                        const bool prepare = library_->game(id).backend == "umu";
                        finish(title + " installed.");
                        if (prepare) launchGame(id, true);
                        if (!issue.isEmpty()) message(title + " installed. Initial saves need attention: " + issue);
                    } catch (const std::exception &e) { finish(title + " installed. " + QString::fromUtf8(e.what())); }
                });
                poll->start(100);
                connection->onError = {};
                exchange->onError = {};
                connection->close();
            };
            exchange->install(game.descriptor);
            row->updateProgress("Preparing files on " + game.peer.name);
        } catch (const std::exception &e) { failed(QString::fromUtf8(e.what())); }
    };
    try { connection->connectTo(game.peer.address, game.peer.port); }
    catch (const std::exception &e) { failed(QString::fromUtf8(e.what())); }
}
void Window::syncSavesFromPeer(const QString &gameId, QWidget *parent) {
    if (!library_ || !rootAvailable()) throw std::runtime_error("Reconnect the Games folder before transferring saves.");
    if (loadSaveServerConfig(*library_).enabled)
        throw std::runtime_error("Turn off automatic server sync before transferring peer saves.");
    if (loadSaveConfig(*library_, gameId).mappings.isEmpty())
        throw std::runtime_error("Choose this game's save location before transferring saves.");
    auto peers = trustedPeers(*library_);
    if (peers.isEmpty()) {
        devices();
        peers = trustedPeers(*library_);
        if (peers.isEmpty()) return;
    }
    QStringList choices;
    int firstOnline = -1;
    for (int i = 0; i < peers.size(); ++i) {
        const auto &peer = peers[i];
        const bool isOnline = onlinePeers_.contains(peer.fingerprint);
        if (isOnline && firstOnline < 0) firstOnline = i;
        choices.append(peer.name + " · " + peer.fingerprint.left(12) +
                       (peer.address.isEmpty() || peer.port == 0 ? " · no remembered address" :
                        isOnline ? " · online" : QString()));
    }
    QDialog chooser(parent); chooser.setWindowTitle("Sync saves");
    auto chooserLayout = new QVBoxLayout(&chooser);
    chooserLayout->addWidget(new QLabel("Choose the source device:", &chooser));
    auto source = new QComboBox(&chooser); source->addItems(choices);
    if (firstOnline >= 0) source->setCurrentIndex(firstOnline);
    chooserLayout->addWidget(source);
    auto chooserButtons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &chooser);
    chooserLayout->addWidget(chooserButtons);
    connect(chooserButtons, &QDialogButtonBox::accepted, &chooser, &QDialog::accept);
    connect(chooserButtons, &QDialogButtonBox::rejected, &chooser, &QDialog::reject);
    if (chooser.exec() != QDialog::Accepted) return;
    const auto selected = source->currentIndex();
    if (selected < 0) return;
    const auto peer = peers[selected];
    if (peer.address.isEmpty() || peer.port == 0) {
        QMessageBox::information(parent, "Transfer saves", "Open Devices and connect to this paired device first.");
        return;
    }
    const auto root = library_->root();
    const auto [result, local] = runSaveOperation(parent, "Fetching saves",
        "Checking the selected device and verifying both save states…", [root, gameId, fingerprint = peer.fingerprint] {
            Library worker(root);
            const auto local = captureVerifiedSaveState(worker, gameId, "before manual peer transfer");
            const auto result = refreshLinkedPeerSaves(worker, gameId, 5000, fingerprint);
            return std::pair{result, local};
        });
    if (!result.issues.isEmpty()) {
        QMessageBox::information(parent, "Transfer saves", result.issues.join("\n"));
        return;
    }
    if (result.peersChecked == 0) {
        QMessageBox::information(parent, "Transfer saves", "The selected device is unavailable. Open Devices to reconnect it.");
        return;
    }
    const auto snapshotId = result.latestSnapshotId;
    if (snapshotId.isEmpty()) {
        QMessageBox::information(parent, "Transfer saves", "This device has no verified save state for the matching game.");
        return;
    }
    if (local.id == snapshotId) {
        QMessageBox::information(parent, "Transfer saves", "These saves are already installed locally.");
        return;
    }
    const auto formatStamp = [](const QString &iso) -> QString {
        const auto dt = QDateTime::fromString(iso, Qt::ISODateWithMs);
        return dt.isValid() ? dt.toLocalTime().toString("dd-MM-yyyy HH:mm") : QString("unknown time");
    };
    const auto peerStamp = formatStamp(result.latestSnapshotCreated);
    const auto localStamp = formatStamp(local.created);
    QString title = "Replace local saves?";
    QString prompt;
    QMessageBox::Icon icon = QMessageBox::Question;
    if (result.latestRelation == "ahead") {
        prompt = peer.name + " has newer saves (" + peerStamp + ") based on your current progress.\n\n"
                 "Replace local saves (" + localStamp + ")? Novelty keeps an Undo backup.";
    } else if (result.latestRelation == "behind") {
        title = "Replace with older saves?";
        icon = QMessageBox::Warning;
        prompt = peer.name + "'s saves (" + peerStamp + ") are OLDER than this device's saves (" + localStamp + ").\n\n"
                 "Replacing will roll back your local progress (Undo will be available). Continue?";
    } else if (result.latestRelation == "conflict") {
        title = "Saves have diverged";
        icon = QMessageBox::Warning;
        prompt = "Both this device (" + localStamp + ") and " + peer.name + " (" + peerStamp + ") have separate un-synced progress.\n\n"
                 "Replacing will overwrite this device's branch with " + peer.name + "'s saves (Undo will be available). Continue?";
    } else {
        prompt = "Install saves from " + peer.name + " (" + peerStamp + ")?\n\n"
                 "Novelty will keep your current local state so you can undo this transfer.";
    }
    if (local.files > 0 || result.latestRelation == "behind" || result.latestRelation == "conflict") {
        QMessageBox confirm(icon, title, prompt, QMessageBox::Yes | QMessageBox::No, parent);
        confirm.setDefaultButton(result.latestRelation == "ahead" || result.latestRelation == "available"
                                 ? QMessageBox::Yes : QMessageBox::No);
        if (confirm.exec() != QMessageBox::Yes) return;
    }
    runSaveOperation(parent, "Transferring saves",
        "Installing the selected saves and recording Undo…", [root, gameId, snapshotId, expected = local.id] {
            Library worker(root);
            replaceSavesFromPeer(worker, gameId, snapshotId, expected);
        });
    message("Saves transferred from " + peer.name + ". Undo is available in Manage → Saves.");
}
} // namespace novelty
