#pragma once
#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qjsonobject.h>

namespace novelty {
struct HookFilters {
    bool redraws = true, characters = true, phrases = true;
    bool ruby = true, joinLines = false, regex = false;
    QString find, replacement;
};
QString processHookText(const QString &raw, const HookFilters &filters, QString *error = nullptr);
QJsonObject hookReadings(const QString &raw, const QString &processed);

// Normalize hooked VN text (newlines, control chars) and optionally strip
// uniform character repetition (e.g. "ここんんににちちはは") and cyclic phrase repeats.
QString cleanHookText(const QString &raw, bool cleanRepeats = false);

// Merge an incoming hooked text chunk into an in-flight flush buffer, handling
// cumulative hooks ("春" -> "春の" -> "春の風"), overlapping windows, and chunked output.
QString mergeHookChunk(const QString &pending, const QString &incoming);

// Single-line compact preview for stream lists.
QString hookStreamPreview(const QString &text, int maxChars = 48);

// Relative evidence for a dialogue stream. A zero score means "no suggestion".
int hookDialogueScore(const QStringList &lines);
} // namespace novelty
