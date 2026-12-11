/* audio_mp3.c -- v2.18: MP3 duration scan (header-only) + player
 * child mode (minimp3 decode -> ALSA "default").
 * v2.20: AAC/M4A playback (FAAD2, vendored at src/vendor/faad2/,
 * GPL -- see COPYING there) + progress-bar seek. Format is
 * sniffed by file header, never by suffix: ftyp -> M4A demux
 * (audio_m4a.c) + FAAD2, ADTS sync -> raw AAC + FAAD2, anything
 * else -> MP3/minimp3. An M4A renamed .mp3 therefore plays.
 *
 * v2.21: list-entry slowness fix. The duration probe now reads
 * only the file head (Xing/Info/VBRI frame count, else bitrate
 * estimate; ADTS likewise head-sampled in audio_m4a.c) instead
 * of walking every frame header in the file, and the remaining
 * frame walks (seek, exact scan kept for tests) refill their
 * 64 KiB window only near its end instead of memmove-ing it per
 * frame. Also: launch_nes() stops manual playback before a game
 * (ui_mp3.c mp3_stop_playback), whichever game_audio setting.
 *
 * Duration scan: parse frame headers, never decode audio data, so
 * listing is cheap. A frame header is 4 bytes: 0xFF, then 0xE0 mask
 * bits, version (2 bits: 00=MPEG2.5, 10=MPEG2, 11=MPEG1, 01 reserved),
 * layer (2 bits: 01=Layer III), protection, bitrate index (4 bits:
 * 0=free, 15=bad), samplerate index (2 bits: 3=reserved), padding,
 * private, mode (2 bits: 3=mono), ... Frame length in bytes is
 * 144*bitrate/samplerate (+padding) for MPEG-1, 72*bitrate/samplerate
 * (+padding) for MPEG-2/2.5; samples per frame are 1152 (MPEG-1)
 * and 576 (MPEG-2/2.5). Three consecutive valid frames lock the
 * stream (guards against false syncs inside ID3/tag junk); after
 * the lock, an undecodable stretch ends the scan (trailing tags).
 *
 * Player: reads the file in 64 KiB chunks, feeds minimp3, writes
 * interleaved S16 PCM with snd_pcm_writei. The PCM device is opened
 * lazily on the first decoded frame, with that frame's rate and
 * channels (MP3 rates vary: 44100 stereo is typical, 48000/mono
 * also occur); if they change mid-file the device is reopened.
 * SIGTERM/SIGINT set a stop flag -- the loop then drops the PCM
 * buffer and exits 0 (stop is clean, no half-written state).
 */
#include "audio_mp3.h"
#include "audio_m4a.h"
#include "audio_mixer.h"
#include "vendor/faad2/neaacdec.h"

#include <alsa/asoundlib.h>

#include <dirent.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MINIMP3_IMPLEMENTATION
#include "vendor/minimp3.h"

/* ---- shared helpers ---- */

int audio_mp3_name_is_mp3(const char *name)
{
    size_t n = strlen(name);
    if (n < 4) return 0;
    const char *e = name + n - 4;
    return e[0] == '.' &&
           (e[1] == 'm' || e[1] == 'M') &&
           (e[2] == 'p' || e[2] == 'P') &&
           (e[3] == '3');
}

/* v2.20: list/shuffle/count suffix set. Playback sniffs the
 * header, so this only decides what gets listed. */
int audio_mp3_name_is_music(const char *name)
{
    size_t n = strlen(name);
    if (n < 4) return 0;
    const char *e = name + n - 4;
    if (e[0] != '.') return 0;
    char a = e[1], b = e[2], c = e[3];
    if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
    if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return (a == 'm' && b == 'p' && c == '3') ||
           (a == 'm' && b == '4' && c == 'a') ||
           (a == 'a' && b == 'a' && c == 'c');
}

long audio_mp3_clamp_seek(long target_sec, long total_sec)
{
    if (target_sec < 0) return 0;
    if (total_sec > 0 && target_sec > total_sec) return total_sec;
    return target_sec;
}

long audio_mp3_duration_sec(const mp3_info_t *info)
{
    if (!info || info->rate <= 0 || info->samples <= 0) return 0;
    return info->samples / info->rate;
}

/* ---- (a) header-only duration scan ---- */

/* MPEG-1 Layer III bitrates (kbps) by index 1..14; MPEG-2/2.5 differ. */
static const int mp3_br_mpeg1[15] =
    { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };
static const int mp3_br_mpeg2[15] =
    { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 };
static const int mp3_sr_mpeg1[3] = { 44100, 48000, 32000 };
static const int mp3_sr_mpeg2[3] = { 22050, 24000, 16000 };
static const int mp3_sr_mpeg25[3] = { 11025, 12000, 8000 };

/* Parse one 4-byte header at p. On success fills frame_bytes,
 * samples_per_frame, rate, channels, bitrate (kbps) and returns
 * 1; otherwise 0. `ver` is the MPEG version id (0=2.5, 2=2, 3=1)
 * for cross-frame consistency checks by the caller. Any output
 * may be NULL. */
