"""One private stdin request from the reader. Return original spans and optional kana."""
import json
import re
import sys

KANJI = re.compile(r"[々〇㐀-䶿一-鿿\U00020000-\U000323af]")
HIRAGANA = str.maketrans({n: n - 0x60 for n in range(0x30a1, 0x30f7)})


def annotate(text, readings, tokenizer):
    parts = []

    def add(base, kana=""):
        if not base:
            return
        if not kana and parts and not parts[-1][1]:
            parts[-1][0] += base
        else:
            parts.append([base, kana])

    def analyze(chunk):
        if not chunk or not tokenizer or not KANJI.search(chunk):
            add(chunk)
            return
        for word in tokenizer.tokenize(chunk):
            base = word.raw_surface()
            kana = word.reading_form().translate(HIRAGANA)
            if word.is_oov() or not KANJI.search(base) or not re.fullmatch("[ぁ-ゖー]+", kana):
                add(base)
                continue
            # Keep kana already written before/after the kanji outside the ruby.
            left, right = 0, len(base)
            while left < right and kana.startswith(base[left]):
                left += 1
                kana = kana[1:]
            while right > left and kana.endswith(base[right - 1]):
                right -= 1
                kana = kana[:-1]
            add(base[:left])
            add(base[left:right], kana)
            add(base[right:])

    # Game-supplied readings take precedence over dictionary guesses.
    start = 0
    for base in readings:
        index = text.find(base, start)
        if index < 0:
            continue
        analyze(text[start:index])
        add(base, readings[base].translate(HIRAGANA))
        start = index + len(base)
    analyze(text[start:])
    if "".join(base for base, _ in parts) != text:
        raise ValueError("Surface mismatch")
    return parts


if __name__ == "__main__":
    record = json.load(sys.stdin.buffer)
    readings = record.get("readings", {})
    readings = dict(sorted(readings.items(), key=lambda pair: record["text"].find(pair[0])))
    try:
        from sudachipy import Dictionary
        tokenizer = Dictionary(dict="core").tokenizer()
    except ImportError:
        if not readings:
            sys.exit(2)
        tokenizer = None
    print(json.dumps(annotate(record["text"], readings, tokenizer), ensure_ascii=True))
