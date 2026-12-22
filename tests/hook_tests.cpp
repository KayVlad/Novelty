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
#include <QtCore/qjsonarray.h>
#include <QtGui/qclipboard.h>
#include <QtGui/qguiapplication.h>
#include <QtNetwork/qtcpsocket.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qtableview.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qlineedit.h>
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
const QString maitetsu = "「砂撒きを確認。……粘着力の増加は確認できず。脱線の危険があります。速度低減を進言します」";
QString mixedRedraws(const QString &line, qsizetype start = -1) {
    QString result;
    for (qsizetype length = start < 0 ? line.size() - 10 : start; length <= line.size(); ++length) {
        const auto frame = line.left(length);
        for (auto ch : frame) { result += ch; result += ch; }
        result += frame;
    }
    return result + line;
}
void pipelineAndWebSocketTest() {
    check(cleanHookText("\r\n\uFEFF　春の風が吹いた。\x01\r\n", false) == "　春の風が吹いた。", "control/BOM normalization");
    check(cleanHookText("ここんんににちちはは", true) == "こんにちは", "uniform char repeat removal");
    check(cleanHookText("ゆっくり", true) == "ゆっくり", "natural Japanese preserved");
    check(cleanHookText("春の風が吹いた。春の風が吹いた。", true) == "春の風が吹いた。", "cyclic phrase repeat removal");
    check(cleanHookText("台詞\n台詞", true) == "台詞", "duplicate line repeat removal");
    const QString dialogue = "「粘着力が著しく低下しています。砂撒きを進言します」";
    QString redraws;
    for (qsizetype i = 1; i <= dialogue.size(); ++i) redraws += dialogue.left(i);
    check(cleanHookText(redraws, true) == dialogue, "Maitetsu packed progressive redraws");
    check(cleanHookText(redraws, false) == redraws, "raw redraws available with cleanup off");
    check(cleanHookText(redraws.left(1) + redraws.mid(3) + dialogue, true) == dialogue,
          "skipped redraw and duplicate completed frame");
    check(cleanHookText("「「ま「まま「ままま「ままま待って！」", true) == "「ままま待って！」",
          "intentional stutter inside redraws");
    check(cleanHookText(mixedRedraws(maitetsu), true) == maitetsu, "Maitetsu doubled and ordinary redraws");
    check(cleanHookText(mixedRedraws(maitetsu, 1), true) == maitetsu, "mixed redraws from first character");
    check(cleanHookText(mixedRedraws(maitetsu, maitetsu.size()-1), true) == maitetsu, "mixed redraws in short final buffer");
    check(cleanHookText("「砂「砂撒「砂撒き「砂撒きを「砂撒きを確認。」「別の台詞」", true).endsWith("「別の台詞」"),
          "unrelated sentence preserved");
    check(processHookText("「%l砂撒き;砂撒き%l;を確認。……%l粘着;粘着%l;力」", {}) == "「砂撒きを確認。……粘着力」",
          "KiriKiri annotated dialogue");
    check(processHookText("｜春《はる》の[ruby text=\"かぜ\"]風", {}) == "春の風", "ruby annotations");
    const QString ruby = "｜七海《ななみ》と[eruby text=\"そら\" str=\"空\"]";
    check(processHookText(ruby, {}) == "七海と空" &&
          hookReadings(ruby, "七海と空") == QJsonObject{{"七海","ななみ"},{"空","そら"}}, "game readings");
    check(hookReadings(ruby, "七海と七海").isEmpty(), "ignore ambiguous or removed bases");
    HookFilters filters;
    filters.find = "^(.*)！$"; filters.regex = true; filters.replacement = "\\1。";
    check(processHookText("こんにちは！", filters) == "こんにちは。", "regex capture replacement");
    QString error;
    filters.find = "(";
    check(processHookText("日本語", filters, &error) == "日本語" && !error.isEmpty(), "invalid pattern keeps input");
    for (const auto *line : {"「あ、あ、あの！」", "「まだ」「まだまだ」「まだまだだ」", "「春「春の「違う文」"})
        check(cleanHookText(line, true) == line, "preserve ordinary repetition and incomplete matches");
    check(mergeHookChunk("「春", "「春の風") == "「春の風", "cumulative chunk merge");
    check(mergeHookChunk("春の風が", "風が吹いた。") == "春の風が吹いた。", "overlapping chunk merge");
    check(mergeHookChunk("春", "の風") == "春の風", "sequential chunk merge");
    check(hookStreamPreview("一行目\n二行目", 20) == "一行目 二行目", "single-line preview");
    check(!hookDialogueScore({"Save", "Load", "Options"}) &&
          !hookDialogueScore({"Where are you?", "Where are you?", "Where are you?"}), "no menu or repeated suggestion");
    check(hookDialogueScore({"Where are you?", "I'm here!", "I see you."}) > 0, "dialogue suggestion across languages");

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

    // The local page gets a replay. External WebSocket clients below still
    // receive only live, plain text, even when there is already some history.
    ws.broadcast("前の行");
    const auto host = "127.0.0.1:" + QByteArray::number(ws.port());
    for (const bool local : {false, true}) {
        QTcpSocket reader;
        reader.connectToHost(QHostAddress::LocalHost, ws.port());
        check(reader.waitForConnected(), "reader connection");
        const auto origin = local ? "http://" + host : QByteArray("https://example.org");
        reader.write("GET /reader HTTP/1.1\r\nHost: " + host + "\r\nOrigin: " + origin +
                     "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
        reader.flush();
        QByteArray response;
        check(waitFor([&] {
            response.append(reader.readAll());
            return local ? response.contains("前の行") : response.contains("403 Forbidden");
        }), "reader history is restricted to the built-in page");
        if (local) {
            check(response.contains("\"session\":") && response.contains("\"id\":1"), "reader replay has an identity");
            reader.disconnectFromHost();
            check(waitFor([&] { return ws.clientCount() == 0; }), "reader disconnected");
        } else check(!response.contains("前の行"), "no replay on foreign origin");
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
    auto *deepL = view.findChild<QPushButton *>("hookDeepL");
    check(deepL && deepL->isEnabled(), "DeepL available for browser session");
    deepL->click();
    auto *dialog = view.findChild<QDialog *>();
    check(dialog && dialog->findChild<QLineEdit *>()->echoMode() == QLineEdit::Password, "DeepL masks the key");
    dialog->reject();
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
    send({{"event","thread"},{"name","DialogueA"},{"hookcode","fixture-a"},{"key","42:a"},{"pid",42}});
    // Lamune's encoding detector emits these lines between ordinary JSON events.
    socket.write("0.333333 SHIFT_JIS 932\r\n0.750000 BIG5 950\r\n");
    send({{"event","thread"},{"name","DialogueB"},{"key","42:b"},{"pid",42}});
    send({{"event","info"},{"text","Diagnostic output"}});
    for(int i=0;i<220;++i) send({{"event","text"},{"text",QString("日本語 %1").arg(i)},{"key","42:b"},{"pid",42}});
    for (const auto *line : {"「ここにいるよ。」", "「そこにいるの？」", "「ここに来て！」", "別の台詞"})
        send({{"event","text"},{"text",line},{"key","42:a"},{"pid",42}});
    check(waitFor([&]{return streams->count()==2;}),"encoding diagnostics do not interrupt stream discovery");
    check(latest->toPlainText().isEmpty(),"manual selection");
    check(waitFor([&]{return streams->item(1)->text().contains("日本語 219");}), "live stream preview");
    check(waitFor([&]{return streams->item(0)->text().contains("Recommended");}) &&
          streams->currentRow() == -1, "recommendation does not select a stream");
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
    const auto presetPath = root + "/.novelty/installations/one/hook-prefs.json";
    check(!QFileInfo::exists(presetPath), "switching streams does not save a preset");
    flushBox->setCurrentIndex(flushBox->findData(300));
    view.findChild<QPushButton *>("hookSavePreset")->click();
    check(readJson(presetPath)["hook_code"] == "fixture-a", "preset includes hook identity");
    streams->setCurrentRow(1);
    check(readJson(presetPath)["preferred_stream_name"] == "DialogueA", "preview preserves preset");
    streams->setCurrentRow(0);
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
    int pid=0;
    check(!decodeTextEvent("0.333333 SHIFT_JIS 932\r\n",pid), "encoding guess cannot precede target identification");
    pid=42;
    auto guess=decodeTextEvent("1.000000 UTF-8 65001\n",pid);
    check(guess && guess->kind==TextEventKind::Ignore && pid==42, "encoding guess ignored without changing target");
    check(!decodeTextEvent("0.333333 SHIFT_JIS 932 extra\r\n",pid) &&
          !decodeTextEvent("not a diagnostic\n",pid) &&
          !decodeTextEvent("{\"event\":\"text\",\n",pid), "invalid helper events still rejected");
    check(!decodeTextEvent("{\"event\":\"text\",\"pid\":41,\"key\":\"41:a\",\"text\":\"x\"}",pid),"wrong PID rejected");
    check(!decodeTextEvent(QByteArray(33000,'a'),pid) && !decodeTextEvent(QByteArray(1,char(255)),pid),"frame and Unicode validation");
    view.finish();
    check(view.webSocketPort() == 0 && waitFor([&] { return wsClient.state() == QAbstractSocket::UnconnectedState; }),
          "ending capture releases port and old reader");
    check(!loadAppSettings()["hookCleanRepeats"].toBool() && loadAppSettings()["hookFlushMs"].toInt() == 0,
          "game-specific processing does not overwrite global defaults");

    // Verify per-game remembered stream auto-selection on next launch.
    {
        HookInspector second(root, "one", "Fixture", nullptr);
        check(second.webSocketPort() == freePort, "next game can open the same reader port");
        check(second.findChild<QComboBox *>("hookFlushMs")->currentData().toInt() == 300 &&
              second.findChild<QCheckBox *>("hookCleanRepeats")->isChecked(), "preset restores delay and filter");
        auto req2 = readJson(hookDirectory(second.session()) + "/request.json");
        QTcpSocket s2; s2.connectToHost(QHostAddress::LocalHost, req2["port"].toInt());
        check(s2.waitForConnected(), "second inspector connect");
        auto send2 = [&](QJsonObject o) { s2.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'); s2.flush(); };
        send2({{"event","hello"},{"token",req2["token"]}});
        check(waitFor([&] { return s2.canReadLine(); }), "second auth");
        s2.readLine();
        send2({{"event","target"},{"pid",99},{"controls",true}});
        send2({{"event","ready"},{"flushMs",100},{"codepage",932}});
        send2({{"event","attached"},{"pid",99}});
        check(waitFor([&] { return s2.canReadLine(); }) && s2.readLine() == "flush 300\n", "native line delay");
        send2({{"event","thread"},{"name","DialogueA"},{"hookcode","fixture-b"},{"key","99:x"},{"pid",99}});
        send2({{"event","thread"},{"name","DialogueA"},{"hookcode","fixture-a"},{"key","99:y"},{"pid",99}});
        auto *s2Streams = second.findChild<QListWidget *>("hookStreams");
        check(waitFor([&] { return s2Streams->currentRow() == 1; }), "preset distinguishes same-name streams");
        second.show();
        second.close();
        send2({{"event","text"},{"text","「待って！」"},{"key","99:y"},{"pid",99}});
        send2({{"event","text"},{"text","彼は走った。"},{"key","99:y"},{"pid",99}});
        auto *recent = second.findChild<QPlainTextEdit *>("hookHistory");
        check(waitFor([&] { return recent->toPlainText() == "「待って！」\n彼は走った。"; }),
              "hidden selector captures separate native sentences");
        second.show();
        second.findChild<QPushButton *>("hookAdvanced")->click();
        second.findChild<QPushButton *>("hookCopyCode")->click();
        check(QGuiApplication::clipboard()->text() == "fixture-a", "copy selected hook code");
        recent->selectAll();
        const auto selection = recent->textCursor().selectedText();
        send2({{"event","text"},{"text","また明日。"},{"key","99:y"},{"pid",99}});
        check(waitFor([&] { return recent->toPlainText().endsWith("また明日。"); }) &&
              recent->textCursor().selectedText() == selection, "new dialogue preserves history selection");
        send2({{"event","text"},{"text","「「粘着「粘着力「粘着力が「粘着力が低い。」"},{"key","99:y"},{"pid",99}});
        check(waitFor([&] { return recent->toPlainText().endsWith("「粘着力が低い。」"); }) &&
              !recent->toPlainText().contains("「「粘着"), "native redraws cleaned before display");
        second.findChild<QComboBox *>("hookCodePage")->setCurrentIndex(1);
        second.findChild<QPushButton *>("hookPcHooks")->click();
        second.findChild<QLineEdit *>("hookCode")->setText("example");
        second.findChild<QPushButton *>("hookInsert")->click();
        for (auto line : {"codepage 65001\n", "pchooks\n", "insert example\n"})
            check(waitFor([&] { return s2.canReadLine(); }) && s2.readLine() == line, "private control delivery");
        send2({{"event","attach_error"},{"pid",99},{"text","Bad code"}});
        send2({{"event","thread"},{"name","DialogueA"},{"hookcode","fixture-a"},{"key","99:z"},{"pid",99}});
        check(waitFor([&] { return s2Streams->count() == 3; }) && s2Streams->currentRow() == -1,
              "rejected code leaves capture active and ambiguous preset falls back to manual");
        s2Streams->setCurrentRow(0);
        send2({{"event","thread"},{"name","DialogueA"},{"hookcode","fixture-a"},{"key","99:w"},{"pid",99}});
        check(waitFor([&] { return s2Streams->count() == 4; }) && s2Streams->currentRow() == 0, "manual selection wins");
        second.findChild<QPushButton *>("hookForgetPreset")->click();
        check(!QFileInfo::exists(presetPath), "forget preset");
        second.findChild<QPushButton *>("hookStop")->click();
        check(second.webSocketPort() == 0, "explicit stop releases reader");
    }
    // Same hook code, different contexts. Restore in the original output
    // order even when the new process creates the streams in reverse order.
    for (int pass = 0; pass < 2; ++pass) {
        HookInspector selector(root, "one", "Maitetsu", nullptr);
        auto request = readJson(hookDirectory(selector.session()) + "/request.json");
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, request["port"].toInt());
        check(client.waitForConnected(), "selector connection");
        auto send = [&](QJsonObject message) {
            client.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
            client.flush();
        };
        auto list = selector.findChild<QListWidget *>("hookStreams");
        auto combine = selector.findChild<QCheckBox *>("hookCombine");
        auto latest = selector.findChild<QPlainTextEdit *>("hookLatest");
        const int pid = 123 + pass;
        auto event = [&](QString type, QString context, QString text = {}) {
            send({{"event",type},{"pid",pid},{"key",QString::number(pid)+":"+context},
                  {"name","KiriKiriZ"},{"hookcode","example"},{"text",text},
                  {"ctx",(pass ? "bbaa" : "ccee") + context},{"ctx2","a"}});
        };
        send({{"event","hello"},{"token",request["token"]}});
        check(waitFor([&]{return client.canReadLine();}), "selector authentication");
        client.readLine();
        send({{"event","target"},{"pid",pid},{"controls",true}});
        send({{"event","ready"},{"flushMs",100},{"codepage",932}});
        send({{"event","connected"},{"pid",pid}});
        send({{"event","attached"},{"pid",pid}});
        check(waitFor([&]{return client.canReadLine();}) && client.readLine()=="flush 1\n","native minimum delay");
        if (!pass) {
            selector.findChild<QLineEdit *>("hookCode")->setText("example");
            selector.findChild<QPushButton *>("hookInsert")->click();
        }
        check(waitFor([&]{return client.canReadLine();}) && client.readLine()=="insert example\n",
              "working custom hook inserted on first launch and restored on second");
        event("thread",pass ? "2222" : "1111");
        event("thread","3333");
        event("thread",pass ? "1111" : "2222");
        check(waitFor([&]{return list->count()==3;}),"all candidate streams");
        check(list->item(1)->text().contains("3333:a"),"visible hook context");
        if (!pass) {
            selector.findChild<QCheckBox *>("hookCleanRepeats")->setChecked(true);
            list->setCurrentRow(0);
            combine->setChecked(true);
            list->item(2)->setCheckState(Qt::Checked);
            list->setCurrentRow(2);
        }
        check(combine->isChecked() && list->item(pass ? 2 : 0)->text().startsWith("1. ") &&
              list->item(pass ? 0 : 2)->text().startsWith("2. ") && list->item(1)->checkState()==Qt::Unchecked,
              "checked order matches saved contexts");
        auto *clipboard = QGuiApplication::clipboard();
        clipboard->clear();
        event("text","3333","other text");
        event("text","2222",mixedRedraws(maitetsu));
        event("text","1111","レイルロオド");
        const auto expected = QString("レイルロオド\n")+maitetsu;
        check(waitFor([&]{ return clipboard->text()==expected; }),"ordered merged speaker and clean dialogue");
        check(latest->toPlainText()==maitetsu,"single processed preview");
        auto raw = selector.findChild<QCheckBox *>("hookRaw");
        raw->setChecked(true);
        check(latest->toPlainText()==mixedRedraws(maitetsu),"raw preview");
        raw->setChecked(false);
        auto search = selector.findChild<QLineEdit *>("hookSearch");
        search->setText("脱線の危険");
        check(list->item(1)->isHidden() && !list->currentItem()->isHidden(), "filter by dialogue");
        search->clear();
        check(!list->item(1)->isHidden(),"restore list");
        if (!pass) {
            selector.findChild<QPushButton *>("hookSavePreset")->click();
            check(readJson(presetPath)["streams"].toArray().size()==2,"save ordered group");
        }
        list->setCurrentRow(1);
        event("text","1111","レイルロオド");
        event("text","2222","「了解。」");
        check(waitFor([&]{return clipboard->text()=="レイルロオド\n「了解。」";}),
              "preview keeps active group and repeated speaker");
        bool processed = false;
        QTimer::singleShot(0, &selector, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->findChild<QLineEdit *>("hookFind")->setText("other ");
            processed = dialog->findChild<QPlainTextEdit *>("hookProcessedPreview")->toPlainText()=="text";
            dialog->accept();
        });
        selector.findChild<QPushButton *>("hookProcessing")->click();
        check(processed && latest->toPlainText()=="text","live filter preview");
        check(clipboard->text()=="レイルロオド\n「了解。」","preview never sends text");
        if (pass) selector.findChild<QPushButton *>("hookForgetPreset")->click();
        check(!client.canReadLine(),"connected and attached do not insert twice");
        selector.finish();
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
    if (qgetenv("NOVELTY_LUNAHOST") == "direct") {
        create(tools + "/LunaSubprocess32.exe");
        create(tools + "/LunaSubprocess64.exe");
    } else create(tools + "/kimochi-hookd-x64.exe");
    for (const QString &name : QStringList{"LunaHost64.dll", "LunaHook64.dll",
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
        check(!QFileInfo::exists(lib.prefix(game.id)) && !QFileInfo::exists(appDataDirectory()+"/tools/lunahook") &&
              !QFileInfo::exists(appDataDirectory()+"/tools/lunahost"),"first-use cancellation preserves prefix and stores");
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
