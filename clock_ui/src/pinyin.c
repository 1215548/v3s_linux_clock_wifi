/* pinyin.c -- v2.9: toneless pinyin lookup over the generated tables.
 * Pure lookup, no LVGL, no threads, no allocation: safe to call from
 * the UI thread on every keystroke. Binary search over the 413 sorted
 * syllables; the candidate list is a slice of the static table. */
#include <string.h>
#include "pinyin.h"

int pinyin_lookup(const char *syl, const uint16_t **out)
{
    int lo = 0, hi = PINYIN_SYL_COUNT - 1;
    if (!syl || !syl[0] || !out) return 0;
    *out = NULL;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(syl, pinyin_syls[mid].syl);
        if (c == 0) {
            *out = &pinyin_chars[pinyin_syls[mid].off];
            return pinyin_syls[mid].cnt;
        }
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return 0;
}

int pinyin_utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}
