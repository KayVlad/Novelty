#include "lan_workers.h"
#include "lan_games.h"
#include "metadata.h"
#include <QtCore/qbuffer.h>
#include <QtCore/qdatetime.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qeventloop.h>
#include <QtCore/qfileinfo.h>
#include <QtGui/qimagereader.h>

namespace novelty {
PeerService::PeerService(const QString &root, QObject *parent) : QThread(parent), root_(root) {
    setObjectName("peerService");
    auto listening = listening_.get_future();
    start();
    port_ = listening.get();
}

PeerService::~PeerService() {
    quit();
    wait();
}

void PeerService::run() {
    bool started = false;
    try {
        Library library(root_);
        LanListener listener(library, false);
        listener.onConnection = [this, &library](LanConnection *connection) {
            ++connections_;
            connect(connection, &QObject::destroyed, [this] { --connections_; });
            connection->onReady = [&library, connection](const QString &) {
                auto router = new LanSaveExchange(library, *connection, connection);
                auto games = new LanGameExchange(library, *connection, *router, connection);
                games->coverStamp = [&library](const QString &id) {
                    const QFileInfo file(metadataCoverPath(library.dataRoot(), id));
                    return QString::number(file.lastModified().toMSecsSinceEpoch()) + ':' + QString::number(file.size());
                };
                games->previewData = [&library](const QString &id) {
                    const auto path = metadataCoverPath(library.dataRoot(), id);
                    QImageReader reader(path);
                    reader.setAutoTransform(true);
                    if (reader.size().isValid()) reader.setScaledSize(reader.size().scaled(240, 336, Qt::KeepAspectRatio));
                    const auto image = reader.read();
                    QByteArray bytes;
                    QBuffer buffer(&bytes);
                    buffer.open(QIODevice::WriteOnly);
                    if (!image.isNull()) image.scaled(240, 336, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&buffer, "JPEG", 65);
                    return QJsonObject{{"cover_absent", !QFileInfo::exists(path)},
                        {"cover", bytes.size() <= 30 * 1024 ? QString::fromLatin1(bytes.toBase64()) : QString()}};
                };
            };
            connection->onClosed = [connection] { connection->deleteLater(); };
            return true;
        };
        if (!listener.listen(QHostAddress::AnyIPv4, 38373) && !listener.listen(QHostAddress::AnyIPv4, 0)) {
            error = listener.errorString();
            listening_.set_value(0);
            return;
        }
        QTimer::singleShot(0, &listener, [&] {
            started = true;
            listening_.set_value(listener.serverPort());
        });
        exec();
    } catch (const std::exception &e) {
        if (!started) {
            error = QString::fromUtf8(e.what());
            listening_.set_value(0);
        }
    }
}

GameDownload::GameDownload(const QString &root, const TrustedPeer &peer, const QJsonObject &descriptor, QObject *parent)
    : QThread(parent), root_(root), peer_(peer), descriptor_(descriptor) {}

GameDownload::~GameDownload() {
    requestInterruption();
    wait();
}

void GameDownload::report(const QString &text, qint64 done, qint64 total, bool publishing) {
    QMetaObject::invokeMethod(this, [this, text, done, total, publishing] {
        if (progress) progress(text, done, total, publishing);
    }, Qt::QueuedConnection);
}

void GameDownload::run() {
    try {
        Library library(root_);
        QEventLoop loop;
        LanConnection connection(library, false);
        LanSaveExchange router(library, connection);
        LanGameExchange exchange(library, connection, router);
        bool publishing = false;
        const auto failed = [&](const QString &reason) {
            error = reason;
            loop.quit();
        };
        connection.onError = [&](const QString &reason) { if (!publishing) failed(reason); };
        connection.onReady = [&](const QString &fingerprint) {
            if (fingerprint != peer_.fingerprint) { failed("The device identity changed."); return; }
            exchange.install(descriptor_);
            report("Preparing files on " + peer_.name);
        };
        router.onError = exchange.onError = failed;
        exchange.onPhase = [&](const QString &phase) { report(phase); };
        exchange.onStatus = [&](const QString &phase) {
            publishing = true;
            report(phase, 0, 0, true);
        };
        QElapsedTimer clock;
        qint64 reused = 0, lastUpdate = -150;
        exchange.onReused = [&](qint64 bytes) { reused = bytes; clock.start(); };
        exchange.onProgress = [&](qint64 done, qint64 total) {
            const auto elapsed = clock.elapsed();
            if (elapsed - lastUpdate < 150 && done != total) return;
            lastUpdate = elapsed;
            constexpr double mib = 1024 * 1024;
            auto text = QString("Downloading · %1 / %2 MiB").arg(done / mib, 0, 'f', 1).arg(total / mib, 0, 'f', 1);
            if (elapsed >= 500) text += QString(" · %1 MiB/s").arg(done / mib * 1000 / elapsed, 0, 'f', 1);
            if (reused) text += QString(" · %1 MiB reused").arg(reused / mib, 0, 'f', 1);
            report(text, done, total);
        };
        exchange.onInstalled = [&](const QString &id) {
            installedId = id;
            loop.quit();
        };
        QTimer cancel;
        connect(&cancel, &QTimer::timeout, &loop, [&] {
            if (!publishing && isInterruptionRequested()) {
                connection.close();
                failed("Download cancelled. Verified progress is kept for retry.");
            }
        });
        cancel.start(50);
        if (isInterruptionRequested()) { error = "Download cancelled."; return; }
        connection.connectTo(peer_.address, peer_.port);
        if (error.isEmpty()) loop.exec();
        connection.close();
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
    }
}
}
