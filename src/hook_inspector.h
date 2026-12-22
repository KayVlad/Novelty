#pragma once
#include "text_pipeline.h"
#include <QtWidgets/qdialog.h>
#include <QtCore/qhash.h>
#include <QtCore/qjsonarray.h>
#include <QtCore/qstringlist.h>
#include <memory>

class QTcpServer;
class QTcpSocket;
class QListWidget;
class QListWidgetItem;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QCheckBox;
class QComboBox;
class QPushButton;
class QTimer;
class QBoxLayout;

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
        QString name, hookCode, context;
        QStringList lines;
        QString pending, lastEmitted, lastRaw;
        int score = 0;
    };
    void resizeEvent(QResizeEvent *) override;
    void receive(QTcpSocket *);
    void render();
    bool eventLine(const QByteArray &);
    void flushStream(const QString &key);
    void flushAllPending();
    void commitLine(const QString &key, const QString &rawLine);
    void dispatchOutput(const QString &line, const QString &raw);
    void queueOutput(const QString &key, const QString &line);
    void flushCombined();
    void setCombinedStreams(const QStringList &keys);
    QStringList outputKeys() const;
    void refreshItems();
    void editFilters();
    void refreshProcessing();
    void showLatest();
    bool streamVisible(const QString &key, const StreamState &state) const;
    void updateStreamItem(const QString &key);
    void applyStreamFilter();
    void applyFontSize();
    void applyAlwaysOnTop();
    void syncWebSocket();
    void updateWebSocketLabel();
    void loadPreferences();
    void savePreset(bool clear);
    void restoreStream();
    void updateRecommendation();
    void sendControl(const QString &command);
    void stop(const QString &message);

    QString id_, dir_, token_, reply_, presetPath_, recommendation_;
    QString codePath_, insertedCode_, restoreCode_, lastCombined_;
    QJsonArray preferred_;
    QStringList combined_;
    struct CollectedLine { QString text, raw; };
    QHash<QString, CollectedLine> collected_;
    HookFilters filters_;
    QTcpServer *server_;
    QTcpSocket *client_ = nullptr;
    const QString gameTitle_;
    std::unique_ptr<TextWebSocketServer> wsServer_;
    QBoxLayout *controlGroups_;
    QListWidget *streams_;
    QLabel *status_, *wsStatus_;
    QPlainTextEdit *latest_, *history_;
    QCheckBox *autoCopyBox_, *wsBox_, *pauseBox_, *dedupeBox_, *cleanRepeatsBox_, *onTopBox_, *hideEmptyBox_;
    QCheckBox *combineBox_, *rawBox_;
    QPushButton *openBrowserBtn_, *copyWsBtn_, *deepLBtn_, *savePresetBtn_, *forgetBtn_, *insertBtn_, *pcHooksBtn_, *copyCodeBtn_;
    QComboBox *flushBox_, *codePageBox_, *separatorBox_;
    QLineEdit *codeEdit_, *search_;
    QTimer *flushTimer_, *combineTimer_;
    QHash<QString, StreamState> text_;
    QHash<QString, qint64> pendingSince_;
    int pid_ = 0;
    int wsPort_ = 6677;
    int fontSize_ = 15;
    int flushDelayMs() const;
    QString wsError_;
    bool manualSelection_ = false;
    bool controls_ = false, nativeFlush_ = false, attached_ = false;
    bool loadingPrefs_ = false;
    bool terminal_ = false;
};
} // namespace novelty