static int mp3_parse_header(const uint8_t *p, int *frame_bytes,
                            int *samples, int *rate, int *channels,
                            int *ver_out, int *bitrate_kbps)
{
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return 0;
    int ver = (p[1] >> 3) & 0x03;      /* 0=2.5, 1=reserved, 2=2, 3=1 */
    int layer = (p[1] >> 1) & 0x03;    /* 1 = Layer III */
    if (ver == 1 || layer != 1) return 0;
    int bri = (p[2] >> 4) & 0x0F;
    int sri = (p[2] >> 2) & 0x03;
    if (bri == 0 || bri == 15 || sri == 3) return 0;
    int pad = (p[2] >> 1) & 0x01;
    int mode = (p[3] >> 6) & 0x03;     /* 3 = mono */
    int br, sr, spf, coef;
    if (ver == 3) { br = mp3_br_mpeg1[bri]; sr = mp3_sr_mpeg1[sri]; spf = 1152; coef = 144; }
    else if (ver == 2) { br = mp3_br_mpeg2[bri]; sr = mp3_sr_mpeg2[sri]; spf = 576; coef = 72; }
    else { br = mp3_br_mpeg2[bri]; sr = mp3_sr_mpeg25[sri]; spf = 576; coef = 72; }
    int fb = (coef * br * 1000) / sr + pad;
    if (fb < 4) return 0;
    if (frame_bytes) *frame_bytes = fb;
    if (samples) *samples = spf;
    if (rate) *rate = sr;
    if (channels) *channels = (mode == 3) ? 1 : 2;
    if (ver_out) *ver_out = ver;
    if (bitrate_kbps) *bitrate_kbps = br;
    return 1;
}

static int mp3_cmp_name(const void *a, const void *b)
{
    return strcmp(((const mp3_item_t *)a)->name,
                  ((const mp3_item_t *)b)->name);
}

/* v2.21: refill threshold for the frame walks below. A frame is
 * at most ~1442 bytes (320 kbps / 32 kHz MPEG-1, 160 kbps /
 * 8 kHz MPEG-2.5), so once >= 4 KiB is buffered a whole frame
 * always fits; memmove+fread only happen near the buffer end.
 * (v2.20 refilled at the top of every frame iteration: a ~64 KiB
 * memmove per ~400-byte frame, which is what made entering the
 * MP3 list slow on the board.) */
#define MP3_WALK_REFILL_BELOW 4096

/* Full frame-header walk (exact sample count). v2.21: no longer
 * used by the list screen (audio_mp3_probe_file below is); kept
 * as the exact reference the host test compares the fast probe
 * against. */
int audio_mp3_scan_file(const char *path, mp3_info_t *info)
{
    if (!path || !info) return -1;
    memset(info, 0, sizeof(*info));
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    /* 64 KiB window + 4 KiB slack so a frame header never straddles
     * the refill boundary. */
    static uint8_t buf[65536 + 4096];
    size_t len = 0;      /* valid bytes in buf */
    size_t pos = 0;      /* scan offset inside buf */
    long base = 0;       /* absolute offset of buf[0] */
    int eof = 0;
    long total_samples = 0;
    long pending = 0;   /* samples of the pre-lock run of frames */
    int rate = 0, channels = 0, ver0 = -1;
    int locked = 0;      /* have 3 consecutive valid frames */
    int consecutive = 0;

    while (1) {
        /* Refill only when the buffered tail gets short: keep the
         * unconsumed tail, append fresh bytes. */
        if (!eof && len - pos < MP3_WALK_REFILL_BELOW) {
            if (pos > 0) {
                memmove(buf, buf + pos, len - pos);
                len -= pos;
                base += (long)pos;
                pos = 0;
            }
            size_t want = sizeof(buf) - len;
            size_t got = fread(buf + len, 1, want, f);
            len += got;
            if (got < want) eof = 1;
        }
        /* ID3v2 tag at the very start: "ID3" + 10-byte header, size
         * is synchsafe (7 bits per byte). Skip it once, by seeking
         * (embedded cover art can be megabytes -- do not hunt sync
         * through it byte by byte). */
        if (base == 0 && pos == 0 && len >= 10 &&
            memcmp(buf, "ID3", 3) == 0) {
            long tag = 10 + (long)(((buf[6] & 0x7F) << 21) |
                                   ((buf[7] & 0x7F) << 14) |
                                   ((buf[8] & 0x7F) << 7) |
                                   (buf[9] & 0x7F));
            if (buf[5] & 0x10) tag += 10;   /* ID3v2 footer */
            if (fseeko(f, tag, SEEK_SET) != 0) break;
            base = tag;
            len = 0;
            pos = 0;
            eof = 0;
            continue;
        }
        if (len - pos < 4) break;   /* need a full header */
        int fb, spf, sr, ch, ver;
        if (mp3_parse_header(buf + pos, &fb, &spf, &sr, &ch, &ver,
                             NULL)) {
            if (!locked) {
                /* Lock only on 3 consecutive frames with the same
                 * version/rate -- a lone 0xFFEx inside junk must not
                 * start the count. The first header seeds ver0/rate
                 * (rate starts 0, so the seed must happen BEFORE
                 * the consistency check, or frame 1 is misjudged). */
                if (ver0 < 0) { ver0 = ver; rate = sr; consecutive = 0; pending = 0; }
                if (ver != ver0 || sr != rate) {
                    /* Inconsistent header: treat as junk, step 1. */
                    ver0 = ver; rate = sr; consecutive = 0; pending = 0;
                    pos++;
                    continue;
                }
            }
            /* The whole frame must be buffered before it is counted:
             * a partial frame at the window end is re-parsed after
             * the refill, so counting it here would count it twice.
             * fb <= ~1442 < MP3_WALK_REFILL_BELOW, so the refill
             * condition above is guaranteed to fire. */
            if ((size_t)fb > len - pos) {
                if (eof) break;   /* truncated last frame: done */
                continue;   /* refill at loop top, re-parse */
            }
            if (!locked) {
                consecutive++;
                pending += spf;
                if (consecutive >= 3) {
                    locked = 1;
                    total_samples += pending;
                    pending = 0;
                    rate = sr;
                    channels = ch;
                }
            } else {
                total_samples += spf;
                rate = sr;
                channels = ch;
            }
            pos += (size_t)fb;
        } else {
            if (locked) break;   /* trailing tag/garbage: done */
            pos++;   /* hunt for the first sync */
        }
    }
    fclose(f);
    if (!locked || total_samples <= 0 || rate <= 0) return -1;
    info->samples = total_samples;
    info->rate = rate;
    info->channels = channels;
    return 0;
}

