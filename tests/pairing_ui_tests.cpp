#include "window.h"
#include "app_settings.h"
#include "lan_workers.h"
#include <QtCore/qdir.h>
#include <QtCore/qtemporarydir.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qmessagebox.h>
#include <QtNetwork/qtcpserver.h>
#include <cstdio>

using namespace novelty;

static void require(bool ok, const char *why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::_Exit(1); }
}
static void waitFor(const std::function<bool()> &ready, const char *why) {
    QElapsedTimer clock; clock.start();
    while (!ready() && clock.elapsed() < 5000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    require(ready(), why);
}
template<class T> T *control(QObject &parent, const char *name) {
    auto item = parent.findChild<T *>(name);
    require(item != nullptr, name);
    return item;
}

// Use two real modal dialogs, including their TLS listeners and device stores.
static void pairScreen(Window &window, const std::function<void(QDialog &)> &inspect) {
    QTimer::singleShot(0, &window, [&] {
        auto devices = control<QDialog>(window, "devicesDialog");
        QTimer::singleShot(0, devices, [&] {
            auto pair = control<QDialog>(window, "pairDeviceDialog");
            inspect(*pair);
            pair->reject();
        });
        control<QPushButton>(*devices, "pairDevice")->click();
        devices->reject();
    });
    window.devices();
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    require(tmp.isValid(), "temporary root");
    qputenv("NOVELTY_TEST_APP_DATA_DIR", QFile::encodeName(tmp.path() + "/app"));
    setAppSetting("autoGeUpdates", false);
    QDir().mkpath(tmp.path() + "/a");
    QDir().mkpath(tmp.path() + "/b");
    Library a(tmp.path() + "/a"), b(tmp.path() + "/b");
    Window first(a.root()), second(b.root());
    first.show(); second.show();
    for (bool confirm : {false, true}) {
        pairScreen(first, [&](QDialog &host) {
            pairScreen(second, [&](QDialog &guest) {
                control<QLineEdit>(guest, "pairingHost")->setText("127.0.0.1");
                control<QLineEdit>(guest, "pairingPeerPort")->setText(host.property("pairingPort").toString());
                control<QPushButton>(guest, "pairingConnect")->click();
                auto phrase = control<QLabel>(host, "pairingPhrase");
                auto digits = control<QLineEdit>(guest, "pairingCode");
                auto submit = control<QPushButton>(guest, "approvePairing");
                auto approve = control<QPushButton>(host, "approvePairing");
                waitFor([&] { return phrase->isVisible() && digits->isEnabled(); }, "code entry");
                const auto code = phrase->text().remove(' ');
                require(code.size() == 6 && !approve->isVisible(), "six digits and no premature approval");
                digits->setText(code == "000000" ? "000001" : "000000");
                submit->click();
                require(control<QLabel>(guest, "pairingStatus")->text().contains("does not match"), "wrong code");
                digits->setText(code);
                submit->click();
                waitFor([&] { return approve->isVisible() && approve->isEnabled(); }, "host approval");
                require(trustedPeers(a).isEmpty() && trustedPeers(b).isEmpty(), "premature trust");
                if (!confirm) return;
                approve->click();
                waitFor([&] {
                    return trustedPeers(a).size() == 1 && trustedPeers(b).size() == 1 &&
                        trustedPeers(a).first().port == dynamic_cast<PeerService *>(control<QThread>(second, "peerService"))->serverPort() &&
                        trustedPeers(b).first().port == dynamic_cast<PeerService *>(control<QThread>(first, "peerService"))->serverPort();
                }, "both sides must store service endpoints");
            });
        });
        require(trustedPeers(a).size() == int(confirm) && trustedPeers(b).size() == int(confirm), "cancellation and retry");
    }
    QTimer::singleShot(0, &first, [&] {
        auto dialog = control<QDialog>(first, "devicesDialog");
        auto list = control<QListWidget>(*dialog, "trustedDevices");
        const auto servicePort = trustedPeers(a).first().port;
        QTcpServer reserve;
        require(reserve.listen(QHostAddress::LocalHost, 0), "unused port");
        const auto closedPort = reserve.serverPort();
        reserve.close();
        for (const auto port : {closedPort, servicePort}) {
            list->setCurrentRow(0);
            QTimer::singleShot(0, dialog, [=] {
                auto edit = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                require(edit != nullptr, "reconnect dialog");
                control<QLineEdit>(*edit, "reconnectPort")->setText(QString::number(port));
                edit->accept();
            });
            bool rejected = false;
            QTimer alerts;
            QObject::connect(&alerts, &QTimer::timeout, dialog, [&] {
                if (auto warning = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    rejected = true;
                    warning->accept();
                }
            });
            alerts.start(10);
            control<QPushButton>(*dialog, "reconnectDevice")->click();
            require(rejected == (port == closedPort) && trustedPeers(a).first().port == servicePort,
                    "reconnect must only remember verified endpoints");
        }
        list->setCurrentRow(0);
        control<QPushButton>(*dialog, "revokeDevice")->click();
        require(trustedPeers(a).isEmpty() && trustedPeers(b).size() == 1, "local revocation");
        dialog->reject();
    });
    first.devices();
    std::puts("PASS: pairing screens, wrong code, cancellation, confirmation, reconnect and revocation");
}
