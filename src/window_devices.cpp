#include "lan_workers.h"
#include "window_internal.h"
#include <net/if.h>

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
QList<in_addr> lanBroadcastAddresses() {
    QList<in_addr> targets;
    QSet<quint32> seen;
    ifaddrs *interfaces = nullptr;
    if (::getifaddrs(&interfaces) == 0) {
        for (auto entry = interfaces; entry; entry = entry->ifa_next) {
            if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET ||
                !(entry->ifa_flags & IFF_UP) || (entry->ifa_flags & IFF_LOOPBACK) ||
                !(entry->ifa_flags & IFF_BROADCAST) || !entry->ifa_broadaddr ||
                entry->ifa_broadaddr->sa_family != AF_INET) continue;
            const auto addr = reinterpret_cast<sockaddr_in *>(entry->ifa_broadaddr)->sin_addr;
            if (addr.s_addr == 0 || seen.contains(addr.s_addr)) continue;
            seen.insert(addr.s_addr);
            targets.append(addr);
        }
        ::freeifaddrs(interfaces);
    }
    if (targets.isEmpty()) {
        in_addr fallback{}; fallback.s_addr = htonl(INADDR_BROADCAST);
        targets.append(fallback);
    }
    return targets;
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
    auto emptyHint = new QLabel("Pair a nearby PC or Steam Deck to transfer games and sync saves.", &dialog);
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
    auto pairButton = new QPushButton("Pair device…", &dialog); pairButton->setObjectName("pairDevice"); markPrimary(pairButton);
    auto renameButton = new QPushButton("Rename…", &dialog); renameButton->setEnabled(false);
    auto reconnectButton = new QPushButton("Reconnect…", &dialog); reconnectButton->setEnabled(false);
    auto revokeButton = new QPushButton("Revoke", &dialog); markDanger(revokeButton); revokeButton->setEnabled(false);
    actions->addWidget(pairButton); actions->addWidget(renameButton); actions->addWidget(reconnectButton);
    actions->addStretch(); actions->addWidget(revokeButton); trustedBody->addLayout(actions);
    connect(list, &QListWidget::itemSelectionChanged, &dialog, [=] {
        const bool selected = list->currentItem() != nullptr;
        renameButton->setEnabled(selected);
        reconnectButton->setEnabled(selected);
        revokeButton->setEnabled(selected);
    });
    connect(renameButton, &QPushButton::clicked, &dialog, [&, this] {
        if (!list->currentItem()) return;
        const auto fp = list->currentItem()->data(Qt::UserRole).toString();
        QString currentName;
        for (const auto &peer : trustedPeers(*library_)) if (peer.fingerprint == fp) currentName = peer.name;
        QDialog edit(&dialog); edit.setWindowTitle("Rename device"); edit.resize(360, 140);
        auto box = new QVBoxLayout(&edit); box->setContentsMargins(16, 14, 16, 14); box->setSpacing(10);
        auto label = new QLabel("Display name for this paired device:", &edit); label->setProperty("muted", true); box->addWidget(label);
        auto input = new QLineEdit(currentName, &edit); input->setMaxLength(80); input->selectAll(); box->addWidget(input);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &edit);
        buttons->button(QDialogButtonBox::Ok)->setText("Save");
        markPrimary(buttons->button(QDialogButtonBox::Ok));
        connect(buttons, &QDialogButtonBox::accepted, &edit, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &edit, &QDialog::reject);
        box->addWidget(buttons);
        if (edit.exec() != QDialog::Accepted) return;
        const auto next = input->text().trimmed();
        if (next.isEmpty() || next == currentName) return;
        try {
            approvePairedPeer(*library_, fp, next);
            render(); refreshPeerGames(); refresh();
        } catch (const std::exception &e) { QMessageBox::warning(&dialog, "Cannot rename device", QString::fromUtf8(e.what())); }
    });
    connect(reconnectButton, &QPushButton::clicked, &dialog, [&, this] {
        if (!list->currentItem()) return;
        const auto fp = list->currentItem()->data(Qt::UserRole).toString();
        TrustedPeer target;
        for (const auto &peer : trustedPeers(*library_)) if (peer.fingerprint == fp) target = peer;
        if (target.fingerprint.isEmpty()) return;
        QDialog edit(&dialog); edit.setWindowTitle("Reconnect " + target.name); edit.resize(380, 160);
        auto box = new QVBoxLayout(&edit); box->setContentsMargins(16, 14, 16, 14); box->setSpacing(10);
        auto hint = new QLabel("Enter " + target.name + "'s current LAN IP and service port (shown at the top of its Devices screen):", &edit);
        hint->setWordWrap(true); hint->setProperty("muted", true); box->addWidget(hint);
        auto row = new QHBoxLayout; row->setSpacing(8);
        auto ip = new QLineEdit(target.address, &edit); ip->setPlaceholderText("LAN IP (e.g. 192.168.1.20)");
        auto portEdit = new QLineEdit(QString::number(target.port ? target.port : 38373), &edit);
        portEdit->setValidator(new QIntValidator(1, 65535, portEdit)); portEdit->setMaximumWidth(84);
        row->addWidget(ip, 1); row->addWidget(portEdit); box->addLayout(row);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &edit);
        buttons->button(QDialogButtonBox::Ok)->setText("Connect");
        markPrimary(buttons->button(QDialogButtonBox::Ok));
        connect(buttons, &QDialogButtonBox::accepted, &edit, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &edit, &QDialog::reject);
        box->addWidget(buttons);
        if (edit.exec() != QDialog::Accepted) return;
        bool validPort = false;
        const auto nextPort = portEdit->text().toUShort(&validPort);
        if (QHostAddress(ip->text().trimmed()).isNull() || !validPort || nextPort == 0) {
            QMessageBox::warning(&dialog, "Invalid address", "Enter a valid LAN IP address and port."); return;
        }
        try {
            rememberPeerEndpoint(*library_, fp, ip->text().trimmed(), nextPort);
            peerLastAttempt_.remove(fp);
            render(); refreshPeerGames();
        } catch (const std::exception &e) { QMessageBox::warning(&dialog, "Cannot update address", QString::fromUtf8(e.what())); }
    });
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
        auto instructions = new QLabel("Open Pair device on both devices. Enter the other device’s address and port here, then select Connect on this device only.", &pair);
        instructions->setProperty("muted", true); instructions->setWordWrap(true); connectBody->addWidget(instructions);
        auto row = new QHBoxLayout; row->setSpacing(8);
        auto host = new QLineEdit(&pair); host->setPlaceholderText("Other device’s LAN IP");
        host->setAccessibleName("Other device’s LAN IP");
        auto port = new QLineEdit(&pair); port->setObjectName("pairingPeerPort");
        port->setPlaceholderText("Port"); port->setAccessibleName("Other device’s port");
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
                for (const auto &target : lanBroadcastAddresses()) {
                    sockaddr_in broadcast{}; broadcast.sin_family = AF_INET; broadcast.sin_port = htons(38374);
                    broadcast.sin_addr = target;
                    ::sendto(discoveryFd, bytes.constData(), size_t(bytes.size()), 0,
                             reinterpret_cast<sockaddr *>(&broadcast), sizeof(broadcast));
                }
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
                        discoveryNote->setText("Select a nearby device to fill in its address and port.");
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
        auto approve = new QPushButton("Pair", &pair); approve->setObjectName("approvePairing");
        markPrimary(approve); approve->setEnabled(false); approve->hide(); verifyBody->addWidget(approve, 0, Qt::AlignRight);
        column->addStretch();
        auto close = new QDialogButtonBox(QDialogButtonBox::Close, &pair);
        connect(close, &QDialogButtonBox::rejected, &pair, &QDialog::reject);
        column->addWidget(close);

        LanConnection *active = nullptr;
        bool enteringCode = false;
        bool paired = false;
        quint16 outgoingPort = 0;
        auto submitCode = [&] {
            if (!active || !enteringCode) return;
            const auto entered = code->text().trimmed();
            if (entered.size() != 6) return;
            if (!active->submitPairingCode(entered)) {
                if (active) {
                    state->setText("That code does not match. Check the other device and try again.");
                    code->selectAll();
                    code->setFocus();
                }
                return;
            }
            approve->setEnabled(false); code->setEnabled(false);
            state->setText("Code matches — pairing with " + active->peerName() + "…");
        };
        auto attach = [&](LanConnection *connection, bool outgoing) {
            enteringCode = outgoing;
            paired = false;
            code->clear(); code->setEnabled(true); code->setVisible(outgoing);
            approve->setVisible(outgoing); approve->setEnabled(false);
            phrase->setProperty("codeActive", false); repolish(phrase); phrase->hide();
            connection->usePairingCode(QSysInfo::machineHostName());
            connection->setServicePort(saveListener_ ? saveListener_->serverPort() : 0);
            connection->onEndpoint = [&, this] { render(); refreshPeerGames(); };
            active = connection; state->setText("Connecting…");
            connection->onPhrase = [&, connection](const QString &fingerprint, const QString &value) {
                if (active != connection) return;
                phrase->setToolTip("Device certificate: " + fingerprint);
                if (enteringCode) {
                    phrase->hide();
                    state->setText("Enter the 6-digit code shown on " + connection->peerName() + ":");
                    approve->setText("Pair");
                    approve->setEnabled(true);
                    approve->show();
                    code->setFocus();
                } else {
                    const QString spaced = value.size() == 6 ? (value.left(3) + "  " + value.mid(3)) : value;
                    phrase->setText(spaced);
                    phrase->setTextFormat(Qt::PlainText);
                    phrase->setProperty("codeActive", true); repolish(phrase);
                    phrase->show();
                    approve->hide();
                    state->setText("Enter this code on " + connection->peerName() + " to pair:");
                }
            };
            connection->onRemoteApproval = [&, connection] {
                if (active == connection && !enteringCode) {
                    state->setText("Code matched — finishing pairing with " + connection->peerName() + "…");
                    connection->approvePairing(connection->peerName());
                }
            };
            connection->onReady = [&, connection](const QString &) {
                if (active != connection) return;
                paired = true;
                code->hide(); approve->hide(); approve->setEnabled(false);
                phrase->setProperty("codeActive", false); repolish(phrase);
                phrase->setText("Paired with " + connection->peerName());
                phrase->show();
                state->setText("Connected — games and saves will sync while Novelty is open.");
                render();
            };
            connection->onError = [&, connection](const QString &error) {
                if (active != connection) return;
                active = nullptr;
                connection->deleteLater();
                if (paired) return; // Closing the temporary pairing socket after success is normal.
                code->hide(); approve->hide(); approve->setEnabled(false);
                phrase->setProperty("codeActive", false); repolish(phrase); phrase->hide();
                state->setText(error);
            };
        };
        listener.onConnection = [&](LanConnection *connection) {
            if (active && paired) {
                auto previous = active; active = nullptr; paired = false;
                previous->close(); previous->deleteLater();
            } else if (active && enteringCode && active->pairingCode().isEmpty() && listener.serverPort() > outgoingPort) {
                // Both users clicked Connect simultaneously: deterministic tie-breaker lets one side yield cleanly.
                auto previous = active; active = nullptr;
                previous->close(); previous->deleteLater();
            } else if (active) {
                return false;
            }
            attach(connection, false); return true;
        };
        connect(connectButton, &QPushButton::clicked, &pair, [&, this] {
            if (active && paired) {
                auto previous = active; active = nullptr; paired = false;
                previous->close(); previous->deleteLater();
            } else if (active) {
                state->setText("Finish or close the current pairing first."); return;
            }
            if (QHostAddress(host->text().trimmed()).isNull()) {
                state->setText("Enter the other device's LAN IP address."); return;
            }
            bool validPort = false;
            const auto number = port->text().toUShort(&validPort);
            if (!validPort || number == 0) { state->setText("Enter a valid port."); return; }
            outgoingPort = number;
            auto connection = new LanConnection(*library_, true, &pair);
            attach(connection, true);
            connection->connectTo(host->text().trimmed(), number);
        });
        connect(code, &QLineEdit::textEdited, &pair, [&](const QString &text) {
            if (enteringCode && text.trimmed().size() == 6) submitCode();
        });
        connect(approve, &QPushButton::clicked, &pair, submitCode);
        connect(code, &QLineEdit::returnPressed, &pair, submitCode);
        connect(&pair, &QDialog::finished, &pair, [&] { listener.close(); if (active) active->close(); });
        pair.exec();
        if (discoveryFd >= 0) ::close(discoveryFd);
    });
    auto close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(close); dialog.exec(); refreshPeerGames();
}
} // namespace novelty
