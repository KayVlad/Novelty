#include "text_pipeline.h"
#include <QtCore/qstringlist.h>
#include <QtCore/qregularexpression.h>
#include <algorithm>

namespace novelty {
namespace {
// Some engines redraw the entire text box for each new character. LunaHook
// can deliver all those snapshots in one event, e.g. 「「春「春の「春の風…
QStringView progressiveLine(QStringView text) {
    if (text.size() < 10) return {};
    const auto first = text.indexOf(text.front(), 1);
    if (first < 1 || first > text.size() / 4) return {};
    auto previous = text.left(first);
    auto rest = text.mid(first);
    int growth = 0;
    while (rest.startsWith(previous)) {
        // Search past the matching prefix so repeated characters inside
        // the dialogue stay intact. A frame can be skipped or drawn twice.
        const auto next = rest.indexOf(previous, previous.size());
        const auto frame = next < 0 ? rest : rest.left(next);
        if (frame.size() > previous.size() + 8) return {};
        if (frame.size() > previous.size()) ++growth;
        if (next < 0) {
            if (growth < 3 || frame.size() < 4) return {};
            return frame;
        }
        previous = frame;
        rest = rest.mid(next);
    }
    return {};
}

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

// KiriKiri can interleave the outline (every glyph drawn twice) and the
// normal text in one buffer. Only accept frames confirmed by the last one.
QString quotedRedraw(const QString &text) {
    const auto open = text.front();
    if (open != QChar(0x300c) && open != QChar(0x300e)) return {};
    if (text.count(open) < 4) return {};
    QString previous;
    int growth = 0;
    bool doubled = false;
    for (qsizetype start = 0; start < text.size();) {
        auto body = start + 1;
        while (body < text.size() && text[body] == open) ++body;
        const auto next = text.indexOf(open, body);
        const auto end = next < 0 ? text.size() : next;
        auto frame = text.mid(body, end - body);
        while (frame.endsWith('\n')) frame.chop(1);
        if (body - start >= 2 && !frame.isEmpty() && frame.size() % 2 == 0) {
            QString glyphs;
            for (qsizetype i = 0; i < frame.size() && frame[i] == frame[i + 1]; i += 2)
                glyphs += frame[i];
            if (glyphs.size() * 2 == frame.size()) {
                frame = glyphs;
                doubled = true;
            }
        }
        if (!frame.startsWith(previous)) return {};
        if (frame.size() > previous.size()) ++growth;
        previous = frame;
        start = end;
    }
    if (growth < (doubled ? 2 : 3) || previous.size() < 4) return {};
    return open + previous;
}

const QRegularExpression marked(R"(%([lI|])([^%;:\n]{1,128})[;:]([^%\n]{1,128})%\1[;:])");
const QRegularExpression eruby(R"tag(\[eruby\s+text="([^"]*)"\s+str="([^"]*)"\])tag");
const QRegularExpression aozora(R"([｜|]([^｜|《》\n]{1,128})《([^《》\n]{1,128})》)");
QString stripRuby(QString text) {
    static const QRegularExpression ruby(R"(\[ruby\s+text=[^\]\n]+\])");
    return text.replace(marked, "\\2").replace(ruby, "").replace(eruby, "\\2").replace(aozora, "\\1");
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

QJsonObject hookReadings(const QString &raw, const QString &processed) {
    QJsonObject readings;
    // Filtering may have removed, replaced or duplicated a span. Only use
    // explicit readings whose written form is still unambiguous in the line.
    auto collect = [&](const QRegularExpression &pattern, int baseGroup, int kanaGroup) {
        auto it = pattern.globalMatch(raw);
        while (it.hasNext() && readings.size() < 128) {
            const auto match = it.next();
            const auto base = match.captured(baseGroup), kana = match.captured(kanaGroup);
            if (!base.isEmpty() && !kana.isEmpty() && base.size() <= 128 && kana.size() <= 128 &&
                processed.count(base) == 1) readings.insert(base, kana);
        }
    };
    if (raw.contains(u'《')) collect(aozora, 1, 2);
    if (raw.contains("[eruby")) collect(eruby, 2, 1);
    if (raw.contains(u'%')) collect(marked, 2, 3);
    return readings;
}

QString cleanHookText(const QString &raw, bool cleanRepeats) {
    HookFilters filters;
    filters.redraws = filters.characters = filters.phrases = cleanRepeats;
    filters.ruby = false;
    return processHookText(raw, filters);
}

QString processHookText(const QString &raw, const HookFilters &filters, QString *error) {
    if (error) error->clear();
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
    if (filters.ruby) out = stripRuby(out);
    if (filters.redraws && !out.isEmpty()) {
        const auto quoted = quotedRedraw(out);
        if (!quoted.isEmpty()) out = quoted;
        else if (const auto finalFrame = progressiveLine(out); !finalFrame.isEmpty()) out = finalFrame.toString();
    }
    if (filters.characters) out = stripUniformCharRepeats(out);
    if (filters.phrases) out = stripCyclicPhraseRepeats(out);
    if (filters.joinLines) out.remove('\n');
    if (!filters.find.isEmpty()) {
        if (filters.regex) {
            const QRegularExpression pattern("(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=100)" + filters.find);
            if (!pattern.isValid()) {
                if (error) *error = pattern.errorString();
                return out;
            }
            // Bound expansion as we go. A lookahead can capture an entire
            // sentence at every character, even when the match is empty.
            QString replaced;
            qsizetype start = 0;
            auto matches = pattern.globalMatch(out);
            while (matches.hasNext() && replaced.size() < 4096) {
                const auto match = matches.next();
                replaced += QStringView(out).mid(start, match.capturedStart() - start);
                start = match.capturedEnd();
                for (qsizetype i = 0; i < filters.replacement.size() && replaced.size() < 4096; ++i) {
                    if (filters.replacement[i] == '\\' && i + 1 < filters.replacement.size()) {
                        const int group = filters.replacement[i+1].digitValue();
                        if (group > 0 && group <= pattern.captureCount()) {
                            replaced += match.capturedView(group);
                            ++i;
                            continue;
                        }
                    }
                    replaced += filters.replacement[i];
                }
            }
            if (replaced.size() < 4096) replaced += QStringView(out).mid(start);
            out = replaced;
        } else out.replace(filters.find, filters.replacement);
        out.truncate(4096);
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
int hookDialogueScore(const QStringList &lines) {
    // Sample a fixed window so a very busy UI hook doesn't win on volume.
    QStringList samples;
    int sentences = 0;
    for (qsizetype i = std::max<qsizetype>(0, lines.size() - 6); i < lines.size(); ++i) {
        const auto &line = lines[i];
        if (line.size() < 5 || line.size() > 512 || samples.contains(line) ||
            line.contains(QChar::ReplacementCharacter)) continue;
        if (std::count_if(line.begin(), line.end(), [](QChar c) { return c.isLetter(); }) < 4) continue;
        samples.append(line);
        if (QStringLiteral("。！？…」』?!.”\"").contains(line.back())) ++sentences;
    }
    if (samples.size() < 3 || sentences < 2) return 0;
    return sentences * 2 + int(samples.size());
}
} // namespace novelty
