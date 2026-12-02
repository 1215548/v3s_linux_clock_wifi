#!/usr/bin/env python3
"""v2.9: generate the pinyin IME tables from test/pinyin.txt
(pinyin-data 0.16.1, mozillazg/pinyin-data, MIT) + the GB2312 1+2 set.

Why a table, not a rule: pinyin readings are lexical data (6763 chars,
most with 1 reading, some polyphonic). The table is compact and lives in
flash: one uint16 codepoint per (syllable, char) pair, syllables sorted
for binary search, chars inside a syllable in FREQUENCY order (Jun Da's
modern-Chinese character frequency list, test/junda_freq.txt, 5223
chars; chars outside the list sort last, by GB2312 code).
Frequency order matters because the IME commits the FIRST candidate on
space/punctuation: GB2312 order is tone/stroke order inside a syllable,
so it puts 呢 first for "ni" and 艾 first for "yi" -- the space key
would type the wrong char. Frequency order puts 你/一/中/好/绿 first
(verified by test_chat_ime.c).

Tone marks are stripped (the IME is toneless: type "zhong", pick 中/种/重
from the list). ü is normalised to 'v' (the standard pinyin-input
convention: type "lv" for 绿; "lu" stays 鲁/陆/路).

Outputs (regenerate with: python3 test/gen_pinyin_data.py):
  src/pinyin_data.c -- the two tables + counts (data only, do not edit)
  stdout -- the measurements (syllable count, pair count, byte sizes,
            GB2312 chars with no pinyin entry -- those still render in
            the font, they just cannot be typed via the IME).
Inputs: test/pinyin.txt (readings) + test/junda_freq.txt (Jun Da
frequency order, one char per line, most frequent first -- scraped
from lingua.mtsu.edu/chinese-computing/old-version1/statistics/
chisa.html, 5223 chars, GB2312-decoded; see the file's header).

The 16px font already covers all 6763 GB2312 chars (verified from the
lv_font_conv -r list in lv_font_gb2312_16.c), so the IME needs NO font
work: every candidate the table can emit decodes (test_pinyin.c checks
exactly that through the real LVGL decoder).
"""
import re
import sys
import unicodedata

TONELESS = str.maketrans({
    'ü': 'v', 'ǖ': 'v', 'ǘ': 'v', 'ǚ': 'v', 'ǜ': 'v',
})


def base_syllable(py):
    py = py.translate(TONELESS)
    # NFD: tone marks become combining marks (U+0300..U+036F) -> drop
    py = ''.join(c for c in unicodedata.normalize('NFD', py)
                 if not (0x0300 <= ord(c) <= 0x036F))
    return py.strip().lower()


def gb2312_chars():
    out = []
    for row in range(16, 88):
        for col in range(1, 95):
            try:
                ch = bytes([0xA0 + row, 0xA0 + col]).decode('gb2312')
            except Exception:
                continue
            out.append((ch, (row << 8) | col))
    return out


