#include "hook_inspector.h"
#include "hook_session.h"
#include "app_settings.h"
#include "text_events.h"
#include "text_pipeline.h"
#include "text_websocket.h"
#include <QtCore/qdatetime.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qtimer.h>
#include <QtCore/qurl.h>
#include <QtCore/quuid.h>
#include <QtGui/qclipboard.h>
#include <QtGui/qdesktopservices.h>
#include <QtGui/qfont.h>
#include <QtGui/qguiapplication.h>
#include <QtGui/qtextcursor.h>
#include <QtNetwork/qtcpserver.h>
#include <QtNetwork/qtcpsocket.h>
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qframe.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qplaintextedit.h>
#include <QtWidgets/qpushbutton.h>
#include <sys/stat.h>
#include <stdexcept>

namespace novelty {
namespace {
constexpr int maxHistoryLines = 200;
QString nonce() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool isSentenceBoundary(const QString &pending, const QString &incoming) {
    if (pending.isEmpty() || incoming.isEmpty()) return false;
    const QChar last = pending.back();
    const QChar first = incoming.front();
    const bool endsSentence = last == QChar(0x3002) || last == QChar(0x300D) || last == QChar(0x300F) ||
                              last == QChar(0xFF01) || last == QChar(0xFF1F) || last == '!' || last == '?';
    const bool startsDialogue = first == QChar(0x300C) || first == QChar(0x300E) || first == QChar(0xFF08) ||
                                first == QChar(0x3010);
    return endsSentence && startsDialogue;
}
} // namespace

HookInspector::HookInspector(const QString &root, const QString &game, const QString &title, QWidget *parent)
    : QDialog(parent), id_(nonce()), dir_(hookDirectory(id_)), token_(nonce()), reply_(nonce()),
      root_(root), gameId_(game), server_(new QTcpServer(this)),
      wsServer_(std::make_unique<TextWebSocketServer>(this)), flushTimer_(new QTimer(this)) {
    setObjectName("hookInspector");
    setWindowTitle("Game text — " + title);
    resize(900, 580);
    setMinimumSize(660, 420);
    setAttribute(Qt::WA_DeleteOnClose);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(10);

    auto *headerBar = new QFrame(this);
    headerBar->setProperty("sectionCard", true);
    auto *header = new QHBoxLayout(headerBar);
    header->setContentsMargins(12, 9, 12, 9);
    header->setSpacing(8);
    status_ = new QLabel("Waiting for the game…", headerBar);
    status_->setObjectName("hookStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    header->addWidget(status_, 1);

    wsStatus_ = new QLabel(headerBar);
    wsStatus_->setObjectName("hookWsStatus");
    wsStatus_->setTextFormat(Qt::PlainText);
    wsStatus_->setStyleSheet("background: #142840; border: 1px solid #294669; color: #b7d0ea; border-radius: 10px; padding: 3px 10px; font-size: 12px; font-weight: 600;");
    header->addWidget(wsStatus_);

    openBrowserBtn_ = new QPushButton("Open texthooker", headerBar);
    openBrowserBtn_->setObjectName("hookOpenBrowser");
    openBrowserBtn_->setProperty("primary", true);
    openBrowserBtn_->setToolTip("Open the built-in Yomitan-ready texthooker page in your browser.");
    header->addWidget(openBrowserBtn_);

    copyWsBtn_ = new QPushButton("Copy WS URL", headerBar);
    copyWsBtn_->setObjectName("hookCopyWsUrl");
    copyWsBtn_->setToolTip("Copy the local WebSocket URL for texthooker-ui, exSTATic, or other readers.");
    header->addWidget(copyWsBtn_);
    layout->addWidget(headerBar);

    auto *controlsBar = new QFrame(this);
    controlsBar->setProperty("sectionCard", true);
    auto *controls = new QHBoxLayout(controlsBar);
    controls->setContentsMargins(12, 8, 12, 8);
    controls->setSpacing(10);
    autoCopyBox_ = new QCheckBox("Auto-copy", controlsBar);
    autoCopyBox_->setObjectName("hookAutoCopy");
    autoCopyBox_->setToolTip("Automatically copy each finalized line from the selected stream to the clipboard.");
    wsBox_ = new QCheckBox("WebSocket", controlsBar);
    wsBox_->setObjectName("hookWsToggle");
    wsBox_->setToolTip("Broadcast finalized lines on the local WebSocket server.");
    pauseBox_ = new QCheckBox("Pause", controlsBar);
    pauseBox_->setObjectName("hookPause");
    pauseBox_->setToolTip("Temporarily stop sending hooked text to history, clipboard, and WebSocket.");
    dedupeBox_ = new QCheckBox("Dedupe", controlsBar);
    dedupeBox_->setObjectName("hookDedupe");
    dedupeBox_->setToolTip("Ignore consecutive identical lines.");
    cleanRepeatsBox_ = new QCheckBox("Clean repeats", controlsBar);
    cleanRepeatsBox_->setObjectName("hookCleanRepeats");
    cleanRepeatsBox_->setToolTip("Remove repeated characters (e.g. ここんんににちちはは) and duplicated phrases.");
    onTopBox_ = new QCheckBox("On top", controlsBar);
    onTopBox_->setObjectName("hookOnTop");
    onTopBox_->setToolTip("Keep this inspector above other windows.");

    auto *flushLabel = new QLabel("Flush:", controlsBar);
    flushLabel->setProperty("muted", true);
    flushBox_ = new QComboBox(controlsBar);
    flushBox_->setObjectName("hookFlushMs");
    for (int ms : {0, 50, 100, 150, 200, 300, 500, 1000})
        flushBox_->addItem(ms == 0 ? "0 ms (instant)" : QString::number(ms) + " ms", ms);
    flushBox_->setToolTip("Wait briefly to combine character-by-character or chunked hooks before emitting a line. Choose 0 ms for immediate output.");

    auto *fontDown = new QPushButton("A−", controlsBar);
    fontDown->setObjectName("hookFontSmaller");
    fontDown->setFixedWidth(36);
    auto *fontUp = new QPushButton("A+", controlsBar);
    fontUp->setObjectName("hookFontLarger");
    fontUp->setFixedWidth(36);

    controls->addWidget(autoCopyBox_);
    controls->addWidget(wsBox_);
    controls->addWidget(pauseBox_);
    controls->addWidget(dedupeBox_);
    controls->addWidget(cleanRepeatsBox_);
    controls->addWidget(flushLabel);
    controls->addWidget(flushBox_);
    controls->addStretch();
    controls->addWidget(onTopBox_);
    controls->addWidget(fontDown);
    controls->addWidget(fontUp);
    layout->addWidget(controlsBar);

    auto *columns = new QHBoxLayout;
    columns->setSpacing(12);

    auto *left = new QFrame(this);
    left->setProperty("sectionCard", true);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(12, 10, 12, 12);
    leftLayout->setSpacing(8);
    auto *streamHeader = new QHBoxLayout;
    auto *streamsHeading = new QLabel("TEXT STREAMS", left);
    streamsHeading->setProperty("sectionHeading", true);
    streamHeader->addWidget(streamsHeading);
    streamHeader->addStretch();
    hideEmptyBox_ = new QCheckBox("Hide empty", left);
    hideEmptyBox_->setObjectName("hookHideEmpty");
    streamHeader->addWidget(hideEmptyBox_);
    leftLayout->addLayout(streamHeader);

    streams_ = new QListWidget(left);
    streams_->setObjectName("hookStreams");
    streams_->setAccessibleName("Text streams");
    streams_->setWordWrap(false);
    leftLayout->addWidget(streams_, 1);

    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(10);

    auto *latestCard = new QFrame(right);
    latestCard->setProperty("sectionCard", true);
    auto *latestCardLayout = new QVBoxLayout(latestCard);
    latestCardLayout->setContentsMargins(12, 10, 12, 12);
    latestCardLayout->setSpacing(8);
    auto *latestHeader = new QHBoxLayout;
    auto *latestHeading = new QLabel("SELECTED STREAM", latestCard);
    latestHeading->setProperty("sectionHeading", true);
    latestHeader->addWidget(latestHeading);
    latestHeader->addStretch();
    auto *copyLatest = new QPushButton("Copy", latestCard);
    copyLatest->setObjectName("hookCopyLatest");
    latestHeader->addWidget(copyLatest);
    latestCardLayout->addLayout(latestHeader);

    latest_ = new QPlainTextEdit(latestCard);
    latest_->setReadOnly(true);
    latest_->setObjectName("hookLatest");
    latest_->setPlaceholderText("Select a text stream.");
    latest_->setMaximumHeight(130);
    latestCardLayout->addWidget(latest_);
    rightLayout->addWidget(latestCard);

    auto *historyCard = new QFrame(right);
    historyCard->setProperty("sectionCard", true);
    auto *historyCardLayout = new QVBoxLayout(historyCard);
    historyCardLayout->setContentsMargins(12, 10, 12, 12);
    historyCardLayout->setSpacing(8);
    auto *historyHeader = new QHBoxLayout;
    auto *historyHeading = new QLabel("RECENT TEXT", historyCard);
    historyHeading->setProperty("sectionHeading", true);
    historyHeader->addWidget(historyHeading);
    historyHeader->addStretch();
    auto *clearHistory = new QPushButton("Clear", historyCard);
    clearHistory->setObjectName("hookClearHistory");
    historyHeader->addWidget(clearHistory);
    historyCardLayout->addLayout(historyHeader);

    history_ = new QPlainTextEdit(historyCard);
    history_->setReadOnly(true);
    history_->setObjectName("hookHistory");
    historyCardLayout->addWidget(history_, 1);
    rightLayout->addWidget(historyCard, 1);

    columns->addWidget(left, 1);
    columns->addWidget(right, 2);
    layout->addLayout(columns, 1);

    wsServer_->onClientsChanged = [this](int) { updateWebSocketLabel(); };

    loadPreferences();
    applyFontSize();
    syncWebSocket();

    const auto persistSetting = [](const QString &key, const QJsonValue &value) {
        try { setAppSetting(key, value); } catch (...) {}
    };
    connect(autoCopyBox_, &QCheckBox::toggled, this, [this, persistSetting](bool checked) {
        if (!loadingPrefs_) persistSetting("hookAutoCopy", checked);
    });
    connect(wsBox_, &QCheckBox::toggled, this, [this, persistSetting](bool checked) {
        if (!loadingPrefs_) persistSetting("hookWebSocketEnabled", checked);
        syncWebSocket();
    });
    connect(dedupeBox_, &QCheckBox::toggled, this, [this, persistSetting](bool checked) {
        if (!loadingPrefs_) persistSetting("hookDedupe", checked);
    });
    connect(cleanRepeatsBox_, &QCheckBox::toggled, this, [this, persistSetting](bool checked) {
        if (!loadingPrefs_) persistSetting("hookCleanRepeats", checked);
    });
    connect(flushBox_, &QComboBox::currentIndexChanged, this, [this, persistSetting](int) {
        const int ms = flushDelayMs();
        if (!loadingPrefs_) persistSetting("hookFlushMs", ms);
        if (ms == 0) flushAllPending();
    });
    connect(onTopBox_, &QCheckBox::toggled, this, [this, persistSetting](bool checked) {
        if (!loadingPrefs_) persistSetting("hookAlwaysOnTop", checked);
        applyAlwaysOnTop();
    });
    connect(fontDown, &QPushButton::clicked, this, [this, persistSetting] {
        fontSize_ = std::max(10, fontSize_ - 1);
        applyFontSize();
        persistSetting("hookFontSize", fontSize_);
    });
    connect(fontUp, &QPushButton::clicked, this, [this, persistSetting] {
        fontSize_ = std::min(36, fontSize_ + 1);
        applyFontSize();
        persistSetting("hookFontSize", fontSize_);
    });
    connect(hideEmptyBox_, &QCheckBox::toggled, this, [this] { applyStreamFilter(); });
    connect(copyLatest, &QPushButton::clicked, this, [this] {
        if (!latest_->toPlainText().isEmpty())
            if (auto *cb = QGuiApplication::clipboard()) cb->setText(latest_->toPlainText());
    });
    connect(clearHistory, &QPushButton::clicked, this, [this] {
        const auto *item = streams_->currentItem();
        if (!item) return;
        const auto key = item->data(Qt::UserRole).toString();
        auto it = text_.find(key);
        if (it != text_.end()) {
            it->lines.clear();
            it->pending.clear();
            it->lastEmitted.clear();
            pendingSince_.remove(key);
            updateStreamItem(key);
        }
        render();
    });
    connect(openBrowserBtn_, &QPushButton::clicked, this, [this] {
        if (wsServer_->isListening())
            QDesktopServices::openUrl(QUrl(QString("http://127.0.0.1:%1/").arg(wsServer_->port())));
    });
    connect(copyWsBtn_, &QPushButton::clicked, this, [this] {
        const int activePort = wsServer_->isListening() ? int(wsServer_->port()) : wsPort_;
        if (auto *cb = QGuiApplication::clipboard())
            cb->setText(QString("ws://127.0.0.1:%1").arg(activePort));
    });
    connect(streams_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && !autoSelected_) {
            const auto *item = streams_->item(row);
            if (item) {
                const auto name = item->data(Qt::UserRole + 1).toString();
                if (!name.isEmpty()) savePreferredStream(name);
            }
        }
        render();
    });

