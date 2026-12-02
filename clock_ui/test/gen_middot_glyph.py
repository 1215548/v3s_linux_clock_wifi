#!/usr/bin/env python3
"""v2.8: generate the missing 16px glyph for U+00B7 (· MIDDLE DOT) and patch
it into lv_font_gb2312_16.c (FONT_CJK, the font every CJK label uses).

Audit (test/audit_font16.py) found the 16px font misses exactly ONE char
used by UI strings: U+00B7, in the menu hint '拖动旋转 · 点卡片或中间进入'
and the toast hint '上滑或点空白处收起 · 下拉可改截图与时间位置' -- both
rendered with FONT_CJK, so the dot is currently an invisible gap. (The 43
chat chars from the v2.8 brief are NOT missing from this font: all 43
resolve already. The chat screen's blank Chinese had a different cause --
ui_chat.c never set a font, so everything fell back to LV_FONT_DEFAULT
Montserrat 14, which has no CJK at all. That is fixed in ui_chat.c.)

Method: same as gen_shuo_glyph.py / gen_hua_glyph.py (28px fixes), but at
16px. Render · with PIL from Noto Sans CJK SC, crop to the ink box,
quantize to 4 bit, prefilter (lineN ^= lineN-1) and RLE-encode with an
exact mirror of the LVGL 8.3 decoder in lvgl/src/font/lv_font_fmt_txt.c
(rle_next states SINGLE/REPEATE/COUNTER). Verified twice: a Python mirror
of the decoder here, and the real LVGL decoder in test_font16.c.

Metrics calibrated against siblings in the SAME 16px font (glyph top in
the 21px line = 16 - box_h - ofs_y; line top +3 is the CJK em top, from
中 box 14x14 ofs (1,-1) -> top 3):
  中  PIL ink 14x16, LVGL box 14x14 ofs (1,-1)   -> top 3
  。  PIL ink  6x6,  LVGL box  6x5  ofs (0,-1)   -> top 12 (bottom stop)
  …  PIL ink 14x3,  LVGL box 14x3  ofs (1, 5)   -> top 8 (mid-line mark)
  ·  PIL ink  4x4 (l=6): box 4x4, ofs_x = 6 (dot centred in the 16px
     em, x 6..9), ofs_y = 4 -> top 8, the same mid-line band as …, and
     the dot centre (row 10) is exactly the ideograph vertical centre.
adv_w = 256 like every other CJK glyph in this font.

Patch shape (no shifting of existing ids): the new glyph gets id 7541
(glyph_dsc has 7541 entries, ids 0..7540); bitmap bytes are appended at
bitmap_index 707642 (glyph_bitmap is 707642 bytes); ONE new cmap maps
exactly U+00B7 -> 7541 (FORMAT0_TINY, range_length 1). The cmap MUST sit
at index 1, right after the ASCII cmap and BEFORE the sparse cmap at
range_start 164 (range 164..713 already contains 183 = U+00B7; cmap
lookup is first-match, so a later cmap would never be reached -- the
same placement trap that bit the 说 fix on first attempt). cmap_num
55 -> 56. No kern change: this font uses kern_pairs (kern_classes = 0),
and new ids > 255 behave like every existing CJK id (no pair matches).

Outputs: the C fragments (printed) + test/middot_golden.txt (4x4
4-bit pixels, one row per line, space separated) for test_font16.c.
"""
import sys
from PIL import Image, ImageDraw, ImageFont

TTF = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
SIZE = 16
CHAR = "·"
ADV_W = 256
OFS_Y = 4

# --- render + crop -------------------------------------------------------
font = ImageFont.truetype(TTF, SIZE, index=2)
img = Image.new("L", (60, 60), 0)
ImageDraw.Draw(img).text((0, 0), CHAR, font=font, fill=255, anchor="lt")
l, t, r, b = img.getbbox()
box_w, box_h = r - l, b - t
ofs_x = l
print(f"ink bbox l={l} t={t} r={r} b={b} -> box {box_w}x{box_h} ofs_x={ofs_x} ofs_y={OFS_Y}", file=sys.stderr)
assert (box_w, box_h) == (4, 4), (box_w, box_h)  # middle dot at 16px; adjust if this ever fails

px = []
for y in range(t, b):
    row = []
    for x in range(l, r):
        g = img.getpixel((x, y))
        row.append(min(15, (g * 15 + 127) // 255))
    px.append(row)

# golden file for the host test
with open("test/middot_golden.txt", "w") as f:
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
print("/* v2.8: glyph U+00B7 (·), id 7541 -- appended bitmap bytes */")
for i in range(0, len(enc), 16):
    chunk = ", ".join(f"0x{b:02x}" for b in enc[i:i + 16])
    print(f"    {chunk},")
print("/* v2.8: glyph_dsc entry, id 7541 */")
print(f"    {{.bitmap_index = 707642, .adv_w = {ADV_W}, .box_w = {box_w}, "
      f".box_h = {box_h}, .ofs_x = {ofs_x}, .ofs_y = {OFS_Y}}},")
print("/* v2.8: 2nd cmap: U+00B7 -> 7541, BEFORE the sparse cmap at 164; cmap_num 55 -> 56 */")
print("    {")
print("        .range_start = 0xB7, .range_length = 1, .glyph_id_start = 7541,")
print("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY")
print("    },")
