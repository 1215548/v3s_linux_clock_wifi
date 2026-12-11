/* audio_m4a.c -- v2.20: M4A demuxer + ADTS helpers (see header).
 *
 * Box walking is deliberately small and defensive: every box size
 * is clamped to its parent range and to the file size, counts are
 * capped, and any inconsistency fails the parse instead of
 * trusting the file. The frame table is built in a second pass
 * from recorded stbl box offsets, so box order inside stbl does
 * not matter.
 */
#include "audio_m4a.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- big-endian readers ---- */
static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t be64(const uint8_t *p)
{
    return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}
static uint32_t be16(const uint8_t *p)
{
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}
static int type_is(const uint8_t *p, const char *t)
{
    return memcmp(p, t, 4) == 0;
}

/* Read exactly n bytes at absolute offset. 0 ok, -1 fail. */
static int read_at(FILE *f, uint64_t off, void *buf, size_t n)
{
    if (fseeko(f, (off_t)off, SEEK_SET) != 0) return -1;
    if (n && fread(buf, 1, n, f) != n) return -1;
    return 0;
}

/* One box header. content_off/content_len exclude the header. */
typedef struct {
    uint8_t type[4];
    uint64_t off;         /* box start */
    uint64_t size;        /* whole box incl. header */
    uint64_t content_off;
    uint64_t content_len;
} box_t;

/* Parse the box header at `off`, bounded by parent end `end`.
 * Returns 1 on success, 0 if no (complete) box there. */
static int box_at(FILE *f, uint64_t off, uint64_t end, box_t *b)
{
    uint8_t hdr[16];
    if (off + 8 > end) return 0;
    if (read_at(f, off, hdr, 8) != 0) return 0;
    uint32_t size32 = be32(hdr);
    uint64_t hdr_len = 8;
    uint64_t size;
    if (size32 == 1) {           /* 64-bit largesize */
        if (off + 16 > end) return 0;
        if (read_at(f, off + 8, hdr + 8, 8) != 0) return 0;
        size = be64(hdr + 8);
        hdr_len = 16;
    } else if (size32 == 0) {    /* extends to parent end */
        size = end - off;
    } else {
        size = size32;
    }
    if (size < hdr_len) return 0;
    if (off + size > end) size = end - off;   /* clamp truncated box */
    if (size < hdr_len) return 0;
    memcpy(b->type, hdr + 4, 4);
    b->off = off;
    b->size = size;
    b->content_off = off + hdr_len;
    b->content_len = size - hdr_len;
    return 1;
}

/* ---- per-track parse context ---- */
typedef struct {
    int is_audio;            /* hdlr 'soun' */
    int have_mdhd;
    uint32_t timescale;
    uint64_t md_duration;
    int have_mp4a;
    int sample_rate;
    int channels;
    uint8_t asc[64];
    int asc_len;
    /* stbl box content ranges, 0 length = absent */
    uint64_t stts_off, stts_len;
    uint64_t stsc_off, stsc_len;
    uint64_t stsz_off, stsz_len;
    uint64_t stco_off, stco_len;
    int stco_is64;
} track_t;

/* esds descriptor walk: find DecoderSpecificInfo (tag 0x05) and
 * copy its payload (the AudioSpecificConfig). Recursive descent
 * over 0x03 (ES_Descriptor) / 0x04 (DecoderConfigDescriptor). */
static int esds_find_asc(const uint8_t *p, size_t len,
                         uint8_t *asc, int asc_cap)
{
    size_t pos = 0;
    while (pos < len) {
        uint8_t tag = p[pos++];
        /* descriptor length: up to 4 bytes, 0x80 = continuation */
        size_t dlen = 0;
        int nb = 0;
        while (pos < len && nb < 4) {
            uint8_t b = p[pos++];
            dlen = (dlen << 7) | (size_t)(b & 0x7F);
            nb++;
            if (!(b & 0x80)) break;
        }
        if (pos + dlen > len) dlen = len - pos;
        if (tag == 0x05) {
            if (dlen == 0 || dlen > (size_t)asc_cap) return 0;
            memcpy(asc, p + pos, dlen);
            return (int)dlen;
        }
        if (tag == 0x03 && dlen >= 3) {
            /* ES_ID(2) + flags(1); flag bits may add fields, but
             * the nested descriptors follow right after the fixed
             * part in every real-world file; also try skipping
             * the optional fields when flags say so. */
            size_t skip = 3;
            uint8_t flags = p[pos + 2];
            if (flags & 0x80) skip += 2;        /* streamDependence */
            if (flags & 0x40) {                 /* URL_Flag */
                if (pos + skip < pos + dlen)
                    skip += 1 + p[pos + skip];
            }
            if (flags & 0x20) skip += 2;        /* OCRstreamFlag */
            if (skip < dlen) {
                int r = esds_find_asc(p + pos + skip, dlen - skip,
                                      asc, asc_cap);
                if (r > 0) return r;
            }
        } else if (tag == 0x04 && dlen >= 13) {
            /* DecoderConfigDescriptor fixed part is 13 bytes,
             * DecoderSpecificInfo follows. */
            int r = esds_find_asc(p + pos + 13, dlen - 13,
                                  asc, asc_cap);
            if (r > 0) return r;
        }
        pos += dlen;
    }
    return 0;
}

