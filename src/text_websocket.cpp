#include "text_websocket.h"
#include "reader.h"
#include <QtCore/qjsondocument.h>
#include <QtCore/qjsonobject.h>
#include <QtCore/quuid.h>
#include <QtCore/qcryptographichash.h>
#include <QtCore/qtimer.h>
#include <QtNetwork/qhostaddress.h>
#include <QtNetwork/qtcpserver.h>
#include <QtNetwork/qtcpsocket.h>

namespace novelty {
namespace {
constexpr int maxPeers = 16;
constexpr int maxHeaderBytes = 16 * 1024;
constexpr int maxFrameBytes = 64 * 1024;

QByteArray websocketAccept(const QByteArray &key) {
    static const QByteArray guid("258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    return QCryptographicHash::hash(key + guid, QCryptographicHash::Sha1).toBase64();
}

// Only the built-in page requests replay. External text readers stay live-only.
constexpr int historyLines = 200;
constexpr int historyLimit = 512 * 1024;
constexpr int writeLimit = 1024 * 1024;

QByteArray message(const QJsonObject &obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}
} // namespace

TextWebSocketServer::TextWebSocketServer(QObject *parent, QNetworkAccessManager *network)
    : QObject(parent), network_(network), server_(new QTcpServer(this)) {
    connect(server_, &QTcpServer::newConnection, this, [this] {
        while (auto *socket = server_->nextPendingConnection()) {
            if (peers_.size() >= maxPeers) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            socket->setReadBufferSize(maxFrameBytes * 2);
            peers_.insert(socket, Peer{});
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { handleReadyRead(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] { removeSocket(socket); });
            QTimer::singleShot(3000, socket, [this, socket] {
                const auto it = peers_.constFind(socket);
                if (it != peers_.cend() && !it->upgraded) socket->abort();
            });
        }
    });
}

TextWebSocketServer::~TextWebSocketServer() {
    stop();
}

bool TextWebSocketServer::start(quint16 port, QString *error, const QString &title) {
    stop();
    if (!server_->listen(QHostAddress::LocalHost, port)) {
        if (error) *error = server_->errorString();
        return false;
    }
    title_ = title.left(200);
    session_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return true;
}

void TextWebSocketServer::stop() {
    cancelAids();
    if (server_->isListening()) server_->close();
    history_.clear();
    historyBytes_ = 0;
    sequence_ = 0;
    const auto sockets = peers_.keys();
    peers_.clear();
    for (auto *socket : sockets) {
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->disconnectFromHost();
        socket->deleteLater();
    }
    if (onClientsChanged) onClientsChanged(0);
}

bool TextWebSocketServer::isListening() const { return server_->isListening(); }
quint16 TextWebSocketServer::port() const { return server_->serverPort(); }

int TextWebSocketServer::clientCount() const {
    int count = 0;
    for (auto it = peers_.cbegin(); it != peers_.cend(); ++it)
        if (it->upgraded) ++count;
    return count;
}

void TextWebSocketServer::broadcast(const QString &text, const QJsonObject &readings) {
    if (!isListening() || text.isEmpty()) return;
    const auto payload = text.toUtf8();
    QJsonObject data{{"id", ++sequence_}, {"text", text}};
    if (!readings.isEmpty()) data["readings"] = readings;
    const auto record = message(data);
    history_.append(record);
    historyBytes_ += record.size();
    while (history_.size() > historyLines || historyBytes_ > historyLimit)
        historyBytes_ -= history_.takeFirst().size();
    const auto sockets = peers_.keys();
    for (auto *socket : sockets) {
        const auto it = peers_.constFind(socket);
        if (it == peers_.cend() || !it->upgraded) continue;
        // A stalled tab must never block the game or grow the launcher indefinitely.
        if (socket->bytesToWrite() > writeLimit) socket->abort();
        else sendFrame(socket, 0x1, it->reader ? record : payload);
    }
}

void TextWebSocketServer::sendFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload) {
    QByteArray frame;
    frame.reserve(payload.size() + 10);
    frame.append(static_cast<char>(0x80 | (opcode & 0x0F)));
    const quint64 len = static_cast<quint64>(payload.size());
    if (len < 126) {
        frame.append(static_cast<char>(len));
    } else if (len <= 0xFFFF) {
        frame.append(static_cast<char>(126));
        frame.append(static_cast<char>((len >> 8) & 0xFF));
        frame.append(static_cast<char>(len & 0xFF));
    } else {
        frame.append(static_cast<char>(127));
        for (int shift = 56; shift >= 0; shift -= 8)
            frame.append(static_cast<char>((len >> shift) & 0xFF));
    }
    frame.append(payload);
    socket->write(frame);
}

void TextWebSocketServer::handleReadyRead(QTcpSocket *socket) {
    auto it = peers_.find(socket);
    if (it == peers_.end()) return;
    it->buffer.append(socket->read(maxFrameBytes));
    if (!it->upgraded) handleHttp(socket, *it);
    else handleWebSocket(socket, *it);
}

void TextWebSocketServer::handleHttp(QTcpSocket *socket, Peer &peer) {
    const qsizetype end = peer.buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (peer.buffer.size() > maxHeaderBytes) socket->abort();
        return;
    }
    if (end > maxHeaderBytes) { socket->abort(); return; }
    const QByteArray head = peer.buffer.left(end);
    peer.buffer.remove(0, end + 4);
    const auto lines = head.split('\n');
    if (lines.isEmpty()) { socket->abort(); return; }
    const auto requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) { socket->abort(); return; }
    const QByteArray method = requestLine[0];
    const QByteArray path = requestLine[1].split('?').first();
    if (method != "GET") {
        socket->write("HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
        socket->disconnectFromHost();
        return;
    }
    QByteArray upgrade, wsKey, origin, host;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const auto colon = lines[i].indexOf(':');
        if (colon <= 0) continue;
        const auto name = lines[i].left(colon).trimmed().toLower();
        const auto value = lines[i].mid(colon + 1).trimmed();
        if (name == "host") host = value.toLower();
        else if (name == "origin") origin = value.toLower();
        else if (name == "upgrade") upgrade = value.toLower();
        else if (name == "sec-websocket-key") wsKey = value;
    }
    if (upgrade == "websocket" && !wsKey.isEmpty() && wsKey.size() <= 64) {
        if (path == "/reader") {
            const auto suffix = ":" + QByteArray::number(port());
            if ((host != "127.0.0.1" + suffix && host != "localhost" + suffix) ||
                origin != "http://" + host) {
                socket->write("HTTP/1.1 403 Forbidden\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
                socket->disconnectFromHost();
                return;
            }
            peer.reader = true;
        }
        const QByteArray response =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + websocketAccept(wsKey) + "\r\n\r\n";
        socket->write(response);
        socket->flush();
        peer.upgraded = true;
        if (peer.reader) {
            sendFrame(socket, 1, message({{"session", session_}, {"title", title_}, {"deepL", !deepLKey_.isEmpty()},
                                          {"first", sequence_ - history_.size() + 1}}));
            for (const auto &record : history_) sendFrame(socket, 1, record);
        }
        if (!peer.buffer.isEmpty()) handleWebSocket(socket, peer);
        if (onClientsChanged) onClientsChanged(clientCount());
        return;
    }
    if (path == "/" || path == "/index.html") {
        static const auto body = QByteArray::fromRawData(readerHtml, sizeof(readerHtml) - 1);
        const QByteArray response =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/html; charset=utf-8\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "X-Frame-Options: DENY\r\n"
            "Referrer-Policy: no-referrer\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n"
            "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
        socket->write(response);
        socket->disconnectFromHost();
        return;
    }
    socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    socket->disconnectFromHost();
}

