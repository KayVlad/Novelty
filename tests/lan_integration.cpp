#include "release.h"
#include "core.h"
#include "runner_fixture.h"
#include "setup.h"
#include "devices.h"
#include "lan_connection.h"
#include "lan_saves.h"
#include "lan_sync.h"
#include "lan_games.h"
#include "game_environment_bundle.h"
#include "saves.h"
#include "pairing.h"
#include "peer_tls.h"
#include "save_server_state.h"
#include "save_server_config.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qeventloop.h>
#include <QtCore/qfile.h>
#include <QtCore/qdir.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qtimer.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qthread.h>
#include <QtCore/qjsondocument.h>
#include <QtSql/qsqlquery.h>
#include <QtSql/qsqlerror.h>
#include <QtNetwork/qhostaddress.h>
#include <cstdio>
#include <stdexcept>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>

using namespace novelty;

static void catalogueTests(const QString &root) {
    QDir().mkpath(root + "/source"); QDir().mkpath(root + "/target");
    Library source(root + "/source"), target(root + "/target");
    approvePairedPeer(source, ensureDeviceIdentity(target).fingerprint, "Target");
    approvePairedPeer(target, ensureDeviceIdentity(source).fingerprint, "Source");
    for (int i = 0; i < 66; ++i) {
        const auto folder = source.root() + QString("/Game%1").arg(i);
        QDir().mkpath(folder); QFile file(folder + "/game.exe");
        if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error("Cannot create catalogue fixture");
    }
    source.import(discover(source.root()), {});
    for (int scenario = 0; scenario < 7; ++scenario) {
        if (scenario == 1) for (const auto &game : source.games()) {
            auto config = loadSaveConfig(source, game.id);
            config.gameIdentity = config.releaseIdentity = config.saveCompatibility = QString(256, QChar(0x65e5));
            saveSaveConfig(source, game.id, config);
        }
        QEventLoop loop; QTimer timer; timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QString error; QJsonArray catalogue; int pages = 0, sourceRequests = 0;
        bool bounded = true;
        LanListener listener(source, false);
        if (!listener.listen(QHostAddress::LocalHost, 0)) throw std::runtime_error("Cannot listen for catalogue fixture");
        listener.onConnection = [&](LanConnection *connection) {
            if (scenario < 3) {
                auto router = new LanSaveExchange(source, *connection, connection);
                new LanGameExchange(source, *connection, *router, connection);
            } else {
                connection->onMessage = [&, connection](const QJsonObject &request) {
                    const auto remoteId = scenario == 6 || sourceRequests == 0
                        ? "11111111-1111-4111-b111-111111111111" : "22222222-2222-4222-b222-222222222222";
                    QJsonObject response{{"type", "game-found"}, {"request_id", request["request_id"]},
                        {"games", QJsonArray{QJsonObject{{"name", "Game"}, {"profile_game_id", remoteId}}}}};
                    if (scenario != 3) {
                        response["catalogue_schema"] = 1;
                        response["after"] = scenario == 4 ? "unexpected" : request["after"].toString();
                        response["next_after"] = "ffffffff-ffff-4fff-bfff-ffffffffffff";
                    }
                    ++sourceRequests; connection->send(response);
                };
            }
            return true;
        };
        LanConnection client(target, false);
        client.onError = [&](const QString &reason) { error = reason; loop.quit(); };
        client.onReady = [&](const QString &) {
            if (scenario == 2) {
                client.onMessage = [&](const QJsonObject &message) {
                    error = message["message"].toString(); loop.quit();
                };
                client.send({{"type", "game-list"}, {"request_id", "33333333-3333-4333-b333-333333333333"}});
                return;
            }
            auto router = new LanSaveExchange(target, client, &client);
            auto exchange = new LanGameExchange(target, client, *router, &client);
            const auto route = client.onMessage;
            client.onMessage = [&, route](const QJsonObject &message) {
                if (message["type"] == "game-found") {
                    ++pages;
                    bounded &= message["games"].toArray().size() <= 64 &&
                        QJsonDocument(message).toJson(QJsonDocument::Compact).size() <= 64 * 1024;
                }
                route(message);
            };
            exchange->onCatalogue = [&](const QJsonArray &games) { catalogue = games; loop.quit(); };
            exchange->onError = [&](const QString &reason) { error = reason; loop.quit(); };
            exchange->catalogue();
        };
        client.connectTo("127.0.0.1", listener.serverPort());
        timer.start(6000); loop.exec(); timer.stop(); client.close();
        if (scenario < 2) {
            QSet<QString> ids;
            for (const auto &item : catalogue) ids.insert(item.toObject()["profile_game_id"].toString());
            if (!error.isEmpty() || catalogue.size() != 66 || ids.size() != 66 || pages < 2 || !bounded)
                throw std::runtime_error(("Paged catalogue failed: " + error).toStdString());
        } else if (!catalogue.isEmpty() || error.isEmpty() ||
                   ((scenario == 2 || scenario == 3) && !error.contains("Update both devices"))) {
            throw std::runtime_error(("Invalid or legacy catalogue was not rejected clearly: " + error).toStdString());
        }
    }
    std::puts("PASS: complete 66-game catalogues, bounded Unicode pages, legacy update errors and invalid continuation rejection");
}

