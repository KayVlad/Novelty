#include "text_websocket.h"
#include "app_settings.h"
#include "core.h"
#include "reader.h"
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qpointer.h>
#include <QtCore/qtimer.h>
#include <QtNetwork/qnetworkaccessmanager.h>
#include <QtNetwork/qnetworkreply.h>
#include <QtNetwork/qtcpsocket.h>

namespace novelty {
void TextWebSocketServer::setDeepLKey(const QByteArray &key) {
    if (translation_) translation_->abort();
    deepLKey_ = key.trimmed();
    const auto update = QJsonDocument(QJsonObject{{"deepL", !deepLKey_.isEmpty()}}).toJson(QJsonDocument::Compact);
    for (auto it = peers_.cbegin(); it != peers_.cend(); ++it)
        if (it->reader) sendFrame(it.key(), 1, update);
}

void TextWebSocketServer::cancelAids() {
    results_.clear();
    deepLKey_.clear();
    if (translation_) {
        translation_->disconnect(this);
        translation_->abort();
        translation_->deleteLater();
        translation_ = nullptr;
    }
    if (tokenizer_) {
        tokenizer_->disconnect(this);
        tokenizer_->kill();
        tokenizer_->deleteLater();
        tokenizer_ = nullptr;
    }
}

void TextWebSocketServer::readerRequest(QTcpSocket *socket, const QJsonObject &request) {
    const auto aid = request["aid"].toString();
    const auto id = request["id"].toInteger();
    if (request["session"].toString() != session_ || id < 1 ||
        (aid != "furigana" && aid != "translate")) return;
    const auto target = aid == "translate" ? request["target"].toString() : QString();
    const auto cacheKey = aid + '/' + QString::number(id) + '/' + target;
    auto reply = [this, peer = QPointer<QTcpSocket>(socket), aid, id, target](QJsonValue value, QString error) {
        if (!peer || !peers_.contains(peer)) return;
        const QJsonObject result{{"aid", aid}, {"id", id}, {"target", target}, {"value", value}, {"error", error}};
        sendFrame(peer, 1, QJsonDocument(result).toJson(QJsonDocument::Compact));
    };
    // Only the server chooses the text. Never accept arbitrary input for a paid request.
    const auto index = id - (sequence_ - history_.size() + 1);
    if (index < 0 || index >= history_.size())
        return reply({}, "This line has expired. Use Send latest to resend the current line.");
    if (const auto cached = results_.object(cacheKey)) return reply(*cached, {});
    const auto record = QJsonDocument::fromJson(history_.at(index)).object();
    const auto text = record["text"].toString();
    if (text.isEmpty() || text.size() > 4096) return reply({}, "Choose a line of up to 4,096 characters.");
    auto done = [this, cacheKey, reply](QJsonValue value, QString error) {
        if (error.isEmpty()) results_.insert(cacheKey, new QJsonValue(value));
        reply(value, error);
    };
    if (aid == "furigana") furigana(record, done);
    else translate(text, target, done);
}

void TextWebSocketServer::furigana(const QJsonObject &record, Completion done) {
    if (tokenizer_) return done({}, "Still looking up another line. Try again shortly.");
    auto *process = tokenizer_ = new QProcess(this);
    const auto python = appDataDirectory() + "/tools/furigana/bin/python3";
    process->setProcessEnvironment(externalToolEnvironment());
    auto finish = [this, process, done](int code) {
        tokenizer_ = nullptr;
        process->deleteLater();
        if (code == 2) return done({}, "Install SudachiPy and SudachiDict Core for furigana. See the LunaHook guide.");
        const auto parts = QJsonDocument::fromJson(process->readAllStandardOutput()).array();
        if (code != 0 || parts.isEmpty()) return done({}, "Could not read this line. Check the local furigana installation.");
        done(parts, {});
    };
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(2);
    });
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit ? code : -1);
    });
    QTimer::singleShot(8000, process, &QProcess::kill);
    process->start(QFileInfo(python).isExecutable() ? python : QString("python3"),
                   {"-I", "-c", QString::fromUtf8(furiganaScript)});
    process->write(QJsonDocument(record).toJson(QJsonDocument::Compact));
    process->closeWriteChannel();
}

void TextWebSocketServer::translate(const QString &text, const QString &target, Completion done) {
    static const QStringList languages{"EN-US", "EN-GB", "DE", "ES", "FR", "IT", "KO", "PT-BR", "ZH-HANS"};
    if (!languages.contains(target)) return done({}, "Choose a supported translation language.");
    if (deepLKey_.isEmpty()) return done({}, "Set a DeepL API key in LunaHook.");
    if (translation_) return done({}, "Another translation is in progress. Try again shortly.");
    if (!network_) network_ = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(deepLKey_.endsWith(":fx") ? "https://api-free.deepl.com/v2/translate"
                                                          : "https://api.deepl.com/v2/translate"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15000);
    request.setRawHeader("Content-Type", "application/json");
    request.setRawHeader("Authorization", "DeepL-Auth-Key " + deepLKey_);
    const QJsonObject body{{"source_lang", "JA"}, {"target_lang", target}, {"text", QJsonArray{text}}};
    auto *reply = translation_ = network_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        translation_ = nullptr;
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 403 || status == 401) return done({}, "DeepL rejected the key. Check it in LunaHook.");
        if (status == 456) return done({}, "DeepL usage limit reached.");
        if (status == 429 || status == 529) return done({}, "DeepL is busy. Please wait before trying again.");
        if (status != 200 || reply->error() != QNetworkReply::NoError)
            return done({}, "DeepL could not translate this line. Try again later.");
        const auto translations = QJsonDocument::fromJson(reply->readAll()).object()["translations"].toArray();
        const auto text = translations.at(0).toObject()["text"].toString();
        if (text.isEmpty()) return done({}, "DeepL returned no translation.");
        done(text, {});
    });
}
} // namespace novelty