/* Parse an stsd box content: first entry must be mp4a; extract
 * channels/rate and the esds ASC. 0 ok, -1 fail. */
static int parse_stsd(FILE *f, const box_t *stsd, track_t *tr)
{
    if (stsd->content_len < 8) return -1;
    uint8_t hdr[8];
    if (read_at(f, stsd->content_off, hdr, 8) != 0) return -1;
    uint32_t count = be32(hdr + 4);
    if (count < 1) return -1;
    box_t entry;
    if (!box_at(f, stsd->content_off + 8,
                stsd->content_off + stsd->content_len, &entry))
        return -1;
    if (!type_is(entry.type, "mp4a")) return -1;
    /* Read the whole entry (bounded) -- fields + child boxes. */
    uint64_t elen = entry.size;
    if (elen < 36 || elen > 65536) return -1;
    uint8_t *buf = (uint8_t *)malloc((size_t)elen);
    if (!buf) return -1;
    int rc = -1;
    if (read_at(f, entry.off, buf, (size_t)elen) != 0) goto out;
    tr->channels = (int)be16(buf + 24);
    tr->sample_rate = (int)(be32(buf + 32) >> 16);
    tr->have_mp4a = 1;
    /* Child boxes start after the fixed mp4a fields: 36 bytes for
     * version 0, 52 for version 1. Walk children looking for esds;
     * if the walk finds nothing, fall back to scanning for the
     * esds box signature inside the entry (some muxers pad). */
    {
        int version = (int)be16(buf + 16);
        size_t starts[2] = { 36, 52 };
        int nstarts = (version == 1) ? 2 : 1;
        for (int s = 0; s < nstarts && tr->asc_len == 0; s++) {
            size_t pos = starts[s];
            while (pos + 8 <= (size_t)elen) {
                uint32_t bsz = be32(buf + pos);
                if (bsz < 8 || pos + bsz > (size_t)elen) break;
                if (type_is(buf + pos + 4, "esds") && bsz > 12) {
                    /* skip size+type+version/flags */
                    tr->asc_len = esds_find_asc(buf + pos + 12,
                                                bsz - 12,
                                                tr->asc,
                                                (int)sizeof(tr->asc));
                    break;
                }
                pos += bsz;
            }
        }
        if (tr->asc_len == 0) {
            for (size_t i = 36; i + 12 <= (size_t)elen; i++) {
                if (type_is(buf + i + 4, "esds")) {
                    uint32_t bsz = be32(buf + i);
                    if (bsz >= 12 && i + bsz <= (size_t)elen) {
                        tr->asc_len = esds_find_asc(buf + i + 12,
                                                    bsz - 12,
                                                    tr->asc,
                                                    (int)sizeof(tr->asc));
                        if (tr->asc_len > 0) break;
                    }
                }
            }
        }
    }
    rc = 0;
out:
    free(buf);
    return rc;
}

/* Walk one container range, dispatching on box type via callback
 * style switch in the caller -- here: stbl children. */
static void parse_stbl(FILE *f, const box_t *stbl, track_t *tr)
{
    uint64_t pos = stbl->content_off;
    uint64_t end = stbl->content_off + stbl->content_len;
    box_t b;
    while (box_at(f, pos, end, &b)) {
        if (type_is(b.type, "stsd")) {
            parse_stsd(f, &b, tr);
        } else if (type_is(b.type, "stts")) {
            tr->stts_off = b.content_off; tr->stts_len = b.content_len;
        } else if (type_is(b.type, "stsc")) {
            tr->stsc_off = b.content_off; tr->stsc_len = b.content_len;
        } else if (type_is(b.type, "stsz")) {
            tr->stsz_off = b.content_off; tr->stsz_len = b.content_len;
        } else if (type_is(b.type, "stco")) {
            tr->stco_off = b.content_off; tr->stco_len = b.content_len;
            tr->stco_is64 = 0;
        } else if (type_is(b.type, "co64")) {
            tr->stco_off = b.content_off; tr->stco_len = b.content_len;
            tr->stco_is64 = 1;
        }
        pos = b.off + b.size;
    }
}

