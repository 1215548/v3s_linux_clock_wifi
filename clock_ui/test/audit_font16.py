#!/usr/bin/env python3
"""v2.8 audit: every non-ASCII char used in UI string literals across src/*.c
and src/*.h, checked against a font's cmap with the EXACT LVGL 8.3 decoder
semantics from lvgl/src/font/lv_font_fmt_txt.c get_glyph_dsc_id():

  - cmaps are scanned in order; the FIRST cmap whose range contains the
    codepoint wins, even if it yields glyph_id 0 (char skipped).
  - FORMAT0_TINY: glyph_id = start + rcp (always >= 1 -> present).
  - FORMAT0_FULL: glyph_id = start + ofs8[rcp] (always >= 1 -> present).
  - SPARSE_TINY / SPARSE_FULL: present iff (cp - range_start) is in
    unicode_list (binary search); otherwise glyph_id stays 0 -> missing.
  - A returned glyph id whose glyph_dsc has adv_w == 0 is also invisible
    (only id 0 is reserved; space has adv_w > 0).

Usage: audit_font16.py [font.c ...]  (default: lv_font_gb2312_16.c
and lv_font_gb2312_28.c in the tree root).
Prints per-font missing chars with U+XXXX, the char, and the source
files/strings they appear in. Exit 1 if anything is missing.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"

# v2.11: files whose strings are rendered ONLY in the 16px font
# (FONT_CJK). wx_cities.h holds the province/city names shown in the
# weather screen's dropdowns (lv_dropdown + list, both FONT_CJK); the
# 16px font covers all GB2312 chars, so they render there. They are
# never shown in the 28px font, so the 28px check would be a false
# positive for them -- skip those chars for the 28px font only. A char
# that also appears in any other file is still checked in both fonts.
FONT16_ONLY = {"wx_cities.h"}


def extract_strings():
    """Return {char: set((file, string))} for non-ASCII chars in real C
    string literals only (comments and char literals excluded). Tokenizes
    the file tracking normal / line-comment / block-comment / string /
    char-literal states; decodes \\n \\t \\\" \\\\ \\xHH escapes."""
    out = {}
    for p in sorted(SRC.glob("*.c")) + sorted(SRC.glob("*.h")):
        text = p.read_text(errors="replace")
        i, n = 0, len(text)
        while i < n:
            c = text[i]
            if c == "/" and i + 1 < n and text[i + 1] == "/":
                j = text.find("\n", i)
                i = n if j < 0 else j
            elif c == "/" and i + 1 < n and text[i + 1] == "*":
                j = text.find("*/", i + 2)
                i = n if j < 0 else j + 2
            elif c == "'":
                # char literal: skip to closing ' (handle escapes)
                i += 1
                while i < n and text[i] != "'":
                    i += 2 if text[i] == "\\" else 1
                i += 1
            elif c == '"':
                j = i + 1
                buf = []
                while j < n and text[j] != '"':
                    if text[j] == "\\" and j + 1 < n:
                        e = text[j + 1]
                        if e == "x":
                            k = j + 2
                            hx = ""
                            while k < n and text[k] in "0123456789abcdefABCDEF":
                                hx += text[k]
                                k += 1
                            buf.append(chr(int(hx, 16)) if hx else "x")
                            j = k
                        else:
                            buf.append({"n": "\n", "t": "\t", "r": "\r",
                                        '"': '"', "\\": "\\", "'": "'",
                                        "0": "\0"}.get(e, e))
                            j += 2
                    elif text[j] == "\n":
                        break  # unterminated literal: bail out
                    else:
                        buf.append(text[j])
                        j += 1
                s = "".join(buf)
                for ch in s:
                    if ord(ch) > 127:
                        out.setdefault(ch, set()).add((p.name, s))
                i = j + 1
            else:
                i += 1
    return out


def parse_int(tok):
    return int(tok, 16) if tok.lower().startswith("0x") else int(tok)


