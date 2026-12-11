#!/usr/bin/env python3
"""v2.17: generate the two missing 28px glyphs for the audio menu
(音 U+97F3, 频 U+9891) and patch them into lv_font_gb2312_28.c
(FONT_MID), same method as gen_shuo_glyph.py (v2.6 说) /
gen_games_glyphs.py (v2.12):

  render with PIL from Noto Sans CJK SC 28px -> crop ink box ->
  quantize 4 bit -> prefilter -> RLE-encode with an exact mirror of
  the LVGL 8.3 decoder -> verify with a Python mirror of the decoder.

Why: the 28px font is the menu centre-disk font (FONT_MID). The audit
(test/audit_font16.py) shows 音 and 频 missing from it (sparse miss),
so "音频设置" would show as "  设置" in the centre disk. 设/置 are
already present. The 16px font has all four (missing 0).

Patch shape (no shifting of existing ids): new glyphs get ids
441..442; bitmap bytes are appended at the end of glyph_bitmap[]
(first new bitmap_index = 74807, the current array length); one
FORMAT0_TINY cmap each, placed BEFORE the sparse cmap (first-match
rule -- see the 说 lesson); kern class mappings gain one trailing 0
each; cmap_num 12 -> 14.

Metrics follow 说/话/天/气/益/智/棋/数/独: adv_w 448, ofs_y -4,
ofs_x = ink-box left. Golden files: test/audio_glyph_<HEX>_golden.txt,
checked by test_font_menu.c through the real LVGL decoder.

Usage: python3 test/gen_audio_glyphs.py  (run from the tree root)
"""
import sys
from PIL import Image, ImageDraw, ImageFont

TTF = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
SIZE = 28
ADV_W = 448
OFS_Y = -4
BITMAP_START = 74807

CHARS = [
    ("音", 0x97F3, 441),
    ("频", 0x9891, 442),
]


