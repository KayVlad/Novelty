#pragma once
#include <QtWidgets/qdialog.h>
#include <QtCore/qhash.h>
#include <QtCore/qstringlist.h>
#include <memory>

class QTcpServer;
class QTcpSocket;
class QListWidget;
class QLabel;
class QPlainTextEdit;
class QCheckBox;
class QComboBox;
class QPushButton;
class QTimer;

namespace novelty {
class TextWebSocketServer;

class HookInspector : public QDialog {
public:
    HookInspector(const QString &root, const QString &game, const QString &title, QWidget *parent);
    ~HookInspector() override;
    QString session() const { return id_; }
    quint16 webSocketPort() const;
    void finish();
private:
    struct StreamState {
        QString name;
        QStringList lines;
        QString pending;
        QString lastEmitted;
    };
    void receive(QTcpSocket *);
    void render();
    bool eventLine(const QByteArray &);
    void flushStream(const QString &key);
    void flushAllPending();
    void commitLine(const QString &key, const QString &rawLine);
    void dispatchOutput(const QString &line);
    void updateStreamItem(const QString &key);
    void applyStreamFilter();
    void applyFontSize();
    void applyAlwaysOnTop();
    void syncWebSocket();
    void updateWebSocketLabel();
    void loadPreferences();
    void savePreferredStream(const QString &name);
    void stop(const QString &message);

    QString id_, dir_, token_, reply_, root_, gameId_, preferredStreamName_;
    QTcpServer *server_;
    QTcpSocket *client_ = nullptr;
    std::unique_ptr<TextWebSocketServer> wsServer_;
    QListWidget *streams_;
    QLabel *status_, *wsStatus_;
    QPlainTextEdit *latest_, *history_;
    QCheckBox *autoCopyBox_, *wsBox_, *pauseBox_, *dedupeBox_, *cleanRepeatsBox_, *onTopBox_, *hideEmptyBox_;
    QPushButton *openBrowserBtn_, *copyWsBtn_;
    QComboBox *flushBox_;
    QTimer *flushTimer_;
    QHash<QString, StreamState> text_;
    QHash<QString, qint64> pendingSince_;
    int pid_ = 0;
    int wsPort_ = 6677;
    int fontSize_ = 15;
    int flushDelayMs() const;
    QString wsError_;
    bool autoSelected_ = false;
    bool loadingPrefs_ = false;
    bool terminal_ = false;
};
} // namespace novelty