    flushTimer_->setInterval(30);
    connect(flushTimer_, &QTimer::timeout, this, [this] {
        if (pendingSince_.isEmpty()) { flushTimer_->stop(); return; }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const int delay = flushDelayMs();
        QStringList ready;
        for (auto it = pendingSince_.cbegin(); it != pendingSince_.cend(); ++it)
            if (now - it.value() >= delay) ready.append(it.key());
        for (const auto &key : ready) flushStream(key);
        if (pendingSince_.isEmpty()) flushTimer_->stop();
    });

    connect(server_, &QTcpServer::newConnection, this, [this] {
        while (auto *socket = server_->nextPendingConnection()) {
            if (client_ || terminal_ || server_->findChildren<QTcpSocket *>().size() > 8) {
                socket->abort(); socket->deleteLater(); continue;
            }
            socket->setReadBufferSize(65536);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { receive(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                if (client_ == socket) { client_ = nullptr; if (!terminal_) stop("Text helper disconnected."); }
                socket->deleteLater();
            });
            QTimer::singleShot(1500, socket, [this, socket] { if (socket != client_) socket->abort(); });
        }
    });
    if (!server_->listen(QHostAddress::LocalHost))
        throw std::runtime_error("Cannot open the local text inspector connection.");
    if (!QDir().mkpath(QFileInfo(dir_).absolutePath()) ||
        canonicalPath(QFileInfo(dir_).absolutePath()) != QFileInfo(dir_).absolutePath() ||
        ::mkdir(QFile::encodeName(dir_), 0700) != 0)
        throw std::runtime_error("Cannot create a private text inspector session.");
    try {
        writeJson(dir_ + "/request.json",
                  {{"root", root}, {"game", game}, {"port", server_->serverPort()}, {"token", token_}, {"reply", reply_}});
    } catch (...) { QDir(dir_).removeRecursively(); throw; }

