// Sends one text event per stdin line for the optional browser integration test.
#include "text_websocket.h"
#include <QtCore/qcoreapplication.h>
#include <QtCore/qtimer.h>
#include <poll.h>
#include <unistd.h>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    novelty::TextWebSocketServer server;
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
            } else server.broadcast(QString::fromUtf8(line));
        }
    });
    return app.exec();
}
