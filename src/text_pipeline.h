#pragma once
#include <QtCore/qstring.h>

namespace novelty {
// Normalize hooked VN text (newlines, control chars) and optionally strip
// uniform character repetition (e.g. "ここんんににちちはは") and cyclic phrase repeats.
QString cleanHookText(const QString &raw, bool cleanRepeats = false);

// Merge an incoming hooked text chunk into an in-flight flush buffer, handling
// cumulative hooks ("春" -> "春の" -> "春の風"), overlapping windows, and chunked output.
QString mergeHookChunk(const QString &pending, const QString &incoming);

// Single-line compact preview for stream lists.
QString hookStreamPreview(const QString &text, int maxChars = 48);
} // namespace novelty