    auto *poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, [this] {
        if (!terminal_ && QFileInfo::exists(dir_ + "/status.json")) {
            try { stop(readJson(dir_ + "/status.json")["error"].toString().left(512)); }
            catch (...) { stop("Text session status could not be read."); }
        }
    });
    poll->start(250);
    if (onTopBox_->isChecked()) applyAlwaysOnTop();
}

HookInspector::~HookInspector() {
    flushTimer_->stop();
    wsServer_->stop();
    // Disarm socket callbacks before QObject destroys children.
    for (auto *socket : server_->findChildren<QTcpSocket *>()) QObject::disconnect(socket, nullptr, this, nullptr);
    QDir(dir_).removeRecursively();
}

quint16 HookInspector::webSocketPort() const {
    return wsServer_->isListening() ? wsServer_->port() : 0;
}

int HookInspector::flushDelayMs() const {
    return flushBox_->currentData().toInt();
}

void HookInspector::loadPreferences() {
    loadingPrefs_ = true;
    QJsonObject settings;
    try { settings = loadAppSettings(); } catch (...) { settings = defaultAppSettings(); }
    wsPort_ = settings["hookWebSocketPort"].toInt(6677);
    fontSize_ = settings["hookFontSize"].toInt(15);
    wsBox_->setChecked(settings["hookWebSocketEnabled"].toBool(true));
    autoCopyBox_->setChecked(settings["hookAutoCopy"].toBool(false));
    const int savedFlush = std::clamp(settings["hookFlushMs"].toInt(150), 0, 1500);
    int flushIdx = flushBox_->findData(savedFlush);
    if (flushIdx < 0) {
        flushBox_->addItem(QString::number(savedFlush) + " ms", savedFlush);
        flushIdx = flushBox_->count() - 1;
    }
    flushBox_->setCurrentIndex(flushIdx);
    dedupeBox_->setChecked(settings["hookDedupe"].toBool(true));
    cleanRepeatsBox_->setChecked(settings["hookCleanRepeats"].toBool(false));
    onTopBox_->setChecked(settings["hookAlwaysOnTop"].toBool(false));
    loadingPrefs_ = false;
    if (!root_.isEmpty() && !gameId_.isEmpty()) {
        try {
            const auto prefs = readJson(root_ + "/.novelty/installations/" + gameId_ + "/hook-prefs.json");
            if (prefs["schema"].toInt() == 1)
                preferredStreamName_ = prefs["preferred_stream_name"].toString().left(256);
        } catch (...) {}
    }
}

