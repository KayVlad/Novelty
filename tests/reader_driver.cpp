// Sends one text event per stdin line for the optional browser integration test.
#include "text_websocket.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qtimer.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qjsonarray.h>
#include <QtNetwork/qnetworkreply.h>
#include <poll.h>
#include <unistd.h>
#include <cstdio>
#include <algorithm>

// Never contact a translation service in tests, even on a developer's machine.
class TestReply : public QNetworkReply {
    QByteArray data_ = R"({"translations":[{"text":"The moon lights the sea."}]})";
public:
    TestReply(int status, QObject *parent) : QNetworkReply(parent) {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        open(ReadOnly);
        QTimer::singleShot(20, this, [this] { setFinished(true); emit finished(); });
    }
    void abort() override { setFinished(true); emit finished(); }
    qint64 readData(char *dest, qint64 size) override {
        if (data_.isEmpty()) return -1;
        const auto n = std::min<qint64>(size, data_.size());
        std::copy_n(data_.constData(), n, dest);
        data_.remove(0, n);
        return n;
    }
};

class TestNetwork : public QNetworkAccessManager {
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *out) override {
        const auto body = QJsonDocument::fromJson(out->readAll()).object();
        if (op != PostOperation || request.url() != QUrl("https://api-free.deepl.com/v2/translate") ||
            request.rawHeader("Authorization") != "DeepL-Auth-Key fake:fx" ||
            body["source_lang"] != "JA" || body["text"].toArray() != QJsonArray{"月が海を照らす。"}) {
            qFatal("Unexpected translation request");
        }
        return new TestReply(body["target_lang"] == "EN-US" ? 200 : 456, this);
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    TestNetwork network;
    novelty::TextWebSocketServer server(nullptr, &network);
    if (!server.start(0, nullptr, "夏の便り")) return 1;
    std::printf("%d\n", server.port());
    std::fflush(stdout);
    QByteArray pending;
    QTimer input; input.start(10);
    QObject::connect(&input, &QTimer::timeout, [&] {
        pollfd pipe{STDIN_FILENO, POLLIN, 0};
        if (::poll(&pipe, 1, 0) <= 0) return;
        char bytes[8192];
        const auto count = ::read(STDIN_FILENO, bytes, sizeof bytes);
        if (count <= 0) { app.quit(); return; }
        pending.append(bytes, count);
        while (pending.contains('\n')) {
            const auto end = pending.indexOf('\n');
            const auto line = pending.first(end);
            pending.remove(0, end + 1);
            if (line == "/new") {
                const auto port = server.port();
                if (!server.start(port, nullptr, "New session")) app.exit(1);
            } else if (line == "/deepl") server.setDeepLKey("fake:fx");
            else if (line == "/ruby") server.broadcast("七海", {{"七海","ななみ"}});
            else server.broadcast(QString::fromUtf8(line));
        }
    });
    return app.exec();
}