void TextWebSocketServer::handleWebSocket(QTcpSocket *socket, Peer &peer) {
    while (peer.buffer.size() >= 2) {
        const quint8 b0 = static_cast<quint8>(peer.buffer[0]);
        const quint8 b1 = static_cast<quint8>(peer.buffer[1]);
        const quint8 opcode = b0 & 0x0F;
        const bool masked = (b1 & 0x80) != 0;
        quint64 len = b1 & 0x7F;
        qsizetype pos = 2;
        if (len == 126) {
            if (peer.buffer.size() < pos + 2) return;
            len = (static_cast<quint64>(static_cast<quint8>(peer.buffer[pos])) << 8) |
                  static_cast<quint8>(peer.buffer[pos + 1]);
            pos += 2;
        } else if (len == 127) {
            if (peer.buffer.size() < pos + 8) return;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | static_cast<quint8>(peer.buffer[pos + i]);
            pos += 8;
        }
        if (!masked || len > static_cast<quint64>(maxFrameBytes)) {
            socket->abort();
            return;
        }
        const qsizetype frameSize = pos + 4 + static_cast<qsizetype>(len);
        if (peer.buffer.size() < frameSize) return;
        const QByteArray mask = peer.buffer.mid(pos, 4);
        QByteArray payload = peer.buffer.mid(pos + 4, static_cast<qsizetype>(len));
        for (qsizetype i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(payload[i] ^ mask[i & 3]);
        peer.buffer.remove(0, frameSize);
        if (opcode == 0x8) {
            sendFrame(socket, 0x8, payload.left(2));
            socket->disconnectFromHost();
            return;
        }
        if (opcode == 0x9) {
            sendFrame(socket, 0xA, payload.left(125));
        }
        if (peer.reader && b0 == 0x81 && len <= 512) {
            readerRequest(socket, QJsonDocument::fromJson(payload).object());
        }
    }
}

void TextWebSocketServer::removeSocket(QTcpSocket *socket) {
    const auto it = peers_.find(socket);
    const bool wasUpgraded = it != peers_.end() && it->upgraded;
    if (it != peers_.end()) peers_.erase(it);
    socket->deleteLater();
    if (wasUpgraded && onClientsChanged) onClientsChanged(clientCount());
}
} // namespace novelty