static uint32_t mp3_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* v2.21: fast duration probe for the list screen / progress bar.
 * Reads only the file head (skip ID3v2 by seeking, hunt the first
 * frame in one 64 KiB window, read the first frame + the last
 * 128 bytes) -- never walks the whole file, so listing stays
 * fast however large the songs are.
 *
 * Exact when the first frame carries a Xing/Info header (VBR) or
 * a VBRI header: total frames x samples-per-frame / rate.
 * Otherwise estimated from the first frame's bitrate and the
 * audio byte count (file size minus ID3v2 head, first-frame junk
 * and an ID3v1 tail): exact for CBR, approximate for VBR without
 * Xing (only the displayed duration / progress-bar end moves).
 * Returns 0 on success, -1 if no valid frame is found near the
 * head (garbage file -> listed with duration 0, may still play). */
int audio_mp3_probe_file(const char *path, mp3_info_t *info)
{
    if (!path || !info) return -1;
    memset(info, 0, sizeof(*info));
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseeko(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long fsize = (long)ftello(f);
    if (fsize < 4) { fclose(f); return -1; }

    /* Skip an ID3v2 tag by seeking (cover art can be megabytes). */
    long audio_off = 0;
    uint8_t hdr[10];
    if (fseeko(f, 0, SEEK_SET) == 0 && fread(hdr, 1, 10, f) == 10 &&
        memcmp(hdr, "ID3", 3) == 0) {
        audio_off = 10 + (long)(((hdr[6] & 0x7F) << 21) |
                                ((hdr[7] & 0x7F) << 14) |
                                ((hdr[8] & 0x7F) << 7) |
                                (hdr[9] & 0x7F));
        if (hdr[5] & 0x10) audio_off += 10;   /* ID3v2 footer */
        if (audio_off >= fsize) { fclose(f); return -1; }
    }

    /* Hunt the first valid frame in one head window. A candidate
     * must be confirmed by a second header (same version/rate)
     * exactly one frame later when that header is inside the
     * window, so a lone 0xFFEx inside junk does not lock. */
    static uint8_t win[65536];
    if (fseeko(f, audio_off, SEEK_SET) != 0) { fclose(f); return -1; }
    size_t wlen = fread(win, 1, sizeof(win), f);
    long frame_off = -1;
    int fb = 0, spf = 0, sr = 0, ch = 0, ver = 0, br = 0;
    for (size_t i = 0; i + 4 <= wlen; i++) {
        int fb2, spf2, sr2, ch2, ver2, br2;
        if (!mp3_parse_header(win + i, &fb2, &spf2, &sr2, &ch2,
                              &ver2, &br2))
            continue;
        if (i + (size_t)fb2 + 4 <= wlen) {
            int fb3, spf3, sr3, ch3, ver3;
            if (!mp3_parse_header(win + i + fb2, &fb3, &spf3, &sr3,
                                  &ch3, &ver3, NULL) ||
                ver3 != ver2 || sr3 != sr2)
                continue;   /* false sync inside junk */
        }
        frame_off = audio_off + (long)i;
        fb = fb2; spf = spf2; sr = sr2; ch = ch2; ver = ver2;
        br = br2;
        break;
    }
    if (frame_off < 0) { fclose(f); return -1; }
    info->rate = sr;
    info->channels = ch;

    /* First frame bytes, for Xing/Info/VBRI. */
    uint8_t frame[2048];
    size_t flen = 0;
    if (fseeko(f, frame_off, SEEK_SET) == 0)
        flen = fread(frame, 1, sizeof(frame), f);

    /* Xing/Info sits after header + optional CRC + side info.
     * Side-info size: MPEG-1 mono 17 / else 32; MPEG-2/2.5
     * mono 9 / else 17. */
    int side = (ver == 3) ? (ch == 1 ? 17 : 32)
                          : (ch == 1 ? 9 : 17);
    size_t xoff = 4 + ((frame[1] & 0x01) ? 0 : 2) + (size_t)side;
    long total_frames = -1;
    if (flen >= xoff + 8 &&
        (memcmp(frame + xoff, "Xing", 4) == 0 ||
         memcmp(frame + xoff, "Info", 4) == 0)) {
        uint32_t flags = mp3_be32(frame + xoff + 4);
        if ((flags & 0x01) && flen >= xoff + 12)
            total_frames = (long)mp3_be32(frame + xoff + 8);
    }
    /* VBRI (Fraunhofer) is at a fixed offset 36 from frame start:
     * "VBRI" + version(2) + delay(2) + quality(2) + bytes(4) +
     * frames(4). */
    if (total_frames <= 0 && flen >= 36 + 18 &&
        memcmp(frame + 36, "VBRI", 4) == 0)
        total_frames = (long)mp3_be32(frame + 36 + 14);
    if (total_frames > 0) {
        info->samples = total_frames * (long)spf;
        fclose(f);
        return 0;
    }

    /* Estimate: audio bytes x 8 / first-frame bitrate. Deduct an
     * ID3v1 tail (128 bytes starting "TAG") when present. */
    long audio_bytes = fsize - frame_off;
    if (fsize >= 128 &&
        fseeko(f, fsize - 128, SEEK_SET) == 0) {
        uint8_t tail[3];
        if (fread(tail, 1, 3, f) == 3 && memcmp(tail, "TAG", 3) == 0)
            audio_bytes -= 128;
    }
    fclose(f);
    if (audio_bytes <= 0 || br <= 0) return -1;
    info->samples = (long)((double)audio_bytes * 8.0 /
                           ((double)br * 1000.0) * (double)sr);
    if (info->samples <= 0) info->samples = spf;
    (void)fb;
    return 0;
}

/* v2.19: light collect -- name/path only, duration_sec left 0.
 * Shared by audio_mp3_scan_dir (which then fills durations),
 * audio_mp3_count_dir and the shuffle player (which must start
 * fast, not header-scan every file first). Same filters as the
 * v2.18 scan: no dotfiles, .mp3 suffix case-insensitive, regular
 * files only (lstat, no symlink following), name-sorted.
 * Returns the count, or -1 if the dir cannot be opened. */
static int mp3_collect_dir(const char *dir, mp3_list_t *list)
{
    if (!dir || !list) return -1;
    list->n = 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (!audio_mp3_name_is_music(e->d_name)) continue;
        if (list->n >= MP3_LIST_MAX) break;
        char full[512];
        if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full))
            continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;
        mp3_item_t *it = &list->items[list->n];
        snprintf(it->name, sizeof(it->name), "%s", e->d_name);
        snprintf(it->path, sizeof(it->path), "%s", full);
        it->duration_sec = 0;
        list->n++;
    }
    closedir(d);
    qsort(list->items, (size_t)list->n, sizeof(mp3_item_t), mp3_cmp_name);
    return list->n;
}

