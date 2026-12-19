#pragma once

#include "lan_connection.h"
#include "lan_saves.h"
#include <QtCore/qcryptographichash.h>
#include <QtCore/qfile.h>
#include <QtCore/qhash.h>
#include <QtCore/qjsonarray.h>
#include <QtCore/qlockfile.h>
#include <QtCore/qset.h>
#include <QtCore/qtimer.h>
#include <QtCore/qtemporarydir.h>
#include <future>
#include <thread>

namespace novelty {

// A trusted peer can list portable game folders and pull one folder into a
// profile-local staging directory. Complete files survive a disconnected peer.
class LanGameExchange : public QObject {
public:
    struct Entry {
        QString path;
        bool directory = false;
        qint64 size = 0;
        QString sha256;
        int mode = -1;
        QString reusePath = {}; // Relative to managed runners or runtime, never a prefix.
        QString source = {};    // Sender only, never populated from the network.
        QByteArray checkpoints = {};
    };
    LanGameExchange(Library &, LanConnection &, LanSaveExchange &, QObject *parent = nullptr);
    ~LanGameExchange() override;
    void catalogue();
    void history(const QString &remoteId, const QString &localId);
    std::function<void(const QString &)> onHistory;
    void preview(const QString &profileGameId);
    void install(const QJsonObject &descriptor);
    std::function<void(const QJsonArray &)> onCatalogue;
    std::function<void(const QString &, const QJsonObject &)> onPreview;
    std::function<QJsonObject(const QString &)> previewData;
    std::function<QString(const QString &)> coverStamp;
    std::function<void(qint64, qint64)> onProgress;
    std::function<void(const QString &)> onPhase, onStatus;
    std::function<void(qint64)> onReused;
    std::function<void(const QString &)> onInstalled;
    std::function<void(const QString &)> onError;
private:
    void handle(const QJsonObject &);
    void sendCatalogue(const QJsonObject &);
    void sendManifest(const QJsonObject &);
    void sendFile(const QJsonObject &);
    void openNextFile();
    void pump();
    void receiveBegin(const QJsonObject &);
    void receiveEntry(const QJsonObject &);
    void receiveManifestEnd(const QJsonObject &);
    void requestNext();
    void receiveFileBegin(const QJsonObject &);
    void receiveChunk(const QString &, const QByteArray &);
    void receiveFileEnd(const QJsonObject &);
    void finalize();
    void fail(const QString &);
    void releaseSending();
    Library &library_;
    LanConnection &connection_;
    LanSaveExchange &router_;
    QTimer timeout_, manifestPoll_, resumePoll_, sendingTimeout_, finalPoll_;
    QString requestId_, remoteGameId_, stage_, sendingFolder_, sendingRequest_;
    QString previewId_;
    QString historyId_, historyLocal_, historyAfter_;
    QHash<QString, QString> historyRevisions_;
    QHash<QString, QString> previewGames_;
    QString catalogueAfter_;
    QJsonArray catalogueGames_;
    QSet<QString> catalogueGameIds_;
    QJsonObject descriptor_;
    QJsonObject sendingDescriptor_;
    std::shared_ptr<QTemporaryDir> sendingEnvironment_;
    QList<Entry> entries_, sendingEntries_;
    QSet<QString> receivedPaths_;
    QSet<QString> verifiedStagedFiles_;
    QList<int> sendQueue_;
    int requestedThrough_ = 0, sendingCurrent_ = -1;
    qint64 resumeOffset_ = 0, networkBytes_ = 0, networkTotal_ = 0;
    struct Resume {
        QSet<QString> verified;
        qint64 reused = 0, offset = 0;
        QString partial;
        std::shared_ptr<QCryptographicHash> hash;
    };
    Resume resume_;
    std::atomic<int> scanPhase_{0};
    std::atomic<qint64> scannedBytes_{0};
    int expectedEntries_ = 0, receivedEntries_ = 0, nextEntry_ = 0;
    int sendingIndex_ = 0;
    qint64 totalBytes_ = 0, completeBytes_ = 0, currentBytes_ = 0, sendingBytes_ = 0, sendingCurrentBytes_ = 0;
    qint64 lastManifestHeartbeat_ = 0;
    QString currentPath_, sendingPath_;
    QFile currentFile_, sendingFile_;
    std::shared_ptr<QCryptographicHash> currentHash_;
    bool receivingManifest_ = false, sendingManifest_ = false, sendingFileActive_ = false;
    std::jthread manifestWorker_;
    std::future<QPair<QList<Entry>, qint64>> manifestFuture_;
    std::jthread resumeWorker_;
    std::future<Resume> resumeFuture_;
    std::shared_ptr<QLockFile> sendingGameLock_;
    std::jthread finalWorker_;
    std::future<QString> finalFuture_;
};

// Validate the complete untrusted manifest before creating or fetching files.
void validateLanGameManifest(const QJsonObject &descriptor,
                             const QList<LanGameExchange::Entry> &entries, qint64 totalBytes);
QPair<QList<LanGameExchange::Entry>, qint64> previewLanGameManifest(const Library &, const QString &gameId);

} // namespace novelty
