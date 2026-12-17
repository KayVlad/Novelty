#include "text_pipeline.h"
#include <QtCore/qstringlist.h>
#include <algorithm>

namespace novelty {
namespace {
QString stripUniformCharRepeats(const QString &text) {
    // Only collapse when the entire non-empty text divides cleanly into uniform k-char runs
    // (k = 4, 3, 2) and is long enough to avoid mangling short natural words like "いい".
    const qsizetype n = text.size();
    if (n < 6) return text;
    for (int k : {4, 3, 2}) {
        if (n % k != 0 || n / k < 3) continue;
        bool uniform = true;
        for (qsizetype i = 0; i < n && uniform; i += k) {
            const QChar ch = text[i];
            for (int j = 1; j < k; ++j) {
                if (text[i + j] != ch) { uniform = false; break; }
            }
        }
        if (uniform) {
            QString out;
            out.reserve(n / k);
            for (qsizetype i = 0; i < n; i += k) out.append(text[i]);
            return out;
        }
    }
    return text;
}

QString stripCyclicPhraseRepeats(const QString &text) {
    const qsizetype n = text.size();
    if (n < 4) return text;
    // Exact r-fold repeat of a phrase of length >= 2 (e.g. "春の風が吹いた。春の風が吹いた。").
    for (qsizetype unit = 2; unit * 2 <= n; ++unit) {
        if (n % unit != 0) continue;
        const auto base = QStringView(text).left(unit);
        bool matches = true;
        for (qsizetype offset = unit; offset < n; offset += unit) {
            if (QStringView(text).mid(offset, unit) != base) { matches = false; break; }
        }
        if (matches) return base.toString();
    }
    // Duplicate lines separated by newlines (e.g. "台詞\n台詞").
    if (text.contains('\n')) {
        const auto lines = text.split('\n', Qt::SkipEmptyParts);
        if (lines.size() >= 2 && std::all_of(lines.begin() + 1, lines.end(),
                                             [&](const QString &line) { return line == lines.first(); }))
            return lines.first();
    }
    return text;
}
} // namespace

QString cleanHookText(const QString &raw, bool cleanRepeats) {
    QString out;
    out.reserve(raw.size());
    for (qsizetype i = 0; i < raw.size(); ++i) {
        const QChar ch = raw[i];
        if (ch == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
            out.append('\n');
            continue;
        }
        const ushort u = ch.unicode();
        if (ch == '\n' || ch == '\t') { out.append(ch); continue; }
        // Drop C0/C1 control characters and BOM/zero-width noise.
        if (u < 0x20 || (u >= 0x7F && u <= 0x9F) || u == 0xFEFF || u == 0x200B) continue;
        out.append(ch);
    }
    // Trim leading/trailing ASCII whitespace and empty lines while preserving Japanese fullwidth spaces inside text.
    qsizetype start = 0;
    while (start < out.size() && (out[start] == ' ' || out[start] == '\t' || out[start] == '\n')) ++start;
    qsizetype end = out.size();
    while (end > start && (out[end - 1] == ' ' || out[end - 1] == '\t' || out[end - 1] == '\n')) --end;
    out = out.mid(start, end - start);
    if (out.isEmpty()) return {};
    if (cleanRepeats) {
        out = stripUniformCharRepeats(out);
        out = stripCyclicPhraseRepeats(out);
    }
    return out;
}

QString mergeHookChunk(const QString &pending, const QString &incoming) {
    if (incoming.isEmpty()) return pending;
    if (pending.isEmpty()) return incoming;
    if (incoming == pending) return pending;
    // Cumulative / progressive text box updates ("春" -> "春の" -> "春の風").
    if (incoming.startsWith(pending)) return incoming;
    if (pending.startsWith(incoming) && incoming.size() * 2 >= pending.size()) return pending;
    // Overlapping window ("春の風が" + "風が吹いた。" -> "春の風が吹いた。").
    const qsizetype maxOverlap = std::min(pending.size(), incoming.size());
    for (qsizetype len = maxOverlap; len >= 2; --len) {
        if (QStringView(pending).right(len) == QStringView(incoming).left(len))
            return pending + incoming.mid(len);
    }
    return pending + incoming;
}

QString hookStreamPreview(const QString &text, int maxChars) {
    QString single = text;
    single.replace('\r', ' ');
    single.replace('\n', ' ');
    single = single.trimmed();
    if (maxChars > 1 && single.size() > maxChars) return single.left(maxChars - 1) + QChar(0x2026);
    return single;
}
} // namespace novelty