/* v2.20: per-file duration by header sniff (suffix lies: an M4A
 * renamed .mp3 must show its mdhd duration, not 0).
 * v2.21: MP3 uses the fast head probe (Xing/VBRI exact, else
 * bitrate estimate) and ADTS a head-sampled estimate -- the
 * list screen must not walk whole files. */
static long music_file_duration(const char *path)
{
    if (audio_m4a_is_ftyp_file(path)) {
        long dur = 0;
        if (audio_m4a_probe(path, &dur, NULL, NULL) == 0)
            return dur;
        return 0;
    }
    if (audio_adts_is_file(path)) {
        long dur = audio_adts_scan_duration(path);
        return dur > 0 ? dur : 0;
    }
    mp3_info_t info;
    return (audio_mp3_probe_file(path, &info) == 0)
        ? audio_mp3_duration_sec(&info) : 0;
}

int audio_mp3_scan_dir(const char *dir, mp3_list_t *list)
{
    int n = mp3_collect_dir(dir, list);
    if (n < 0) return -1;
    for (int i = 0; i < list->n; i++)
        list->items[i].duration_sec =
            music_file_duration(list->items[i].path);
    return list->n;
}

int audio_mp3_count_dir(const char *dir)
{
    if (!dir) return -1;
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (!audio_mp3_name_is_music(e->d_name)) continue;
        char full[512];
        if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full))
            continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;
        n++;
    }
    closedir(d);
    return n;
}

/* ---- (b) player child mode ---- */

static volatile sig_atomic_t g_mp3_stop = 0;
static void mp3_sig_stop(int sig)
{
    (void)sig;
    g_mp3_stop = 1;
}

/* Open (or reopen) the PCM device for rate/channels. Returns 0 on
 * success. On failure the caller logs and exits 1. */
