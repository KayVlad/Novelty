#include "window_internal.h"
#include "download_progress.h"

namespace novelty {
namespace {
QString detailsRevision(const Game &game, const QString &path) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QJsonDocument(QJsonObject{{"name", game.name}, {"metadata", game.metadata}}).toJson(QJsonDocument::Compact));
    QFile file(path);
    if (file.exists() && (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly) || !hash.addData(&file)))
        throw std::runtime_error("Cannot verify the local cover.");
    return QString::fromLatin1(hash.result().toHex());
}
void rememberDetails(Library &lib, const QString &id, const PeerGame &peer) {
    writeJson(lib.gamePath(id, "peer-details.json"), {
        {"source", peer.id()}, {"revision", peer.descriptor["preview_revision"]},
        {"name", peer.descriptor["name"]},
        {"local", detailsRevision(lib.game(id), metadataCoverPath(lib.dataRoot(), id))}});
}
}
void Window::applyPeerDetails(const PeerGame &peer, bool manual) {
    const auto id = peer.localId;
    if (id.isEmpty() || !peer.previewFetched || !peer.online || !rootAvailable()) return;
    const auto record = readJson(library_->gamePath(id, "peer-details.json"));
    const auto name = peer.descriptor["name"].toString();
    const auto revision = peer.descriptor["preview_revision"].toString();
    if (!manual && (record["source"] != peer.id() || revision.isEmpty() ||
        (record["revision"] == revision && record["name"] == name))) return;
    const auto local = library_->game(id);
    const auto path = metadataCoverPath(library_->dataRoot(), id);
    if (!manual && record["local"] != detailsRevision(local, path)) return; // Local edits pause following.
    const auto config = loadSaveConfig(*library_, id);
    auto key = config.profileGameId;
    for (const auto &link : config.peerLinks)
        if (link.fingerprint == peer.peer.fingerprint) key = link.profileGameId;
    if (key != peer.descriptor["profile_game_id"].toString()) return;
    library_->updatePeerDetails(local, name, peer.descriptor["metadata"].toObject());
    if (!peer.cover.isNull()) {
        QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
        if (!peer.cover.save(&buffer, "PNG") || !saveMetadataCover(path, bytes))
            throw std::runtime_error("Cannot store the updated cover.");
    } else if (peer.descriptor["cover_absent"].toBool() && QFileInfo::exists(path) && !QFile::remove(path)) {
        throw std::runtime_error("Cannot clear the old cover.");
    }
    invalidateCover(path);
    rememberDetails(*library_, id, peer);
}
void Window::choosePeerDetails() {
    const auto id = selected().id;
    if (!rootAvailable() || id.isEmpty()) return;
    try {
        QList<PeerGame> sources;
        QStringList labels;
        for (const auto &games : std::as_const(peerGames_)) for (const auto &peer : games)
            if (peer.localId == id && peer.online && peer.previewFetched) {
                sources.append(peer);
                labels.append(peer.peer.name + " · " + peer.descriptor["name"].toString() + " · " + peer.peer.fingerprint.left(8));
            }
        labels.append("Keep local details and stop following");
        QDialog dialog(this);
        dialog.setWindowTitle("Sync game details");
        auto layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel("Replace the title, VNDB details and preview cover from a paired device.\n"
            "Future changes follow that device until you edit these details locally.", &dialog));
        auto choice = new QComboBox(&dialog); choice->addItems(labels);
        layout->addWidget(choice);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted || choice->currentIndex() < 0) return;
        if (choice->currentIndex() == sources.size()) writeJson(library_->gamePath(id, "peer-details.json"), {});
        else applyPeerDetails(sources.at(choice->currentIndex()), true);
        refresh();
    } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
}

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
            auto histories = std::make_shared<QList<QPair<QString, QString>>>();
            const auto next = [this, peer, exchange, remaining, histories, finish] {
                if (remaining->isEmpty() && histories->isEmpty()) {
                    for (const auto &game : peerGames_.value(peer.fingerprint)) {
                        try { applyPeerDetails(game, false); }
                        catch (const std::exception &) { /* Retry after a busy game or library reconnects. */ }
                    }
                    refresh(); finish(); return;
                }
                if (remaining->isEmpty()) {
                    const auto pair = histories->takeFirst();
                    exchange->history(pair.first, pair.second);
                    return;
                }
                try { exchange->preview(remaining->takeFirst()); }
                catch (const std::exception &e) { finish(QString::fromUtf8(e.what())); }
            };
            exchange->onError = finish;
            exchange->onHistory = [this, peer, next](const QString &id) {
                for (auto &game : peerGames_[peer.fingerprint]) if (game.descriptor["profile_game_id"] == id)
                    game.syncedHistory = game.descriptor["history_revision"].toString();
                next();
            };
            exchange->onCatalogue = [this, peer, remaining, histories, next](const QJsonArray &catalogue) {
                QHash<QString, QString> linked;
                for (const auto &local : library_->games()) {
                    try {
                        const auto config = loadSaveConfig(*library_, local.id);
                        auto key = config.profileGameId;
                        for (const auto &link : config.peerLinks)
                            if (link.fingerprint == peer.fingerprint) key = link.profileGameId;
                        linked.insert(key, linked.contains(key) ? QString() : local.id);
                    } catch (const std::exception &) {}
                }
                auto namedPeer = peer;
                for (const auto &known : trustedPeers(*library_)) if (known.fingerprint == peer.fingerprint) namedPeer.name = known.name;
                QList<PeerGame> games;
                for (const auto &item : catalogue) {
                    PeerGame game; game.peer = namedPeer; game.descriptor = item.toObject();
                    const auto remoteId = game.descriptor["profile_game_id"].toString();
                    game.localId = linked.value(remoteId);
                    for (const auto &prior : peerGames_.value(peer.fingerprint)) if (prior.id() == game.id()) {
                        if (game.localId == prior.localId) game.syncedHistory = prior.syncedHistory;
                        const auto revision = game.descriptor["preview_revision"].toString();
                        if (revision != prior.descriptor["preview_revision"].toString() ||
                            (revision.isEmpty() && QDateTime::currentMSecsSinceEpoch() - prior.previewFetched > 300000)) break;
                        game.previewFetched = prior.previewFetched;
                        game.cover = prior.cover;
                        game.descriptor["metadata"] = prior.descriptor["metadata"];
                        game.descriptor["cover_absent"] = prior.descriptor["cover_absent"];
                        break;
                    }
                    if (game.descriptor["preview_available"].toBool() && !game.previewFetched)
                        remaining->append(game.descriptor["profile_game_id"].toString());
                    const auto history = game.descriptor["history_revision"].toString();
                    if (!game.localId.isEmpty() && history.size() == 64 && history != game.syncedHistory)
                        histories->append({remoteId, game.localId});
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
                next();
            };
            exchange->onPreview = [this, peer, next](const QString &id, const QJsonObject &preview) {
                for (auto &game : peerGames_[peer.fingerprint]) if (game.descriptor["profile_game_id"] == id) {
                    if (!preview["metadata"].isObject() ||
                        QJsonDocument(preview["metadata"].toObject()).toJson(QJsonDocument::Compact).size() > 16384) break;
                    game.descriptor["cover_absent"] = preview["cover_absent"].toBool();
                    game.previewFetched = QDateTime::currentMSecsSinceEpoch();
                    game.descriptor["metadata"] = preview["metadata"].toObject();
                    const auto encoded = preview["cover"].toString();
                    if (encoded.size() <= 40 * 1024) {
                        QBuffer buffer; buffer.setData(QByteArray::fromBase64(encoded.toLatin1())); buffer.open(QIODevice::ReadOnly);
                        QImageReader reader(&buffer, "JPEG");
                        const auto size = reader.size();
                        if (size.isValid() && size.width() <= 240 && size.height() <= 336) game.cover = reader.read();
                    }
                }
                next();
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
                try { rememberDetails(*library_, id, game); }
                catch (const std::exception &) { /* Keep the installation even if following fails. */ }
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
                        peerLastAttempt_.remove(fingerprint);
                        QTimer::singleShot(0, this, [this] { refreshPeerGames(); });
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
bool Window::syncSavesFromPeer(const QString &gameId, QWidget *parent, const QString &fingerprint) {
    if (!library_ || !rootAvailable()) throw std::runtime_error("Reconnect the Games folder before transferring saves.");
    if (loadSaveServerConfig(*library_).enabled)
        throw std::runtime_error("Turn off automatic server sync before transferring peer saves.");
    if (loadSaveConfig(*library_, gameId).mappings.isEmpty())
        throw std::runtime_error("Choose this game's save location before transferring saves.");
    auto peers = trustedPeers(*library_);
    if (!fingerprint.isEmpty()) {
        peers.removeIf([&](const auto &p) { return p.fingerprint != fingerprint; });
        if (peers.isEmpty()) return false;
    }
    if (peers.isEmpty()) {
        devices();
        peers = trustedPeers(*library_);
        if (peers.isEmpty()) return false;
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
    if (fingerprint.isEmpty() && chooser.exec() != QDialog::Accepted) return false;
    const auto selected = source->currentIndex();
    if (selected < 0) return false;
    const auto peer = peers[selected];
    if (peer.address.isEmpty() || peer.port == 0) {
        QMessageBox::information(parent, "Transfer saves", "Open Devices and connect to this paired device first.");
        return false;
    }
    const auto root = library_->root();
    const auto [result, local] = runSaveOperation(parent, "Fetching saves",
        "Checking the selected device and verifying both save states…", [root, gameId, fingerprint = peer.fingerprint, exact = !fingerprint.isEmpty()] {
            Library worker(root);
            const auto local = captureVerifiedSaveState(worker, gameId, "before manual peer transfer");
            const auto result = refreshLinkedPeerSaves(worker, gameId, 5000, fingerprint, exact);
            return std::pair{result, local};
        });
    if (!result.issues.isEmpty()) {
        QMessageBox::information(parent, "Transfer saves", result.issues.join("\n"));
        return false;
    }
    if (result.peersChecked == 0) {
        QMessageBox::information(parent, "Transfer saves", "The selected device is unavailable. Open Devices to reconnect it.");
        return false;
    }
    const auto snapshotId = result.latestSnapshotId;
    if (snapshotId.isEmpty()) {
        QMessageBox::information(parent, "Transfer saves", "This device has no verified save state for the matching game.");
        return false;
    }
    if (local.id == snapshotId) {
        if (!fingerprint.isEmpty()) return true;
        QMessageBox::information(parent, "Transfer saves", "These saves are already installed locally.");
        return false;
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
        if (confirm.exec() != QMessageBox::Yes) return false;
    }
    runSaveOperation(parent, "Transferring saves",
        "Installing the selected saves and recording Undo…", [root, gameId, snapshotId, expected = local.id] {
            Library worker(root);
            replaceSavesFromPeer(worker, gameId, snapshotId, expected);
        });
    message("Saves transferred from " + peer.name + ". Undo is available in Manage → Saves.");
    return true;
}
} // namespace novelty