def parse_font(path):
    text = Path(path).read_text(errors="replace")
    arrays = {}
    for m in re.finditer(
        r"static const (?:uint16_t|uint8_t) (\w+)\[\] = \{(.*?)\};",
        text, re.S,
    ):
        vals = [parse_int(t) for t in re.findall(r"0x[0-9a-fA-F]+|\d+", m.group(2))]
        arrays[m.group(1)] = vals
    cmaps = []
    cmap_re = re.compile(
        r"\{\s*\.range_start\s*=\s*(0x[0-9a-fA-F]+|\d+),\s*\.range_length\s*=\s*"
        r"(0x[0-9a-fA-F]+|\d+),\s*\.glyph_id_start\s*=\s*(0x[0-9a-fA-F]+|\d+),"
        r"\s*\.unicode_list\s*=\s*(\w+|NULL),\s*\.glyph_id_ofs_list\s*=\s*"
        r"(\w+|NULL),\s*\.list_length\s*=\s*(0x[0-9a-fA-F]+|\d+),\s*\.type\s*=\s*"
        r"(LV_FONT_FMT_TXT_CMAP_\w+)",
        re.S,
    )
    for m in cmap_re.finditer(text):
        cmaps.append(
            {
                "start": parse_int(m.group(1)),
                "length": parse_int(m.group(2)),
                "gid_start": parse_int(m.group(3)),
                "ulist": None if m.group(4) == "NULL" else m.group(4),
                "ofs": None if m.group(5) == "NULL" else m.group(5),
                "list_len": parse_int(m.group(6)),
                "type": m.group(7),
            }
        )
    # glyph_dsc adv_w per id
    dsc_re = re.compile(
        r"\{\.bitmap_index\s*=\s*\d+,\s*\.adv_w\s*=\s*(\d+),"
    )
    dsc_sec = re.search(
        r"static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc\[\] = \{(.*?)\n\};",
        text, re.S,
    )
    adv = [int(v) for v in dsc_re.findall(dsc_sec.group(1))] if dsc_sec else []
    cmap_num = re.search(r"\.cmap_num\s*=\s*(\d+)", text)
    return {
        "name": Path(path).name,
        "cmaps": cmaps,
        "arrays": arrays,
        "adv": adv,
        "cmap_num": int(cmap_num.group(1)) if cmap_num else len(cmaps),
    }


def glyph_id(font, cp):
    """Mirror get_glyph_dsc_id(); None -> no cmap covers it, 0 -> skipped."""
    for c in font["cmaps"]:
        rcp = cp - c["start"]
        if rcp < 0 or rcp >= c["length"]:
            continue
        t = c["type"]
        if t == "LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY":
            return c["gid_start"] + rcp
        if t == "LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL":
            ofs = font["arrays"][c["ofs"]]
            return c["gid_start"] + ofs[rcp]
        if t in ("LV_FONT_FMT_TXT_CMAP_SPARSE_TINY", "LV_FONT_FMT_TXT_CMAP_SPARSE_FULL"):
            ul = font["arrays"][c["ulist"]]
            if rcp in ul:
                if t == "LV_FONT_FMT_TXT_CMAP_SPARSE_TINY":
                    return c["gid_start"] + ul.index(rcp)
                ofs = font["arrays"][c["ofs"]]
                return c["gid_start"] + ofs[ul.index(rcp)]
            return 0
        raise ValueError(f"unknown cmap type {t}")
    return None


def main():
    fonts = sys.argv[1:] or [
        str(ROOT / "lv_font_gb2312_16.c"),
        str(ROOT / "lv_font_gb2312_28.c"),
    ]
    used = extract_strings()
    print(f"non-ASCII chars used in UI literals: {len(used)}")
    all_chars = sorted(used, key=lambda c: ord(c))
    print("used: " + " ".join(f"U+{ord(c):04X}" for c in all_chars))
    bad = False
    for fpath in fonts:
        font = parse_font(fpath)
        assert len(font["cmaps"]) == font["cmap_num"], (
            f"{font['name']}: parsed {len(font['cmaps'])} cmaps but cmap_num="
            f"{font['cmap_num']}"
        )
        missing = []
        is_28px = "28" in Path(fpath).name
        for ch in all_chars:
            # v2.11: 16px-only chars (wx_cities.h) are not checked
            # against the 28px font -- they are never rendered in it.
            if is_28px and all(f in FONT16_ONLY for f, _ in used[ch]):
                continue
            gid = glyph_id(font, ord(ch))
            if gid is None or gid == 0:
                missing.append((ch, "no cmap" if gid is None else "sparse miss"))
            elif gid >= len(font["adv"]) or font["adv"][gid] == 0:
                missing.append((ch, f"gid {gid} adv_w 0"))
        print(f"\n== {font['name']}: {len(font['cmaps'])} cmaps, "
              f"{len(font['adv'])} glyph_dsc, missing {len(missing)} ==")
        for ch, why in missing:
            srcs = sorted({f for f, _ in used[ch]})
            print(f"  U+{ord(ch):04X} {ch}  ({why})  in {', '.join(srcs)}")
            for f, s in sorted(used[ch]):
                print(f"      [{f}] {s!r}")
        if missing:
            bad = True
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
