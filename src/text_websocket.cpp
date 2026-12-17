#include "text_websocket.h"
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

const QByteArray &texthookerHtml() {
    static const QByteArray html = R"HTML(<!doctype html>
<html lang="ja">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Novelty Texthooker</title>
<style>
  :root { --bg: #0a1423; --panel: #122237; --border: #263b55; --text: #e6edf7; --muted: #9eafc5; --accent: #315f87; --font-size: 24px; }
  * { box-sizing: border-box; }
  body { margin: 0; background: var(--bg); color: var(--text); font-family: "Noto Sans CJK JP", "Hiragino Sans", "Yu Gothic", system-ui, sans-serif; }
  header { position: sticky; top: 0; z-index: 10; display: flex; flex-wrap: wrap; align-items: center; gap: 8px; padding: 10px 16px; background: var(--panel); border-bottom: 1px solid var(--border); font-size: 13px; }
  .badge { padding: 3px 8px; border-radius: 999px; background: #21344d; color: var(--muted); font-weight: 600; }
  .badge.ok { background: #174534; color: #8ff0c3; }
  .stats { color: var(--muted); margin-right: auto; }
  button { background: #1b2c43; color: var(--text); border: 1px solid #354b69; border-radius: 6px; padding: 5px 10px; cursor: pointer; font-size: 13px; }
  button:hover { background: #29415f; }
  button.active { background: var(--accent); border-color: #4c80aa; }
  main { max-width: 960px; margin: 0 auto; padding: 18px 20px 45vh; }
  .line { position: relative; margin: 0 0 14px; padding: 12px 40px 12px 16px; background: var(--panel); border: 1px solid var(--border); border-radius: 8px; font-size: var(--font-size); line-height: 1.7; white-space: pre-wrap; word-break: break-word; }
  .line .del { position: absolute; top: 8px; right: 8px; opacity: 0; padding: 2px 7px; font-size: 12px; }
  .line:hover .del { opacity: 0.85; }
  .empty { color: var(--muted); text-align: center; margin-top: 20vh; font-size: 15px; }
</style>
</head>
<body>
<header>
  <span id="status" class="badge">Connecting…</span>
  <span id="stats" class="stats">0 lines · 0 chars</span>
  <button id="smaller" title="Smaller text">A−</button>
  <button id="larger" title="Larger text">A+</button>
  <button id="autoscroll" class="active">Auto-scroll</button>
  <button id="pause">Pause</button>
  <button id="clear">Clear</button>
</header>
<main id="log"><div class="empty" id="empty">Waiting for hooked game text… Hover Japanese words with Yomitan once text appears.</div></main>
<script>
(() => {
  const log = document.getElementById('log');
  const empty = document.getElementById('empty');
  const status = document.getElementById('status');
  const stats = document.getElementById('stats');
  const pauseBtn = document.getElementById('pause');
  const autoBtn = document.getElementById('autoscroll');
  let paused = false, autoscroll = true, lines = 0, chars = 0, ws = null;
  let fontSize = Number(localStorage.getItem('novelty_th_font')) || 24;
  const applyFont = () => {
    fontSize = Math.max(14, Math.min(48, fontSize));
    document.documentElement.style.setProperty('--font-size', fontSize + 'px');
    localStorage.setItem('novelty_th_font', String(fontSize));
  };
  const updateStats = () => { stats.textContent = `${lines} lines · ${chars} chars`; };
  const addLine = (text) => {
    if (paused || !text) return;
    if (empty.parentNode) empty.remove();
    const p = document.createElement('p');
    p.className = 'line';
    const body = document.createElement('span');
    body.textContent = text;
    const del = document.createElement('button');
    del.className = 'del';
    del.textContent = '×';
    del.title = 'Remove line';
    del.onclick = () => { lines--; chars -= text.length; p.remove(); updateStats(); };
    p.appendChild(body);
    p.appendChild(del);
    log.appendChild(p);
    lines++; chars += text.length;
    while (log.children.length > 500) {
      const first = log.firstElementChild;
      if (first && first !== empty) { chars -= (first.firstElementChild?.textContent.length || 0); lines--; first.remove(); }
      else break;
    }
    updateStats();
    if (autoscroll) window.scrollTo({ top: document.body.scrollHeight, behavior: 'smooth' });
  };
  document.getElementById('smaller').onclick = () => { fontSize -= 2; applyFont(); };
  document.getElementById('larger').onclick = () => { fontSize += 2; applyFont(); };
  autoBtn.onclick = () => { autoscroll = !autoscroll; autoBtn.classList.toggle('active', autoscroll); };
  pauseBtn.onclick = () => { paused = !paused; pauseBtn.classList.toggle('active', paused); pauseBtn.textContent = paused ? 'Resume' : 'Pause'; };
  document.getElementById('clear').onclick = () => { log.innerHTML = ''; log.appendChild(empty); lines = 0; chars = 0; updateStats(); };
  applyFont();
  const connect = () => {
    const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
    ws = new WebSocket(`${proto}//${location.host}/`);
    ws.onopen = () => { status.textContent = 'Connected'; status.className = 'badge ok'; };
    ws.onmessage = (e) => { if (typeof e.data === 'string') addLine(e.data); };
    ws.onclose = () => { status.textContent = 'Reconnecting…'; status.className = 'badge'; setTimeout(connect, 1500); };
    ws.onerror = () => { ws.close(); };
  };
  connect();
})();
</script>
</body>
</html>
)HTML";
    return html;
}
} // namespace

TextWebSocketServer::TextWebSocketServer(QObject *parent)
    : QObject(parent), server_(new QTcpServer(this)) {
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

bool TextWebSocketServer::start(quint16 port, QString *error) {
    stop();
    if (!server_->listen(QHostAddress::LocalHost, port)) {
        if (error) *error = server_->errorString();
        return false;
    }
    return true;
}

void TextWebSocketServer::stop() {
    if (server_->isListening()) server_->close();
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

void TextWebSocketServer::broadcast(const QString &text) {
    const auto payload = text.toUtf8();
    const auto sockets = peers_.keys();
    for (auto *socket : sockets) {
        const auto it = peers_.constFind(socket);
        if (it != peers_.cend() && it->upgraded) sendFrame(socket, 0x1, payload);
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
    QByteArray upgrade, wsKey;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const auto colon = lines[i].indexOf(':');
        if (colon <= 0) continue;
        const auto name = lines[i].left(colon).trimmed().toLower();
        const auto value = lines[i].mid(colon + 1).trimmed();
        if (name == "upgrade") upgrade = value.toLower();
        else if (name == "sec-websocket-key") wsKey = value;
    }
    if (upgrade == "websocket" && !wsKey.isEmpty() && wsKey.size() <= 64) {
        const QByteArray response =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + websocketAccept(wsKey) + "\r\n\r\n";
        socket->write(response);
        socket->flush();
        peer.upgraded = true;
        if (onClientsChanged) onClientsChanged(clientCount());
        if (!peer.buffer.isEmpty()) handleWebSocket(socket, peer);
        return;
    }
    if (path == "/" || path == "/index.html") {
        const auto &body = texthookerHtml();
        const QByteArray response =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/html; charset=utf-8\r\n"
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
