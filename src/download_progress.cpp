#include "download_progress.h"
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qframe.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qprogressbar.h>
#include <QtWidgets/qpushbutton.h>

namespace novelty {
DownloadProgress::DownloadProgress(QVBoxLayout *footer, const QString &title, const QString &action)
    : QWidget(footer->parentWidget()), title_(title) {
    auto outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto card = new QFrame(this);
    card->setProperty("sectionCard", true);
    auto row = new QHBoxLayout(card);
    row->setContentsMargins(12, 8, 12, 8);
    row->setSpacing(12);
    label_ = new QLabel(card);
    label_->setTextFormat(Qt::PlainText);
    label_->setWordWrap(true);
    row->addWidget(label_, 1);
    bar_ = new QProgressBar(card);
    bar_->setObjectName("downloadProgress");
    bar_->setAccessibleName(title);
    row->addWidget(bar_, 1);
    button = new QPushButton(action, card);
    button->setVisible(!action.isEmpty());
    row->addWidget(button);
    outer->addWidget(card);
    footer->addWidget(this);
    updateProgress({});
}
void DownloadProgress::updateProgress(const QString &phase, qint64 done, qint64 total) {
    label_->setText(phase.isEmpty() ? title_ : title_ + " · " + phase);
    bar_->setRange(0, total > 0 ? 100 : 0);
    if (total > 0) bar_->setValue(qBound(0, int(100.0 * done / total), 100));
}
void DownloadProgress::readInstallerOutput(const QByteArray &chunk) {
    auto lines = (partialLine_ + chunk).split('\n');
    partialLine_ = lines.takeLast().right(128);
    for (const auto &line : lines) {
        if (!line.startsWith("NOVELTY_PROGRESS ")) continue;
        bool ok = false;
        const int percent = line.sliced(17).trimmed().toInt(&ok);
        if (!ok || percent < 0 || percent > 100) continue;
        if (percent == 100) updateProgress("Verifying and installing");
        else updateProgress("Downloading", percent, 100);
    }
}
}
