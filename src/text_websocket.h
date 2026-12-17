#pragma once
#include <QtCore/qobject.h>
#include <QtCore/qstring.h>
#include <QtCore/qhash.h>
#include <QtCore/qbytearray.h>
#include <functional>

class QTcpServer;
class QTcpSocket;

namespace novelty {
// Loopback-only RFC 6455 WebSocket broadcaster + built-in Yomitan-ready texthooker HTML page.
class TextWebSocketServer : public QObject {
public:
    explicit TextWebSocketServer(QObject *parent = nullptr);
    ~TextWebSocketServer() override;

    bool start(quint16 port, QString *error = nullptr);
    void stop();
    bool isListening() const;
    quint16 port() const;
    int clientCount() const;
    void broadcast(const QString &text);

    std::function<void(int)> onClientsChanged;
private:
    struct Peer {
        bool upgraded = false;
        QByteArray buffer;
    };
    void handleReadyRead(QTcpSocket *socket);
    void handleHttp(QTcpSocket *socket, Peer &peer);
    void handleWebSocket(QTcpSocket *socket, Peer &peer);
    void sendFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload);
    void removeSocket(QTcpSocket *socket);

    QTcpServer *server_;
    QHash<QTcpSocket *, Peer> peers_;
};
} // namespace novelty