static void codePairingTests(const QString &root) {
    QDir().mkpath(root + "/host"); QDir().mkpath(root + "/guest");
    Library host(root + "/host"), guest(root + "/guest");
    const auto hostId = ensureDeviceIdentity(host), guestId = ensureDeviceIdentity(guest);
    for (int scenario = 0; scenario < 7; ++scenario) {
        QEventLoop loop; QTimer timeout; timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        QString hostCode, guestCode, error;
        bool remoteApprovalWithoutTrust = false;
        bool hostReady = false, guestReady = false, submitted = false;
        LanListener listener(host, true);
        if (!listener.listen(QHostAddress::LocalHost, 0)) throw std::runtime_error("Cannot listen for code pairing.");
        LanConnection client(guest, true); client.usePairingCode("Bazzite desk");
        const auto submit = [&] {
            if (hostCode.isEmpty() || guestCode.isEmpty() || submitted) return;
            submitted = true;
            if (hostCode != guestCode || hostCode.size() != 6 || !trustedPeers(host).isEmpty() || !trustedPeers(guest).isEmpty())
                throw std::runtime_error("Code pairing trusted a device before verification.");
            const auto wrong = hostCode == "000000" ? "000001" : "000000";
            if (client.submitPairingCode(wrong)) throw std::runtime_error("Wrong pairing code was accepted.");
            if (scenario == 1) { client.submitPairingCode(wrong); client.submitPairingCode(wrong); }
            else if (!client.submitPairingCode(hostCode)) throw std::runtime_error("Matching code was rejected.");
        };
        listener.onConnection = [&](LanConnection *connection) {
            connection->usePairingCode("Steam Deck");
            connection->onPhrase = [&, connection](const QString &, const QString &code) {
                if (connection->peerName() != "Bazzite desk") throw std::runtime_error("Pairing lost the device name.");
                hostCode = code; submit();
            };
            connection->onRemoteApproval = [&, connection] {
                if (!trustedPeers(host).isEmpty() || !trustedPeers(guest).isEmpty())
                    throw std::runtime_error("Displaying device must confirm before trust is saved.");
                if (scenario == 5) {
                    remoteApprovalWithoutTrust = true; loop.quit(); return;
                }
                connection->approvePairing(connection->peerName());
            };
            connection->onReady = [&](const QString &) { hostReady = true; if (guestReady) loop.quit(); };
            connection->onError = [&](const QString &message) { error = message; loop.quit(); };
            return true;
        };
        client.onPhrase = [&](const QString &, const QString &code) { guestCode = code; submit(); };
        client.onReady = [&](const QString &) { guestReady = true; if (hostReady) loop.quit(); };
        client.onError = [&](const QString &message) { error = message; loop.quit(); };
        QSslSocket malformed;
        if (scenario >= 2 && scenario != 5) {
            configureDeviceTls(malformed, guestId);
            QObject::connect(&malformed, &QSslSocket::sslErrors, &loop, [&](const QList<QSslError> &errors) {
                acceptExpectedPeerTlsErrors(malformed, errors);
            });
            QObject::connect(&malformed, &QSslSocket::encrypted, &loop, [&] {
                if (scenario == 4) {
                    malformed.write(encodeControlFrame(QJsonDocument(QJsonObject{{"type", "pair-approve"}}).toJson()));
                    return;
                }
                const auto commitment = QCryptographicHash::hash(QByteArray(32, 'a'), QCryptographicHash::Sha256).toHex();
                malformed.write(encodeControlFrame(QJsonDocument(QJsonObject{{"type", "pair-hello"}, {"version", scenario == 6 ? QString("99.0.0") : releaseVersion()},
                    {"nonce", QString::fromLatin1(commitment)}, {"verification", "code-v1"}, {"name", scenario == 3 ? QString("Bazzite\u202e desk") : QString("Bazzite desk")}}).toJson()));
                malformed.write(encodeControlFrame(QJsonDocument(QJsonObject{{"type", "pair-code-nonce"},
                    {"nonce", QString::fromLatin1(QByteArray(32, 'b').toHex())}}).toJson()));
            });
            malformed.connectToHostEncrypted("127.0.0.1", listener.serverPort(), "novelty.local");
        } else client.connectTo("127.0.0.1", listener.serverPort());
        timeout.start(3000); loop.exec(); timeout.stop(); client.close(); malformed.abort();
        if (scenario == 0) {
            if (!error.isEmpty() || !hostReady || !guestReady || trustedPeers(host).first().name != "Bazzite desk" ||
                trustedPeers(guest).first().name != "Steam Deck") throw std::runtime_error(("Code pairing failed: " + error).toStdString());
            revokePeer(host, guestId.fingerprint); revokePeer(guest, hostId.fingerprint);
        } else if (scenario == 5) {
            if (!remoteApprovalWithoutTrust || hostReady || guestReady || !trustedPeers(host).isEmpty() || !trustedPeers(guest).isEmpty())
                throw std::runtime_error("Remote approval or cancellation bypassed local human confirmation.");
        } else if (error.isEmpty() || hostReady || guestReady || !trustedPeers(host).isEmpty() || !trustedPeers(guest).isEmpty())
            throw std::runtime_error("Invalid code or nonce commitment was not rejected safely.");
        if (scenario == 6 && (!error.contains("99.0.0") || !error.contains(releaseVersion())))
            throw std::runtime_error("Mismatched pairing did not show both versions.");
        if (scenario == 2 && !error.contains("changed during")) throw std::runtime_error("Nonce commitment was not checked.");
    }
    std::puts("PASS: six-digit pairing, device names, wrong-code limit, two-sided approval and nonce commitment verification");
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir temp;
        if (!temp.isValid()) throw std::runtime_error("Cannot create LAN fixture libraries.");
        if (!QDir().mkpath(temp.path() + "/deck") || !QDir().mkpath(temp.path() + "/desktop"))
            throw std::runtime_error("Cannot create LAN fixture Games folders.");
        QDir().mkpath(temp.path() + "/deck/Game/saves");
        QDir().mkpath(temp.path() + "/desktop/Game");
        QFile deckExe(temp.path() + "/deck/Game/game.exe"), desktopExe(temp.path() + "/desktop/Game/game.exe");
        if (!deckExe.open(QIODevice::WriteOnly) || !desktopExe.open(QIODevice::WriteOnly))
            throw std::runtime_error("Cannot create LAN fixture executables.");
        deckExe.close(); desktopExe.close();
        Library deck(temp.path() + "/deck"), desktop(temp.path() + "/desktop");
        qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(temp.path() + "/app"));
        saveSaveServerConfig(deck, {false, QUrl("https://source.example"), "source-private-token",
            "44444444-4444-4444-b444-444444444444"});
        deck.import({inspect(temp.path() + "/deck/Game")}, {});
        desktop.import({inspect(temp.path() + "/desktop/Game")}, {});
        const auto deckGame = deck.games().first(), desktopGame = desktop.games().first();
        const auto sourceRunner = temp.path() + "/source-proton";
        QDir().mkpath(sourceRunner); QFile proton(sourceRunner + "/proton");
        if (!proton.open(QIODevice::WriteOnly)) throw std::runtime_error("Cannot create source Proton fixture.");
        proton.write("#!/bin/sh\nexit 0\n"); proton.close();
        QFile::setPermissions(sourceRunner + "/proton", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const auto sourceUmu = temp.path() + "/source-umu";
        QFile umu(sourceUmu); if (!umu.open(QIODevice::WriteOnly)) throw std::runtime_error("Cannot create source umu fixture.");
        umu.write("#!/bin/sh\nexit 0\n"); umu.close(); QFile::setPermissions(sourceUmu, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        deck.setSettings({{"umu", sourceUmu}});
        auto sourceGame = deck.game(deckGame.id); sourceGame.runner = sourceRunner; sourceGame.name = "Friendly display title";
        sourceGame.locale = "ja_JP.UTF-8"; sourceGame.environment["TZ"] = "Asia/Tokyo";
        sourceGame.recipeId = "source-only-recipe";
        sourceGame.arguments = {"--asset=" + sourceGame.folder + "/assets", "--literal"};
        deck.save(sourceGame);
        QDir().mkpath(deck.prefix(deckGame.id) + "/drive_c");
        QFile registry(deck.prefix(deckGame.id) + "/system.reg");
        if (!registry.open(QIODevice::WriteOnly)) throw std::runtime_error("Cannot create source registry fixture.");
        registry.write("WINE REGISTRY Version 2\n[Software\\NoveltyFixture]\n\"Installed\"=\"yes\"\n"); registry.close();
        preparePrefix(deck, deck.game(deckGame.id), [] { return 0; });
        ensureGameMappings(deck, deck.game(deckGame.id));

        auto sourceConfig = loadSaveConfig(deck, deckGame.id);
        sourceConfig.mappings = {{"game", "saves"}};
        sourceConfig.serverGameKey = "custom-shared-server-game";
        saveSaveConfig(deck, deckGame.id, sourceConfig);
        auto targetConfig = loadSaveConfig(desktop, desktopGame.id);
        targetConfig.mappings = sourceConfig.mappings;
        saveSaveConfig(desktop, desktopGame.id, targetConfig);
        QFile save(deckGame.folder + "/saves/slot1.sav");
        if (!save.open(QIODevice::WriteOnly) || save.write("LAN progress") != 12)
            throw std::runtime_error("Cannot write LAN fixture save.");
        save.close();
        const auto sourceSnapshot = createSaveSnapshot(deck, deckGame.id);
        LanListener listener(deck, true);
        if (!listener.listen(QHostAddress::LocalHost, 0)) {
            std::puts("SKIP: localhost TCP binding is unavailable here");
            return 77;
        }
        {
            QDir().mkpath(temp.path() + "/invalid-identity"); Library invalid(temp.path() + "/invalid-identity");
            const auto identity = ensureDeviceIdentity(invalid);
            QFile key(identity.privateKeyPath); if (!key.open(QIODevice::WriteOnly)) throw std::runtime_error("identity fault setup");
            key.write("invalid key"); key.close();
            int descriptors[2]; if (::socketpair(AF_UNIX, SOCK_STREAM, 0, descriptors)) throw std::runtime_error("descriptor fixture");
            LanConnection rejected(invalid, true); rejected.acceptDescriptor(descriptors[0]);
            if (::fcntl(descriptors[0], F_GETFD) != -1 || errno != EBADF) throw std::runtime_error("Failed TLS configuration leaked accepted descriptor.");
            ::close(descriptors[1]);
        }
        codePairingTests(temp.path() + "/code-pairing");
        QString firstPhrase, secondPhrase, error;
        bool serverReady = false, clientReady = false, serverEndpoint = false, clientEndpoint = false;
        QEventLoop pairing;
        QTimer timeout; timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &pairing, &QEventLoop::quit);
        auto checkReady = [&] { if (serverReady && clientReady && serverEndpoint && clientEndpoint) pairing.quit(); };
        listener.onConnection = [&](LanConnection *connection) {
            connection->setServicePort(41231);
            connection->onEndpoint = [&] { serverEndpoint = true; checkReady(); };
            connection->onPhrase = [&, connection](const QString &, const QString &phrase) {
                firstPhrase = phrase; connection->approvePairing("Desktop");
            };
            connection->onReady = [&](const QString &) { serverReady = true; checkReady(); };
            connection->onError = [&](const QString &message) { error = message; pairing.quit(); };
            return true;
        };
        LanConnection client(desktop, true);
        client.setServicePort(41232);
        client.onEndpoint = [&] { clientEndpoint = true; checkReady(); };
        client.onPhrase = [&](const QString &, const QString &phrase) {
            secondPhrase = phrase; client.approvePairing("Deck");
        };
        client.onReady = [&](const QString &) { clientReady = true; checkReady(); };
        client.onError = [&](const QString &message) { error = message; pairing.quit(); };
        client.connectTo("127.0.0.1", listener.serverPort());
        timeout.start(15000); pairing.exec(); timeout.stop();
        if (!error.isEmpty() || !serverReady || !clientReady || firstPhrase.isEmpty() || firstPhrase != secondPhrase ||
            !isTrustedPeer(deck, ensureDeviceIdentity(desktop).fingerprint) ||
            !isTrustedPeer(desktop, ensureDeviceIdentity(deck).fingerprint))
            throw std::runtime_error(("Pairing failed: " + error).toStdString());
        if (!serverEndpoint || !clientEndpoint || trustedPeers(deck).first().port != 41232 ||
            trustedPeers(desktop).first().port != 41231 || trustedPeers(deck).first().address != "127.0.0.1")
            throw std::runtime_error("Pairing did not remember the actual transfer listeners on both devices.");
        std::puts("PASS: two-sided TLS pairing, matching phrase and automatic transfer endpoints");
        client.close(); listener.close();

        for (const auto &otherVersion : {QString(), QString("0.1.0"), QString("99.0.0")}) {
            QEventLoop loop;
            LanListener service(deck, false);
            if (!service.listen(QHostAddress::LocalHost, 0)) throw std::runtime_error("Version fixture listen failed");
            bool ready = false, delivered = false, mismatch = false;
            QString issue;
            service.onConnection = [&](LanConnection *connection) {
                connection->onReady = [&](const QString &) { ready = true; };
                connection->onMessage = [&](const QJsonObject &) { delivered = true; };
                connection->onError = [&, connection](const QString &reason) {
                    mismatch = connection->versionMismatch();
                    issue = reason;
                    loop.quit();
                };
                return true;
            };
            QSslSocket peer;
            configureDeviceTls(peer, ensureDeviceIdentity(desktop));
            QObject::connect(&peer, &QSslSocket::sslErrors, &loop, [&](const QList<QSslError> &errors) {
                acceptExpectedPeerTlsErrors(peer, errors);
            });
            QObject::connect(&peer, &QSslSocket::encrypted, &loop, [&] {
                QByteArray frames;
                if (!otherVersion.isEmpty()) frames += encodeControlFrame(QJsonDocument(QJsonObject{
                    {"type", "novelty-version"}, {"version", otherVersion}}).toJson());
                frames += encodeControlFrame(QJsonDocument(QJsonObject{{"type", "game-list"}}).toJson());
                peer.write(frames);
            });
            QTimer::singleShot(3000, &loop, &QEventLoop::quit);
            peer.connectToHostEncrypted("127.0.0.1", service.serverPort(), "novelty.local");
            loop.exec();
            if (ready || delivered || !mismatch || !issue.contains(releaseVersion()) ||
                (!otherVersion.isEmpty() && !issue.contains(otherVersion)) ||
                (otherVersion == "99.0.0" && !issue.contains("Update this device")) ||
                (otherVersion == "0.1.0" && !issue.contains("Update the other device")) ||
                !isTrustedPeer(deck, ensureDeviceIdentity(desktop).fingerprint))
                throw std::runtime_error("Version mismatch leaked a ready connection, application data or changed trust.");
        }
        std::puts("PASS: missing, older and newer versions cannot exchange data, pairing survives");

        {
            QEventLoop admission;
            LanListener bounded(deck, false);
            if (!bounded.listen(QHostAddress::LocalHost, 0)) throw std::runtime_error("Cannot listen for admission fixture.");
            int accepted = 0;
            bounded.onConnection = [&](LanConnection *) { ++accepted; return true; };
            QList<QTcpSocket *> idle;
            for (int i = 0; i < 12; ++i) {
                auto socket = new QTcpSocket(&admission); idle.append(socket);
                socket->connectToHost(QHostAddress::LocalHost, bounded.serverPort());
            }
            QTimer::singleShot(200, &admission, &QEventLoop::quit); admission.exec();
            for (auto socket : idle) socket->abort();
            if (accepted != 4) throw std::runtime_error("Unauthenticated sockets bypassed the listener's connection bound.");
        }
        std::puts("PASS: unauthenticated connection admission is bounded");

        {
            QEventLoop burst;
            LanListener burstListener(deck, false);
            if (!burstListener.listen(QHostAddress::LocalHost, 0)) throw std::runtime_error("Cannot listen for framing fixture.");
            int received = 0;
            QString burstError;
            burstListener.onConnection = [&](LanConnection *connection) {
                connection->onReady = [connection](const QString &) {
                    QByteArray frames;
                    for (int i = 0; i < 12; ++i) frames += encodeControlFrame(QJsonDocument(QJsonObject{
                        {"type", "audit-frame"}, {"index", i}, {"data", QString(60000, 'x')}}).toJson(QJsonDocument::Compact));
                    auto socket = connection->findChild<QSslSocket *>();
                    socket->write(frames.left(12000)); // Leave an incomplete frame in the application buffer.
                    QTimer::singleShot(30, connection, [socket, tail = frames.mid(12000)] { socket->write(tail); });
                };
                return true;
            };
            LanConnection burstClient(desktop, false);
            auto burstSocket = burstClient.findChild<QSslSocket *>();
            bool heldRead = false, coalesced = false;
            QObject::connect(burstSocket, &QSslSocket::readyRead, &burst, [&] {
                if (!burstClient.ready() || heldRead || received) return;
                heldRead = true; burstSocket->blockSignals(true);
                QTimer::singleShot(150, &burst, [&] {
                    coalesced = burstSocket->bytesAvailable() >= 128 * 1024;
                    burstSocket->blockSignals(false);
                    QMetaObject::invokeMethod(burstSocket, "readyRead", Qt::DirectConnection);
                });
            });
            burstClient.onError = [&](const QString &reason) { burstError = reason; burst.quit(); };
            burstClient.onMessage = [&](const QJsonObject &message) {
                if (message["index"].toInt(-1) != received || message["data"].toString().size() != 60000) {
                    burstError = "Framed burst changed order or contents."; burst.quit(); return;
                }
                if (++received == 12) burst.quit();
            };
            QTimer burstTimeout; burstTimeout.setSingleShot(true);
            QObject::connect(&burstTimeout, &QTimer::timeout, &burst, &QEventLoop::quit);
            burstClient.connectTo("127.0.0.1", burstListener.serverPort());
            burstTimeout.start(3000); burst.exec(); burstTimeout.stop(); burstClient.close();
            if (!coalesced || received != 12 || !burstError.isEmpty()) throw std::runtime_error(("Framed TLS burst failed: " + burstError).toStdString());
        }
        std::puts("PASS: large coalesced TLS frame burst");

        LanListener trustedListener(deck, false);
        if (!trustedListener.listen(QHostAddress::LocalHost, 0))
            throw std::runtime_error("Cannot listen for trusted save transfer.");
        QEventLoop transfer;
        QTimer transferTimeout; transferTimeout.setSingleShot(true);
        QObject::connect(&transferTimeout, &QTimer::timeout, &transfer, &QEventLoop::quit);
        bool imported = false, binarySave = false;
        qint64 peakPending = 0;
        QString transferError;
        trustedListener.onConnection = [&](LanConnection *connection) {
            connection->onReady = [&, connection](const QString &) {
                auto router = new LanSaveExchange(deck, *connection, connection);
                new LanGameExchange(deck, *connection, *router, connection);
                auto socket = connection->findChild<QSslSocket *>();
                connection->onDrain = [&, socket, pump = connection->onDrain] {
                    pump();
                    peakPending = std::max(peakPending, socket->bytesToWrite() + socket->encryptedBytesToWrite());
                };
            };
            connection->onError = [&, connection](const QString &message) {
                transferError = message; transfer.quit(); connection->deleteLater();
            };
            return true;
        };
        LanConnection trustedClient(desktop, false);
        trustedClient.onError = [&](const QString &message) { transferError = message; transfer.quit(); };
        trustedClient.onReady = [&](const QString &fingerprint) {
            auto exchange = new LanSaveExchange(desktop, trustedClient, &trustedClient);
            exchange->onError = [&](const QString &message) { transferError = message; transfer.quit(); };
            trustedClient.onSaveBlock = [&, receive = trustedClient.onSaveBlock](const QString &id, const QByteArray &bytes) {
                binarySave = true;
                receive(id, bytes);
            };
            exchange->onMatches = [&, exchange, fingerprint](const QJsonArray &matches) {
                if (matches.size() != 1) { transferError = "Expected one compatible game."; transfer.quit(); return; }
                const auto item = matches.first().toObject();
                try {
                    linkPeerSaveGame(desktop, desktopGame.id, fingerprint, item["profile_game_id"].toString());
                    exchange->fetch(desktopGame.id, item["profile_game_id"].toString(), item["snapshot_id"].toString());
                } catch (const std::exception &e) { transferError = QString::fromUtf8(e.what()); transfer.quit(); }
            };
            exchange->onImported = [&](const SaveImportResult &result) {
                if (!result.added || result.relation != "available" || result.snapshotId != sourceSnapshot.id) {
                    transferError = "Imported snapshot has the wrong ancestry."; transfer.quit(); return;
                }
                try {
                    restoreSaveSnapshot(desktop, desktopGame.id, result.snapshotId);
                    QFile restored(desktopGame.folder + "/saves/slot1.sav");
                    if (!restored.open(QIODevice::ReadOnly) || restored.readAll() != "LAN progress")
                        throw std::runtime_error("Transferred save did not restore.");
                    imported = true; transfer.quit();
                } catch (const std::exception &e) { transferError = QString::fromUtf8(e.what()); transfer.quit(); }
            };
            try { exchange->locate(loadSaveConfig(desktop, desktopGame.id)); }
            catch (const std::exception &e) { transferError = QString::fromUtf8(e.what()); transfer.quit(); }
        };
        trustedClient.connectTo("127.0.0.1", trustedListener.serverPort());
        transferTimeout.start(15000); transfer.exec(); transferTimeout.stop();
        if (!transferError.isEmpty() || !imported || !binarySave)
            throw std::runtime_error(("Save transfer failed: " + transferError).toStdString());
        std::puts("PASS: authenticated snapshot transfer, import and fresh-install restore");
        {
            // After version negotiation the legacy save encoding still works. Never trigger the old
            // multi-gigabyte environment capture when requesting a game.
            LanConnection legacy(desktop, false);
            QEventLoop loop;
            bool update = false, chunks = false, complete = false;
            legacy.onReady = [&](const QString &) {
                legacy.send({{"type", "game-manifest"}, {"environment_schema", 1},
                             {"request_id", sourceSnapshot.id}, {"profile_game_id", sourceConfig.profileGameId}});
            };
            legacy.onMessage = [&](const QJsonObject &message) {
                if (message["type"] == "game-error") {
                    update = message["message"].toString().contains("Update both devices");
                    legacy.send({{"type", "save-get"}, {"request_id", sourceSnapshot.id},
                                 {"profile_game_id", sourceConfig.profileGameId}, {"snapshot_id", sourceSnapshot.id}});
                }
                if (message["type"] == "save-chunk" && !message["data"].toString().isEmpty()) chunks = true;
                if (message["type"] == "save-end") { complete = true; loop.quit(); }
            };
            legacy.onError = [&](const QString &) { loop.quit(); };
            QTimer::singleShot(5000, &loop, &QEventLoop::quit);
            legacy.connectTo("127.0.0.1", trustedListener.serverPort());
            loop.exec();
            legacy.close();
            if (!update || !chunks || !complete) throw std::runtime_error("Legacy peer compatibility failed.");
        }
        std::puts("PASS: same-version peers reject legacy game requests and support the legacy save encoding");
        QFile newer(deckGame.folder + "/saves/slot1.sav");
        if (!newer.open(QIODevice::WriteOnly | QIODevice::Truncate) || newer.write("new LAN progress") != 16)
            throw std::runtime_error("Cannot write newer LAN fixture save.");
        newer.close();
        createSaveSnapshot(deck, deckGame.id);
        QFile newest(deckGame.folder + "/saves/slot1.sav");
        if (!newest.open(QIODevice::WriteOnly | QIODevice::Truncate) || newest.write("newest LAN progress") != 19)
            throw std::runtime_error("Cannot write latest LAN fixture save.");
        newest.close();
        const auto nextSnapshot = createSaveSnapshot(deck, deckGame.id);
        rememberPeerEndpoint(desktop, ensureDeviceIdentity(deck).fingerprint,
                             "127.0.0.1", trustedListener.serverPort());
        const auto refresh = refreshLinkedPeerSaves(desktop, desktopGame.id);
        const auto candidates = importedSaveCandidates(desktop, desktopGame.id);
        if (!refresh.issues.isEmpty() || refresh.snapshotsImported != 2 || candidates.size() != 1 ||
            candidates.first().snapshotId != nextSnapshot.id || candidates.first().relation != "ahead")
            throw std::runtime_error("Automatic before-Play peer check did not find the newer save.");
        restoreSaveSnapshot(desktop, desktopGame.id, nextSnapshot.id);
        std::puts("PASS: remembered peer endpoint supplies an ahead save before Play");

        QDir().mkpath(temp.path() + "/new-device");
        Library newDevice(temp.path() + "/new-device");
        saveSaveServerConfig(newDevice, {false, QUrl("https://target.example"), "target-private-token",
            "55555555-5555-4555-b555-555555555555"});
        approvePairedPeer(newDevice, ensureDeviceIdentity(deck).fingerprint, "Deck");
        approvePairedPeer(deck, ensureDeviceIdentity(newDevice).fingerprint, "New device");
        QEventLoop gameTransfer;
        QTimer gameTimeout; gameTimeout.setSingleShot(true);
        QObject::connect(&gameTimeout, &QTimer::timeout, &gameTransfer, &QEventLoop::quit);
        QString gameError, installedId;
        bool senderProtected = false;
        bool interruptTransfer = false, interrupted = false;
        constexpr int mib = 1024 * 1024;
        const auto fixture = [](const QString &path, const QByteArray &bytes) {
            QFile file(path);
            if (!QDir().mkpath(QFileInfo(path).path()) || !file.open(QIODevice::WriteOnly) ||
                file.write(bytes) != bytes.size()) throw std::runtime_error("Cannot create LAN v2 fixture");
        };
        fixture(deckGame.folder + "/a-asset.bin", QByteArray(128 * 1024, 'x'));
        fixture(deckGame.folder + "/b-asset.bin", QByteArray(5 * mib, 'y'));
        // More than one request batch, with both a local hit and a same-size mismatch.
        for (int i = 0; i < 140; ++i)
            fixture(sourceRunner + "/share/file" + QString::number(i), QByteArray::number(i));
        const auto managed = newDevice.dataRoot() + "/runners/source-proton";
        fixture(sourceRunner + "/exact", QByteArray(mib, 'e'));
        fixture(managed + "/exact", QByteArray(mib, 'e'));
        fixture(sourceRunner + "/different", "source");
        fixture(managed + "/different", "target");
        fixture(deck.dataRoot() + "/runtime/umu/runtime-file", QByteArray(mib, 'r'));
        fixture(newDevice.dataRoot() + "/runtime/umu/runtime-file", QByteArray(mib, 'r'));
        qint64 reused = 0, offset = -1, headerSize = -1;
        bool binaryGame = false, sentLocalMatch = false, sentMismatch = false;
        qint64 interruptAfter = mib + 256 * 1024;
        const auto registrationSql = [&](const QString &statement) {
            const auto connection = QStringLiteral("lan-registration-fault");
            {
                auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
                db.setDatabaseName(newDevice.dataRoot() + "/library.sqlite");
                if (!db.open()) throw std::runtime_error("Cannot open LAN registration fault fixture.");
                QSqlQuery query(db);
                if (!query.exec(statement)) throw std::runtime_error(query.lastError().text().toStdString());
            }
            QSqlDatabase::removeDatabase(connection);
        };
        const auto runGameTransfer = [&] {
        gameError.clear(); installedId.clear();
        QElapsedTimer wait; wait.start();
        while (deck.supervisorActive(deckGame.id) && wait.elapsed() < 2000) {
            QCoreApplication::processEvents(); QThread::msleep(5);
        }
        LanConnection gameClient(newDevice, false);
        gameClient.onError = [&](const QString &reason) { gameError = reason; gameTransfer.quit(); };
        gameClient.onReady = [&](const QString &) {
            auto router = new LanSaveExchange(newDevice, gameClient, &gameClient);
            auto exchange = new LanGameExchange(newDevice, gameClient, *router, &gameClient);
            exchange->onError = [&](const QString &reason) { gameError = reason; gameTransfer.quit(); };
            exchange->onCatalogue = [&, exchange](const QJsonArray &games) {
                try {
                    if (games.size() != 1) throw std::runtime_error("Expected one peer game.");
                    exchange->install(games.first().toObject());
                } catch (const std::exception &e) { gameError = QString::fromUtf8(e.what()); gameTransfer.quit(); }
            };
            QHash<QString, QString> hints;
            gameClient.onMessage = [&, hints, receive = gameClient.onMessage](const QJsonObject &message) mutable {
                const auto path = message["path"].toString();
                if (message["type"] == "game-entry") {
                    hints.insert(path, message["reuse"].toString());
                    if (path == environmentArchiveName) headerSize = message["size"].toInteger();
                }
                if (message["type"] == "game-file-begin") {
                    if (path == "b-asset.bin") offset = message["offset"].toInteger(-1);
                    const auto hint = hints.value(path);
                    if (hint.endsWith("/exact") || hint.endsWith("/runtime-file")) sentLocalMatch = true;
                    if (hint.endsWith("/different")) sentMismatch = true;
                }
                receive(message);
            };
            gameClient.onGameBlock = [&, receive = gameClient.onGameBlock](const QString &id, const QByteArray &bytes) {
                binaryGame = true;
                receive(id, bytes);
            };
            exchange->onReused = [&](qint64 bytes) { reused = bytes; };
            exchange->onProgress = [&](qint64 done, qint64) {
                if (interruptTransfer && done > interruptAfter) {
                    interruptTransfer = false; interrupted = true;
                    gameClient.close(); gameTransfer.quit();
                }
            };
            exchange->onInstalled = [&](const QString &id) {
                installedId = id;
                auto changed = loadSaveConfig(deck, deckGame.id); changed.mappings = {{"game", "ChangedDuringTransfer"}};
                try { saveSaveConfig(deck, deckGame.id, changed); }
                catch (const std::exception &) { senderProtected = true; }
                gameTransfer.quit();
            };
            try { exchange->catalogue(); }
            catch (const std::exception &e) { gameError = QString::fromUtf8(e.what()); gameTransfer.quit(); }
        };
        gameClient.connectTo("127.0.0.1", trustedListener.serverPort());
        gameTimeout.start(15000); gameTransfer.exec(); gameTimeout.stop();
        if (!installedId.isEmpty()) {
            QElapsedTimer acknowledged; acknowledged.start();
            while (deck.supervisorActive(deckGame.id) && acknowledged.elapsed() < 2000) {
                QCoreApplication::processEvents(); QThread::msleep(5);
            }
            if (!gameClient.ready() || deck.supervisorActive(deckGame.id))
                throw std::runtime_error("Completion acknowledgement did not release source lock on the live connection.");
        }
        gameClient.close();
        };
        auto uncaptured = deck.game(deckGame.id); uncaptured.environment["NOVELTY_APP_EXTERNAL"] = "/uncaptured-source-dependency";
        deck.save(uncaptured); runGameTransfer();
        if (!gameError.contains("uncaptured host path") || !installedId.isEmpty() || !newDevice.games().isEmpty())
            throw std::runtime_error(("Source environment blocker was not delivered clearly: " + gameError).toStdString());
        uncaptured.environment.remove("NOVELTY_APP_EXTERNAL"); deck.save(uncaptured);
        interruptTransfer = true; runGameTransfer();
        if (!interrupted || !installedId.isEmpty() || !newDevice.games().isEmpty())
            throw std::runtime_error("An interrupted transfer registered a game");
        if (!binaryGame || reused != 2 * mib || headerSize <= 0 || headerSize >= mib)
            throw std::runtime_error("LAN v2 did not separate the environment header or reuse verified files.");
        interruptAfter = 2 * mib + 256 * 1024;
        interruptTransfer = true; interrupted = false; offset = -1;
        runGameTransfer();
        if (!interrupted || offset != mib || !gameError.isEmpty())
            throw std::runtime_error(("LAN v2 did not resume at a verified checkpoint: " + gameError).toStdString());
        // Simulate an outdated staged file + removed file left behind from an interrupted attempt;
        // retrying must self-heal by pruning stale entries and re-downloading changed files.
        const auto stageDir = newDevice.root() + "/.novelty-incoming-" +
            ensureDeviceIdentity(deck).fingerprint.left(16) + '-' + loadSaveConfig(deck, deckGame.id).profileGameId;
        if (!QFileInfo(stageDir).isDir()) throw std::runtime_error("Expected incoming LAN stage after interruption");
        {
            QFile badPartial(stageDir + "/b-asset.bin.novelty-part");
            if (!badPartial.open(QIODevice::ReadWrite) || badPartial.write("!") != 1)
                throw std::runtime_error("Could not corrupt the resume fixture");
            offset = -1;
            QFile stale(stageDir + "/obsolete-from-prior-attempt.bin");
            if (!stale.open(QIODevice::WriteOnly) || stale.write("stale") != 5)
                throw std::runtime_error("Could not seed stale staged file");
            QFile outdated(stageDir + "/Game.exe");
            if (outdated.open(QIODevice::WriteOnly)) outdated.write("outdated-bytes");
        }
        registrationSql("CREATE TRIGGER fail_game_update BEFORE UPDATE ON games BEGIN SELECT RAISE(ABORT,'injected registration failure'); END");
        runGameTransfer();
        if (gameError.isEmpty() || !installedId.isEmpty() ||
            !QFileInfo::exists(newDevice.root() + "/Game/.novelty-transfer.json") || !discover(newDevice.root()).isEmpty())
            throw std::runtime_error("Failed LAN registration did not retain its retry marker and hide incomplete discovery.");
        if (offset != 0 || sentLocalMatch || !sentMismatch ||
            peakPending < LanConnection::blockSize || peakPending > LanConnection::highWater + 70 * 1024)
            throw std::runtime_error("LAN v2 failed corrupt checkpoint fallback, runtime selection or queue bound.");
        registrationSql("DROP TRIGGER fail_game_update");
        runGameTransfer();
        if (!gameError.isEmpty() || installedId.isEmpty() ||
            !QFileInfo(newDevice.game(installedId).executable).isFile() ||
            newDevice.game(installedId).folder != newDevice.root() + "/Game")
            throw std::runtime_error(("LAN game install failed: " + gameError).toStdString());
        const auto reproduced = newDevice.game(installedId);
        QFile different(reproduced.runner + "/different"), original(managed + "/different");
        if (!different.open(QIODevice::ReadOnly) || different.readAll() != "source" ||
            !original.open(QIODevice::ReadOnly) || original.readAll() != "target" ||
            !QFileInfo::exists(reproduced.runner + "/share/file139") ||
            QFileInfo::exists(reproduced.folder + '/' + environmentPartsName) ||
            QFileInfo::exists(reproduced.folder + '/' + environmentArchiveName))
            throw std::runtime_error("LAN v2 did not isolate the runtime or clean up its transfer files.");
        std::puts("PASS: binary saves and games, bounded TLS backlog, verified resume, runtime reuse and batched files");
        if (reproduced.arguments != QStringList{"--asset=" + reproduced.folder + "/assets", "--literal"} ||
            defaultServerGameKey(newDevice, installedId) != defaultServerGameKey(deck, deckGame.id))
            throw std::runtime_error("LAN registration lost rebound arguments or the explicit server game link");
        const auto privateServer = loadSaveServerConfig(newDevice);
        if (privateServer.url != QUrl("https://target.example") || privateServer.token != "target-private-token" ||
            privateServer.serverId != "55555555-5555-4555-b555-555555555555" || privateServer.enabled)
            throw std::runtime_error("Game transfer changed device-private server settings");
        if (reproduced.name != "Friendly display title" || reproduced.recipeId != "source-only-recipe" || reproduced.locale != "ja_JP.UTF-8" ||
            reproduced.environment.value("TZ") != "Asia/Tokyo" || !setupComplete(newDevice, reproduced) ||
            !QFileInfo::exists(reproduced.runner + "/proton") || reproduced.runner == sourceRunner ||
            canonicalPath(newDevice.prefix(installedId) + "/drive_c/NoveltyGames") != newDevice.root())
            throw std::runtime_error("LAN install did not reproduce the source environment.");
        if (!senderProtected || newDevice.games().size() != 1 || QFileInfo::exists(newDevice.root() + "/Game/.novelty-transfer.json") ||
            QFileInfo::exists(newDevice.root() + "/Game/obsolete-from-prior-attempt.bin") ||
            QFileInfo::exists(newDevice.game(installedId).folder + "/saves/slot1.sav"))
            throw std::runtime_error("Retry duplicated the game, kept stale files, or transferred saves with installation files.");
        QElapsedTimer unlockWait; unlockWait.start();
        while (deck.supervisorActive(deckGame.id) && unlockWait.elapsed() < 2000) {
            QCoreApplication::processEvents(); QThread::msleep(5);
        }
        QLockFile unlocked(deck.gamePath(deckGame.id, "launch.lock")); unlocked.setStaleLockTime(0);
        if (!unlocked.tryLock()) throw std::runtime_error("Successful/disconnected game transfer retained the source launch lock.");
        unlocked.unlock();
        rememberPeerEndpoint(newDevice, ensureDeviceIdentity(deck).fingerprint,
                             "127.0.0.1", trustedListener.serverPort());
        {
            // While the source game is busy, save lookup must report a clean busy error rather than dropping the connection.
            QLockFile busyLock(deck.gamePath(deckGame.id, "launch.lock")); busyLock.setStaleLockTime(0);
            if (!busyLock.tryLock()) throw std::runtime_error("Could not hold source lock for busy save test");
            const auto busySaves = refreshLinkedPeerSaves(newDevice, installedId);
            busyLock.unlock();
            if (busySaves.issues.isEmpty() || !busySaves.issues.first().contains("busy", Qt::CaseInsensitive))
                throw std::runtime_error(("Busy source did not return a clear error: " + busySaves.issues.join("; ")).toStdString());
        }
        const auto gameSaves = refreshLinkedPeerSaves(newDevice, installedId);
        if (!gameSaves.issues.isEmpty() || gameSaves.snapshotsImported != 3 ||
            importedSaveCandidates(newDevice, installedId).size() != 1)
            throw std::runtime_error("New LAN game did not reconcile its source save history.");
        restoreSaveSnapshot(newDevice, installedId, nextSnapshot.id);
        std::puts("PASS: trusted LAN game install and saved-progress reconciliation");
        {
            // Native (non-umu) Linux game transfer: preserves executable bits, rebases arguments/env, skips Proton bundle.
            const auto nativeFolder = deck.root() + "/NativeNovel";
            QDir().mkpath(nativeFolder + "/bin");
            QDir().mkpath(nativeFolder + "/saves");
            QFile launcher(nativeFolder + "/launch.sh");
            if (!launcher.open(QIODevice::WriteOnly) || launcher.write("#!/bin/sh\nexec \"$(dirname \"$0\")/bin/runner\"\n") <= 0)
                throw std::runtime_error("Cannot create native launcher fixture.");
            launcher.close();
            QFile::setPermissions(nativeFolder + "/launch.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
            QFile helper(nativeFolder + "/bin/runner");
            if (!helper.open(QIODevice::WriteOnly) || helper.write("#!/bin/sh\nexit 0\n") <= 0)
                throw std::runtime_error("Cannot create native helper fixture.");
            helper.close();
            QFile::setPermissions(nativeFolder + "/bin/runner", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
            QFile nativeSave(nativeFolder + "/saves/slot1.dat");
            if (!nativeSave.open(QIODevice::WriteOnly) || nativeSave.write("native-progress") <= 0)
                throw std::runtime_error("Cannot create native save fixture.");
            nativeSave.close();
            if (deck.import({inspect(nativeFolder, deck.root())}, {}) != 1)
                throw std::runtime_error("Cannot import native LAN fixture.");
            Game nativeDeckGame;
            for (const auto &g : deck.games()) if (g.folder == nativeFolder) nativeDeckGame = g;
            if (nativeDeckGame.id.isEmpty() || nativeDeckGame.backend != "native")
                throw std::runtime_error("Imported fixture did not use native backend.");
            nativeDeckGame.name = "Native Linux VN";
            nativeDeckGame.executable = nativeFolder + "/launch.sh";
            nativeDeckGame.workingDirectory = nativeFolder;
            nativeDeckGame.locale = "ja_JP.UTF-8";
            nativeDeckGame.arguments = {"--root=" + nativeFolder + "/bin", "--windowed"};
            nativeDeckGame.environment["TZ"] = "Asia/Tokyo";
            nativeDeckGame.environment["NOVELTY_APP_DATA"] = nativeFolder + "/bin";
            auto nativeSaveCfg = loadSaveConfig(deck, nativeDeckGame.id);
            nativeSaveCfg.mappings = {{"game", "saves"}};
            deck.save(nativeDeckGame, &nativeSaveCfg);
            const auto nativeSnap = createSaveSnapshot(deck, nativeDeckGame.id, "native-initial");
            QString nativeError, nativeInstalledId;
            QEventLoop nativeLoop; QTimer nativeTimer; nativeTimer.setSingleShot(true);
            QObject::connect(&nativeTimer, &QTimer::timeout, &nativeLoop, [&] { nativeError = "Native LAN transfer timed out."; nativeLoop.quit(); });
            LanConnection nativeClient(newDevice, false);
            nativeClient.onError = [&](const QString &reason) { nativeError = reason; nativeLoop.quit(); };
            nativeClient.onReady = [&](const QString &) {
                auto router = new LanSaveExchange(newDevice, nativeClient, &nativeClient);
                auto exchange = new LanGameExchange(newDevice, nativeClient, *router, &nativeClient);
                exchange->onError = [&](const QString &reason) { nativeError = reason; nativeLoop.quit(); };
                exchange->onCatalogue = [&, exchange](const QJsonArray &games) {
                    try {
                        QJsonObject targetItem;
                        for (const auto &item : games)
                            if (item.toObject()["profile_game_id"].toString() == nativeSaveCfg.profileGameId)
                                targetItem = item.toObject();
                        if (targetItem.isEmpty()) throw std::runtime_error("Native game missing from LAN catalogue.");
                        exchange->install(targetItem);
                    } catch (const std::exception &e) { nativeError = QString::fromUtf8(e.what()); nativeLoop.quit(); }
                };
                exchange->onInstalled = [&](const QString &id) { nativeInstalledId = id; nativeLoop.quit(); };
                try { exchange->catalogue(); }
                catch (const std::exception &e) { nativeError = QString::fromUtf8(e.what()); nativeLoop.quit(); }
            };
            nativeClient.connectTo("127.0.0.1", trustedListener.serverPort());
            nativeTimer.start(15000); nativeLoop.exec(); nativeTimer.stop(); nativeClient.close();
            if (!nativeError.isEmpty() || nativeInstalledId.isEmpty())
                throw std::runtime_error(("Native LAN transfer failed: " + nativeError).toStdString());
            const auto receivedNative = newDevice.game(nativeInstalledId);
            if (receivedNative.backend != "native" || receivedNative.name != "Native Linux VN" ||
                !nativeExecutable(receivedNative.executable) ||
                !QFileInfo(receivedNative.folder + "/bin/runner").isExecutable() ||
                receivedNative.arguments != QStringList{"--root=" + receivedNative.folder + "/bin", "--windowed"} ||
                receivedNative.environment.value("TZ") != "Asia/Tokyo" ||
                receivedNative.environment.value("NOVELTY_APP_DATA") != receivedNative.folder + "/bin" ||
                newDevice.status(receivedNative) != "Ready" ||
                QFileInfo::exists(receivedNative.folder + "/saves/slot1.dat"))
                throw std::runtime_error("Native LAN install lost permissions, rebased config, or included saves.");
            const auto cmd = launchCommand(newDevice, receivedNative, false);
            if (cmd.program != canonicalPath(receivedNative.executable))
                throw std::runtime_error("Received native game did not produce a valid launch command.");
            const auto nativeSaves = refreshLinkedPeerSaves(newDevice, nativeInstalledId);
            if (!nativeSaves.issues.isEmpty() || nativeSaves.snapshotsImported != 1 ||
                !adoptInitialPeerSave(newDevice, nativeInstalledId) ||
                !QFileInfo::exists(receivedNative.folder + "/saves/slot1.dat") ||
                appliedSaveSnapshotId(newDevice, nativeInstalledId) != nativeSnap.id)
                throw std::runtime_error("Received native game did not adopt initial peer saves.");
            std::puts("PASS: native (non-umu) LAN game install, permissions and initial save adoption");

            // Selected-peer relation detection: current, ahead, behind, and conflict (diverged).
            const auto deckFp = ensureDeviceIdentity(deck).fingerprint;
            if (!differingPeerSaves(newDevice, nativeInstalledId, 2000).isEmpty())
                throw std::runtime_error("Current saves should not prompt before play.");
            const auto checkCurrent = refreshLinkedPeerSaves(newDevice, nativeInstalledId, 5000, deckFp);
            if (!checkCurrent.issues.isEmpty() || checkCurrent.latestRelation != "current")
                throw std::runtime_error("Expected 'current' save relation when both devices match.");
            // Advance source (deck) -> newDevice sees 'ahead' with timestamp.
            {
                QFile s(nativeFolder + "/saves/slot1.dat");
                if (!s.open(QIODevice::WriteOnly) || s.write("deck-chapter-2") <= 0)
                    throw std::runtime_error("Cannot advance source save.");
            }
            const auto deckCh2 = createSaveSnapshot(deck, nativeDeckGame.id, "deck-ch2");
            if (!differingPeerSaves(newDevice, nativeInstalledId, 2000).contains(deckFp) ||
                appliedSaveSnapshotId(newDevice, nativeInstalledId) != nativeSnap.id ||
                !importedSaveCandidates(newDevice, nativeInstalledId).isEmpty())
                throw std::runtime_error("Head check must find newer progress without downloading it.");
            const auto checkAhead = refreshLinkedPeerSaves(newDevice, nativeInstalledId, 5000, deckFp);
            if (!checkAhead.issues.isEmpty() || checkAhead.latestRelation != "ahead" ||
                checkAhead.latestSnapshotId != deckCh2.id || checkAhead.latestSnapshotCreated.isEmpty())
                throw std::runtime_error("Expected 'ahead' save relation with timestamp when peer is newer.");
            // Advance newDevice on a different branch -> newDevice sees 'conflict' (diverged).
            {
                QFile s(receivedNative.folder + "/saves/slot1.dat");
                if (!s.open(QIODevice::WriteOnly) || s.write("new-device-alt-route") <= 0)
                    throw std::runtime_error("Cannot diverge receiver save.");
            }
            createSaveSnapshot(newDevice, nativeInstalledId, "local-alt-route");
            const auto checkDiverged = refreshLinkedPeerSaves(newDevice, nativeInstalledId, 5000, deckFp);
            if (!checkDiverged.issues.isEmpty() || checkDiverged.latestRelation != "conflict")
                throw std::runtime_error("Expected 'conflict' save relation when both devices diverged.");
            // Now replace newDevice with deckCh2, then advance newDevice further -> deck is 'behind'.
            replaceSavesFromPeer(newDevice, nativeInstalledId, deckCh2.id, appliedSaveSnapshotId(newDevice, nativeInstalledId));
            {
                QFile s(receivedNative.folder + "/saves/slot1.dat");
                if (!s.open(QIODevice::WriteOnly) || s.write("new-device-ch3") <= 0)
                    throw std::runtime_error("Cannot advance receiver past source.");
            }
            createSaveSnapshot(newDevice, nativeInstalledId, "receiver-ch3");
            const auto checkBehind = refreshLinkedPeerSaves(newDevice, nativeInstalledId, 5000, deckFp);
            if (!checkBehind.issues.isEmpty() || checkBehind.latestRelation != "behind")
                throw std::runtime_error("Expected 'behind' save relation when peer is older.");

            // Fail-fast before downloading any bytes if destination folder already exists.
            const auto collisionFolder = deck.root() + "/CollisionTitle";
            QDir().mkpath(collisionFolder);
            {
                QFile sh(collisionFolder + "/run.sh");
                if (!sh.open(QIODevice::WriteOnly) || sh.write("#!/bin/sh\nexit 0\n") <= 0)
                    throw std::runtime_error("Cannot create collision fixture.");
            }
            QFile::setPermissions(collisionFolder + "/run.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            if (deck.import({inspect(collisionFolder, deck.root())}, {}) != 1)
                throw std::runtime_error("Cannot import collision fixture.");
            Game collisionDeck;
            for (const auto &g : deck.games()) if (g.folder == collisionFolder) collisionDeck = g;
            const auto collisionProfileId = loadSaveConfig(deck, collisionDeck.id).profileGameId;
            QDir().mkpath(newDevice.root() + "/CollisionTitle");
            bool gotChunk = false; QString collisionError;
            QEventLoop collLoop; QTimer collTimer; collTimer.setSingleShot(true);
            QObject::connect(&collTimer, &QTimer::timeout, &collLoop, [&] { collisionError = "timeout"; collLoop.quit(); });
            LanConnection collClient(newDevice, false);
            collClient.onError = [&](const QString &r) { collisionError = r; collLoop.quit(); };
            collClient.onReady = [&](const QString &) {
                auto router = new LanSaveExchange(newDevice, collClient, &collClient);
                auto ex = new LanGameExchange(newDevice, collClient, *router, &collClient);
                ex->onProgress = [&](qint64 done, qint64) { if (done > 0) gotChunk = true; };
                ex->onError = [&](const QString &r) { collisionError = r; collLoop.quit(); };
                ex->onCatalogue = [&, ex](const QJsonArray &games) {
                    for (const auto &v : games)
                        if (v.toObject()["profile_game_id"].toString() == collisionProfileId) { ex->install(v.toObject()); return; }
                    collisionError = "missing"; collLoop.quit();
                };
                ex->catalogue();
            };
            collClient.connectTo("127.0.0.1", trustedListener.serverPort());
            collTimer.start(10000); collLoop.exec(); collTimer.stop(); collClient.close();
            if (gotChunk || !collisionError.contains("already exists in Games"))
                throw std::runtime_error(("Existing-folder collision did not fail fast: " + collisionError).toStdString());

            // One-sided revoke: pairing attempt must report clear pair-error to the revoked side.
            QDir().mkpath(temp.path() + "/OneSidedA"); QDir().mkpath(temp.path() + "/OneSidedB");
            Library sideA(temp.path() + "/OneSidedA"), sideB(temp.path() + "/OneSidedB");
            const auto fpA = ensureDeviceIdentity(sideA).fingerprint;
            ensureDeviceIdentity(sideB);
            approvePairedPeer(sideB, fpA, "SideA"); // B still trusts A, A does not trust B.
            LanListener oneSidedListener(sideB, true);
            if (!oneSidedListener.listen(QHostAddress::LocalHost, 0))
                throw std::runtime_error("Cannot listen for one-sided revoke test.");
            oneSidedListener.onConnection = [](LanConnection *c) { c->usePairingCode("SideB"); return true; };
            QEventLoop revokeLoop; QTimer revokeTimer; revokeTimer.setSingleShot(true);
            QObject::connect(&revokeTimer, &QTimer::timeout, &revokeLoop, &QEventLoop::quit);
            QString revokeError;
            LanConnection revokeClient(sideA, true); revokeClient.usePairingCode("SideA");
            revokeClient.onError = [&](const QString &r) { revokeError = r; revokeLoop.quit(); };
            revokeClient.connectTo("127.0.0.1", oneSidedListener.serverPort());
            revokeTimer.start(5000); revokeLoop.exec(); revokeTimer.stop();
            revokeClient.close(); oneSidedListener.close();
            if (!revokeError.contains("still trusts you"))
                throw std::runtime_error(("One-sided revoke did not explain why pairing failed: " + revokeError).toStdString());
            std::puts("PASS: save relation detection (ahead/behind/conflict), fail-fast folder collision, and one-sided revoke clarity");
        }
        // These callbacks capture local event loops, so destroy the listener's connections first.
        trustedClient.close(); trustedListener.close();
        const auto trustedConnections = trustedListener.children();
        for (auto child : trustedConnections)
            if (auto connection = dynamic_cast<LanConnection *>(child)) delete connection;
        const auto pairingConnections = listener.children();
        for (auto child : pairingConnections)
            if (auto connection = dynamic_cast<LanConnection *>(child)) delete connection;
        catalogueTests(temp.path() + "/catalogues");
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1;
    }
    return 0;
}