void HookInspector::savePreferredStream(const QString &name) {
    preferredStreamName_ = name;
    if (root_.isEmpty() || gameId_.isEmpty()) return;
    const auto installDir = root_ + "/.novelty/installations/" + gameId_;
    if (!QFileInfo(installDir).isDir()) return;
    try {
        writeJson(installDir + "/hook-prefs.json", {{"schema", 1}, {"preferred_stream_name", name}});
    } catch (...) {}
}

void HookInspector::applyFontSize() {
    QFont f = latest_->font();
    f.setPointSize(fontSize_);
    latest_->setFont(f);
    history_->setFont(f);
}

void HookInspector::applyAlwaysOnTop() {
    const bool wasVisible = isVisible();
    setWindowFlag(Qt::WindowStaysOnTopHint, onTopBox_->isChecked());
    if (wasVisible) show();
}

void HookInspector::syncWebSocket() {
    wsError_.clear();
    if (!wsBox_->isChecked()) {
        wsServer_->stop();
    } else if (!wsServer_->isListening() || wsServer_->port() != wsPort_) {
        if (!wsServer_->start(static_cast<quint16>(wsPort_), &wsError_)) {
            if (wsError_.isEmpty()) wsError_ = "Port unavailable";
        }
    }
    updateWebSocketLabel();
}

