#pragma once
#include <QtCore/qstring.h>
#include <optional>
namespace novelty {
enum class TextEventKind { Ready, Target, Attached, Detached, StreamAdded, StreamRemoved, Text, AttachError, Failed, Stopped, Ignore };
struct TextEvent {
    TextEventKind kind;
    QString stream, value;
    QString hookCode = {};
    QString context = {};
    bool controls = false, nativeFlush = false, codePage = false;
};
// Decode one bounded provider line. Consumers use session-local stream IDs and Unicode text.
std::optional<TextEvent> decodeTextEvent(const QByteArray &line, int &targetPid);
}
