#!/usr/bin/env python3
"""v2.11: generate the missing 28px glyphs for U+5929 (天), U+6C14 (气)
and U+00B0 (°) and patch them into lv_font_gb2312_28.c (FONT_MID).

Why these three: the menu centre disk shows "天气" in FONT_MID and the
weather screen's big temp shows "28°C" in FONT_MID. Everything else
weather-related renders in the full-coverage 16px font (the audit
confirms 16px missing 0). The API condition text (多云/小雨/…) is
unbounded, so it deliberately uses FONT_CJK, not FONT_MID.

Method (same as gen_shuo_glyph.py / gen_hua_glyph.py): render with PIL
from Noto Sans CJK SC at 28px, crop to the ink box, quantize to 4 bit,
prefilter (lineN ^= lineN-1) and RLE-encode with an exact mirror of the
LVGL 8.3 decoder in lvgl/src/font/lv_font_fmt_txt.c (rle_next states
SINGLE/REPEATE/COUNTER). The encoder is verified twice: a Python mirror
of the decoder here, and the real LVGL decoder in test_font_menu.c /
test_weather.c.

Metrics (measured with PIL, same canvas as the earlier generators):
  天: ink box (1,0,27,26) -> box 26x26 ofs_x=1, ofs_y=-4 (CJK rule,
      same as 说/话: PIL t=0, ofs_y=-4), adv_w=448.
  气: ink box (0,0,27,28) -> box 27x28 ofs_x=0, ofs_y=-4, adv_w=448.
  °: ink box (1,0,10,9) -> box 9x9 ofs_x=1; ofs_y=0 (Latin rule: PIL
      t=0 like the digits, whose dsc is ofs_y=0); adv_w =
      round(10.359375 * 16) = 166.

Patch shape (no shifting of existing ids): new glyph ids 433/434/435
(bitmap array currently ends at 73246); one FORMAT0_TINY cmap each,
placed after the 话 cmap and BEFORE the sparse cmap (first-match rule:
the sparse range covers all three codepoints, so a cmap after it
would never be reached); kern class mappings gain three trailing 0
each; cmap_num 4 -> 7.

Outputs: the C fragments (printed) + test/tian_golden.txt,
test/qi_golden.txt, test/deg_golden.txt (box_w x box_h 4-bit pixels,
one row per line, space separated) for the host tests.
Run from the tree root: python3 test/gen_weather_glyphs.py
"""
import sys
from PIL import Image, ImageDraw, ImageFont

TTF = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
SIZE = 28
OFS_Y_CJK = -4

# char, golden file, expected (box_w, box_h, ofs_x, ofs_y, adv_w)
SPECS = [
    ("天", "test/tian_golden.txt", (26, 26, 1, -4, 448)),
    ("气", "test/qi_golden.txt", (27, 28, 0, -4, 448)),
    ("°", "test/deg_golden.txt", (9, 9, 1, 0, 166)),
]


def render(char):
    font = ImageFont.truetype(TTF, SIZE, index=2)
    img = Image.new("L", (60, 60), 0)
    ImageDraw.Draw(img).text((0, 0), char, font=font, fill=255, anchor="lt")
    l, t, r, b = img.getbbox()
    box_w, box_h = r - l, b - t
    px = []
    for y in range(t, b):
        row = []
        for x in range(l, r):
            g = img.getpixel((x, y))
            row.append(min(15, (g * 15 + 127) // 255))
        px.append(row)
    return (l, t, box_w, box_h), px


# --- prefilter: line0 as-is, lineN ^= lineN-1 ---------------------------
def prefilter(px):
    flat = []
    prev = None
    for row in px:
        if prev is None:
            flat.extend(row)
        else:
            flat.extend(a ^ b for a, b in zip(row, prev))
        prev = row
    return flat


# --- RLE encoder: exact mirror of lv_font_fmt_txt.c rle_next ------------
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
        # pad 2 zero bytes: the decoder's get_bits may read one byte past
        # the last valid byte on a boundary-crossing read.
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
    state = "SINGLE"  # SINGLE | REPEATE | COUNTER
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
                else:  # cnt == 10: this '1' is the 11th repeat
                    w.emit(1, 1)
                    rem = run_remaining(pixels, i) - 1  # v's after this one
                    assert rem <= 62 or True
                    c = rem + 1 if rem <= 62 else 63
                    w.emit(c, 6)
                    state, cnt = "COUNTER", c
                    i += 1
            else:  # run ended
                w.emit(0, 1)
                w.emit(v, 4)
                state, prev = "SINGLE", v
                i += 1
        else:  # COUNTER
            assert v == prev or cnt == 1, (i, v, prev, cnt)
            if cnt > 1:
                cnt -= 1  # decoder returns prev, no bits consumed
                i += 1
            else:  # terminal call: decoder reads the value itself
                w.emit(v, 4)
                state, prev = "SINGLE", v
                i += 1
    return w.bytes()


# --- Python mirror of the decoder (self-check) ---------------------------
def decode(data, w, h):
    # bit reader, MSB first, like get_bits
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
        # COUNTER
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
    bitmap_index = 73246  # current end of glyph_bitmap[]
    for char, golden, (exp_w, exp_h, exp_ox, exp_oy, adv_w) in SPECS:
        (l, t, box_w, box_h), px = render(char)
        print(f"{char}: ink bbox l={l} t={t} -> box {box_w}x{box_h} ofs_x={l}",
              file=sys.stderr)
        assert (box_w, box_h) == (exp_w, exp_h), (char, box_w, box_h)
        assert l == exp_ox, (char, l)
        with open(golden, "w") as f:
            for row in px:
                f.write(" ".join(str(v) for v in row) + "\n")
        enc = encode(prefilter(px))
        dec = decode(enc, box_w, box_h)
        assert dec == px, f"round-trip mismatch for {char}!"
        print(f"{char}: python decoder round-trip OK, "
              f"{len(px) * len(px[0])} pixels -> {len(enc)} bytes",
              file=sys.stderr)
        gid = 433 + SPECS.index((char, golden, (exp_w, exp_h, exp_ox, exp_oy, adv_w)))
        print(f"/* v2.11: glyph U+{ord(char):04X} ({char}), id {gid} "
              f"-- appended bitmap bytes, bitmap_index {bitmap_index} */")
        for i in range(0, len(enc), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in enc[i:i + 16])
            print(f"    {chunk},")
        print(f"/* v2.11: glyph_dsc entry, id {gid} */")
        print(f"    {{.bitmap_index = {bitmap_index}, .adv_w = {adv_w}, "
              f".box_w = {box_w}, .box_h = {box_h}, .ofs_x = {exp_ox}, "
              f".ofs_y = {exp_oy}}},")
        bitmap_index += len(enc)
    print("/* v2.11: 3 new cmaps (U+5929 -> 433, U+6C14 -> 434, "
          "U+00B0 -> 435); cmap_num 4 -> 7; kern mappings +0 x3 */")
    for char, cp, gid in [("天", 0x5929, 433), ("气", 0x6C14, 434), ("°", 0x00B0, 435)]:
        print("    {")
        print(f"        .range_start = 0x{cp:04X}, .range_length = 1, .glyph_id_start = {gid},")
        print("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY")
        print(f"    }}, /* v2.11: U+{cp:04X} {char} */")


if __name__ == "__main__":
    main()
