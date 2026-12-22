#pragma once
#include <QtCore/qobject.h>
#include <QtCore/qstring.h>
#include <QtCore/qhash.h>
#include <QtCore/qbytearray.h>
#include <QtCore/qlist.h>
#include <QtCore/qjsonobject.h>
#include <QtCore/qcache.h>
#include <functional>

class QTcpServer;
class QTcpSocket;
class QNetworkAccessManager;
class QNetworkReply;
class QProcess;

namespace novelty {
// Loopback-only RFC 6455 WebSocket broadcaster + built-in Yomitan-ready texthooker HTML page.
class TextWebSocketServer : public QObject {
public:
    explicit TextWebSocketServer(QObject *parent = nullptr, QNetworkAccessManager *network = nullptr);
    ~TextWebSocketServer() override;

    bool start(quint16 port, QString *error = nullptr, const QString &title = {});
    void stop();
    bool isListening() const;
    quint16 port() const;
    int clientCount() const;
    void broadcast(const QString &text, const QJsonObject &readings = {});
    void setDeepLKey(const QByteArray &key);

    std::function<void(int)> onClientsChanged;
private:
    struct Peer {
        bool upgraded = false;
        bool reader = false;
        QByteArray buffer;
    };
    void handleReadyRead(QTcpSocket *socket);
    void handleHttp(QTcpSocket *socket, Peer &peer);
    void handleWebSocket(QTcpSocket *socket, Peer &peer);
    void sendFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload);
    void removeSocket(QTcpSocket *socket);
    void readerRequest(QTcpSocket *socket, const QJsonObject &request);
    using Completion = std::function<void(QJsonValue, QString)>;
    void furigana(const QJsonObject &record, Completion done);
    void translate(const QString &text, const QString &target, Completion done);
    void cancelAids();

    QNetworkAccessManager *network_;
    QNetworkReply *translation_ = nullptr;
    QProcess *tokenizer_ = nullptr;
    QByteArray deepLKey_;
    QCache<QString, QJsonValue> results_{200};

    QString title_, session_;
    QList<QByteArray> history_;
    qsizetype historyBytes_ = 0;
    qint64 sequence_ = 0;
    QTcpServer *server_;
    QHash<QTcpSocket *, Peer> peers_;
};
} // namespace novelty
