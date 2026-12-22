#include "hook_inspector.h"
#include "hook_session.h"
#include "app_settings.h"
#include "text_events.h"
#include "text_pipeline.h"
#include "text_websocket.h"
#include <QtCore/qdatetime.h>
#include <QtCore/qcryptographichash.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qobject.h>
#include <QtCore/qtimer.h>
#include <QtCore/qurl.h>
#include <QtCore/quuid.h>
#include <QtGui/qclipboard.h>
#include <QtGui/qdesktopservices.h>
#include <QtGui/qfont.h>
#include <QtGui/qevent.h>
#include <QtGui/qguiapplication.h>
#include <QtGui/qtextcursor.h>
#include <QtNetwork/qtcpserver.h>
#include <QtNetwork/qtcpsocket.h>
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qframe.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qplaintextedit.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qscrollbar.h>
#include <algorithm>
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
      presetPath_(root + "/.novelty/installations/" + game + "/hook-prefs.json"), server_(new QTcpServer(this)),
      gameTitle_(title), wsServer_(std::make_unique<TextWebSocketServer>(this)), flushTimer_(new QTimer(this)) {
    setObjectName("hookInspector");
    codePath_ = appDataDirectory() + "/hook-codes/" +
                QCryptographicHash::hash(presetPath_.toUtf8(), QCryptographicHash::Sha256).toHex() + ".json";
    setWindowTitle("LunaHook — " + title);
    resize(980, 600);
    setMinimumSize(660, 420);
    // Closing the selector hides it. The launch owns capture until finish().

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
    controlGroups_ = new QHBoxLayout(controlsBar);
    controlGroups_->setContentsMargins(12, 8, 12, 8);
    controlGroups_->setSpacing(10);
    auto *controls = new QHBoxLayout;
    auto *display = new QHBoxLayout;
    display->setSpacing(8);
    controlGroups_->addLayout(controls);
    controlGroups_->addLayout(display, 1);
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
    cleanRepeatsBox_->setToolTip("Clean progressive text redraws, doubled characters and repeated phrases.");
    onTopBox_ = new QCheckBox("On top", controlsBar);
    onTopBox_->setObjectName("hookOnTop");
    onTopBox_->setToolTip("Keep this inspector above other windows.");

    auto *flushLabel = new QLabel("Flush", controlsBar);
    flushLabel->setProperty("muted", true);
    flushBox_ = new QComboBox(controlsBar);
    flushBox_->setObjectName("hookFlushMs");
    for (int ms : {0, 50, 100, 150, 200, 300, 500, 1000})
        flushBox_->addItem(ms == 0 ? "0 ms (instant)" : QString::number(ms) + " ms", ms);
    flushBox_->setToolTip("LunaHook line delay. Increase for fragmented text or reduce for faster output. Instant uses the shortest supported delay.");

    auto *fontDown = new QPushButton("A−", controlsBar);
    fontDown->setObjectName("hookFontSmaller");
    fontDown->setFixedWidth(38);
    fontDown->setAccessibleName("Decrease text size");
    fontDown->setToolTip("Decrease text size");
    auto *fontUp = new QPushButton("A+", controlsBar);
    fontUp->setObjectName("hookFontLarger");
    fontUp->setFixedWidth(38);
    fontUp->setAccessibleName("Increase text size");
    fontUp->setToolTip("Increase text size");

    controls->addWidget(autoCopyBox_);
    controls->addWidget(wsBox_);
    controls->addWidget(pauseBox_);
    controls->addWidget(dedupeBox_);
    controls->addWidget(cleanRepeatsBox_);
    display->addWidget(flushLabel);
    display->addWidget(flushBox_);
    display->addStretch();
    display->addWidget(onTopBox_);
    display->addWidget(fontDown);
    display->addWidget(fontUp);
    layout->addWidget(controlsBar);

    auto *actions = new QHBoxLayout;
    auto *advanced = new QPushButton("Hook settings", this);
    advanced->setCheckable(true);
    advanced->setObjectName("hookAdvanced");
    actions->addWidget(advanced);
    auto *processing = new QPushButton("Text processing…", this);
    processing->setObjectName("hookProcessing");
    actions->addWidget(processing);
    connect(processing, &QPushButton::clicked, this, [this] { editFilters(); });
    deepLBtn_ = new QPushButton("DeepL…", this);
    deepLBtn_->setObjectName("hookDeepL");
    deepLBtn_->setToolTip("Set a temporary DeepL API key for inline translations in the browser reader.");
    actions->addWidget(deepLBtn_);
    connect(deepLBtn_, &QPushButton::clicked, this, [this] {
        auto *dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("DeepL translation");
        auto *layout = new QVBoxLayout(dialog);
        layout->addWidget(new QLabel("Enter a DeepL API key for inline translation in this reader session.\n"
                                     "Only lines you request go to DeepL and count toward your quota.\n"
                                     "Leave blank and press OK to switch back to the DeepL website.", dialog));
        auto *key = new QLineEdit(dialog);
        key->setEchoMode(QLineEdit::Password);
        key->setPlaceholderText("DeepL API key (Free or Pro)");
        key->setMaxLength(256);
        layout->addWidget(key);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, dialog, [this, dialog, key] {
            wsServer_->setDeepLKey(key->text().toUtf8());
            dialog->accept();
        });
        dialog->open();
    });
    savePresetBtn_ = new QPushButton("Save preset", this);
    savePresetBtn_->setObjectName("hookSavePreset");
    savePresetBtn_->setToolTip("Remember active streams, delay, encoding and filters. Working custom hooks you inserted and selected will be reinserted on this device.");
    savePresetBtn_->setEnabled(false);
    actions->addWidget(savePresetBtn_);
    forgetBtn_ = new QPushButton("Forget preset", this);
    forgetBtn_->setObjectName("hookForgetPreset");
    forgetBtn_->setEnabled(false);
    actions->addWidget(forgetBtn_);
    actions->addStretch();
    auto *hide = new QPushButton("Hide", this);
    hide->setToolTip("Keep capturing. Reopen with Ctrl+Shift+P in Novelty.");
    actions->addWidget(hide);
    auto *stopBtn = new QPushButton("Stop hook", this);
    stopBtn->setObjectName("hookStop");
    stopBtn->setProperty("danger", true);
    actions->addWidget(stopBtn);
    layout->addLayout(actions);
    auto *options = new QWidget(this);
    auto *optionsLayout = new QHBoxLayout(options);
    optionsLayout->setContentsMargins(0, 0, 0, 0);
    codeEdit_ = new QLineEdit(options);
    codeEdit_->setPlaceholderText("Custom H-code");
    codeEdit_->setToolTip("Insert a trusted game-specific code. Select the resulting stream and save its preset to reuse it.");
    codeEdit_->setObjectName("hookCode");
    codeEdit_->setMaxLength(512);
    optionsLayout->addWidget(codeEdit_, 1);
    insertBtn_ = new QPushButton("Insert hook", options);
    insertBtn_->setObjectName("hookInsert");
    insertBtn_->setEnabled(false);
    optionsLayout->addWidget(insertBtn_);
    pcHooksBtn_ = new QPushButton("Add PC hooks", options);
    pcHooksBtn_->setObjectName("hookPcHooks");
    pcHooksBtn_->setEnabled(false);
    pcHooksBtn_->setToolTip("Try generic Windows text hooks if the game has no usable dialogue stream.");
    optionsLayout->addWidget(pcHooksBtn_);
    optionsLayout->addWidget(new QLabel("Code page", options));
    codePageBox_ = new QComboBox(options);
    codePageBox_->setObjectName("hookCodePage");
    codePageBox_->addItem("932 · Shift-JIS", 932);
    codePageBox_->addItem("65001 · UTF-8", 65001);
    codePageBox_->addItem("936 · GBK", 936);
    codePageBox_->addItem("950 · Big5", 950);
    codePageBox_->addItem("949 · Korean", 949);
    codePageBox_->addItem("1252 · Western", 1252);
    codePageBox_->addItem("1251 · Cyrillic", 1251);
    codePageBox_->setToolTip("Used only for multibyte hooks with no specified encoding.");
    codePageBox_->setEnabled(false);
    optionsLayout->addWidget(codePageBox_);
    options->hide();
    layout->addWidget(options);
    connect(advanced, &QPushButton::toggled, options, &QWidget::setVisible);
    connect(hide, &QPushButton::clicked, this, &QWidget::hide);
    connect(stopBtn, &QPushButton::clicked, this, [this] { stop("Text capture stopped. The game can keep running."); });
    connect(savePresetBtn_, &QPushButton::clicked, this, [this] { savePreset(false); });
    connect(forgetBtn_, &QPushButton::clicked, this, [this] { savePreset(true); });
    connect(insertBtn_, &QPushButton::clicked, this, [this] {
        const auto code = codeEdit_->text().trimmed();
        if (code.isEmpty() || std::any_of(code.cbegin(), code.cend(), [](QChar c) { return !c.isPrint(); })) {
            status_->setText("Enter a single hook code.");
            return;
        }
        insertedCode_ = code;
        sendControl("insert " + code);
    });
    connect(codeEdit_, &QLineEdit::returnPressed, insertBtn_, &QPushButton::click);
    connect(pcHooksBtn_, &QPushButton::clicked, this, [this] { sendControl("pchooks"); });
    connect(codePageBox_, &QComboBox::currentIndexChanged, this, [this] {
        if (codePageBox_->isEnabled()) sendControl("codepage " + codePageBox_->currentData().toString());
    });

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
    search_ = new QLineEdit(left);
    search_->setObjectName("hookSearch");
    search_->setClearButtonEnabled(true);
    search_->setPlaceholderText("Find dialogue, hook or context");
    search_->setMaxLength(256);
    leftLayout->addWidget(search_);
    connect(search_, &QLineEdit::textChanged, this, [this] { applyStreamFilter(); });

    streams_ = new QListWidget(left);
    streams_->setObjectName("hookStreams");
    streams_->setAccessibleName("Text streams");
    streams_->setWordWrap(false);
    streams_->setResizeMode(QListView::Adjust);
    streams_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    streams_->setTextElideMode(Qt::ElideRight);
    leftLayout->addWidget(streams_, 1);
    auto *combineRow = new QHBoxLayout;
    combineBox_ = new QCheckBox("Combine", left);
    combineBox_->setToolTip("Check streams in output order, for example speaker first and dialogue second. Click a row to preview it.");
    combineBox_->setObjectName("hookCombine");
    combineRow->addWidget(combineBox_);
    separatorBox_ = new QComboBox(left);
    separatorBox_->setObjectName("hookSeparator");
    separatorBox_->addItem("New line", "\n");
    separatorBox_->addItem("Space", " ");
    separatorBox_->addItem("No space", "");
    separatorBox_->setEnabled(false);
    combineRow->addWidget(separatorBox_, 1);
    leftLayout->addLayout(combineRow);
    combineTimer_ = new QTimer(this);
    combineTimer_->setSingleShot(true);
    connect(combineTimer_, &QTimer::timeout, this, [this] { flushCombined(); });
    connect(combineBox_, &QCheckBox::toggled, this, [this](bool on) {
        manualSelection_ = true;
        const auto *selected = streams_->currentItem();
        setCombinedStreams(on && selected ? QStringList{selected->data(Qt::UserRole).toString()} : QStringList{});
        status_->setText(on ? "Check streams in output order." : "Output follows the selected stream.");
    });
    connect(streams_, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        if (!combineBox_->isChecked()) return;
        const QString key = item->data(Qt::UserRole).toString();
        if (!text_.contains(key) || combined_.contains(key) == (item->checkState() == Qt::Checked)) return;
        manualSelection_ = true;
        auto keys = combined_;
        if (item->checkState() == Qt::Checked) keys.append(key);
        else keys.removeAll(key);
        setCombinedStreams(keys);
        status_->setText(QString("Output · %1 checked streams").arg(keys.size()));
    });
    connect(streams_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (combineBox_->isChecked())
            item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
    });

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
    auto *latestHeading = new QLabel("PREVIEW", latestCard);
    latestHeading->setProperty("sectionHeading", true);
    latestHeader->addWidget(latestHeading);
    latestHeader->addStretch();
    rawBox_ = new QCheckBox("Raw", latestCard);
    rawBox_->setObjectName("hookRaw");
    rawBox_->setToolTip("Preview the most recent text before processing. Output stays processed.");
    latestHeader->addWidget(rawBox_);
    connect(rawBox_, &QCheckBox::toggled, this, [this] { showLatest(); });
    copyCodeBtn_ = new QPushButton("Copy code", latestCard);
    copyCodeBtn_->setObjectName("hookCopyCode");
    copyCodeBtn_->setToolTip("Copy the selected stream’s hook code");
    copyCodeBtn_->setEnabled(false);
    latestHeader->addWidget(copyCodeBtn_);
    connect(copyCodeBtn_, &QPushButton::clicked, this, [this] {
        if (const auto *item = streams_->currentItem()) {
            const auto code = text_.value(item->data(Qt::UserRole).toString()).hookCode;
            if (!code.isEmpty()) QGuiApplication::clipboard()->setText(code);
        }
    });
    auto *copyLatest = new QPushButton("Copy", latestCard);
    copyLatest->setObjectName("hookCopyLatest");
    copyLatest->setToolTip("Copy the text shown in the preview");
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
    auto *sendLatest = new QPushButton("Send latest", historyCard);
    sendLatest->setObjectName("hookSendLatest");
    sendLatest->setToolTip("Send the latest processed text from the active streams to your reader or clipboard.");
    historyHeader->addWidget(sendLatest);
    connect(sendLatest, &QPushButton::clicked, this, [this] {
        QStringList parts, raw;
        for (const auto &key : outputKeys()) {
            const auto part = processHookText(text_.value(key).lastRaw, filters_);
            if (!part.isEmpty()) { parts.append(part); raw.append(text_.value(key).lastRaw); }
        }
        collected_.clear();
        combineTimer_->stop();
        dispatchOutput(parts.join(separatorBox_->currentData().toString()), raw.join('\n'));
    });
    auto *clearHistory = new QPushButton("Clear", historyCard);
    clearHistory->setObjectName("hookClearHistory");
    historyHeader->addWidget(clearHistory);
    historyCardLayout->addLayout(historyHeader);

    history_ = new QPlainTextEdit(historyCard);
    history_->setReadOnly(true);
    history_->setMaximumBlockCount(maxHistoryLines);
    history_->setObjectName("hookHistory");
    historyCardLayout->addWidget(history_, 1);
    rightLayout->addWidget(historyCard, 1);

    columns->addWidget(left, 1);
    columns->addWidget(right, 2);
    layout->addLayout(columns, 1);
    for (auto *button : findChildren<QPushButton *>()) button->setAutoDefault(false);

    wsServer_->onClientsChanged = [this](int) { updateWebSocketLabel(); };

    loadPreferences();
    connect(cleanRepeatsBox_, &QCheckBox::toggled, this, [this](bool on) {
        filters_.characters = filters_.phrases = filters_.redraws = on;
        refreshProcessing();
    });
    connect(pauseBox_, &QCheckBox::toggled, this, [this](bool on) {
        if (on) { combineTimer_->stop(); collected_.clear(); }
    });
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
    connect(flushBox_, &QComboBox::currentIndexChanged, this, [this](int) {
        const int ms = flushDelayMs();
        if (nativeFlush_) sendControl("flush " + QString::number(std::max(1, ms)));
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
            it->lastRaw.clear();
            it->score = 0;
            updateRecommendation();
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
        if (row >= 0 && !combineBox_->isChecked()) {
            manualSelection_ = true;
            if (!terminal_) status_->setText("Attached · " + streams_->item(row)->text().section('\n', 0, 0));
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

void HookInspector::updateRecommendation() {
    QString best;
    int score = 0;
    for (auto it = text_.cbegin(); it != text_.cend(); ++it) {
        if (it->score > score) {
            score = it->score;
            best = it.key();
        } else if (it->score == score) best.clear();
    }
    if (best == recommendation_) return;
    const auto old = recommendation_;
    recommendation_ = best;
    if (!old.isEmpty()) updateStreamItem(old);
    if (!best.isEmpty()) updateStreamItem(best);
}

void HookInspector::sendControl(const QString &command) {
    if (!controls_ || !client_ || terminal_) return;
    const auto data = command.toUtf8() + '\n';
    if (data.size() > 2048 || client_->bytesToWrite() > 8192 || client_->write(data) != data.size()) {
        status_->setText("Could not send the hook setting.");
    } else if (command.startsWith("insert ") || command == "pchooks") {
        status_->setText("Hook requested. Advance the dialogue to check for new streams.");
    }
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
    if (terminal_ || !wsBox_->isChecked()) {
        wsServer_->stop();
    } else if (!wsServer_->isListening() || wsServer_->port() != wsPort_) {
        if (!wsServer_->start(static_cast<quint16>(wsPort_), &wsError_, gameTitle_)) {
            if (wsError_.isEmpty()) wsError_ = "Port unavailable";
        }
    }
    updateWebSocketLabel();
}

void HookInspector::updateWebSocketLabel() {
    const bool listening = wsServer_->isListening();
    openBrowserBtn_->setEnabled(listening);
    copyWsBtn_->setEnabled(listening);
    deepLBtn_->setEnabled(listening);
    if (terminal_ || !wsBox_->isChecked()) {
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
    if (terminal_) return;
    flushAllPending();
    flushCombined();
    terminal_ = true;
    wsBox_->setEnabled(false);
    wsServer_->stop();
    insertBtn_->setEnabled(false);
    pcHooksBtn_->setEnabled(false);
    codePageBox_->setEnabled(false);
    findChild<QPushButton *>("hookStop")->setEnabled(false);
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
    it->lastRaw = rawLine;
    const QString cleaned = processHookText(rawLine, filters_);
    const bool current = streams_->currentItem() && streams_->currentItem()->data(Qt::UserRole).toString() == key;
    if (current) latest_->setPlainText(rawBox_->isChecked() ? rawLine : cleaned);
    if (cleaned.isEmpty()) return;
    // A name can repeat across different sentences. Dedupe the completed
    // combination, never drop the name before the dialogue arrives.
    if (dedupeBox_->isChecked() && cleaned == it->lastEmitted && !combined_.contains(key)) return;
    it->lastEmitted = cleaned;
    it->lines.append(cleaned);
    if (it->lines.size() > maxHistoryLines) it->lines.removeFirst();
    it->score = hookDialogueScore(it->lines);
    updateRecommendation();
    updateStreamItem(key);
    if (current) {
        // Qt extends a selection ending at the last character on append. Track
        // both ends as cursors so they also move when old blocks are trimmed.
        auto *bar = history_->verticalScrollBar();
        auto cursor = history_->textCursor();
        const bool selecting = cursor.hasSelection();
        const int scroll = bar->value();
        const bool follow = scroll == bar->maximum() && !selecting;
        auto anchor = cursor;
        anchor.setPosition(cursor.anchor());
        cursor.setKeepPositionOnInsert(true);
        anchor.setKeepPositionOnInsert(true);
        history_->appendPlainText(cleaned);
        if (selecting) {
            anchor.setPosition(cursor.position(), QTextCursor::KeepAnchor);
            history_->setTextCursor(anchor);
        }
        bar->setValue(follow ? bar->maximum() : scroll);
    }
    if (combineBox_->isChecked()) queueOutput(key, cleaned);
    else if (current) dispatchOutput(cleaned, rawLine);
}

QStringList HookInspector::outputKeys() const {
    if (combineBox_->isChecked()) return combined_;
    const auto *item = streams_->currentItem();
    return item ? QStringList{item->data(Qt::UserRole).toString()} : QStringList{};
}

void HookInspector::setCombinedStreams(const QStringList &keys) {
    combineTimer_->stop();
    collected_.clear();
    lastCombined_.clear();
    combined_ = keys;
    separatorBox_->setEnabled(combineBox_->isChecked());
    refreshItems();
    savePresetBtn_->setEnabled(!outputKeys().isEmpty());
}

void HookInspector::queueOutput(const QString &key, const QString &line) {
    if (!combined_.contains(key)) return;
    if (collected_.contains(key)) {
        if (dedupeBox_->isChecked() && collected_.value(key).text == line) return;
        flushCombined();
    }
    collected_.insert(key, CollectedLine{line, text_.value(key).lastRaw});
    if (collected_.size() == combined_.size()) flushCombined();
    else combineTimer_->start(std::clamp(flushDelayMs(), 20, 100));
}

void HookInspector::flushCombined() {
    combineTimer_->stop();
    QStringList parts, raw;
    for (const auto &key : combined_) {
        if (!collected_.contains(key)) continue;
        parts.append(collected_.value(key).text);
        raw.append(collected_.value(key).raw);
    }
    collected_.clear();
    const auto line = parts.join(separatorBox_->currentData().toString());
    if (line.isEmpty() || (dedupeBox_->isChecked() && line == lastCombined_)) return;
    lastCombined_ = line;
    dispatchOutput(line, raw.join('\n'));
}

void HookInspector::dispatchOutput(const QString &line, const QString &raw) {
    if (pauseBox_->isChecked() || line.isEmpty()) return;
    if (autoCopyBox_->isChecked()) {
        if (auto *cb = QGuiApplication::clipboard()) cb->setText(line);
    }
    if (wsBox_->isChecked() && wsServer_->isListening())
        wsServer_->broadcast(line, filters_.ruby ? hookReadings(raw, line) : QJsonObject{});
}

void HookInspector::resizeEvent(QResizeEvent *event) {
    QDialog::resizeEvent(event);
    const auto margins = controlGroups_->contentsMargins();
    const int available = controlGroups_->parentWidget()->width() - margins.left() - margins.right();
    const int needed = controlGroups_->itemAt(0)->minimumSize().width() + controlGroups_->spacing()
                     + controlGroups_->itemAt(1)->minimumSize().width();
    controlGroups_->setDirection(available < needed ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}

void HookInspector::updateStreamItem(const QString &key) {
    const auto it = text_.constFind(key);
    if (it == text_.cend()) return;
    const QSignalBlocker block(streams_);
    for (int i = 0; i < streams_->count(); ++i) {
        auto *item = streams_->item(i);
        if (item->data(Qt::UserRole).toString() != key) continue;
        const auto order = combined_.indexOf(key);
        const auto context = it->context.isEmpty() ? QString() : " · " + it->context;
        QString title = (it->name.isEmpty() ? key : it->name) + context;
        if (key == recommendation_) title = "★ " + title + " · Recommended";
        if (order >= 0) title = QString::number(order + 1) + ". " + title;
        if (combineBox_->isChecked()) item->setCheckState(order >= 0 ? Qt::Checked : Qt::Unchecked);
        else item->setData(Qt::CheckStateRole, QVariant{});
        const bool hasText = !it->lines.isEmpty();
        item->setText(hasText ? title + '\n' + hookStreamPreview(it->lines.last()) : title);
        QFont f = item->font();
        item->setToolTip("<qt>" + item->text().toHtmlEscaped().replace("\n", "<br>") + "<br>" +
                         key.toHtmlEscaped() + "<br>" + it->hookCode.toHtmlEscaped() + "</qt>");
        f.setBold(key == recommendation_ || order >= 0);
        item->setFont(f);
        item->setHidden(!streamVisible(key, it.value()));
        break;
    }
}

bool HookInspector::streamVisible(const QString &key, const StreamState &state) const {
    const auto query = search_->text().trimmed();
    if (!query.isEmpty()) {
        const auto matches = [&](const QString &s) { return s.contains(query, Qt::CaseInsensitive); };
        if (!matches(state.name) && !matches(state.hookCode) && !matches(state.context) &&
            !matches(state.lastRaw) && !std::any_of(state.lines.cbegin(), state.lines.cend(), matches)) return false;
    }
    return !hideEmptyBox_->isChecked() || !state.lines.isEmpty() || outputKeys().contains(key);
}

void HookInspector::refreshItems() {
    for (const auto &key : text_.keys()) updateStreamItem(key);
}

void HookInspector::refreshProcessing() {
    for (auto it = text_.begin(); it != text_.end(); ++it) {
        if (!it->lines.isEmpty() && !it->lastRaw.isEmpty()) {
            it->lines.last() = processHookText(it->lastRaw, filters_);
            it->score = hookDialogueScore(it->lines);
        }
    }
    updateRecommendation();
    refreshItems();
    render();
}

void HookInspector::applyStreamFilter() {
    for (int i = 0; i < streams_->count(); ++i) {
        auto *item = streams_->item(i);
        const auto key = item->data(Qt::UserRole).toString();
        item->setHidden(!streamVisible(key, text_.value(key)));
    }
}

bool HookInspector::eventLine(const QByteArray &line) {
    auto event = decodeTextEvent(line, pid_);
    if (!event) return false;
    using Kind = TextEventKind;
    const auto &key = event->stream;
    switch (event->kind) {
    case Kind::Ready:
        if (controls_) {
            nativeFlush_ = event->nativeFlush;
            if (nativeFlush_) sendControl("flush " + QString::number(std::max(1, flushDelayMs())));
            codePageBox_->setEnabled(event->codePage);
            if (event->codePage && codePageBox_->currentData().toInt() != 932)
                sendControl("codepage " + codePageBox_->currentData().toString());
        }
        if (!pid_) status_->setText("Text helper ready. Waiting for the game…");
        return true;
    case Kind::Target:
        controls_ = event->controls;
        status_->setText("Attaching to the game…");
        return true;
    case Kind::Attached:
    case Kind::Detached:
        attached_ = event->kind == Kind::Attached;
        insertBtn_->setEnabled(controls_ && attached_);
        pcHooksBtn_->setEnabled(controls_ && attached_);
        status_->setText(!attached_ ? "Game detached." : streams_->currentItem() ? "Attached" : "Attached · select a text stream");
        if (controls_ && attached_ && !restoreCode_.isEmpty()) {
            insertedCode_ = std::exchange(restoreCode_, QString{});
            sendControl("insert " + insertedCode_);
        }
        return true;
    case Kind::AttachError:
        // The helper also uses attach_error for a rejected manual hook.
        if (attached_) { status_->setText(event->value); return true; }
        stop(event->value);
        return true;
    case Kind::Failed: stop(event->value); return true;
    case Kind::Stopped: stop("Text session stopped."); return true;
    case Kind::Ignore: return true;
    case Kind::StreamRemoved: {
        // Dispatch the last buffered line while the selected stream still exists.
        flushStream(key);
        if (combined_.contains(key)) {
            flushCombined();
            combined_.removeAll(key);
        }
        const bool selected = streams_->currentItem() && streams_->currentItem()->data(Qt::UserRole) == key;
        for (int i = 0; i < streams_->count(); ++i) if (streams_->item(i)->data(Qt::UserRole) == key) {
            const QSignalBlocker block(streams_);
            delete streams_->takeItem(i);
            if (selected) streams_->setCurrentRow(-1);
            break;
        }
        text_.remove(key);
        restoreStream();
        refreshItems();
        updateRecommendation();
        if (selected) render();
        return true;
    }
    case Kind::StreamAdded: {
        const auto &name = event->value;
        if (name.size() > 256 || text_.contains(key) || text_.size() >= 64) return true;
        const QString displayName = name.isEmpty() ? key : name;
        auto *item = new QListWidgetItem(displayName, streams_);
        item->setData(Qt::UserRole, key);
        item->setHidden(hideEmptyBox_->isChecked());
        text_.insert(key, StreamState{name, event->hookCode, event->context, {}, {}, {}, {}});
        updateStreamItem(key);
        restoreStream();
        return true;
    }
    case Kind::Text: break;
    }
    auto it = text_.find(key);
    if (it == text_.end() || pauseBox_->isChecked()) return true;
    const auto &value = event->value;
    if (value.isEmpty()) return true;
    const int flushMs = flushDelayMs();
    if (nativeFlush_ || flushMs <= 0) {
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

void HookInspector::showLatest() {
    const auto *item = streams_->currentItem();
    const auto raw = item ? text_.value(item->data(Qt::UserRole).toString()).lastRaw : QString();
    latest_->setPlainText(rawBox_->isChecked() ? raw : processHookText(raw, filters_));
}

void HookInspector::render() {
    const auto *item = streams_->currentItem();
    const auto stream = item ? text_.constFind(item->data(Qt::UserRole).toString()) : text_.cend();
    copyCodeBtn_->setEnabled(stream != text_.cend() && !stream->hookCode.isEmpty());
    savePresetBtn_->setEnabled(!outputKeys().isEmpty());
    const auto lines = stream != text_.cend() ? stream->lines : QStringList{};
    showLatest();
    history_->setPlainText(lines.join("\n"));
    history_->moveCursor(QTextCursor::End);
}
} // namespace novelty
