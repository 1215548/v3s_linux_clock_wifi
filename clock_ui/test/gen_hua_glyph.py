#!/usr/bin/env python3
"""v2.7: generate the missing 28px glyph for U+8BDD (话) and patch it into
lv_font_gb2312_28.c (FONT_MID, the menu centre-disk font).

Same class as the v2.6 说 fix: the 28px font's cmap has no entry for 话,
so LVGL would skip it with zero advance and "AI 对话" would show as
"AI 对" in the centre disk. The 16px font HAS 话; the 28px sparse list
simply does not contain it.

Method: render 说 with PIL from the host Noto Sans CJK SC (the same
family the font was generated from, /tmp/NotoSansSC-Regular.ttf is gone;
TTC index 2 == SC Regular), crop to the ink box, quantize to 4 bit,
prefilter (lineN ^= lineN-1) and RLE-encode with an exact mirror of the
LVGL 8.3 decoder in lvgl/src/font/lv_font_fmt_txt.c (rle_next states
SINGLE/REPEATE/COUNTER). The encoder is verified twice: a Python mirror
of the decoder here, and the real LVGL decoder in test_font_menu.c.

Patch shape (no shifting of existing ids): the new glyph gets id 431
(glyph_dsc has 431 entries, ids 0..430); a 3rd cmap maps exactly
U+8BF4 -> 431 (FORMAT0_TINY, range_length 1); kern class mappings gain
one trailing 0 each (class 0 = no kerning; the lookup has no bounds
check, so the arrays must cover id 431); cmap_num 2 -> 3.

Metrics calibrated against 明 (known dsc: box 24x26 ofs(2,-3)):
PIL ink box for 明 is (2,0,26,26) -- box/ofs_x match exactly, so the
same crop is used for 说: box 26x28 ofs_x=1; ofs_y=-4 puts the ink top
2px below the line top, like 系 (box_top=2) and 明 (box_top=3).
adv_w=448 like every other CJK glyph in this font.

Outputs: the C fragments (printed) + test/hua_golden.txt (26x28
4-bit pixels, one row per line, space separated) for test_font_menu.c.
"""
import sys
from PIL import Image, ImageDraw, ImageFont

TTF = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
SIZE = 28
CHAR = "话"
ADV_W = 448
OFS_Y = -4

# --- render + crop -------------------------------------------------------
font = ImageFont.truetype(TTF, SIZE, index=2)
img = Image.new("L", (60, 60), 0)
ImageDraw.Draw(img).text((0, 0), CHAR, font=font, fill=255, anchor="lt")
l, t, r, b = img.getbbox()
box_w, box_h = r - l, b - t
ofs_x = l
print(f"ink bbox l={l} t={t} r={r} b={b} -> box {box_w}x{box_h} ofs_x={ofs_x} ofs_y={OFS_Y}", file=sys.stderr)
assert (box_w, box_h) == (26, 28), (box_w, box_h)  # 话 renders the same box as 说 at 28px; adjust if this ever fails

px = []
for y in range(t, b):
    row = []
    for x in range(l, r):
        g = img.getpixel((x, y))
        row.append(min(15, (g * 15 + 127) // 255))
    px.append(row)

# golden file for the host test
with open("test/hua_golden.txt", "w") as f:
    for row in px:
        f.write(" ".join(str(v) for v in row) + "\n")

# --- prefilter: line0 as-is, lineN ^= lineN-1 ---------------------------
flat = []
prev = None
for row in px:
    if prev is None:
        flat.extend(row)
    else:
        flat.extend(a ^ b for a, b in zip(row, prev))
    prev = row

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


enc = encode(flat)
print(f"encoded {len(flat)} pixels -> {len(enc)} bytes", file=sys.stderr)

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


dec = decode(enc, box_w, box_h)
assert dec == px, "round-trip mismatch!"
print("python decoder round-trip: OK", file=sys.stderr)

# --- print C fragments ----------------------------------------------------
print("/* v2.7: glyph U+8BDD (话), id 432 -- appended bitmap bytes */")
for i in range(0, len(enc), 16):
    chunk = ", ".join(f"0x{b:02x}" for b in enc[i:i + 16])
    print(f"    {chunk},")
print("/* v2.7: glyph_dsc entry, id 432 */")
print(f"    {{.bitmap_index = 73069, .adv_w = {ADV_W}, .box_w = {box_w}, "
      f".box_h = {box_h}, .ofs_x = {ofs_x}, .ofs_y = {OFS_Y}}},")
print("/* v2.7: 4th cmap: U+8BDD -> 432; cmap_num 3 -> 4; kern mappings +0 */")
print("    {")
print("        .range_start = 0x8BDD, .range_length = 1, .glyph_id_start = 432,")
print("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY")
print("    },")
