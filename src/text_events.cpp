#include "text_events.h"
#include <QtCore/qjsondocument.h>
#include <QtCore/qjsonobject.h>
#include <QtCore/qregularexpression.h>
namespace novelty {
std::optional<TextEvent> decodeTextEvent(const QByteArray &line, int &targetPid) {
    if (line.size() > 32768 || !line.isValidUtf8()) return {};
    using Kind = TextEventKind;
    const auto simple = [](Kind kind) { return TextEvent{kind, {}, {}}; };
    // LunaHost can print encoding guesses between events, e.g. "0.333333 SHIFT_JIS 932".
    // Accept only this diagnostic format once the companion has identified the game.
    if (targetPid > 0 && (line.startsWith("0.") || line.startsWith("1."))) {
        static const QRegularExpression guess(
            R"(\A(?:0\.[0-9]{6}|1\.000000) [A-Za-z0-9_.-]{1,32} [0-9]{1,5}(?:\r?\n)?\z)");
        if (guess.match(QString::fromUtf8(line)).hasMatch()) return simple(Kind::Ignore);
    }
    const auto obj = QJsonDocument::fromJson(line).object();
    const auto type = obj["event"].toString();
    const int pid = obj["pid"].toInt();
    if (type == "target") {
        if (targetPid || pid <= 0) return {};
        targetPid = pid;
        auto event = simple(Kind::Target);
        event.controls = obj["controls"].toBool();
        return event;
    }
    if (type == "error" || type == "attach_error") {
        if (!obj["text"].isString() || (type == "attach_error" && pid != targetPid)) return {};
        return TextEvent{type == "attach_error" ? Kind::AttachError : Kind::Failed, {}, obj["text"].toString().left(512)};
    }
    if (type == "stopped") return simple(Kind::Stopped);
    if (type == "ready") {
        auto event = simple(Kind::Ready);
        event.nativeFlush = obj["flushMs"].toInt() > 0;
        event.codePage = obj["codepage"].toInt() > 0;
        return event;
    }
    if (type == "info" || type == "hook" || type == "embed" || type == "emu_game") return simple(Kind::Ignore);
    if (pid <= 0 || pid != targetPid) return {};
    if (type == "connected" || type == "attached") return simple(Kind::Attached);
    if (type == "disconnected") return simple(Kind::Detached);
    const auto key = obj["key"].toString();
    if (key.isEmpty() || key.size() > 120 || !key.startsWith(QString::number(pid) + ':')) return {};
    if (type == "thread_removed") return TextEvent{Kind::StreamRemoved, key, {}};
    if (type == "thread" && obj["name"].isString()) {
        TextEvent result{Kind::StreamAdded, key, obj["name"].toString().left(256), obj["hookcode"].toString().left(512)};
        // LunaHost matches the low word of the calling context and the split
        // context. The process ID and absolute address change on relaunch.
        bool ok1 = false, ok2 = false;
        const auto ctx = obj["ctx"].toString().toULongLong(&ok1, 16);
        const auto split = obj["ctx2"].toString().toULongLong(&ok2, 16);
        if (ok1 && ok2) result.context = QString::number(ctx & 0xffff, 16) + ":" + QString::number(split, 16);
        return result;
    }
    if (type == "text" && obj["text"].isString()) return TextEvent{Kind::Text, key, obj["text"].toString().left(4096)};
    return {};
}
}