static void parse_minf(FILE *f, const box_t *minf, track_t *tr)
{
    uint64_t pos = minf->content_off;
    uint64_t end = minf->content_off + minf->content_len;
    box_t b;
    while (box_at(f, pos, end, &b)) {
        if (type_is(b.type, "stbl")) parse_stbl(f, &b, tr);
        pos = b.off + b.size;
    }
}

static void parse_mdia(FILE *f, const box_t *mdia, track_t *tr)
{
    uint64_t pos = mdia->content_off;
    uint64_t end = mdia->content_off + mdia->content_len;
    box_t b;
    while (box_at(f, pos, end, &b)) {
        if (type_is(b.type, "mdhd") && b.content_len >= 20) {
            uint8_t buf[32];
            size_t want = b.content_len < sizeof(buf)
                          ? (size_t)b.content_len : sizeof(buf);
            if (read_at(f, b.content_off, buf, want) == 0) {
                int version = buf[0];
                if (version == 1 && want >= 32) {
                    tr->timescale = be32(buf + 20);
                    tr->md_duration = be64(buf + 24);
                    tr->have_mdhd = 1;
                } else if (version == 0 && want >= 20) {
                    tr->timescale = be32(buf + 12);
                    tr->md_duration = be32(buf + 16);
                    tr->have_mdhd = 1;
                }
            }
        } else if (type_is(b.type, "hdlr") && b.content_len >= 12) {
            uint8_t buf[12];
            if (read_at(f, b.content_off, buf, 12) == 0)
                tr->is_audio = type_is(buf + 8, "soun");
        } else if (type_is(b.type, "minf")) {
            parse_minf(f, &b, tr);
        }
        pos = b.off + b.size;
    }
}

/* Find the audio track. Fills *tr. 0 ok, -1 fail. */
static int find_audio_track(FILE *f, uint64_t file_size, track_t *tr)
{
    memset(tr, 0, sizeof(*tr));
    uint64_t pos = 0;
    box_t b;
    int found = 0;
    while (box_at(f, pos, file_size, &b)) {
        if (type_is(b.type, "moov")) {
            uint64_t tpos = b.content_off;
            uint64_t tend = b.content_off + b.content_len;
            box_t tb;
            while (box_at(f, tpos, tend, &tb)) {
                if (type_is(tb.type, "trak")) {
                    track_t cand;
                    memset(&cand, 0, sizeof(cand));
                    uint64_t mpos = tb.content_off;
                    uint64_t mend = tb.content_off + tb.content_len;
                    box_t mb;
                    while (box_at(f, mpos, mend, &mb)) {
                        if (type_is(mb.type, "mdia"))
                            parse_mdia(f, &mb, &cand);
                        mpos = mb.off + mb.size;
                    }
                    /* Audio track = hdlr soun + mp4a sample entry.
                     * Keep the first; a lone mp4a track without a
                     * readable hdlr also counts. */
                    if (cand.have_mp4a && (cand.is_audio || !found)) {
                        *tr = cand;
                        found = 1;
                        if (cand.is_audio) return 0;
                    }
                }
                tpos = tb.off + tb.size;
            }
        }
        pos = b.off + b.size;
    }
    return found ? 0 : -1;
}

static uint64_t file_size_of(FILE *f)
{
    if (fseeko(f, 0, SEEK_END) != 0) return 0;
    off_t n = ftello(f);
    return n > 0 ? (uint64_t)n : 0;
}