def main():
    gb = gb2312_chars()
    gb_code = {ch: code for ch, code in gb}
    gb_set = set(gb_code)
    print("GB2312 level 1+2 unique chars: %d" % len(gb_set))

    readings = {}  # char -> set(base syllables)
    n_lines = 0
    with open('test/pinyin.txt', encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            m = re.match(r'U\+([0-9A-Fa-f]+):\s*([^#]*?)\s*(?:#.*)?$', line)
            if not m:
                continue
            n_lines += 1
            cp = int(m.group(1), 16)
            ch = chr(cp)
            if ch not in gb_set:
                continue
            for py in m.group(2).split(','):
                py = py.strip()
                if not py:
                    continue
                readings.setdefault(ch, set()).add(base_syllable(py))
    print("pinyin.txt lines: %d" % n_lines)

    no_reading = sorted(ch for ch in gb_set if ch not in readings)
    print("GB2312 chars with NO pinyin entry: %d" % len(no_reading))
    if no_reading:
        print("  sample: %s" % ''.join(no_reading[:40]))

    # Jun Da frequency ranks (0 = most frequent); chars outside the
    # list sort last, by GB2312 code (deterministic tiebreak).
    freq_rank = {}
    with open('test/junda_freq.txt', encoding='utf-8') as f:
        for i, line in enumerate(f):
            ch = line.strip()
            if ch:
                freq_rank[ch] = i

    # (syllable -> chars), deduped, chars in FREQUENCY order
    syl_map = {}
    for ch, syls in readings.items():
        for s in syls:
            syl_map.setdefault(s, set()).add(ch)
    syls = sorted(syl_map)
    pairs = 0
    for s in syls:
        chars = sorted(syl_map[s],
                       key=lambda c: (freq_rank.get(c, 1 << 30), gb_code[c]))
        syl_map[s] = chars
        pairs += len(chars)
    for s in ('ni', 'yi', 'zhong', 'hao', 'lv', 'shi', 'wo', 'de', 'ma'):
        print("  first for %-5s: %s" % (s, ''.join(syl_map[s][:4])))
    print("distinct base syllables: %d" % len(syls))
    print("(syllable, char) pairs: %d" % pairs)
    print("max syllable length: %d" % max(len(s) for s in syls))
    print("max candidates per syllable: %d (%s)" %
          (max(len(syl_map[s]) for s in syls),
           max(syls, key=lambda s: len(syl_map[s]))))

    # keep the counts in src/pinyin.h in sync (single source of truth:
    # this generator -- the header is rewritten, not hand-edited).
    with open('src/pinyin.h', encoding='utf-8') as f:
        hdr = f.read()
    hdr = re.sub(r'#define PINYIN_SYL_COUNT \d+',
                 '#define PINYIN_SYL_COUNT %d' % len(syls), hdr)
    hdr = re.sub(r'#define PINYIN_PAIR_COUNT \d+',
                 '#define PINYIN_PAIR_COUNT %d' % pairs, hdr)
    with open('src/pinyin.h', 'w', encoding='utf-8') as f:
        f.write(hdr)

    # emit src/pinyin_data.c
    chars_flat = []
    idx_lines = []
    off = 0
    for s in syls:
        chars = syl_map[s]
        idx_lines.append('    { "%s", %d, %d },' % (s, off, len(chars)))
        chars_flat.extend(ord(c) for c in chars)
        off += len(chars)
    char_lines = []
    for i in range(0, len(chars_flat), 12):
        char_lines.append('    ' + ', '.join('0x%04X' % c
                                              for c in chars_flat[i:i + 12]) + ',')
    with open('src/pinyin_data.c', 'w', encoding='utf-8') as f:
        f.write('/* GENERATED by test/gen_pinyin_data.py from test/pinyin.txt\n')
        f.write(' * (pinyin-data 0.16.1) + the GB2312 level 1+2 set. DO NOT EDIT.\n')
        f.write(' * %d syllables, %d (syllable, char) pairs, %d bytes of tables.\n' %
                (len(syls), pairs,
                 len(syls) * 12 + len(chars_flat) * 2))
        f.write(' * Chars inside a syllable are in FREQUENCY order (Jun Da,\\n')
        f.write(' * test/junda_freq.txt; chars outside the list sort last by\\n')
        f.write(' * GB2312 code). Toneless syllables; ü is stored as "v"\\n')
        f.write(' * (type "lv" for 绿).\\n */\n')
        f.write('#include "pinyin.h"\n\n')
        f.write('const pinyin_syl_t pinyin_syls[PINYIN_SYL_COUNT] = {\n')
        f.write('\n'.join(idx_lines))
        f.write('\n};\n\n')
        f.write('const uint16_t pinyin_chars[PINYIN_PAIR_COUNT] = {\n')
        f.write('\n'.join(char_lines))
        f.write('\n};\n')
    print("wrote src/pinyin_data.c")
    print("table bytes: syls %d + chars %d = %d" %
          (len(syls) * 12, len(chars_flat) * 2,
           len(syls) * 12 + len(chars_flat) * 2))


if __name__ == '__main__':
    main()
