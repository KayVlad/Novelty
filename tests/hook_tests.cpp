#include "hook_inspector.h"
#include "hook_session.h"
#include "text_events.h"
#include "text_pipeline.h"
#include "text_websocket.h"
#include "app_settings.h"
#include "window.h"
#include "playtime.h"
#include "runtime.h"
#include "saves.h"
#include <QtCore/qcryptographichash.h>
#include <QtCore/qdir.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qthread.h>
#include <QtCore/qscopeguard.h>
#include <QtCore/qjsondocument.h>
#include <QtGui/qclipboard.h>
#include <QtGui/qguiapplication.h>
#include <QtNetwork/qtcpsocket.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qtableview.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qplaintextedit.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qpushbutton.h>
#include <QtGui/qaction.h>
#include <stdexcept>
#include <cstdio>
#include <poll.h>
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>
using namespace novelty;
namespace {
void check(bool ok, const QString &reason) { if (!ok) throw std::runtime_error(reason.toStdString()); }
bool waitFor(const std::function<bool()> &f, int ms=5000) {
    QElapsedTimer t; t.start();
    do { QApplication::processEvents(); if (f()) return true; QThread::msleep(10); } while(t.elapsed()<ms);
    return false;
}
void pipelineAndWebSocketTest() {
    check(cleanHookText("\r\n\uFEFF　春の風が吹いた。\x01\r\n", false) == "　春の風が吹いた。", "control/BOM normalization");
    check(cleanHookText("ここんんににちちはは", true) == "こんにちは", "uniform char repeat removal");
    check(cleanHookText("ゆっくり", true) == "ゆっくり", "natural Japanese preserved");
    check(cleanHookText("春の風が吹いた。春の風が吹いた。", true) == "春の風が吹いた。", "cyclic phrase repeat removal");
    check(cleanHookText("台詞\n台詞", true) == "台詞", "duplicate line repeat removal");
    check(mergeHookChunk("「春", "「春の風") == "「春の風", "cumulative chunk merge");
    check(mergeHookChunk("春の風が", "風が吹いた。") == "春の風が吹いた。", "overlapping chunk merge");
    check(mergeHookChunk("春", "の風") == "春の風", "sequential chunk merge");
    check(hookStreamPreview("一行目\n二行目", 20) == "一行目 二行目", "single-line preview");

    TextWebSocketServer ws;
    int clients = 0;
    ws.onClientsChanged = [&](int count) { clients = count; };
    check(ws.start(0) && ws.isListening() && ws.port() > 0, "WebSocket server bind");

    // Built-in texthooker HTML page over HTTP GET /
    {
        QTcpSocket http;
        http.connectToHost(QHostAddress::LocalHost, ws.port());
        check(http.waitForConnected(), "HTTP connect");
        http.write("GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        http.flush();
        QByteArray response;
        check(waitFor([&] {
            response.append(http.readAll());
            return response.contains("Novelty Texthooker") && response.contains("</html>");
        }), "built-in texthooker HTML response");
        check(response.startsWith("HTTP/1.1 200 OK"), "HTTP 200 status");
    }

    // RFC 6455 WebSocket upgrade + broadcast + ping/pong
    {
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, ws.port());
        check(client.waitForConnected(), "WS connect");
        const QByteArray key = "dGhlIHNhbXBsZSBub25jZQ==";
        client.write("GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " + key + "\r\nSec-WebSocket-Version: 13\r\n\r\n");
        client.flush();
        QByteArray handshake;
        check(waitFor([&] {
            handshake.append(client.readAll());
            return handshake.contains("\r\n\r\n");
        }), "WS handshake reply");
        const QByteArray expectedAccept = QCryptographicHash::hash(
            key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
        check(handshake.contains("101 Switching Protocols") && handshake.contains(expectedAccept), "RFC 6455 accept header");
        check(waitFor([&] { return clients == 1 && ws.clientCount() == 1; }), "WS client count incremented");

        ws.broadcast("春の風が吹いた。");
        QByteArray frame;
        check(waitFor([&] {
            frame.append(client.readAll());
            return frame.size() >= 2 && frame.size() >= 2 + (static_cast<quint8>(frame[1]) & 0x7F);
        }), "WS broadcast frame received");
        check(static_cast<quint8>(frame[0]) == 0x81, "WS text frame opcode");
        check(QString::fromUtf8(frame.mid(2)) == "春の風が吹いた。", "WS UTF-8 payload");

        // Send masked Ping frame ("hi") and verify Pong.
        const QByteArray mask("\x12\x34\x56\x78", 4);
        QByteArray ping;
        ping.append(char(0x89)); ping.append(char(0x82)); ping.append(mask);
        ping.append(char('h' ^ mask[0])); ping.append(char('i' ^ mask[1]));
        client.write(ping); client.flush();
        QByteArray pong;
        check(waitFor([&] { pong.append(client.readAll()); return pong.size() >= 4; }), "WS pong received");
        check(static_cast<quint8>(pong[0]) == 0x8A && pong.mid(2, 2) == "hi", "WS pong payload");

        client.disconnectFromHost();
        check(waitFor([&] { return clients == 0 && ws.clientCount() == 0; }), "WS client count decremented");
    }
}
void inspectorTest(const QString &root) {
    pipelineAndWebSocketTest();
    // Pick a free ephemeral port so the test never collides with a running texthooker on 6677.
    int freePort = 0;
    {
        TextWebSocketServer probe;
        check(probe.start(0), "probe free WS port");
        freePort = probe.port();
    }
    setAppSetting("hookWebSocketEnabled", true);
    setAppSetting("hookWebSocketPort", freePort);
    setAppSetting("hookAutoCopy", false);
    setAppSetting("hookFlushMs", 0);
    setAppSetting("hookDedupe", true);
    setAppSetting("hookCleanRepeats", false);
    QDir().mkpath(root + "/.novelty/installations/one");

    HookInspector view(root, "one", "Fixture", nullptr);
    check(view.webSocketPort() == freePort, "inspector started WebSocket server");
    auto request=readJson(hookDirectory(view.session())+"/request.json");
    auto streams=view.findChild<QListWidget *>("hookStreams");
    auto latest=view.findChild<QPlainTextEdit *>("hookLatest");
    auto history=view.findChild<QPlainTextEdit *>("hookHistory");
    auto flushBox=view.findChild<QComboBox *>("hookFlushMs");
    auto pauseBox=view.findChild<QCheckBox *>("hookPause");
    auto cleanRepeats=view.findChild<QCheckBox *>("hookCleanRepeats");
    auto autoCopy=view.findChild<QCheckBox *>("hookAutoCopy");
    QTcpSocket socket; socket.connectToHost(QHostAddress::LocalHost,request["port"].toInt());
    check(socket.waitForConnected(), "inspector connection");
    auto send=[&](QJsonObject o) { socket.write(QJsonDocument(o).toJson(QJsonDocument::Compact)+'\n');socket.flush(); };
    send({{"event","hello"},{"token",request["token"]}});
    check(waitFor([&]{return socket.canReadLine();}) && socket.readLine().trimmed()==request["reply"].toString().toUtf8(),"session authentication");
    send({{"event","ready"}});
    check(waitFor([&] { return view.findChild<QLabel *>("hookStatus")->text().contains("ready"); }),
          "ready event is displayed");
    send({{"event","target"},{"pid",42}});
    send({{"event","thread"},{"name","DialogueA"},{"key","42:a"},{"pid",42}});
    send({{"event","thread"},{"name","DialogueB"},{"key","42:b"},{"pid",42}});
    send({{"event","info"},{"text","Diagnostic output"}});
    for(int i=0;i<220;++i) send({{"event","text"},{"text",QString("日本語 %1").arg(i)},{"key","42:b"},{"pid",42}});
    send({{"event","text"},{"text","別の台詞"},{"key","42:a"},{"pid",42}});
    check(waitFor([&]{return streams->count()==2;}),"separate streams");
    check(latest->toPlainText().isEmpty(),"manual selection");
    check(waitFor([&]{return streams->item(1)->text().contains("日本語 219");}), "live stream preview");
    streams->setCurrentRow(1);
    check(waitFor([&]{return latest->toPlainText()=="日本語 219";}),"Unicode delivery");
    check(history->toPlainText().split('\n').size()==200,"bounded recent history");

    // Connect a WebSocket reader and verify coalescing, repeat cleanup, dedupe, clipboard, and pause.
    QTcpSocket wsClient;
    wsClient.connectToHost(QHostAddress::LocalHost, freePort);
    check(wsClient.waitForConnected(), "inspector WS client connect");
    wsClient.write("GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
    wsClient.flush();
    QByteArray wsHead;
    check(waitFor([&] { wsHead.append(wsClient.readAll()); return wsHead.contains("\r\n\r\n"); }), "inspector WS handshake");

    flushBox->setCurrentIndex(flushBox->findData(50));
    autoCopy->setChecked(true);
    send({{"event","text"},{"text","「春"},{"key","42:b"},{"pid",42}});
    send({{"event","text"},{"text","「春の"},{"key","42:b"},{"pid",42}});
    send({{"event","text"},{"text","「春の風」"},{"key","42:b"},{"pid",42}});
    QByteArray wsData;
    check(waitFor([&] {
        wsData.append(wsClient.readAll());
        return latest->toPlainText() == "「春の風」" && wsData.contains(QByteArray("「春の風」"));
    }), "coalesced flush + WebSocket broadcast");
    if (auto *cb = QGuiApplication::clipboard())
        check(cb->text() == "「春の風」", "auto-copy clipboard");

    // Dedupe suppresses identical repeat; cleanRepeats strips doubled characters.
    wsData.clear();
    flushBox->setCurrentIndex(flushBox->findData(0));
    cleanRepeats->setChecked(true);
    send({{"event","text"},{"text","「春の風」"},{"key","42:b"},{"pid",42}});
    send({{"event","text"},{"text","ここんんににちちはは"},{"key","42:b"},{"pid",42}});
    check(waitFor([&] {
        wsData.append(wsClient.readAll());
        return latest->toPlainText() == "こんにちは" && wsData.contains(QByteArray("こんにちは"));
    }), "repeat cleanup and dedupe");
    check(!wsData.contains(QByteArray("「春の風」")), "consecutive duplicate suppressed");

    // Pause blocks output.
    wsData.clear();
    pauseBox->setChecked(true);
    send({{"event","text"},{"text","一時停止中"},{"key","42:b"},{"pid",42}});
    QThread::msleep(60); QApplication::processEvents();
    check(latest->toPlainText() == "こんにちは" && wsClient.readAll().isEmpty(), "pause suppresses updates");
    pauseBox->setChecked(false);

    streams->setCurrentRow(0);check(latest->toPlainText()=="別の台詞","manual switch");
    flushBox->setCurrentIndex(flushBox->findData(1000));
    send({{"event","text"},{"text","最後の台詞"},{"key","42:a"},{"pid",42}});
    send({{"event","thread_removed"},{"key","42:a"},{"pid",42}});
    check(waitFor([&] {
        wsData.append(wsClient.readAll());
        return streams->count() == 1 && latest->toPlainText().isEmpty() && wsData.contains("最後の台詞");
    }), "stream removal flushes pending dialogue before clearing the selection");
    if (auto *cb = QGuiApplication::clipboard())
        check(cb->text() == "最後の台詞", "final buffered line reaches the clipboard");
    flushBox->setCurrentIndex(flushBox->findData(0));
    QApplication::processEvents();
    wsData.append(wsClient.readAll());
    check(wsData.count(QByteArray("最後の台詞")) == 1, "removed stream cannot flush twice");
    int pid=42;
    check(!decodeTextEvent("{\"event\":\"text\",\"pid\":41,\"key\":\"41:a\",\"text\":\"x\"}",pid),"wrong PID rejected");
    check(!decodeTextEvent(QByteArray(33000,'a'),pid) && !decodeTextEvent(QByteArray(1,char(255)),pid),"frame and Unicode validation");
    wsClient.disconnectFromHost();

    // Verify per-game remembered stream auto-selection on next launch.
    {
        HookInspector second(root, "one", "Fixture", nullptr);
        auto req2 = readJson(hookDirectory(second.session()) + "/request.json");
        QTcpSocket s2; s2.connectToHost(QHostAddress::LocalHost, req2["port"].toInt());
        check(s2.waitForConnected(), "second inspector connect");
        auto send2 = [&](QJsonObject o) { s2.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'); s2.flush(); };
        send2({{"event","hello"},{"token",req2["token"]}});
        check(waitFor([&] { return s2.canReadLine(); }), "second auth");
        s2.readLine();
        send2({{"event","target"},{"pid",99}});
        send2({{"event","thread"},{"name","DialogueA"},{"key","99:x"},{"pid",99}});
        auto *s2Streams = second.findChild<QListWidget *>("hookStreams");
        check(waitFor([&] { return s2Streams->currentRow() == 0; }), "remembered stream auto-selected");
    }
    setAppSetting("hookWebSocketPort", 6677);
    setAppSetting("hookAutoCopy", false);
    setAppSetting("hookFlushMs", 150);
    setAppSetting("hookCleanRepeats", false);
}
void select(Window &window, const QString &name) {
    auto table=window.findChild<QTableView *>("gameList");
    check(waitFor([&] {
        for(int i=0;i<table->model()->rowCount();++i) {
            auto index=table->model()->index(i,0);
            if(index.data().toString()==name) {table->setCurrentIndex(index);return true;}
        }
        return false;
    }),"select "+name);
}
// Restrict fault injection to the packaged companion of this fixture launch.
int fixtureCompanion(const Library &lib, const QString &game) {
    const auto monitor = readJson(lib.gamePath(game, "runtime.json"))["monitor_pid"].toInteger();
    const auto image = QFile::encodeName(QCoreApplication::applicationDirPath() + "/novelty-text-companion.exe");
    for (const auto &entry : QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const int pid = entry.toInt();
        if (pid <= 1 || monitor <= 1 || supervisedWindowProcess(pid, monitor).isEmpty()) continue;
        const int fd = int(syscall(SYS_pidfd_open, pid, 0));
        if (fd < 0) continue;
        QFile maps("/proc/" + entry + "/maps");
        QFile cmd("/proc/" + entry + "/cmdline");
        if (cmd.open(QIODevice::ReadOnly) && cmd.read(32768).split(char(0)).first().endsWith("novelty-text-companion.exe") &&
            maps.open(QIODevice::ReadOnly) && maps.readAll().contains(" " + image + "\n") &&
            !supervisedWindowProcess(pid, monitor).isEmpty()) return fd;
        close(fd);
    }
    return -1;
}
void checkWatchdog(const Library &lib, const Game &game) {
    const int fd = fixtureCompanion(lib, game.id);
    check(fd >= 0, "locate fixture companion");
    check(syscall(SYS_pidfd_send_signal, fd, SIGSTOP, nullptr, 0) == 0, "suspend fixture companion");
    pollfd watch{fd, POLLIN, 0};
    const bool exited = waitFor([&] { return ::poll(&watch, 1, 0) == 1; }, 25000);
    if (!exited) syscall(SYS_pidfd_send_signal, fd, SIGCONT, nullptr, 0);
    close(fd);
    check(exited, "native watchdog released the suspended companion");
    const QFileInfo marker(game.folder + "/end.marker");
    check(marker.exists(), "fixture reached its own exit");
    const auto delay = marker.lastModified().msecsTo(QDateTime::currentDateTime());
    std::fprintf(stderr, "Suspended companion released %lld ms after fixture exit marker\n", static_cast<long long>(delay));
    check(delay >= 0 && delay <= 3000, "three-second helper cleanup limit");
}
void monitorTest(Library &lib, Game game, const QString &script) {
    const auto root = lib.root();
    const auto tools = appDataDirectory() + "/tools";
    game.runner = root + "/fixture-proton";
    QDir().mkpath(game.runner);
    QDir().mkpath(tools);
    auto create = [](const QString &path, const QByteArray &data = {}) {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "create " + path);
    };
    create(game.runner + "/proton", "PROTON_REMOTE_DEBUG_CMD");
    create(tools + "/.lunahook-session.lock");
    for (const QString &name : QStringList{"kimochi-hookd-x64.exe", "LunaHost64.dll", "LunaHook64.dll",
                                           "BakinClrHelper.dll", "LunaTmpFontLoader.dll"})
        create(tools + '/' + name);
    lib.save(game);
    HookInspector inspector(root, game.id, game.name, nullptr);
    claimHookRequest(lib, game, inspector.session());
    QProcess worker;
    worker.start(QCoreApplication::applicationFilePath(), {"--test-monitor", root, game.id, inspector.session(), script});
    check(worker.waitForStarted(), "start fixture monitor");
    check(waitFor([&] { return hookSessionInUse(); }), "hook monitor holds shared installation lease");
    check(waitFor([&] { return worker.state() == QProcess::NotRunning; }, 12000), "fixture monitor stopped");
    check(worker.exitCode() == 0, "fixture monitor returned failure: " + worker.readAllStandardError());
    const QFileInfo marker(root + "/exit");
    check(marker.exists() && marker.lastModified().msecsTo(QDateTime::currentDateTime()) < 3000,
          "fixture watchdog ended within budget");
    const auto stats = readPlaytime(root, game.id);
    check(stats.sessions == 1 && !stats.active && !hookSessionInUse(), "fixture session and lease closed");
    const auto lag = marker.lastModified().msecsTo(stats.recent.first().ended);
    check(lag >= -250 && lag < 1200, "opened time ends before helper cleanup");
    check(!QFileInfo::exists(lib.gamePath(game.id, "runtime.json")), "fixture runtime marker cleared");
}
void smoke(const QStringList &args) {
    // Dedicated, caller-created fixture root. The CI path below uses a temporary directory.
    const auto root=args[3], folder=args[4], runner=args[5], umu=args[6], mode=args.value(7,"play");
    Library lib(root); auto settings=lib.settings(); settings["umu"]=umu; settings["runner"]=runner; lib.setSettings(settings);
    lib.import({inspect(folder)},runner);
    Game g; for(const auto &item: lib.games()) if(item.folder==folder) g=item;
    check(!g.id.isEmpty(),"import game");g.metadata={{"id","fixture"}};lib.save(g);
    auto saves=loadSaveConfig(lib,g.id);saves.mappings={{"game","savedata"}};saveSaveConfig(lib,g.id,saves);
    const auto before=readPlaytime(root,g.id).sessions;
    const auto previousSnapshot = appliedSaveSnapshotId(lib, g.id);
    Window window(root,args[1]); window.show();select(window,g.name);
    const auto cleanup = qScopeGuard([&] {
        if (canForceCloseGame(lib, g.id)) {
            forceCloseGame(lib, g.id);
            waitFor([&] { return !lib.busy(g.id); }, 8000);
        }
    });
    auto hook=window.findChild<QAction *>("listHookAction");
    check(hook && hook->isEnabled() && hook->isVisible(),"list action");
    if (mode == "fail") qputenv("PROTON_REMOTE_DEBUG_CMD", "");
    if (mode == "hang") QFile::remove(folder + "/end.marker");
    if(mode=="plain") window.launch(); else hook->trigger();
    QDialog *inspector=nullptr;
    if(mode!="plain") {
        check(waitFor([&]{inspector=window.findChild<QDialog *>("hookInspector");return inspector!=nullptr;},90000),"hook inspector opened");
        auto streams=inspector->findChild<QListWidget *>("hookStreams");
        auto latest=inspector->findChild<QPlainTextEdit *>("hookLatest");
        auto status=inspector->findChild<QLabel *>("hookStatus");
        if (mode == "fail") {
            check(waitFor([&] { return status->text().contains("already uses a Proton companion"); }, 30000),
                  "helper startup failure reported");
        } else {
            const bool gotStreams = waitFor([&]{return streams->count()>=2;},25000);
            check(gotStreams, "real streams: " + status->text());
            streams->setCurrentRow(0);
            check(waitFor([&]{return latest->toPlainText().contains("春") || latest->toPlainText().contains("月");}),"real Japanese text");
            std::fprintf(stderr,"Extracted %s from %d streams\n",latest->toPlainText().toUtf8().constData(),streams->count());
            inspector->grab().save(root+"/inspector-"+g.name+".png");
            if (mode == "hang") checkWatchdog(lib, g);
        }
        if (mode == "crash") {
            const int fd = fixtureCompanion(lib, g.id);
            check(fd >= 0, "locate fixture companion for crash test");
            const int result = syscall(SYS_pidfd_send_signal, fd, SIGKILL, nullptr, 0);
            close(fd);
            check(result == 0, "stop fixture companion");
            check(waitFor([&] { return status->text().contains("disconnect", Qt::CaseInsensitive); }),
                  "inspector reports unexpected disconnect");
        }
        if(mode=="force") forceCloseGame(lib,g.id);
        if(mode=="disconnect") inspector->close();
    }
    check(waitFor([&]{return !lib.busy(g.id) && lib.status(lib.game(g.id))=="Ready" &&
        readPlaytime(root,g.id).sessions==before+1;},90000),"game completed with one play session and released lock");
    if (mode == "hang") {
        const auto ended = readPlaytime(root, g.id).recent.first().ended;
        const auto delay = QFileInfo(folder + "/end.marker").lastModified().msecsTo(ended);
        std::fprintf(stderr, "Playtime ended %lld ms after fixture exit marker\n", static_cast<long long>(delay));
        check(delay >= -500 && delay < 1300, "helper cleanup excluded from playtime");
    }
    check(!lib.recoveryIssue(g.id).size(),"save barrier cleared");
    const auto snapshot = appliedSaveSnapshotId(lib, g.id);
    check(!snapshot.isEmpty() && snapshot != previousSnapshot, "post-exit snapshot contains this launch’s save");
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    try {
        const auto args=app.arguments();
        if (args.mid(1) == QStringList{"--lunahook", "status"}) {
            const auto json = QJsonDocument(QJsonObject{{"path", appDataDirectory() + "/tools"}}).toJson();
            std::fwrite(json.constData(), 1, json.size(), stdout);
            return 0;
        }
        if (args.value(1) == "--test-monitor") {
            Library lib(args.at(2));
            const auto game = lib.game(args.at(3));
            QFile log(lib.root() + "/monitor.log");
            check(log.open(QIODevice::WriteOnly), "open fixture monitor log");
            Command cmd{"python3", lib.root(), {args.at(5), game.executable, lib.root()},
                        QProcessEnvironment::systemEnvironment()};
            return executeTracked(lib, game.id, cmd, log, true, args.at(4));
        }
        if(args.value(2)=="--real") {setAppSetting("autoGeUpdates",false);smoke(args);return 0;}
        QTemporaryDir tmp; qputenv("NOVELTY_TEST_APP_DATA_DIR",QFile::encodeName(tmp.path()+"/app"));
        setAppSetting("autoGeUpdates",false); inspectorTest(tmp.path());
        const auto root=tmp.path()+"/Games", folder=root+"/Fixture";
        QDir().mkpath(folder);check(QFile::copy(QCoreApplication::applicationDirPath()+"/novelty-text-companion.exe",folder+"/fixture.exe"),"PE fixture");
        Library lib(root);lib.import({inspect(folder)},{});auto game=lib.games().first();
        check(hookGameEligible(game),"PE eligibility");
        HookInspector once(root, game.id, game.name, nullptr);
        claimHookRequest(lib, game, once.session());
        bool replayRejected = false;
        try { claimHookRequest(lib, game, once.session()); }
        catch (const std::exception &) { replayRejected = true; }
        check(replayRejected, "one-shot request replay rejected");
        for(const auto &backend: {"steam","native"}) {game.backend=backend;check(!hookGameEligible(game),"backend exclusion");}
        game.backend="umu";game.installPending=true;check(!hookGameEligible(game),"incomplete exclusion");
        Window window(root,args[1]);window.show();select(window,lib.games().first().name);
        auto action=window.findChild<QAction *>("listHookAction");check(action && action->isVisible(),"list menu eligibility");
        auto grid=static_cast<GameGrid *>(window.findChild<QListView *>("gameGrid"));
        grid->contextAction(window.findChild<QTableView *>("gameList")->currentIndex(),QPoint());
        auto menu=window.findChild<QMenu *>("cardMenu");check(menu && menu->actions().contains(action),"grid menu eligibility");menu->close();
        bool cancelled=false;
        QTimer cancel; QObject::connect(&cancel,&QTimer::timeout,&window,[&] {
            if(auto box=qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                cancelled=true;box->button(QMessageBox::Cancel)->click();cancel.stop();
            }
        }); cancel.start(20);action->trigger();
        check(waitFor([&]{return cancelled;}),"first-use cancellation");
        check(!QFileInfo::exists(lib.prefix(game.id)) && !QFileInfo::exists(appDataDirectory()+"/tools/lunahook"),"first-use cancellation preserves prefix and store");
        for(const auto &bad: {QStringList{"--hook","bad"},QStringList{"--prepare",game.id,"--hook","33e300b4-bbf1-4870-8bf8-e3b0c75b6c38"}})
            check(QProcess::execute(args[1],QStringList{"--root",root}+bad)!=0,"hook CLI validation");
        {
            Window closing(root, args[1]);
            select(closing, lib.games().first().name);
            closing.findChild<QAction *>("listHookAction")->trigger();
            check(closing.findChild<QProcess *>("lunaHookManager"), "window closes during tool lookup");
        }
        monitorTest(lib, lib.game(game.id), args.at(2));
        return 0;
    } catch(const std::exception &e) {std::fprintf(stderr,"FAIL: %s\n",e.what());return 1;}
}
