#include "text_events.h"
#include <QtCore/qjsondocument.h>
#include <QtCore/qjsonobject.h>
namespace novelty {
std::optional<TextEvent> decodeTextEvent(const QByteArray &line, int &targetPid) {
    if (line.size() > 32768 || !line.isValidUtf8()) return {};
    const auto obj = QJsonDocument::fromJson(line).object();
    const auto type = obj["event"].toString();
    const int pid = obj["pid"].toInt();
    using Kind = TextEventKind;
    const auto simple = [](Kind kind) { return TextEvent{kind, {}, {}}; };
    if (type == "target") {
        if (targetPid || pid <= 0) return {};
        targetPid = pid; return simple(Kind::Target);
    }
    if (type == "error" || type == "attach_error") {
        if (!obj["text"].isString() || (type == "attach_error" && pid != targetPid)) return {};
        return TextEvent{Kind::Failed, {}, obj["text"].toString().left(512)};
    }
    if (type == "stopped") return simple(Kind::Stopped);
    if (type == "ready") return simple(Kind::Ready);
    if (type == "info" || type == "hook" || type == "embed" || type == "emu_game") return simple(Kind::Ignore);
    if (pid <= 0 || pid != targetPid) return {};
    if (type == "connected" || type == "attached") return simple(Kind::Attached);
    if (type == "disconnected") return simple(Kind::Detached);
    const auto key = obj["key"].toString();
    if (key.isEmpty() || key.size() > 120 || !key.startsWith(QString::number(pid) + ':')) return {};
    if (type == "thread_removed") return TextEvent{Kind::StreamRemoved, key, {}};
    if (type == "thread" && obj["name"].isString())
        return TextEvent{Kind::StreamAdded, key, obj["name"].toString().left(256)};
    if (type == "text" && obj["text"].isString()) return TextEvent{Kind::Text, key, obj["text"].toString().left(4096)};
    return {};
}
}
