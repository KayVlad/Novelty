#pragma once
#include "devices.h"
#include <QtCore/qthread.h>
#include <future>

namespace novelty {

// Each event loop owns its sockets, SQLite connection and exchange callbacks.
class PeerService final : public QThread {
public:
    PeerService(const QString &root, QObject *parent);
    ~PeerService() override;
    quint16 serverPort() const { return port_; }
    bool busy() const { return connections_.load() != 0; }
    QString error;
private:
    void run() override;
    QString root_;
    std::atomic<int> connections_{0};
    std::promise<quint16> listening_;
    quint16 port_ = 0;
};

class GameDownload final : public QThread {
public:
    GameDownload(const QString &root, const TrustedPeer &, const QJsonObject &, QObject *parent);
    ~GameDownload() override;
    // Called on the GUI thread. Result fields are consumed after finished().
    std::function<void(const QString &, qint64, qint64, bool)> progress;
    QString installedId, error;
private:
    void run() override;
    void report(const QString &, qint64 done = 0, qint64 total = 0, bool publishing = false);
    QString root_;
    TrustedPeer peer_;
    QJsonObject descriptor_;
};
}