static int mp3_pcm_open(snd_pcm_t **pcm, int rate, int channels)
{
    if (*pcm) {
        snd_pcm_drop(*pcm);
        snd_pcm_close(*pcm);
        *pcm = NULL;
    }
    int rc = snd_pcm_open(pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
    if (rc < 0) {
        fprintf(stderr, "[mp3] snd_pcm_open default failed: %s\n", snd_strerror(rc));
        return -1;
    }
    snd_pcm_hw_params_t *hw = NULL;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(*pcm, hw);
    snd_pcm_hw_params_set_access(*pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_hw_params_set_format(*pcm, hw, SND_PCM_FORMAT_S16_LE);
    snd_pcm_hw_params_set_channels(*pcm, hw, (unsigned int)channels);
    unsigned int r = (unsigned int)rate;
    snd_pcm_hw_params_set_rate_near(*pcm, hw, &r, NULL);
    if (snd_pcm_hw_params(*pcm, hw) < 0) {
        fprintf(stderr, "[mp3] snd_pcm_hw_params failed (rate %d, ch %d)\n",
                rate, channels);
        snd_pcm_close(*pcm);
        *pcm = NULL;
        return -1;
    }
    fprintf(stderr, "[mp3] pcm open: %d Hz, %d ch\n", rate, channels);
    return 0;
}

/* v2.20: shared PCM sink for the MP3 and AAC paths. Opens lazily
 * on the first frame (rate/channels come from the decoder) and
 * reopens if they change mid-file. */
typedef struct {
    snd_pcm_t *pcm;
    int rate;
    int ch;
} pcm_out_t;

/* Write frames_per_ch interleaved S16 frames. 0 ok, -1 error.
 * Stops early (returns 0) when g_mp3_stop is set. */
static int pcm_out_write(pcm_out_t *o, const int16_t *samples,
                         int frames_per_ch, int rate, int ch)
{
    if (frames_per_ch <= 0) return 0;
    if (rate != o->rate || ch != o->ch || !o->pcm) {
        if (mp3_pcm_open(&o->pcm, rate, ch) != 0) return -1;
        o->rate = rate;
        o->ch = ch;
    }
    snd_pcm_sframes_t frames = frames_per_ch;
    const int16_t *p = samples;
    while (frames > 0 && !g_mp3_stop) {
        snd_pcm_sframes_t w =
            snd_pcm_writei(o->pcm, p, (snd_pcm_uframes_t)frames);
        if (w == -EPIPE) {
            fprintf(stderr, "[mp3] pcm underrun, recovering\n");
            snd_pcm_prepare(o->pcm);
            continue;
        }
        if (w < 0) {
            fprintf(stderr, "[mp3] pcm write failed: %s\n",
                    snd_strerror((int)w));
            return -1;
        }
        p += w * o->ch;
        frames -= w;
    }
    return 0;
}

static void pcm_out_close(pcm_out_t *o)
{
    if (o->pcm) {
        if (g_mp3_stop) snd_pcm_drop(o->pcm);
        else snd_pcm_drain(o->pcm);
        snd_pcm_close(o->pcm);
        o->pcm = NULL;
    }
}

/* v2.20: MP3 seek -- byte offset of the first frame starting at
 * or after start_sec, by frame-header scan (same lock rules as
 * the duration scan). Past the end -> file size (play nothing).
 * Unparseable file -> 0 (play from the start, decoder decides). */
static long mp3_seek_offset(FILE *f, long start_sec)
{
    if (start_sec <= 0) return 0;
    if (fseeko(f, 0, SEEK_END) != 0) return 0;
    long fsize = (long)ftello(f);
    if (fsize <= 0) return 0;
    static uint8_t buf[65536 + 4096];
    size_t len = 0, pos = 0;
    long base = 0;          /* absolute offset of buf[0] */
    int eof = 0;
    long cum_samples = 0;
    long target = -1;       /* set once rate is known */
    int rate = 0, ver0 = -1, locked = 0, consecutive = 0;
    long pending_samples = 0;
    long pending_off = 0;   /* offset of the pre-lock run start */
    if (fseeko(f, 0, SEEK_SET) != 0) return 0;
    while (1) {
        /* v2.21: refill only near the buffer end (see
         * MP3_WALK_REFILL_BELOW) -- not a 64 KiB memmove per
         * frame. */
        if (!eof && len - pos < MP3_WALK_REFILL_BELOW) {
            if (pos > 0) {
                memmove(buf, buf + pos, len - pos);
                len -= pos;
                base += (long)pos;
                pos = 0;
            }
            size_t want = sizeof(buf) - len;
            size_t got = fread(buf + len, 1, want, f);
            len += got;
            if (got < want) eof = 1;
        }
        if (cum_samples == 0 && !locked && base == 0 && pos == 0 &&
            len >= 10 && memcmp(buf, "ID3", 3) == 0) {
            long tag = 10 + (long)(((buf[6] & 0x7F) << 21) |
                                   ((buf[7] & 0x7F) << 14) |
                                   ((buf[8] & 0x7F) << 7) |
                                   (buf[9] & 0x7F));
            if (buf[5] & 0x10) tag += 10;   /* ID3v2 footer */
            if (fseeko(f, tag, SEEK_SET) != 0) return 0;
            base = tag;
            len = 0;
            pos = 0;
            eof = 0;
            continue;
        }
        if (len - pos < 4) break;
        int fb, spf, sr, ch, ver;
        if (mp3_parse_header(buf + pos, &fb, &spf, &sr, &ch, &ver,
                             NULL)) {
            if (!locked) {
                if (ver0 < 0) {
                    ver0 = ver; rate = sr; consecutive = 0;
                    pending_samples = 0; pending_off = base + (long)pos;
                }
                if (ver != ver0 || sr != rate) {
                    ver0 = ver; rate = sr; consecutive = 0;
                    pending_samples = 0; pending_off = base + (long)pos;
                    pos++;
                    continue;
                }
            }
            if ((size_t)fb > len - pos) {
                if (eof) break;
                continue;   /* refill, re-parse */
            }
            long frame_off = base + (long)pos;
            if (!locked) {
                consecutive++;
                pending_samples += spf;
                if (consecutive >= 3) {
                    locked = 1;
                    cum_samples += pending_samples;
                    target = start_sec * (long)rate;
                    /* The lock run itself may already pass the
                     * target (seek to 0..few frames): start at
                     * the run's first frame. */
                    if (cum_samples - pending_samples >= target)
                        return pending_off;
                    if (cum_samples >= target)
                        return frame_off;
                }
            } else {
                if (cum_samples >= target) return frame_off;
                cum_samples += spf;
            }
            pos += (size_t)fb;
        } else {
            if (locked) break;
            pos++;
        }
    }
    if (!locked) return 0;
    return fsize;   /* target past the last frame */
}

/* Host-test seam for the MP3 seek scan (not in the header: the
 * test declares it extern). Returns the byte offset. */
long audio_mp3_mp3_seek_offset(const char *path, long start_sec)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long off = mp3_seek_offset(f, start_sec);
    fclose(f);
    return off;
}

/* MP3 inner player (minimp3). *samples_out (if non-NULL) receives
 * the decoded per-channel sample count so the shuffle loop can
 * tell a real song from a 0-sample fake. */
static int mp3_play_inner(const char *path, long start_sec,
                          long *samples_out)
{
    if (samples_out) *samples_out = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[mp3] cannot open %s\n", path);
        return 1;
    }
    fprintf(stderr, "[mp3] playing %s (from %ld s)\n", path, start_sec);
    if (start_sec > 0) {
        long off = mp3_seek_offset(f, start_sec);
        if (off > 0) fseeko(f, off, SEEK_SET);
        else fseeko(f, 0, SEEK_SET);
    }

    mp3dec_t dec;
    mp3dec_init(&dec);
    static uint8_t inbuf[65536 + 4096];
    static mp3d_sample_t pcmbuf[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t len = 0, pos = 0;
    int eof = 0;
    pcm_out_t out = { NULL, 0, 0 };
    long total_samples = 0;
    int rc = 0;

    while (!g_mp3_stop) {
        if (pos > 0) {
            memmove(inbuf, inbuf + pos, len - pos);
            len -= pos;
            pos = 0;
        }
        if (!eof && len < sizeof(inbuf)) {
            size_t want = sizeof(inbuf) - len;
            size_t got = fread(inbuf + len, 1, want, f);
            len += got;
            if (got < want) eof = 1;
        }
        if (len == 0) break;
        mp3dec_frame_info_t info;
        memset(&info, 0, sizeof(info));
        int samples = mp3dec_decode_frame(&dec, inbuf, (int)len,
                                          pcmbuf, &info);
        if (info.frame_bytes <= 0) {
            if (!eof) {
                if (len == sizeof(inbuf)) {
                    pos = 1024;   /* corrupt stretch: make progress */
                    continue;
                }
                continue;
            }
            break;
        }
        pos += (size_t)info.frame_bytes;
        if (samples <= 0) continue;
        if (pcm_out_write(&out, pcmbuf, samples,
                          info.hz, info.channels) != 0) {
            rc = 1;
            break;
        }
        total_samples += samples;
    }
    pcm_out_close(&out);
    fclose(f);
    fprintf(stderr, "[mp3] %s: %ld samples played (%.1f s)\n",
            g_mp3_stop ? "stopped" : "done", total_samples,
            out.rate > 0 ? (double)total_samples / out.rate : 0.0);
    fflush(stderr);
    if (samples_out) *samples_out = total_samples;
    return rc;
}

/* v2.20: AAC inner players (FAAD2). Same contract as the MP3
 * inner: 0 = played/stopped (even if 0 samples decoded), 1 =
 * error. samples_out counts per-channel samples. */
static NeAACDecHandle aac_decoder_open(void)
{
    NeAACDecHandle h = NeAACDecOpen();
    if (!h) return NULL;
    NeAACDecConfigurationPtr cfg = NeAACDecGetCurrentConfiguration(h);
    cfg->outputFormat = FAAD_FMT_16BIT;
    cfg->downMatrix = 0;
    NeAACDecSetConfiguration(h, cfg);
    return h;
}

static int aac_play_m4a_inner(const char *path, long start_sec,
                              long *samples_out)
{
    if (samples_out) *samples_out = 0;
    m4a_demux_t d;
    if (audio_m4a_open(path, &d) != 0) {
        fprintf(stderr, "[aac] cannot demux %s\n", path);
        return 1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[aac] cannot open %s\n", path);
        audio_m4a_close(&d);
        return 1;
    }
    fprintf(stderr, "[aac] playing %s (from %ld s, %d frames)\n",
            path, start_sec, d.n_frames);
    NeAACDecHandle dec = aac_decoder_open();
    if (!dec) {
        fclose(f);
        audio_m4a_close(&d);
        return 1;
    }
    unsigned long rate = 0;
    unsigned char ch = 0;
    if (d.asc_len <= 0) {
        fprintf(stderr, "[aac] no AudioSpecificConfig in %s\n", path);
        NeAACDecClose(dec);
        fclose(f);
        audio_m4a_close(&d);
        return 1;
    }
    if (NeAACDecInit2(dec, d.asc, (unsigned long)d.asc_len,
                      &rate, &ch) != 0) {
        fprintf(stderr, "[aac] NeAACDecInit2 failed\n");
        NeAACDecClose(dec);
        fclose(f);
        audio_m4a_close(&d);
        return 1;
    }
    uint8_t *frame = (uint8_t *)malloc(d.max_frame_size);
    if (!frame) {
        NeAACDecClose(dec);
        fclose(f);
        audio_m4a_close(&d);
        return 1;
    }
    pcm_out_t out = { NULL, 0, 0 };
    long total_samples = 0;
    int rc = 0;
    int decode_errors = 0;
    int first = audio_m4a_frame_at_time(&d, start_sec);
    for (int i = first; i < d.n_frames && !g_mp3_stop; i++) {
        if (fseeko(f, (off_t)d.frame_offset[i], SEEK_SET) != 0 ||
            fread(frame, 1, d.frame_size[i], f) != d.frame_size[i]) {
            fprintf(stderr, "[aac] frame %d read failed\n", i);
            rc = 1;
            break;
        }
        NeAACDecFrameInfo info;
        memset(&info, 0, sizeof(info));
        void *pcm = NeAACDecDecode(dec, &info, frame,
                                   (unsigned long)d.frame_size[i]);
        if (info.error) {
            /* One bad frame must not kill the song; FAAD2
             * resyncs on the next frame boundary (we feed exact
             * frames from the table). Cap the log spam. */
            if (++decode_errors <= 5)
                fprintf(stderr, "[aac] frame %d decode error: %s\n", i,
                        NeAACDecGetErrorMessage(info.error));
            continue;
        }
        if (!pcm || info.samples == 0 || info.channels == 0)
            continue;   /* priming frame */
        int per_ch = (int)(info.samples / info.channels);
        if (pcm_out_write(&out, (const int16_t *)pcm, per_ch,
                          (int)info.samplerate,
                          (int)info.channels) != 0) {
            rc = 1;
            break;
        }
        total_samples += per_ch;
    }
    pcm_out_close(&out);
    free(frame);
    NeAACDecClose(dec);
    fclose(f);
    audio_m4a_close(&d);
    fprintf(stderr, "[aac] %s: %ld samples played (%.1f s)\n",
            g_mp3_stop ? "stopped" : "done", total_samples,
            out.rate > 0 ? (double)total_samples / out.rate : 0.0);
    fflush(stderr);
    if (samples_out) *samples_out = total_samples;
    return rc;
}

static int aac_play_adts_inner(const char *path, long start_sec,
                               long *samples_out)
{
    if (samples_out) *samples_out = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[aac] cannot open %s\n", path);
        return 1;
    }
    fprintf(stderr, "[aac] playing %s (ADTS, from %ld s)\n",
            path, start_sec);
    {
        /* First frame at/after start_sec; also skips an ID3v2
         * tag when start_sec == 0. */
        long off = audio_adts_seek_offset(path, start_sec);
        if (off > 0) fseeko(f, off, SEEK_SET);
    }
    NeAACDecHandle dec = aac_decoder_open();
    if (!dec) {
        fclose(f);
        return 1;
    }
    static uint8_t inbuf[65536 + 4096];
    size_t len = 0, pos = 0;
    int eof = 0, inited = 0;
    pcm_out_t out = { NULL, 0, 0 };
    long total_samples = 0;
    int rc = 0;
    while (!g_mp3_stop) {
        if (pos > 0) {
            memmove(inbuf, inbuf + pos, len - pos);
            len -= pos;
            pos = 0;
        }
        if (!eof && len < sizeof(inbuf)) {
            size_t want = sizeof(inbuf) - len;
            size_t got = fread(inbuf + len, 1, want, f);
            len += got;
            if (got < want) eof = 1;
        }
        if (len == 0) break;
        if (!inited) {
            unsigned long rate = 0;
            unsigned char ch = 0;
            long used = NeAACDecInit(dec, inbuf, (unsigned long)len,
                                     &rate, &ch);
            if (used < 0) {
                fprintf(stderr, "[aac] NeAACDecInit failed\n");
                rc = 1;
                break;
            }
            pos += (size_t)used;
            inited = 1;
            continue;
        }
        NeAACDecFrameInfo info;
        memset(&info, 0, sizeof(info));
        void *pcm = NeAACDecDecode(dec, &info, inbuf,
                                   (unsigned long)len);
        if (info.bytesconsumed == 0) {
            if (!eof && len < sizeof(inbuf)) continue;   /* refill */
            break;
        }
        pos += (size_t)info.bytesconsumed;
        if (info.error) continue;
        if (!pcm || info.samples == 0 || info.channels == 0)
            continue;
        int per_ch = (int)(info.samples / info.channels);
        if (pcm_out_write(&out, (const int16_t *)pcm, per_ch,
                          (int)info.samplerate,
                          (int)info.channels) != 0) {
            rc = 1;
            break;
        }
        total_samples += per_ch;
    }
    pcm_out_close(&out);
    NeAACDecClose(dec);
    fclose(f);
    fprintf(stderr, "[aac] %s: %ld samples played (%.1f s)\n",
            g_mp3_stop ? "stopped" : "done", total_samples,
            out.rate > 0 ? (double)total_samples / out.rate : 0.0);
    fflush(stderr);
    if (samples_out) *samples_out = total_samples;
    return rc;
}