int audio_m4a_is_ftyp_file(const char *path)
{
    if (!path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t hdr[12];
    size_t got = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    return got >= 8 && type_is(hdr + 4, "ftyp");
}

int audio_m4a_probe(const char *path, long *duration_sec,
                    int *sample_rate, int *channels)
{
    if (!path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    track_t tr;
    int rc = find_audio_track(f, file_size_of(f), &tr);
    fclose(f);
    if (rc != 0) return -1;
    if (duration_sec) {
        *duration_sec = (tr.have_mdhd && tr.timescale > 0)
            ? (long)(tr.md_duration / tr.timescale) : 0;
    }
    if (sample_rate) *sample_rate = tr.sample_rate;
    if (channels) *channels = tr.channels;
    return 0;
}

/* Read a whole box content into malloc'd memory (bounded). */
static uint8_t *read_box_content(FILE *f, uint64_t off, uint64_t len,
                                 uint64_t cap)
{
    if (len == 0 || len > cap) return NULL;
    uint8_t *buf = (uint8_t *)malloc((size_t)len);
    if (!buf) return NULL;
    if (read_at(f, off, buf, (size_t)len) != 0) {
        free(buf);
        return NULL;
    }
    return buf;
}

#define M4A_MAX_FRAMES 2000000
#define M4A_MAX_FRAME_BYTES (4u * 1024u * 1024u)

int audio_m4a_open(const char *path, m4a_demux_t *d)
{
    if (!path || !d) return -1;
    memset(d, 0, sizeof(*d));
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint64_t fsize = file_size_of(f);
    track_t tr;
    if (find_audio_track(f, fsize, &tr) != 0) {
        fclose(f);
        return -1;
    }
    if (tr.stsz_len < 12 || tr.stco_len < 8 || tr.stsc_len < 8) {
        fclose(f);
        return -1;
    }
    uint8_t *stsz = read_box_content(f, tr.stsz_off, tr.stsz_len,
                                     64u * 1024u * 1024u);
    uint8_t *stsc = read_box_content(f, tr.stsc_off, tr.stsc_len,
                                     16u * 1024u * 1024u);
    uint8_t *stco = read_box_content(f, tr.stco_off, tr.stco_len,
                                     64u * 1024u * 1024u);
    uint8_t *stts = tr.stts_len
        ? read_box_content(f, tr.stts_off, tr.stts_len,
                           16u * 1024u * 1024u)
        : NULL;
    int rc = -1;
    if (!stsz || !stsc || !stco) goto out;

    uint32_t uniform_size = be32(stsz + 4);
    uint32_t n_frames = be32(stsz + 8);
    if (n_frames == 0 || n_frames > M4A_MAX_FRAMES) goto out;
    if (uniform_size == 0 &&
        tr.stsz_len < 12 + (uint64_t)n_frames * 4) goto out;

    uint32_t n_chunks = be32(stco + 4);
    uint32_t chunk_entry = tr.stco_is64 ? 8 : 4;
    if (n_chunks == 0 ||
        tr.stco_len < 8 + (uint64_t)n_chunks * chunk_entry) goto out;

    uint32_t n_stsc = be32(stsc + 4);
    if (n_stsc == 0 || tr.stsc_len < 8 + (uint64_t)n_stsc * 12)
        goto out;

    d->frame_offset = (uint64_t *)calloc(n_frames, sizeof(uint64_t));
    d->frame_size = (uint32_t *)calloc(n_frames, sizeof(uint32_t));
    d->frame_time = (uint64_t *)calloc(n_frames, sizeof(uint64_t));
    if (!d->frame_offset || !d->frame_size || !d->frame_time) goto out;
    d->n_frames = (int)n_frames;

    uint32_t max_sz = 0;
    for (uint32_t i = 0; i < n_frames; i++) {
        uint32_t sz = uniform_size ? uniform_size
                                   : be32(stsz + 12 + (size_t)i * 4);
        if (sz == 0 || sz > M4A_MAX_FRAME_BYTES) goto out;
        d->frame_size[i] = sz;
        if (sz > max_sz) max_sz = sz;
    }
    d->max_frame_size = max_sz;

    /* Frame offsets via chunk map. */
    {
        uint32_t idx = 0;
        uint32_t stsc_i = 0;
        for (uint32_t c = 0; c < n_chunks && idx < n_frames; c++) {
            while (stsc_i + 1 < n_stsc &&
                   be32(stsc + 8 + (size_t)(stsc_i + 1) * 12) <= c + 1)
                stsc_i++;
            uint32_t per_chunk =
                be32(stsc + 8 + (size_t)stsc_i * 12 + 4);
            if (per_chunk == 0) goto out;
            uint64_t off = tr.stco_is64
                ? be64(stco + 8 + (size_t)c * 8)
                : be32(stco + 8 + (size_t)c * 4);
            for (uint32_t s = 0; s < per_chunk && idx < n_frames; s++) {
                if (off + d->frame_size[idx] > fsize) goto out;
                d->frame_offset[idx] = off;
                off += d->frame_size[idx];
                idx++;
            }
        }
        if (idx != n_frames) goto out;
    }

    /* Frame start times from stts (expand run-length deltas). */
    {
        uint64_t cum = 0;
        uint32_t idx = 0;
        uint32_t last_delta = 1024;
        if (stts && tr.stts_len >= 8) {
            uint32_t n_stts = be32(stts + 4);
            if (tr.stts_len >= 8 + (uint64_t)n_stts * 8) {
                for (uint32_t e = 0; e < n_stts && idx < n_frames; e++) {
                    uint32_t cnt = be32(stts + 8 + (size_t)e * 8);
                    uint32_t delta = be32(stts + 8 + (size_t)e * 8 + 4);
                    if (delta) last_delta = delta;
                    for (uint32_t k = 0; k < cnt && idx < n_frames; k++) {
                        d->frame_time[idx++] = cum;
                        cum += delta;
                    }
                }
            }
        }
        while (idx < n_frames) {
            d->frame_time[idx++] = cum;
            cum += last_delta;
        }
        (void)cum;
    }

    d->timescale = tr.timescale ? tr.timescale
                                : (uint32_t)(tr.sample_rate > 0
                                             ? tr.sample_rate : 44100);
    d->sample_rate = tr.sample_rate;
    d->channels = tr.channels;
    memcpy(d->asc, tr.asc, sizeof(d->asc));
    d->asc_len = tr.asc_len;
    if (tr.have_mdhd && tr.timescale > 0) {
        d->duration_sec = (long)(tr.md_duration / tr.timescale);
    } else if (d->n_frames > 0 && d->timescale > 0) {
        uint64_t total = d->frame_time[d->n_frames - 1] + 1024;
        d->duration_sec = (long)(total / d->timescale);
    }
    rc = 0;
out:
    free(stsz);
    free(stsc);
    free(stco);
    free(stts);
    fclose(f);
    if (rc != 0) audio_m4a_close(d);
    return rc;
}

void audio_m4a_close(m4a_demux_t *d)
{
    if (!d) return;
    free(d->frame_offset);
    free(d->frame_size);
    free(d->frame_time);
    memset(d, 0, sizeof(*d));
}

int audio_m4a_frame_at_time(const m4a_demux_t *d, long start_sec)
{
    if (!d || d->n_frames <= 0) return 0;
    if (start_sec <= 0) return 0;
    uint64_t target = (uint64_t)start_sec * (uint64_t)d->timescale;
    /* First frame starting at or after target (binary search;
     * frame_time is non-decreasing). */
    int lo = 0, hi = d->n_frames;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (d->frame_time[mid] < target) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* ---- raw ADTS ---- */

static const int adts_rates[16] = {
    96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
    16000, 12000, 11025, 8000, 7350, 0, 0, 0
};

int audio_adts_parse_header(const uint8_t *p, int *frame_bytes,
                            int *rate, int *channels, int *samples)
{
    if (!p) return 0;
    if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return 0;
    /* layer bits (p[1] >> 1) & 3 must be 0 -- covered by 0xF6 mask
     * keeping sync(4) + ID(1) and requiring layer==0... mask bit
     * pattern: 1111 0 00 x -> (p[1] & 0xF6) == 0xF0. */
    int sf_idx = (p[2] >> 2) & 0x0F;
    if (sf_idx >= 13) return 0;
    int ch = ((p[2] & 0x01) << 2) | ((p[3] >> 6) & 0x03);
    int frame_len = ((p[3] & 0x03) << 11) | (p[4] << 3) |
                    ((p[5] >> 5) & 0x07);
    int raw_blocks = p[6] & 0x03;
    if (frame_len < 7) return 0;
    if (frame_bytes) *frame_bytes = frame_len;
    if (rate) *rate = adts_rates[sf_idx];
    if (channels) *channels = ch;
    if (samples) *samples = 1024 * (raw_blocks + 1);
    return 1;
}

/* Offset of the first ADTS frame (skips an ID3v2 tag), or -1. */
static long adts_first_frame_offset(FILE *f)
{
    uint8_t hdr[10];
    if (read_at(f, 0, hdr, 10) != 0) return -1;
    long off = 0;
    if (memcmp(hdr, "ID3", 3) == 0) {
        off = 10 + (long)(((hdr[6] & 0x7F) << 21) |
                          ((hdr[7] & 0x7F) << 14) |
                          ((hdr[8] & 0x7F) << 7) |
                          (hdr[9] & 0x7F));
    }
    uint8_t h[7];
    if (read_at(f, (uint64_t)off, h, 7) != 0) return -1;
    return audio_adts_parse_header(h, NULL, NULL, NULL, NULL)
               ? off : -1;
}

int audio_adts_is_file(const char *path)
{
    if (!path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    long off = adts_first_frame_offset(f);
    fclose(f);
    return off >= 0;
}

/* Buffered ADTS frame walker (seek path). v2.21: headers are
 * parsed out of a 64 KiB window refilled only when the walk
 * leaves it -- v2.20 did an fseeko+fread(7) per frame.
 * Stops at the first frame starting at/after start_sec and
 * returns its offset; past the end -> file size; -1 if no
 * valid frame. */
static long adts_walk(const char *path, long start_sec)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long off = adts_first_frame_offset(f);
    if (off < 0) {
        fclose(f);
        return -1;
    }
    uint64_t fsize = file_size_of(f);
    static uint8_t buf[65536];
    long base = -1;         /* absolute offset of buf[0] */
    size_t len = 0;         /* valid bytes in buf */
    long cum_samples = 0;
    int rate = 0;
    long result = -1;
    int saw_frame = 0;
    while ((uint64_t)off + 7 <= fsize) {
        if (base < 0 || off < base ||
            (uint64_t)(off - base) + 7 > (uint64_t)len) {
            if (fseeko(f, off, SEEK_SET) != 0) break;
            len = fread(buf, 1, sizeof(buf), f);
            base = off;
            if (len < 7) break;
        }
        const uint8_t *h = buf + (off - base);
        int fb, sr, spf;
        if (!audio_adts_parse_header(h, &fb, &sr, NULL, &spf)) {
            off++;   /* resync hunt (cheap inside the window) */
            continue;
        }
        saw_frame = 1;
        if (rate == 0) rate = sr;
        if (rate > 0 && cum_samples >= start_sec * (long)rate) {
            result = off;
            break;
        }
        cum_samples += spf;
        off += fb;
    }
    if (result < 0 && saw_frame)
        result = (long)fsize;   /* seek past end */
    fclose(f);
    return result;
}

/* v2.21: fast ADTS duration estimate for the list screen.
 * Walks at most the first 128 frames (buffered, head only) to
 * get the average bytes-per-sample, then scales by the audio
 * byte count. Exact for CBR and for files shorter than the
 * sample; approximate for VBR (display/progress only). -1 if
 * no valid frame. (v2.20 walked every frame header in the
 * file, one fseeko+fread per frame.) */
long audio_adts_scan_duration(const char *path)
{
    if (!path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long off = adts_first_frame_offset(f);
    if (off < 0) {
        fclose(f);
        return -1;
    }
    uint64_t fsize = file_size_of(f);
    static uint8_t buf[65536];
    long base = -1;
    size_t len = 0;
    long walked_bytes = 0;
    long walked_samples = 0;
    int rate = 0;
    int frames = 0;
    long cur = off;
    while (frames < 128 && (uint64_t)cur + 7 <= fsize) {
        if (base < 0 || cur < base ||
            (uint64_t)(cur - base) + 7 > (uint64_t)len) {
            if (fseeko(f, cur, SEEK_SET) != 0) break;
            len = fread(buf, 1, sizeof(buf), f);
            base = cur;
            if (len < 7) break;
        }
        int fb, sr, spf;
        if (!audio_adts_parse_header(buf + (cur - base),
                                     &fb, &sr, NULL, &spf)) {
            cur++;   /* resync hunt */
            continue;
        }
        if (rate == 0) rate = sr;
        walked_bytes += fb;
        walked_samples += spf;
        frames++;
        cur += fb;
    }
    fclose(f);
    if (frames == 0 || rate <= 0 || walked_bytes <= 0) return -1;
    if ((uint64_t)cur >= fsize) {
        /* Sampled the whole file: exact. */
        return walked_samples / rate;
    }
    double total_samples = (double)(fsize - (uint64_t)off) *
                           (double)walked_samples /
                           (double)walked_bytes;
    return (long)(total_samples / (double)rate);
}

long audio_adts_seek_offset(const char *path, long start_sec)
{
    if (!path) return -1;
    if (start_sec <= 0) {
        FILE *f = fopen(path, "rb");
        if (!f) return -1;
        long off = adts_first_frame_offset(f);
        fclose(f);
        return off;
    }
    return adts_walk(path, start_sec);
}