void HookInspector::updateWebSocketLabel() {
    const bool listening = wsServer_->isListening();
    openBrowserBtn_->setEnabled(listening);
    copyWsBtn_->setEnabled(listening);
    if (!wsBox_->isChecked()) {
        wsStatus_->setText("WS off");
        wsStatus_->setToolTip("WebSocket server is disabled.");
    } else if (listening) {
        const int clients = wsServer_->clientCount();
        wsStatus_->setText(QString("WS :%1 · %2 %3")
                               .arg(wsServer_->port())
                               .arg(clients)
                               .arg(clients == 1 ? "client" : "clients"));
        wsStatus_->setToolTip(QString("Listening on ws://127.0.0.1:%1 and http://127.0.0.1:%1/").arg(wsServer_->port()));
    } else {
        wsStatus_->setText(QString("WS :%1 busy").arg(wsPort_));
        wsStatus_->setToolTip("Could not bind WebSocket port: " + wsError_);
    }
}

void HookInspector::stop(const QString &message) {
    flushAllPending();
    terminal_ = true;
    status_->setText(message);
    server_->close();
    if (client_) client_->disconnectFromHost();
}

void HookInspector::finish() {
    if (!terminal_) {
        if (QFileInfo::exists(dir_ + "/status.json")) {
            try { stop(readJson(dir_ + "/status.json")["error"].toString()); return; } catch (...) {}
        }
        stop(pid_ ? "Game closed." : "Game closed before a text stream attached.");
    }
}