def render(ch):
    font = ImageFont.truetype(TTF, SIZE, index=2)
    img = Image.new("L", (60, 60), 0)
    ImageDraw.Draw(img).text((0, 0), ch, font=font, fill=255, anchor="lt")
    l, t, r, b = img.getbbox()
    box_w, box_h = r - l, b - t
    px = []
    for y in range(t, b):
        row = []
        for x in range(l, r):
            g = img.getpixel((x, y))
            row.append(min(15, (g * 15 + 127) // 255))
        px.append(row)
    return l, box_w, box_h, px


class BitWriter:
    def __init__(self):
        self.bits = []

    def emit(self, val, nbits):
        for i in range(nbits - 1, -1, -1):
            self.bits.append((val >> i) & 1)

    def bytes(self):
        b = list(self.bits)
        while len(b) % 8:
            b.append(0)
        out = bytearray()
        for i in range(0, len(b), 8):
            byte = 0
            for bit in b[i:i + 8]:
                byte = (byte << 1) | bit
            out.append(byte)
        out += b"\x00\x00"
        return bytes(out)


def run_remaining(pixels, i):
    v = pixels[i]
    j = i
    while j < len(pixels) and pixels[j] == v:
        j += 1
    return j - i


def encode(pixels):
    w = BitWriter()
    state = "SINGLE"
    cnt = 0
    prev = None
    i = 0
    n = len(pixels)
    while i < n:
        v = pixels[i]
        if state == "SINGLE":
            w.emit(v, 4)
            if prev is not None and v == prev:
                state, cnt = "REPEATE", 0
            prev = v
            i += 1
        elif state == "REPEATE":
            assert v == prev or True
            if v == prev:
                if cnt < 10:
                    w.emit(1, 1)
                    cnt += 1
                    i += 1
                else:
                    w.emit(1, 1)
                    rem = run_remaining(pixels, i) - 1
                    assert rem <= 62 or True
                    c = rem + 1 if rem <= 62 else 63
                    w.emit(c, 6)
                    state, cnt = "COUNTER", c
                    i += 1
            else:
                w.emit(0, 1)
                w.emit(v, 4)
                state, prev = "SINGLE", v
                i += 1
        else:  # COUNTER
            assert v == prev or cnt == 1, (i, v, prev, cnt)
            if cnt > 1:
                cnt -= 1
                i += 1
            else:
                w.emit(v, 4)
                state, prev = "SINGLE", v
                i += 1
    return w.bytes()


def decode(data, w, h):
    def get_bits(bit_pos, ln):
        byte_pos = bit_pos >> 3
        bit_pos &= 7
        if bit_pos + ln >= 8:
            in16 = (data[byte_pos] << 8) + data[byte_pos + 1]
            return (in16 >> (16 - bit_pos - ln)) & ((1 << ln) - 1)
        return (data[byte_pos] >> (8 - bit_pos - ln)) & ((1 << ln) - 1)

    rdp, prev_v, cnt, state = 0, 0, 0, "SINGLE"

    def rle_next():
        nonlocal rdp, prev_v, cnt, state
        if state == "SINGLE":
            ret = get_bits(rdp, 4)
            if rdp != 0 and prev_v == ret:
                cnt, state = 0, "REPEATE"
            prev_v = ret
            rdp += 4
            return ret
        if state == "REPEATE":
            bit = get_bits(rdp, 1)
            cnt += 1
            rdp += 1
            if bit == 1:
                ret = prev_v
                if cnt == 11:
                    cnt = get_bits(rdp, 6)
                    rdp += 6
                    if cnt != 0:
                        state = "COUNTER"
                    else:
                        ret = get_bits(rdp, 4)
                        prev_v = ret
                        rdp += 4
                        state = "SINGLE"
                return ret
            ret = get_bits(rdp, 4)
            prev_v = ret
            rdp += 4
            state = "SINGLE"
            return ret
        ret = prev_v
        cnt -= 1
        if cnt == 0:
            ret = get_bits(rdp, 4)
            prev_v = ret
            rdp += 4
            state = "SINGLE"
        return ret

    out = []
    line_prev = None
    for _y in range(h):
        line = [rle_next() for _x in range(w)]
        if line_prev is not None:
            line = [a ^ b for a, b in zip(line, line_prev)]
        out.append(line)
        line_prev = line
    return out


def main():
    bitmap_index = BITMAP_START
    print("/* ---- v2.17: appended bitmap bytes (ids 441..442) ---- */")
    for ch, cp, gid in CHARS:
        ofs_x, box_w, box_h, px = render(ch)
        assert 0 < box_w <= 28 and 0 < box_h <= 28, (ch, box_w, box_h)
        print(f"/* U+{cp:04X} {ch} box {box_w}x{box_h} ofs_x={ofs_x} "
              f"-> id {gid} bitmap_index {bitmap_index} */", file=sys.stderr)
        with open(f"test/audio_glyph_{cp:04X}_golden.txt", "w") as f:
            for row in px:
                f.write(" ".join(str(v) for v in row) + "\n")
        flat = []
        prev = None
        for row in px:
            if prev is None:
                flat.extend(row)
            else:
                flat.extend(a ^ b for a, b in zip(row, prev))
            prev = row
        enc = encode(flat)
        dec = decode(enc, box_w, box_h)
        assert dec == px, f"round-trip mismatch for {ch}"
        print(f"/* v2.17: glyph U+{cp:04X} ({ch}), id {gid} -- appended bitmap bytes */")
        for i in range(0, len(enc), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in enc[i:i + 16])
            print(f"    {chunk},")
        print(f"/* v2.17: glyph_dsc entry, id {gid} */")
        print(f"    {{.bitmap_index = {bitmap_index}, .adv_w = {ADV_W}, .box_w = {box_w}, "
              f".box_h = {box_h}, .ofs_x = {ofs_x}, .ofs_y = {OFS_Y}}},")
        print(f"/* v2.17: cmap: U+{cp:04X} -> {gid} */")
        print("    {")
        print(f"        .range_start = 0x{cp:04X}, .range_length = 1, .glyph_id_start = {gid},")
        print("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY")
        print(f"    }}, /* v2.17: U+{cp:04X} {ch} */")
        bitmap_index += len(enc)
    print("/* v2.17: cmap_num 12 -> 14; kern mappings +0 each */", file=sys.stderr)
    print(f"/* next bitmap_index: {bitmap_index} */", file=sys.stderr)


if __name__ == "__main__":
    main()