/* v2.20: format dispatch by header sniff. Shared by --play-mp3
 * (with seek) and the shuffle player (start_sec 0). */
static int music_play_inner(const char *path, long start_sec,
                            long *samples_out)
{
    if (samples_out) *samples_out = 0;
    if (!path) {
        fprintf(stderr, "[mp3] no file given\n");
        return 1;
    }
    signal(SIGTERM, mp3_sig_stop);
    signal(SIGINT, mp3_sig_stop);
    audio_alsa_env_setup();
    if (start_sec < 0) start_sec = 0;
    if (audio_m4a_is_ftyp_file(path))
        return aac_play_m4a_inner(path, start_sec, samples_out);
    if (audio_adts_is_file(path))
        return aac_play_adts_inner(path, start_sec, samples_out);
    return mp3_play_inner(path, start_sec, samples_out);
}

int audio_mp3_play_file(const char *path)
{
    return music_play_inner(path, 0, NULL);
}

int audio_mp3_play_file_at(const char *path, long start_sec)
{
    return music_play_inner(path, start_sec, NULL);
}

/* ---- (c) v2.19 shuffle player child mode ---- */

void audio_mp3_shuffle_order(int *order, int n, int avoid_first,
                             unsigned (*rand_fn)(void *ctx), void *ctx)
{
    if (!order || n <= 0) return;
    for (int i = 0; i < n; i++) order[i] = i;
    if (n == 1 || !rand_fn) return;
    /* Fisher-Yates, back to front. */
    for (int i = n - 1; i > 0; i--) {
        int j = (int)(rand_fn(ctx) % (unsigned)(i + 1));
        int t = order[i]; order[i] = order[j]; order[j] = t;
    }
    /* Cross-round guard: never open with avoid_first. Swapping the
     * head with a random later slot keeps it a permutation. */
    if (avoid_first >= 0 && order[0] == avoid_first) {
        int j = 1 + (int)(rand_fn(ctx) % (unsigned)(n - 1));
        int t = order[0]; order[0] = order[j]; order[j] = t;
    }
}