void HookInspector::receive(QTcpSocket *socket) {
    // Limit work per event-loop turn even for a noisy game.
    for (int i = 0; i < 64 && !terminal_; ++i) {
        if (!socket->canReadLine()) {
            if (socket->bytesAvailable() > 32768) socket->abort();
            return;
        }
        auto line = socket->readLine(32770);
        if (!line.endsWith('\n') || line.size() > 32768) { socket->abort(); return; }
        if (!client_) {
            const auto hello = QJsonDocument::fromJson(line).object();
            if (hello["event"] != "hello" || hello["token"] != token_) { socket->abort(); return; }
            client_ = socket;
            server_->close();
            socket->write(reply_.toLatin1() + '\n');
            socket->flush();
            status_->setText("Identifying the game…");
        } else if (client_ != socket) {
            socket->abort(); return;
        } else if (!eventLine(line)) {
            stop("Invalid event from the text helper."); return;
        }
    }
    if (!terminal_ && socket->canReadLine()) QTimer::singleShot(0, socket, [this, socket] { receive(socket); });
}

void HookInspector::flushAllPending() {
    const auto keys = pendingSince_.keys();
    for (const auto &key : keys) flushStream(key);
    pendingSince_.clear();
    flushTimer_->stop();
}

void HookInspector::flushStream(const QString &key) {
    pendingSince_.remove(key);
    auto it = text_.find(key);
    if (it == text_.end() || it->pending.isEmpty()) return;
    const QString buffered = std::exchange(it->pending, QString{});
    commitLine(key, buffered);
}

void HookInspector::commitLine(const QString &key, const QString &rawLine) {
    auto it = text_.find(key);
    if (it == text_.end()) return;
    const QString cleaned = cleanHookText(rawLine, cleanRepeatsBox_->isChecked());
    if (cleaned.isEmpty()) return;
    if (dedupeBox_->isChecked() && cleaned == it->lastEmitted) return;
    it->lastEmitted = cleaned;
    it->lines.append(cleaned);
    if (it->lines.size() > maxHistoryLines) it->lines.removeFirst();
    updateStreamItem(key);
    if (streams_->currentItem() && streams_->currentItem()->data(Qt::UserRole).toString() == key) {
        render();
        dispatchOutput(cleaned);
    }
}

void HookInspector::dispatchOutput(const QString &line) {
    if (pauseBox_->isChecked() || line.isEmpty()) return;
    if (autoCopyBox_->isChecked()) {
        if (auto *cb = QGuiApplication::clipboard()) cb->setText(line);
    }
    if (wsBox_->isChecked() && wsServer_->isListening()) wsServer_->broadcast(line);
}

