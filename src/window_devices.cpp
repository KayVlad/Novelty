#include "window_internal.h"

namespace novelty {
namespace {
QStringList localLanAddresses() {
    QStringList addresses;
    ifaddrs *interfaces = nullptr;
    if (::getifaddrs(&interfaces) != 0) return addresses;
    for (auto entry = interfaces; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET) continue;
        char text[INET_ADDRSTRLEN] = {};
        auto address = reinterpret_cast<sockaddr_in *>(entry->ifa_addr);
        if (::inet_ntop(AF_INET, &address->sin_addr, text, sizeof(text)) &&
            QString::fromLatin1(text) != "127.0.0.1") addresses.append(QString::fromLatin1(text));
    }
    ::freeifaddrs(interfaces);
    addresses.removeDuplicates();
    return addresses;
}
}
void Window::devices() {
    if (!library_ || !rootAvailable()) { message("Choose an available Games folder first."); return; }
    try { ensureDeviceIdentity(*library_); }
    catch (const std::exception &e) { message(QString::fromUtf8(e.what())); return; }
    QDialog dialog(this); dialog.setObjectName("devicesDialog"); dialog.setWindowTitle("Devices"); dialog.resize(580, 440);
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
    QVBoxLayout *thisDeviceBody = nullptr;
    layout->addWidget(sectionCard("This device", &dialog, &thisDeviceBody));
    auto own = new QLabel(QSysInfo::machineHostName(), &dialog);
    own->setStyleSheet("font-size: 14px; font-weight: 600; color: #eef5ff;");
    own->setToolTip(ensureDeviceIdentity(*library_).fingerprint);
    own->setWordWrap(true); own->setTextInteractionFlags(Qt::TextSelectableByMouse); thisDeviceBody->addWidget(own);
    auto syncAddress = new QLabel(saveListener_ ?
        "Game transfers and save sync use port " + QString::number(saveListener_->serverPort()) :
        lanListenIssue_, &dialog);
    syncAddress->setProperty("muted", true);
    syncAddress->setWordWrap(true); syncAddress->setTextInteractionFlags(Qt::TextSelectableByMouse);
    thisDeviceBody->addWidget(syncAddress);

    QVBoxLayout *trustedBody = nullptr;
    layout->addWidget(sectionCard("Trusted devices", &dialog, &trustedBody), 1);
    auto list = new QListWidget(&dialog); list->setObjectName("trustedDevices"); trustedBody->addWidget(list, 1);
    auto emptyHint = new QLabel("No paired devices yet. Click Pair device… to connect a nearby Steam Deck or PC on your LAN.", &dialog);
    emptyHint->setProperty("muted", true); emptyHint->setWordWrap(true);
    emptyHint->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    trustedBody->addWidget(emptyHint, 1);
    auto render = [&] {
        list->clear();
        for (const auto &peer : trustedPeers(*library_)) {
            auto item = new QListWidgetItem(peer.name + " — " + peer.fingerprint.left(12) + "…" +
                (peer.address.isEmpty() ? QString() : " · " + peer.address + ':' + QString::number(peer.port)), list);
            item->setData(Qt::UserRole, peer.fingerprint);
            item->setToolTip(peer.fingerprint);
        }
        const bool hasPeers = list->count() > 0;
        list->setVisible(hasPeers);
        emptyHint->setVisible(!hasPeers);
    };
    try { render(); } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); return; }
    auto actions = new QHBoxLayout; actions->setSpacing(8);
    auto pairButton = new QPushButton("Pair device…", &dialog); markPrimary(pairButton);
    auto revokeButton = new QPushButton("Revoke selected", &dialog); markDanger(revokeButton); revokeButton->setEnabled(false);
    actions->addWidget(pairButton); actions->addWidget(revokeButton); actions->addStretch(); trustedBody->addLayout(actions);
    connect(list, &QListWidget::itemSelectionChanged, &dialog,
            [=] { revokeButton->setEnabled(list->currentItem() != nullptr); });
    connect(revokeButton, &QPushButton::clicked, &dialog, [&, this] {
        if (!list->currentItem()) return;
        try { revokePeer(*library_, list->currentItem()->data(Qt::UserRole).toString()); render(); refreshPeerGames(); }
        catch (const std::exception &e) { QMessageBox::warning(&dialog, "Cannot revoke device", QString::fromUtf8(e.what())); }
    });
    connect(pairButton, &QPushButton::clicked, &dialog, [&, this] {
        QDialog pair(&dialog); pair.setObjectName("pairDeviceDialog"); pair.setWindowTitle("Pair a LAN device"); pair.resize(560, 480);
        pair.setStyleSheet(R"(
            QLabel#pairingPhrase {
                background: #0c1829; border: 1px solid #2a496e; border-radius: 8px;
                padding: 12px 16px; color: #eef5ff; font-size: 13px;
            }
            QLabel#pairingPhrase[codeActive="true"] {
                font-family: monospace; font-size: 30px; font-weight: 700; letter-spacing: 6px;
                color: #8fd1ff; border-color: #4f8bc2; background: #0e2038;
            }
            QLineEdit#pairingCode {
                font-family: monospace; font-size: 22px; font-weight: 700; letter-spacing: 6px;
                padding: 8px 14px; max-width: 220px;
            }
        )");
        auto column = new QVBoxLayout(&pair); column->setContentsMargins(18, 16, 18, 16); column->setSpacing(12);
        LanListener listener(*library_, true, &pair);
        if (!listener.listen(QHostAddress::AnyIPv4, 0)) {
            QMessageBox::warning(&pair, "Cannot pair", "Cannot listen for LAN peers: " + listener.errorString()); return;
        }
        auto addresses = localLanAddresses();
        auto local = new QLabel(QSysInfo::machineHostName() + "  ·  " +
            (addresses.isEmpty() ? QString("Check network IP") : addresses.join(", ")) +
            "  ·  port " + QString::number(listener.serverPort()), &pair);
        local->setTextInteractionFlags(Qt::TextSelectableByMouse); local->setWordWrap(true);
        local->setStyleSheet("background: #10243b; border: 1px solid #26486d; border-left: 3px solid #62a4dc; border-radius: 6px; padding: 7px 11px; color: #c9def3; font-size: 12.5px;");
        column->addWidget(local);

        QVBoxLayout *connectBody = nullptr;
        column->addWidget(sectionCard("1. Connect (on one device)", &pair, &connectBody));
        auto instructions = new QLabel("Open Pair device… on both devices, then connect from one side:", &pair);
        instructions->setProperty("muted", true); instructions->setWordWrap(true); connectBody->addWidget(instructions);
        auto row = new QHBoxLayout; row->setSpacing(8);
        auto host = new QLineEdit(&pair); host->setPlaceholderText("Other device's LAN IP (e.g. 192.168.1.20)");
        auto port = new QLineEdit(QString::number(listener.serverPort()), &pair);
        port->setValidator(new QIntValidator(1, 65535, port)); port->setMaximumWidth(84);
        auto connectButton = new QPushButton("Connect", &pair); markPrimary(connectButton);
        row->addWidget(host, 1); row->addWidget(port); row->addWidget(connectButton); connectBody->addLayout(row);
        auto discovered = new QListWidget(&pair); discovered->setObjectName("discoveredPairingDevices");
        discovered->setMaximumHeight(82); discovered->hide(); connectBody->addWidget(discovered);
        auto discoveryNote = new QLabel("Looking for nearby pairing screens…", &pair);
        discoveryNote->setProperty("muted", true); discoveryNote->setWordWrap(true); connectBody->addWidget(discoveryNote);

        QTimer beacon(&pair), discoveryPoll(&pair);
        const auto ownSession = newDiscoverySessionId();
        const int discoveryFd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        int enabled = 1;
        sockaddr_in discoveryAddress{};
        discoveryAddress.sin_family = AF_INET; discoveryAddress.sin_port = htons(38374);
        discoveryAddress.sin_addr.s_addr = htonl(INADDR_ANY);
        const bool discoveryReady = discoveryFd >= 0 &&
            ::setsockopt(discoveryFd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) == 0 &&
            ::setsockopt(discoveryFd, SOL_SOCKET, SO_BROADCAST, &enabled, sizeof(enabled)) == 0 &&
            ::bind(discoveryFd, reinterpret_cast<sockaddr *>(&discoveryAddress), sizeof(discoveryAddress)) == 0;
        if (discoveryReady) {
            beacon.setInterval(2000);
            auto announce = [&] {
                const auto bytes = encodeDiscoveryAnnouncement({ownSession, listener.serverPort()});
                sockaddr_in broadcast{}; broadcast.sin_family = AF_INET; broadcast.sin_port = htons(38374);
                broadcast.sin_addr.s_addr = htonl(INADDR_BROADCAST);
                ::sendto(discoveryFd, bytes.constData(), size_t(bytes.size()), 0,
                         reinterpret_cast<sockaddr *>(&broadcast), sizeof(broadcast));
            };
            connect(&beacon, &QTimer::timeout, &pair, announce);
            discoveryPoll.setInterval(250);
            connect(&discoveryPoll, &QTimer::timeout, &pair, [&] {
                for (;;) {
                    QByteArray bytes(64, Qt::Uninitialized); sockaddr_in sender{}; socklen_t senderSize = sizeof(sender);
                    const auto size = ::recvfrom(discoveryFd, bytes.data(), size_t(bytes.size()), 0,
                                                reinterpret_cast<sockaddr *>(&sender), &senderSize);
                    if (size < 0) { if (errno == EINTR) continue; break; }
                    if (size > bytes.size() || sender.sin_family != AF_INET ||
                        (ntohl(sender.sin_addr.s_addr) >> 24) == 127) continue;
                    char addressBuffer[INET_ADDRSTRLEN];
                    if (!::inet_ntop(AF_INET, &sender.sin_addr, addressBuffer, sizeof(addressBuffer))) continue;
                    bytes.resize(size);
                    DiscoveryAnnouncement item;
                    if (!decodeDiscoveryAnnouncement(bytes, item) || item.sessionId == ownSession) continue;
                    const auto address = QString::fromLatin1(addressBuffer);
                    bool found = false;
                    for (int i = 0; i < discovered->count(); ++i)
                        if (discovered->item(i)->data(Qt::UserRole).toByteArray() == item.sessionId) {
                            discovered->item(i)->setText("Nearby: " + address + ':' + QString::number(item.port));
                            discovered->item(i)->setData(Qt::UserRole + 1, address);
                            discovered->item(i)->setData(Qt::UserRole + 2, int(item.port));
                            found = true; break;
                        }
                    if (!found && discovered->count() < 16) {
                        auto row = new QListWidgetItem("Nearby: " + address + ':' + QString::number(item.port), discovered);
                        row->setData(Qt::UserRole, item.sessionId);
                        row->setData(Qt::UserRole + 1, address); row->setData(Qt::UserRole + 2, int(item.port));
                        discovered->show();
                        discoveryNote->setText("Select a nearby device above, then click Connect:");
                    }
                }
            });
            connect(discovered, &QListWidget::itemSelectionChanged, &pair, [&] {
                if (const auto selected = discovered->currentItem()) {
                    host->setText(selected->data(Qt::UserRole + 1).toString());
                    port->setText(QString::number(selected->data(Qt::UserRole + 2).toInt()));
                }
            });
            discoveryPoll.start(); beacon.start(); announce();
        } else discoveryNote->setText("Enter the other device's IP address and port above.");

        QVBoxLayout *verifyBody = nullptr;
        column->addWidget(sectionCard("2. Verify code", &pair, &verifyBody));
        auto state = new QLabel("Waiting for connection…", &pair); state->setProperty("muted", true);
        state->setTextFormat(Qt::PlainText); state->setWordWrap(true); verifyBody->addWidget(state);
        auto phrase = new QLabel("Waiting for a device…", &pair); phrase->setObjectName("pairingPhrase");
        phrase->setAlignment(Qt::AlignCenter);
        phrase->setTextInteractionFlags(Qt::TextSelectableByMouse); phrase->setWordWrap(true);
        phrase->hide(); verifyBody->addWidget(phrase);
        auto code = new QLineEdit(&pair); code->setObjectName("pairingCode"); code->setMaxLength(6);
        code->setAlignment(Qt::AlignCenter);
        code->setPlaceholderText("000000"); code->setValidator(new QIntValidator(0, 999999, code));
        code->hide(); verifyBody->addWidget(code, 0, Qt::AlignHCenter);
        auto checkedCode = new QCheckBox("Code verified on the other device", &pair);
        verifyBody->addWidget(checkedCode); checkedCode->hide();
        auto approve = new QPushButton("Pair", &pair); approve->setObjectName("approvePairing");
        markPrimary(approve); approve->setEnabled(false); verifyBody->addWidget(approve, 0, Qt::AlignRight);
        column->addStretch();

        LanConnection *active = nullptr;
        bool enteringCode = false;
        auto attach = [&](LanConnection *connection, bool outgoing) {
            enteringCode = outgoing;
            checkedCode->setChecked(false); checkedCode->setVisible(!outgoing);
            code->clear(); code->setEnabled(true); code->setVisible(outgoing);
            phrase->setProperty("codeActive", false); repolish(phrase); phrase->hide();
            connection->usePairingCode(QSysInfo::machineHostName());
            connection->setServicePort(saveListener_ ? saveListener_->serverPort() : 0);
            connection->onEndpoint = [&, this] { render(); refreshPeerGames(); };
            active = connection; approve->setEnabled(false); state->setText("Connecting…");
            connection->onPhrase = [&, connection](const QString &fingerprint, const QString &value) {
                if (active != connection) return;
                phrase->setToolTip("Device certificate: " + fingerprint);
                if (enteringCode) {
                    phrase->hide();
                    state->setText("Enter the 6-digit code shown on " + connection->peerName() + ":");
                    approve->setText("Pair");
                    approve->setEnabled(true);
                    code->setFocus();
                } else {
                    const QString spaced = value.size() == 6 ? (value.left(3) + "  " + value.mid(3)) : value;
                    phrase->setText(spaced);
                    phrase->setTextFormat(Qt::PlainText);
                    phrase->setProperty("codeActive", true); repolish(phrase);
                    phrase->show();
                    state->setText("Type this code on " + connection->peerName() + ", then check the box and click Allow:");
                    approve->setText("Allow " + connection->peerName());
                    approve->setEnabled(false);
                }
            };
            connection->onRemoteApproval = [&, connection] {
                if (active == connection && !enteringCode)
                    state->setText(connection->peerName() + " matched the code. Check the box and click Allow to finish.");
            };
            connection->onReady = [&, connection](const QString &) {
                if (active != connection) return;
                code->hide(); checkedCode->hide(); approve->setEnabled(false);
                phrase->setProperty("codeActive", false); repolish(phrase);
                phrase->setText("Paired with " + connection->peerName());
                phrase->show();
                state->setText("Connected — games and saves will sync while Novelty is open.");
                render();
            };
            connection->onError = [&, connection](const QString &error) {
                if (active != connection) return;
                approve->setEnabled(false); state->setText(error); active = nullptr;
                connection->deleteLater();
            };
        };
        listener.onConnection = [&](LanConnection *connection) {
            if (active) return false;
            attach(connection, false); return true;
        };
        connect(connectButton, &QPushButton::clicked, &pair, [&, this] {
            if (active) { state->setText("Finish or close the current pairing first."); return; }
            if (QHostAddress(host->text().trimmed()).isNull()) {
                state->setText("Enter the other device's LAN IP address."); return;
            }
            bool validPort = false;
            const auto number = port->text().toUShort(&validPort);
            if (!validPort || number == 0) { state->setText("Enter a valid port."); return; }
            auto connection = new LanConnection(*library_, true, &pair);
            attach(connection, true);
            connection->connectTo(host->text().trimmed(), number);
        });
        connect(checkedCode, &QCheckBox::toggled, &pair, [&](bool checked) {
            if (!enteringCode) approve->setEnabled(checked && active && !active->pairingCode().isEmpty());
        });
        connect(approve, &QPushButton::clicked, &pair, [&] {
            if (!active) return;
            if (enteringCode) {
                if (!active->submitPairingCode(code->text())) {
                    if (active) state->setText("That code does not match. Check the other device and retry.");
                    return;
                }
                approve->setEnabled(false); code->setEnabled(false);
                state->setText("Code matches. Confirm pairing on " + active->peerName() + ".");
            } else if (checkedCode->isChecked()) { approve->setEnabled(false); active->approvePairing(active->peerName()); }
        });
        connect(code, &QLineEdit::returnPressed, approve, &QPushButton::click);
        connect(&pair, &QDialog::finished, &pair, [&] { listener.close(); if (active) active->close(); });
        pair.exec();
        if (discoveryFd >= 0) ::close(discoveryFd);
    });
    auto close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(close); dialog.exec(); refreshPeerGames();
}
} // namespace novelty
