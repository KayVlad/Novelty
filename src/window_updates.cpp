#include "window_internal.h"
#include "lan_workers.h"
#include "release.h"
#include <QtWidgets/qapplication.h>
#include <QtCore/qregularexpression.h>

namespace novelty {
void Window::checkAppUpdate(bool manual) {
    if (updateCheck_ || managedInstallRoot().isEmpty()) return;
    if (!manual) {
        try {
            if (!loadAppSettings()["autoAppUpdates"].toBool(true)) return;
        } catch (const std::exception &) { return; }
    }
    const auto status = [this](const QString &text) {
        updateStatus_ = text;
        if (auto label = findChild<QLabel *>("appUpdateStatus")) label->setText(text);
        if (auto button = findChild<QPushButton *>("appUpdateCheck")) button->setEnabled(!updateCheck_);
    };
    auto process = new QProcess(this);
    updateCheck_ = process;
    status("Checking GitHub for updates…");
    const auto finish = [this, process, manual, status](bool success) {
        if (process != updateCheck_) return;
        updateCheck_ = nullptr;
        process->deleteLater();
        const auto result = QJsonDocument::fromJson(process->readAllStandardOutput()).object();
        const auto tag = result["ready"].toString();
        static const QRegularExpression stable(R"(^v[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}$)");
        if (success && stable.match(tag).hasMatch()) {
            try {
                if (!manual && !loadAppSettings()["autoAppUpdates"].toBool(true)) { status({}); return; }
            } catch (const std::exception &) { status({}); return; }
            status("Novelty " + tag + " is ready. Restart from the library to apply it.");
            showAppUpdate(tag);
        } else if (success && result.contains("current")) {
            status("Novelty is up to date.");
        } else if (manual) {
            const auto reason = QString::fromUtf8(process->readAllStandardError()).trimmed().left(180);
            status("Could not check or prepare the update. " + reason);
        } else status({});
    };
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false);
    });
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus exit) {
        finish(!code && exit == QProcess::NormalExit);
    });
    QTimer::singleShot(90000, process, [process] { if (process->state() != QProcess::NotRunning) process->kill(); });
    QStringList args{"-I", QCoreApplication::applicationDirPath() + "/../share/novelty/update.py", "check"};
    if (manual) args.append("--manual");
    process->start("python3", args);
}

void Window::showAppUpdate(const QString &tag) {
    pendingUpdate_ = tag;
    if (updateRow_) { updateRow_->show(); return; }
    auto row = new QFrame(downloads_->parentWidget());
    updateRow_ = row;
    row->setProperty("sectionCard", true);
    auto layout = new QHBoxLayout(row);
    layout->addWidget(new QLabel("Novelty " + tag + " is ready", row), 1);
    auto notes = new QPushButton("What’s new", row);
    auto later = new QPushButton("Later", row);
    auto restart = new QPushButton("Restart && update", row);
    restart->setObjectName("restartForUpdate");
    markPrimary(restart);
    for (auto button : {notes, later, restart}) layout->addWidget(button);
    connect(notes, &QPushButton::clicked, row, [tag] {
        QDesktopServices::openUrl(QUrl("https://github.com/KayVlad/Novelty/releases/tag/" + tag));
    });
    connect(later, &QPushButton::clicked, row, &QWidget::hide);
    connect(restart, &QPushButton::clicked, this, [this] { restartForUpdate(); });
    downloads_->addWidget(row);
}

void Window::restartForUpdate() {
    if (pendingUpdate_.isEmpty() || managedInstallRoot().isEmpty()) return;
    try {
        bool busy = !pendingLaunch_.isEmpty() || hookRunning_ || !hookRequest_.isEmpty() || runtimeJob_ ||
                    umuJob_ || download_ || geProgress_ || importing_ || removing_ || serverRetryProcess_ ||
                    (saveListener_ && saveListener_->busy()) || QApplication::activeModalWidget();
        if (library_ && rootAvailable()) {
            for (const auto &game : library_->games()) if (library_->busy(game.id)) { busy = true; break; }
        }
        if (busy) {
            message("Finish active games, transfers and setup before restarting. The update will wait.");
            return;
        }
        setProperty("restartForUpdate", true);
        QCoreApplication::quit();
    } catch (const std::exception &e) { message(QString::fromUtf8(e.what())); }
}
}
