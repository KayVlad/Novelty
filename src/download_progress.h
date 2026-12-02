#pragma once
#include <QtWidgets/qwidget.h>

class QLabel;
class QProgressBar;
class QPushButton;
class QVBoxLayout;

namespace novelty {
class DownloadProgress : public QWidget {
public:
    explicit DownloadProgress(QVBoxLayout *footer, const QString &title, const QString &action = {});
    void updateProgress(const QString &phase, qint64 done = 0, qint64 total = 0);
    void readInstallerOutput(const QByteArray &chunk);
    QPushButton *button;
private:
    QByteArray partialLine_;
    QString title_;
    QLabel *label_;
    QProgressBar *bar_;
};
}