void HookInspector::updateStreamItem(const QString &key) {
    const auto it = text_.constFind(key);
    if (it == text_.cend()) return;
    for (int i = 0; i < streams_->count(); ++i) {
        auto *item = streams_->item(i);
        if (item->data(Qt::UserRole).toString() != key) continue;
        const QString title = it->name.isEmpty() ? key : it->name;
        const bool hasText = !it->lines.isEmpty();
        item->setText(hasText ? title + '\n' + hookStreamPreview(it->lines.last()) : title);
        QFont f = item->font();
        f.setBold(hasText);
        item->setFont(f);
        item->setHidden(hideEmptyBox_->isChecked() && !hasText && streams_->currentRow() != i);
        break;
    }
}

void HookInspector::applyStreamFilter() {
    const bool hideEmpty = hideEmptyBox_->isChecked();
    for (int i = 0; i < streams_->count(); ++i) {
        auto *item = streams_->item(i);
        const auto key = item->data(Qt::UserRole).toString();
        const bool hasText = !text_.value(key).lines.isEmpty();
        item->setHidden(hideEmpty && !hasText && streams_->currentRow() != i);
    }
}

bool HookInspector::eventLine(const QByteArray &line) {
    auto event = decodeTextEvent(line, pid_);
    if (!event) return false;
    using Kind = TextEventKind;
    const auto &key = event->stream;
    switch (event->kind) {
    case Kind::Ready:
        if (!pid_) status_->setText("Text helper ready. Waiting for the game…");
        return true;
    case Kind::Target: status_->setText("Attaching to the game…"); return true;
    case Kind::Attached: status_->setText("Attached · select a text stream"); return true;
    case Kind::Detached: status_->setText("Game detached."); return true;
    case Kind::Failed: stop(event->value); return true;
    case Kind::Stopped: stop("Text session stopped."); return true;
    case Kind::Ignore: return true;
    case Kind::StreamRemoved: {
        // Dispatch the last buffered line while the selected stream still exists.
        flushStream(key);
        for (int i = 0; i < streams_->count(); ++i) if (streams_->item(i)->data(Qt::UserRole) == key) {
            const bool selected = streams_->currentRow() == i;
            autoSelected_ = true;
            delete streams_->takeItem(i);
            if (selected) streams_->setCurrentRow(-1);
            autoSelected_ = false;
            break;
        }
        text_.remove(key);
        render();
        return true;
    }
    case Kind::StreamAdded: {
        const auto &name = event->value;
        if (name.size() > 256 || text_.contains(key) || text_.size() >= 64) return true;
        const QString displayName = name.isEmpty() ? key : name;
        auto *item = new QListWidgetItem(displayName, streams_);
        item->setData(Qt::UserRole, key);
        item->setData(Qt::UserRole + 1, name);
        item->setToolTip(key);
        item->setHidden(hideEmptyBox_->isChecked());
        text_.insert(key, StreamState{name, {}, {}, {}});
        if (!preferredStreamName_.isEmpty() && name == preferredStreamName_ && !streams_->currentItem()) {
            autoSelected_ = true;
            streams_->setCurrentItem(item);
            autoSelected_ = false;
            item->setHidden(false);
            status_->setText("Attached · auto-selected " + displayName);
        }
        return true;
    }
    case Kind::Text: break;
    }
    auto it = text_.find(key);
    if (it == text_.end() || pauseBox_->isChecked()) return true;
    const auto &value = event->value;
    if (value.isEmpty()) return true;
    const int flushMs = flushDelayMs();
    if (flushMs <= 0) {
        commitLine(key, value);
        return true;
    }
    if (!it->pending.isEmpty() && isSentenceBoundary(it->pending, value))
        flushStream(key);
    it->pending = mergeHookChunk(it->pending, value);
    pendingSince_[key] = QDateTime::currentMSecsSinceEpoch();
    if (!flushTimer_->isActive()) flushTimer_->start();
    return true;
}

void HookInspector::render() {
    const auto *item = streams_->currentItem();
    const auto lines = item ? text_.value(item->data(Qt::UserRole).toString()).lines : QStringList{};
    latest_->setPlainText(lines.isEmpty() ? QString() : lines.last());
    history_->setPlainText(lines.join("\n"));
    history_->moveCursor(QTextCursor::End);
}
} // namespace novelty