/* xorshift32: tiny, no libc rand() state to seed/share. */
static unsigned mp3_xorshift32(void *ctx)
{
    uint32_t *s = (uint32_t *)ctx;
    uint32_t x = *s;
    if (x == 0) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return (unsigned)x;
}

int audio_mp3_play_shuffle_dir(const char *dir)
{
    if (!dir) {
        fprintf(stderr, "[mp3-shuffle] no dir given\n");
        return 1;
    }
    signal(SIGTERM, mp3_sig_stop);
    signal(SIGINT, mp3_sig_stop);
    /* mp3_list_t is ~83 KiB -- static, not stack (same reason the
     * decode buffers above are static). */
    static mp3_list_t list;
    int n = mp3_collect_dir(dir, &list);
    if (n < 0) {
        fprintf(stderr, "[mp3-shuffle] cannot open dir %s\n", dir);
        return 1;
    }
    if (n == 0) {
        fprintf(stderr, "[mp3-shuffle] no music files in %s\n", dir);
        return 1;
    }
    fprintf(stderr, "[mp3-shuffle] %d songs in %s, shuffling\n", n, dir);
    fflush(stderr);

    uint32_t rng = (uint32_t)time(NULL) ^ ((uint32_t)getpid() << 16) ^
                   (uint32_t)(uintptr_t)&list;
    static int order[MP3_LIST_MAX];
    int last_played = -1;   /* index of previous round's last song */
    while (!g_mp3_stop) {
        audio_mp3_shuffle_order(order, n, last_played,
                                mp3_xorshift32, &rng);
        int played = 0;
        for (int i = 0; i < n && !g_mp3_stop; i++) {
            int idx = order[i];
            long samples = 0;
            music_play_inner(list.items[idx].path, 0, &samples);
            if (samples > 0) {
                played++;
                last_played = idx;
            } else if (!g_mp3_stop) {
                fprintf(stderr, "[mp3-shuffle] skipping %s (0 samples)\n",
                        list.items[idx].name);
                fflush(stderr);
            }
        }
        if (g_mp3_stop) break;
        if (played == 0) {
            /* Every file failed to decode (e.g. all M4A renames):
             * exit instead of spinning through the list forever. */
            fprintf(stderr, "[mp3-shuffle] nothing playable in %s, exiting\n",
                    dir);
            fflush(stderr);
            return 1;
        }
    }
    fprintf(stderr, "[mp3-shuffle] stopped\n");
    fflush(stderr);
    return 0;
}
