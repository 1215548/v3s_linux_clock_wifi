/* Host test for v2.18 -- recorder + MP3 logic (src/audio_rec.c,
 * src/audio_mp3.c). Pure logic, no LVGL/ALSA/board audio.
 *
 * Checks:
 *   (a) WAV duration math from file size (48kHz stereo S16_LE =
 *       192000 B/s; <=44 bytes -> 0).
 *   (b) mm:ss formatting (0, 5, 65, 3907, negative).
 *   (c) .wav / .mp3 suffix matching (case-insensitive true suffix;
 *       ".wav.bak" / ".mp3.bak" / extensionless do NOT match).
 *   (d) recording scan: only *.wav regular files, name-sorted
 *       (== chronological for rec_ timestamps), durations from
 *       size; subdirectories and symlinks skipped; missing dir -> -1.
 *   (e) prune: 12 files -> keep 10 deletes the 2 oldest.
 *   (f) new path: rec_YYYYMMDD_HHMMSS.wav in the dir (dir created),
 *       same-second collision gets a _2 suffix.
 *   (g) MP3 header scan on crafted valid frames (128 kbps / 44100
 *       Hz MPEG-1 Layer III, 417 bytes/frame, 1152 samples/frame):
 *       100 frames -> 115200 samples, 44100 Hz, stereo, 2 s.
 *   (h) MP3 scan skips an ID3v2 tag; garbage / 2-frame files fail.
 *   (i) minimp3 really decodes the crafted frames (same decode path
 *       the player child uses): 1152 silent samples per frame.
 *   (j) MP3 dir scan: *.mp3 + *.MP3 listed, .txt ignored, sorted,
 *       durations > 0.
 * Build: same line as test_audio_config.c (test file + all src/*.c
 * except main + lvgl + evdev stub), run from the tree root.
 * Exit 0 = all checks pass.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>
#include "audio_rec.h"
#include "audio_mp3.h"
#include "audio_m4a.h"
#include "vendor/minimp3.h"
#include "vendor/faad2/neaacdec.h"

/* Test seam from audio_mp3.c (MP3 seek scan). */
long audio_mp3_mp3_seek_offset(const char *path, long start_sec);

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

/* v2.19: deterministic LCG rand source for the shuffle tests.
 * ctx points at the unsigned state. */
unsigned test_lcg_rand(void *ctx)
{
    unsigned *s = (unsigned *)ctx;
    *s = *s * 1664525u + 1013904223u;
    return (*s >> 16) & 0x7FFFu;
}

static void write_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot write %s\n", path); failures++; return; }
    if (n) fwrite(data, 1, n, f);
    fclose(f);
}

static void write_zeros(const char *path, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot write %s\n", path); failures++; return; }
    static const char z[4096];
    while (n) {
        size_t w = n > sizeof(z) ? sizeof(z) : n;
        fwrite(z, 1, w, f);
        n -= w;
    }
    fclose(f);
}

/* One crafted MP3 frame: MPEG-1 Layer III, 128 kbps, 44100 Hz,
 * stereo, no CRC. 144*128000/44100 = 417 bytes, 1152 samples.
 * Side info + main data are all zero (silent frame: part2_3_length
 * 0, big_values 0). */
#define MP3_FRAME_BYTES 417
static void write_mp3_frames(const char *path, int frames)
{
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot write %s\n", path); failures++; return; }
    static const unsigned char hdr[4] = { 0xFF, 0xFB, 0x90, 0x00 };
    static const char z[MP3_FRAME_BYTES - 4];
    for (int i = 0; i < frames; i++) {
        fwrite(hdr, 1, 4, f);
        fwrite(z, 1, sizeof(z), f);
    }
    fclose(f);
}

int main(void)
{
    /* (a) WAV duration math */
    CHECK(audio_wav_duration_sec(0) == 0, "wav dur: 0 bytes -> 0 s");
    CHECK(audio_wav_duration_sec(44) == 0, "wav dur: header only -> 0 s");
    CHECK(audio_wav_duration_sec(45) == 0, "wav dur: 45 bytes -> 0 s");
    CHECK(audio_wav_duration_sec(44 + 192000) == 1, "wav dur: 192044 bytes -> 1 s");
    CHECK(audio_wav_duration_sec(44 + 192000 * 65 + 1000) == 65,
          "wav dur: truncates to whole seconds");
    CHECK(audio_wav_duration_sec(44 + 192000 * 600) == 600, "wav dur: 10 min");

    /* (b) mm:ss */
    char buf[16];
    audio_fmt_mmss(buf, sizeof(buf), 0);
    CHECK(strcmp(buf, "00:00") == 0, "mmss: 0 -> 00:00");
    audio_fmt_mmss(buf, sizeof(buf), 5);
    CHECK(strcmp(buf, "00:05") == 0, "mmss: 5 -> 00:05");
    audio_fmt_mmss(buf, sizeof(buf), 65);
    CHECK(strcmp(buf, "01:05") == 0, "mmss: 65 -> 01:05");
    audio_fmt_mmss(buf, sizeof(buf), 3907);
    CHECK(strcmp(buf, "65:07") == 0, "mmss: 3907 -> 65:07");
    audio_fmt_mmss(buf, sizeof(buf), -3);
    CHECK(strcmp(buf, "00:00") == 0, "mmss: negative -> 00:00");

    /* (c) suffix matching */
    CHECK(audio_rec_name_is_wav("a.wav") && audio_rec_name_is_wav("a.WAV") &&
          audio_rec_name_is_wav("a.Wav"), "wav suffix: case-insensitive");
    CHECK(!audio_rec_name_is_wav("a.wav.bak") && !audio_rec_name_is_wav("a.mp3") &&
          !audio_rec_name_is_wav("wav") && !audio_rec_name_is_wav("a.wa"),
          "wav suffix: .bak / wrong ext / short rejected");
    CHECK(audio_mp3_name_is_mp3("a.mp3") && audio_mp3_name_is_mp3("a.MP3"),
          "mp3 suffix: case-insensitive");
    CHECK(!audio_mp3_name_is_mp3("a.mp3.bak") && !audio_mp3_name_is_mp3("a.wav"),
          "mp3 suffix: .bak / wrong ext rejected");

    /* temp dirs */
    char recdir[] = "/tmp/rec_test_XXXXXX";
    char mp3dir[] = "/tmp/mp3_test_XXXXXX";
    CHECK(mkdtemp(recdir) != NULL, "mkdtemp rec dir");
    CHECK(mkdtemp(mp3dir) != NULL, "mkdtemp mp3 dir");

    /* (d) recording scan */
    char p[512];
    snprintf(p, sizeof(p), "%s/rec_20261210_120000.wav", recdir);
    write_zeros(p, 44 + 192000 * 7);           /* 7 s */
    snprintf(p, sizeof(p), "%s/rec_20261210_120100.WAV", recdir);
    write_zeros(p, 44 + 192000 * 3);           /* 3 s, uppercase ext */
    snprintf(p, sizeof(p), "%s/notes.txt", recdir);
    write_zeros(p, 1000);
    snprintf(p, sizeof(p), "%s/sub", recdir);
    mkdir(p, 0777);
    snprintf(p, sizeof(p), "%s/sub/rec_20261210_120200.wav", recdir);
    write_zeros(p, 44 + 192000 * 9);           /* subdir: must NOT list */
    snprintf(p, sizeof(p), "%s/rec_20261210_120000.wav", recdir);
    char linkp[512];
    snprintf(linkp, sizeof(linkp), "%s/link.wav", recdir);
    if (symlink(p, linkp) != 0) { printf("FAIL: cannot create symlink\n"); failures++; }
    rec_list_t rl;
    int n = audio_rec_scan(recdir, &rl);
    CHECK(n == 2, "rec scan: 2 wav files (txt/subdir/symlink skipped)");
    if (n == 2) {
        CHECK(strcmp(rl.items[0].name, "rec_20261210_120000.wav") == 0 &&
              rl.items[0].duration_sec == 7,
              "rec scan: oldest first, 7 s");
        CHECK(strcmp(rl.items[1].name, "rec_20261210_120100.WAV") == 0 &&
              rl.items[1].duration_sec == 3,
              "rec scan: newest second, 3 s, uppercase ext kept");
    }
    CHECK(audio_rec_scan("/tmp/does_not_exist_xyz", &rl) == -1,
          "rec scan: missing dir -> -1");

    /* (e) prune: 12 files -> keep 10, oldest 2 gone */
    for (int i = 0; i < 12; i++) {
        snprintf(p, sizeof(p), "%s/rec_20261210_1300%02d.wav", recdir, i);
        write_zeros(p, 44 + 192000);
    }
    /* total now: 2 old + 12 new = 14 files */
    int pruned = audio_rec_prune(recdir, 10);
    CHECK(pruned == 4, "rec prune: 14 -> 10 deletes 4");
    n = audio_rec_scan(recdir, &rl);
    CHECK(n == 10, "rec prune: 10 remain");
    if (n == 10)
        CHECK(strcmp(rl.items[0].name, "rec_20261210_130002.wav") == 0,
              "rec prune: oldest remaining is 130002");

    /* (f) new path: dir created, rec_*.wav name, collision -> _2 */
    char newdir[] = "/tmp/rec_new_XXXXXX";
    CHECK(mkdtemp(newdir) != NULL, "mkdtemp new-path dir");
    char sub2[512];
    snprintf(sub2, sizeof(sub2), "%s/nested", newdir);
    char out[512];
    /* audio_rec_new_path only mkdirs one level: nested's parent
     * exists, so this must succeed and create nested. */
    CHECK(audio_rec_new_path(sub2, out, sizeof(out)) == 0,
          "rec new path: creates dir, returns 0");
    CHECK(strncmp(out, sub2, strlen(sub2)) == 0 &&
          strstr(out, "rec_20") != NULL &&
          strstr(out, ".wav") != NULL,
          "rec new path: rec_YYYYMMDD_HHMMSS.wav under dir");
    write_zeros(out, 0);   /* occupy the name */
    char out2[512];
    CHECK(audio_rec_new_path(sub2, out2, sizeof(out2)) == 0 &&
          strcmp(out, out2) != 0 && strstr(out2, "_2.wav") != NULL,
          "rec new path: same-second collision -> _2 suffix");

    /* (g) MP3 header scan on crafted frames */
    char mp3p[512];
    snprintf(mp3p, sizeof(mp3p), "%s/song.mp3", mp3dir);
    write_mp3_frames(mp3p, 100);
    mp3_info_t info;
    CHECK(audio_mp3_scan_file(mp3p, &info) == 0, "mp3 scan: crafted file ok");
    CHECK(info.samples == 100L * 1152, "mp3 scan: 100 frames -> 115200 samples");
    CHECK(info.rate == 44100, "mp3 scan: rate 44100");
    CHECK(info.channels == 2, "mp3 scan: stereo");
    CHECK(audio_mp3_duration_sec(&info) == 2, "mp3 scan: 115200/44100 -> 2 s");

    /* (h) ID3v2 prefix skipped; garbage / 2-frame files fail */
    snprintf(mp3p, sizeof(mp3p), "%s/tagged.mp3", mp3dir);
    {
        FILE *f = fopen(mp3p, "wb");
        /* ID3v2 header: "ID3" ver 3.0 flags 0, synchsafe size 10. */
        unsigned char id3[10] = { 'I','D','3', 3, 0, 0, 0, 0, 0, 10 };
        fwrite(id3, 1, 10, f);
        static const char z[10];
        fwrite(z, 1, 10, f);   /* 10-byte tag body */
        fclose(f);
        /* append the frames with a second open */
        FILE *a = fopen(mp3p, "ab");
        static const unsigned char hdr[4] = { 0xFF, 0xFB, 0x90, 0x00 };
        static const char zf[MP3_FRAME_BYTES - 4];
        for (int i = 0; i < 100; i++) { fwrite(hdr, 1, 4, a); fwrite(zf, 1, sizeof(zf), a); }
        fclose(a);
    }
    CHECK(audio_mp3_scan_file(mp3p, &info) == 0 &&
          info.samples == 100L * 1152,
          "mp3 scan: ID3v2 tag skipped, frames counted");
    snprintf(mp3p, sizeof(mp3p), "%s/garbage.mp3", mp3dir);
    write_zeros(mp3p, 1000);
    CHECK(audio_mp3_scan_file(mp3p, &info) == -1, "mp3 scan: garbage -> -1");
    snprintf(mp3p, sizeof(mp3p), "%s/short.mp3", mp3dir);
    write_mp3_frames(mp3p, 2);
    CHECK(audio_mp3_scan_file(mp3p, &info) == -1,
          "mp3 scan: 2 frames (no 3-frame lock) -> -1");
    CHECK(audio_mp3_scan_file("/tmp/does_not_exist_xyz.mp3", &info) == -1,
          "mp3 scan: missing file -> -1");

    /* (i) minimp3 really decodes the crafted frames */
    {
        snprintf(mp3p, sizeof(mp3p), "%s/song.mp3", mp3dir);
        FILE *f = fopen(mp3p, "rb");
        static unsigned char data[MP3_FRAME_BYTES * 4];
        size_t got = fread(data, 1, sizeof(data), f);
        fclose(f);
        mp3dec_t dec;
        mp3dec_init(&dec);
        static mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
        int off = 0, total = 0, frames = 0, ok = 1;
        for (int i = 0; i < 3; i++) {
            mp3dec_frame_info_t fi;
            memset(&fi, 0, sizeof(fi));
            int s = mp3dec_decode_frame(&dec, data + off, (int)(got - off), pcm, &fi);
            if (s != 1152 || fi.frame_bytes != MP3_FRAME_BYTES ||
                fi.hz != 44100 || fi.channels != 2) { ok = 0; break; }
            off += fi.frame_bytes;
            total += s;
            frames++;
        }
        CHECK(ok && frames == 3 && total == 3 * 1152,
              "minimp3: crafted frames decode, 1152 samples each");
    }

    /* (j) MP3 dir scan */
    snprintf(mp3p, sizeof(mp3p), "%s/a.mp3", mp3dir);
    write_mp3_frames(mp3p, 50);
    snprintf(mp3p, sizeof(mp3p), "%s/B.MP3", mp3dir);
    write_mp3_frames(mp3p, 50);
    snprintf(mp3p, sizeof(mp3p), "%s/readme.txt", mp3dir);
    write_zeros(mp3p, 10);
    mp3_list_t ml;
    n = audio_mp3_scan_dir(mp3dir, &ml);
    /* files: song.mp3, tagged.mp3, garbage.mp3, short.mp3, a.mp3,
     * B.MP3 (readme.txt skipped) = 6; garbage/short get duration 0
     * but are still listed. */
    CHECK(n == 6, "mp3 dir scan: 6 mp3 files (txt skipped)");
    if (n == 6) {
        CHECK(strcmp(ml.items[0].name, "B.MP3") == 0,
              "mp3 dir scan: name-sorted, B.MP3 first");
        CHECK(ml.items[0].duration_sec == 1,
              "mp3 dir scan: 50 frames -> 1 s");
    }
    CHECK(audio_mp3_scan_dir("/tmp/does_not_exist_xyz", &ml) == -1,
          "mp3 dir scan: missing dir -> -1");

    /* (k) v2.19 light count (same filters, no duration scan) */
    CHECK(audio_mp3_count_dir(mp3dir) == 6,
          "mp3 count dir: 6 mp3 files (txt skipped, same as scan)");
    CHECK(audio_mp3_count_dir("/tmp/does_not_exist_xyz") == -1,
          "mp3 count dir: missing dir -> -1");
    CHECK(audio_mp3_count_dir(NULL) == -1,
          "mp3 count dir: NULL -> -1");

    /* (l) v2.19 shuffle order: permutation, no dups, avoid_first */
    {
        int order[16];
        int seen[16];
        int ok = 1;
        unsigned seed = 12345u;
        audio_mp3_shuffle_order(order, 16, -1, test_lcg_rand, &seed);
        memset(seen, 0, sizeof(seen));
        for (int i = 0; i < 16; i++) {
            if (order[i] < 0 || order[i] >= 16 || seen[order[i]]) ok = 0;
            else seen[order[i]] = 1;
        }
        CHECK(ok, "shuffle: n=16 output is a permutation (no dups)");
        /* actually shuffled, not identity, for this seed */
        int identity = 1;
        for (int i = 0; i < 16; i++) if (order[i] != i) identity = 0;
        CHECK(!identity, "shuffle: n=16 order is not identity");
        /* avoid_first across many seeds: head never equals it,
         * still a permutation every time */
        ok = 1;
        for (unsigned s = 1; s <= 200 && ok; s++) {
            unsigned sd = s * 2654435761u;
            int avoid = (int)(s % 8);
            audio_mp3_shuffle_order(order, 8, avoid, test_lcg_rand, &sd);
            if (order[0] == avoid) ok = 0;
            memset(seen, 0, sizeof(seen));
            for (int i = 0; i < 8; i++) {
                if (order[i] < 0 || order[i] >= 8 || seen[order[i]]) ok = 0;
                else seen[order[i]] = 1;
            }
        }
        CHECK(ok, "shuffle: avoid_first honoured + permutation, 200 seeds");
        /* cross-round simulation: last of round r never opens r+1 */
        ok = 1;
        int last = -1;
        unsigned sd = 999u;
        for (int round = 0; round < 50 && ok; round++) {
            audio_mp3_shuffle_order(order, 5, last, test_lcg_rand, &sd);
            if (last >= 0 && order[0] == last) ok = 0;
            last = order[4];
        }
        CHECK(ok, "shuffle: 50 rounds, last song never opens next round");
        /* edge cases */
        order[0] = -7;
        audio_mp3_shuffle_order(order, 1, 0, test_lcg_rand, &sd);
        CHECK(order[0] == 0, "shuffle: n=1 -> [0] even with avoid_first=0");
        audio_mp3_shuffle_order(order, 2, 0, test_lcg_rand, &sd);
        CHECK(order[0] == 1 && order[1] == 0,
              "shuffle: n=2 avoid_first=0 -> [1,0]");
        audio_mp3_shuffle_order(order, 0, -1, test_lcg_rand, &sd);
        CHECK(1, "shuffle: n=0 is a no-op (no crash)");
    }


    /* (m) v2.20 music suffix set + seek clamp */
    CHECK(audio_mp3_name_is_music("a.mp3") && audio_mp3_name_is_music("a.M4A") &&
          audio_mp3_name_is_music("a.aac") && audio_mp3_name_is_music("a.AaC"),
          "music suffix: mp3/m4a/aac case-insensitive");
    CHECK(!audio_mp3_name_is_music("a.mp3.bak") &&
          !audio_mp3_name_is_music("a.wav") &&
          !audio_mp3_name_is_music("a.m4b") &&
          !audio_mp3_name_is_music("aac"),
          "music suffix: .bak / wrong ext / short rejected");
    CHECK(audio_mp3_clamp_seek(-5, 100) == 0 &&
          audio_mp3_clamp_seek(50, 100) == 50 &&
          audio_mp3_clamp_seek(150, 100) == 100 &&
          audio_mp3_clamp_seek(150, 0) == 150 &&
          audio_mp3_clamp_seek(0, 100) == 0,
          "clamp seek: low/high/unknown-total");

    /* (n) v2.20 MP3 seek offset: 1000 crafted frames, 417 B and
     * 1152 samples each at 44100 Hz (26.1 s total). First frame
     * starting at/after T seconds: index ceil(T*44100/1152). */
    {
        char seekp[512];
        snprintf(seekp, sizeof(seekp), "%s/seek.mp3", mp3dir);
        write_mp3_frames(seekp, 1000);
        CHECK(audio_mp3_mp3_seek_offset(seekp, 0) == 0,
              "mp3 seek: 0 s -> offset 0");
        CHECK(audio_mp3_mp3_seek_offset(seekp, 1) == 39L * MP3_FRAME_BYTES,
              "mp3 seek: 1 s -> frame 39");
        CHECK(audio_mp3_mp3_seek_offset(seekp, 26) == 996L * MP3_FRAME_BYTES,
              "mp3 seek: 26 s -> frame 996");
        CHECK(audio_mp3_mp3_seek_offset(seekp, 100) == 1000L * MP3_FRAME_BYTES,
              "mp3 seek: past end -> file size");
        snprintf(seekp, sizeof(seekp), "%s/garbage.mp3", mp3dir);
        CHECK(audio_mp3_mp3_seek_offset(seekp, 10) == 0,
              "mp3 seek: garbage file -> offset 0 (play from start)");
    }

    /* (o)+(p) v2.20 M4A demux + FAAD2 decode on the real fixture:
     * ~/workspace/user/files/14.mp3 (M4A/AAC renamed .mp3). */
    {
        const char *fixture = "../../user/files/14.mp3";
        FILE *ff = fopen(fixture, "rb");
        char alt[512];
        if (!ff) {
            const char *home = getenv("HOME");
            snprintf(alt, sizeof(alt), "%s/workspace/user/files/14.mp3",
                     home ? home : "");
            fixture = alt;
            ff = fopen(fixture, "rb");
        }
        CHECK(ff != NULL, "m4a fixture: 14.mp3 present");
        if (ff) fclose(ff);
        CHECK(audio_m4a_is_ftyp_file(fixture) == 1,
              "m4a sniff: ftyp detected despite .mp3 suffix");
        CHECK(audio_adts_is_file(fixture) == 0,
              "m4a sniff: not ADTS");
        long dur = 0; int rate = 0, ch = 0;
        int prc = audio_m4a_probe(fixture, &dur, &rate, &ch);
        CHECK(prc == 0 && dur >= 798 && dur <= 802,
              "m4a probe: duration ~800 s from mdhd");
        CHECK(rate == 44100 && ch == 2,
              "m4a probe: 44100 Hz stereo from stsd");
        m4a_demux_t d;
        int orc = audio_m4a_open(fixture, &d);
        CHECK(orc == 0, "m4a demux: open ok");
        if (orc == 0) {
            CHECK(d.n_frames > 17000 && d.n_frames < 18000,
                  "m4a demux: frame count sane (~17244)");
            CHECK(d.asc_len > 0, "m4a demux: ASC extracted from esds");
            CHECK(d.max_frame_size > 0 && d.max_frame_size < 65536,
                  "m4a demux: max frame size sane");
            CHECK(d.frame_offset[0] > 0 && d.frame_time[0] == 0,
                  "m4a demux: first frame offset/time sane");
            int last = d.n_frames - 1;
            CHECK(d.frame_offset[last] + d.frame_size[last] == 9679551ULL,
                  "m4a demux: last frame ends exactly at EOF");
            int mono = 1;
            for (int i = 1; i < d.n_frames; i++)
                if (d.frame_time[i] < d.frame_time[i - 1] ||
                    d.frame_offset[i] <= d.frame_offset[i - 1])
                    mono = 0;
            CHECK(mono, "m4a demux: offsets/times monotonic");
            CHECK(audio_m4a_frame_at_time(&d, 0) == 0,
                  "m4a seek: 0 s -> frame 0");
            int mid = audio_m4a_frame_at_time(&d, 400);
            CHECK(mid > 8000 && mid < 9000,
                  "m4a seek: 400 s -> ~half the frames");
            CHECK(audio_m4a_frame_at_time(&d, 100000) == d.n_frames,
                  "m4a seek: past end -> n_frames");

            /* (p) FAAD2 decode smoke: first 20 demuxed frames. */
            NeAACDecHandle h = NeAACDecOpen();
            NeAACDecConfigurationPtr cfg =
                NeAACDecGetCurrentConfiguration(h);
            cfg->outputFormat = FAAD_FMT_16BIT;
            NeAACDecSetConfiguration(h, cfg);
            unsigned long srate = 0;
            unsigned char chans = 0;
            long irc = NeAACDecInit2(h, d.asc,
                                     (unsigned long)d.asc_len,
                                     &srate, &chans);
            CHECK(irc == 0 && srate == 44100,
                  "faad2: Init2 with demuxed ASC, 44100 Hz");
            FILE *f = fopen(fixture, "rb");
            unsigned char *fbuf = malloc(d.max_frame_size);
            long total = 0;
            int dec_ok = 1, last_ch = 0;
            for (int i = 0; i < 20; i++) {
                fseeko(f, (off_t)d.frame_offset[i], SEEK_SET);
                if (fread(fbuf, 1, d.frame_size[i], f) != d.frame_size[i]) {
                    dec_ok = 0; break;
                }
                NeAACDecFrameInfo fi;
                memset(&fi, 0, sizeof(fi));
                void *pcm = NeAACDecDecode(h, &fi, fbuf,
                                           (unsigned long)d.frame_size[i]);
                if (fi.error || !pcm) { dec_ok = 0; break; }
                if (fi.samplerate != 44100) dec_ok = 0;
                last_ch = fi.channels;
                total += (long)fi.samples;
            }
            /* HE-AAC: 2048 samples/ch/frame, first frame primes
             * (0 samples): 19 * 2048 * 2 = 77824 expected. */
            CHECK(dec_ok && last_ch == 2 && total >= 70000 &&
                  total <= 20L * 4096,
                  "faad2: 20 frames decode, stereo 44100, samples sane");
            free(fbuf);
            fclose(f);
            NeAACDecClose(h);
        }
        audio_m4a_close(&d);
    }

    /* (q) v2.20 ADTS: crafted frames, AAC LC 44100 stereo,
     * 100-byte frames, 1024 samples each. */
    {
        unsigned char h[7] = { 0xFF, 0xF1, 0x50, 0x80, 12, 0x9F, 0xFC };
        int fb = 0, sr = 0, chn = 0, spf = 0;
        CHECK(audio_adts_parse_header(h, &fb, &sr, &chn, &spf) == 1 &&
              fb == 100 && sr == 44100 && chn == 2 && spf == 1024,
              "adts header: crafted frame parses");
        unsigned char bad[7] = { 0xFF, 0xFB, 0x90, 0x00, 0, 0, 0 };
        CHECK(audio_adts_parse_header(bad, NULL, NULL, NULL, NULL) == 0,
              "adts header: MP3 sync rejected (layer != 0)");
        char adir[] = "/tmp/adts_test_XXXXXX";
        CHECK(mkdtemp(adir) != NULL, "mkdtemp adts dir");
        char ap[512];
        snprintf(ap, sizeof(ap), "%s/song.aac", adir);
        FILE *f = fopen(ap, "wb");
        static const char z[93];
        for (int i = 0; i < 100; i++) {
            fwrite(h, 1, 7, f);
            fwrite(z, 1, 93, f);
        }
        fclose(f);
        CHECK(audio_adts_is_file(ap) == 1, "adts sniff: crafted file");
        CHECK(audio_adts_scan_duration(ap) == 2,
              "adts duration: 100 frames -> 2 s");
        CHECK(audio_adts_seek_offset(ap, 0) == 0,
              "adts seek: 0 s -> offset 0");
        CHECK(audio_adts_seek_offset(ap, 1) == 4400,
              "adts seek: 1 s -> frame 44 (offset 4400)");
        CHECK(audio_adts_seek_offset(ap, 100) == 10000,
              "adts seek: past end -> file size");

        /* (r) dir scan: .aac listed with duration; MP3 content in
         * .m4a listed with MP3 duration; misnamed AAC (.mp3
         * suffix, ftyp inside) listed with mdhd duration. */
        char xp[512];
        snprintf(xp, sizeof(xp), "%s/x.m4a", adir);
        write_mp3_frames(xp, 50);
        const char *fixture = "../../user/files/14.mp3";
        FILE *ff = fopen(fixture, "rb");
        char alt[512];
        if (!ff) {
            const char *home = getenv("HOME");
            snprintf(alt, sizeof(alt), "%s/workspace/user/files/14.mp3",
                     home ? home : "");
            fixture = alt;
        } else fclose(ff);
        char cmd[1200];
        snprintf(cmd, sizeof(cmd), "cp '%s' '%s/fake.mp3'", fixture, adir);
        CHECK(system(cmd) == 0, "dir scan fixture: copied fake.mp3");
        mp3_list_t ml2;
        int n2 = audio_mp3_scan_dir(adir, &ml2);
        CHECK(n2 == 3, "dir scan v2.20: .aac + .m4a + fake.mp3 listed");
        CHECK(audio_mp3_count_dir(adir) == 3,
              "count dir v2.20: 3 music files");
        if (n2 == 3) {
            /* sorted: fake.mp3, song.aac, x.m4a */
            CHECK(strcmp(ml2.items[0].name, "fake.mp3") == 0 &&
                  ml2.items[0].duration_sec >= 798 &&
                  ml2.items[0].duration_sec <= 802,
                  "dir scan v2.20: misnamed AAC shows ~800 s");
            CHECK(strcmp(ml2.items[1].name, "song.aac") == 0 &&
                  ml2.items[1].duration_sec == 2,
                  "dir scan v2.20: .aac duration 2 s");
            CHECK(strcmp(ml2.items[2].name, "x.m4a") == 0 &&
                  ml2.items[2].duration_sec == 1,
                  "dir scan v2.20: MP3-in-.m4a duration by sniff");
        }
    }


    /* (s) v2.21 fast MP3 probe: Xing/Info/VBRI exact frame
     * counts, CBR bitrate estimate vs full scan, garbage -> -1,
     * big-file read-volume proxy (timing), ADTS estimate. */
    {
        char pp[512];
        mp3_info_t pi, si;

        /* Xing: 10 real frames on disk, header claims 1000.
         * MPEG-1 stereo side info 32 -> Xing at frame offset 36.
         * Probe must trust Xing: 1000*1152 samples = 26 s. */
        snprintf(pp, sizeof(pp), "%s/xing.mp3", mp3dir);
        {
            FILE *f = fopen(pp, "wb");
            static const unsigned char hdr[4] = { 0xFF, 0xFB, 0x90, 0x00 };
            unsigned char frame[MP3_FRAME_BYTES];
            memset(frame, 0, sizeof(frame));
            memcpy(frame, hdr, 4);
            memcpy(frame + 36, "Xing", 4);
            frame[43] = 1;                    /* flags: frames present */
            frame[44] = 0; frame[45] = 0;
            frame[46] = 1000 >> 8; frame[47] = 1000 & 0xFF;
            fwrite(frame, 1, sizeof(frame), f);
            static const char z[MP3_FRAME_BYTES - 4];
            for (int i = 0; i < 9; i++) { fwrite(hdr, 1, 4, f); fwrite(z, 1, sizeof(z), f); }
            fclose(f);
        }
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              pi.samples == 1000L * 1152 && pi.rate == 44100 &&
              audio_mp3_duration_sec(&pi) == 26,
              "probe xing: 1000 frames claimed -> exact 26 s");
        /* ID3v2 + Xing: tag skipped by seek, still exact. */
        snprintf(pp, sizeof(pp), "%s/xing_tagged.mp3", mp3dir);
        {
            FILE *f = fopen(pp, "wb");
            unsigned char id3[10] = { 'I','D','3', 3, 0, 0, 0, 0, 0x10, 0 };
            fwrite(id3, 1, 10, f);            /* synchsafe 2048 */
            static const char z[2048];
            fwrite(z, 1, sizeof(z), f);
            fclose(f);
            char cmd[1200];
            snprintf(cmd, sizeof(cmd), "cat '%s/xing.mp3' >> '%s'",
                     mp3dir, pp);
            CHECK(system(cmd) == 0, "probe fixture: tagged xing built");
        }
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              pi.samples == 1000L * 1152,
              "probe xing: ID3v2 tag skipped, still exact");

        /* Info (CBR tag) at same offset, mono: side info 17 ->
         * Xing/Info at frame offset 21. Header byte3 0xC0 = mono. */
        snprintf(pp, sizeof(pp), "%s/info_mono.mp3", mp3dir);
        {
            FILE *f = fopen(pp, "wb");
            unsigned char frame[MP3_FRAME_BYTES];
            memset(frame, 0, sizeof(frame));
            frame[0] = 0xFF; frame[1] = 0xFB; frame[2] = 0x90; frame[3] = 0xC0;
            memcpy(frame + 21, "Info", 4);
            frame[28] = 1;
            frame[29] = 0; frame[30] = 0;
            frame[31] = 500 >> 8; frame[32] = 500 & 0xFF;
            fwrite(frame, 1, sizeof(frame), f);
            fclose(f);
        }
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              pi.samples == 500L * 1152 && pi.channels == 1,
              "probe info mono: offset 21, 500 frames exact");

        /* MPEG-2 stereo: side info 17 -> Xing at 21; 576
         * samples/frame. Header: ver2 L3 64kbps 22050 ->
         * FF F3 80 00, frame 72*64000/22050 = 209 bytes. */
        snprintf(pp, sizeof(pp), "%s/xing_mpeg2.mp3", mp3dir);
        {
            FILE *f = fopen(pp, "wb");
            unsigned char frame[209];
            memset(frame, 0, sizeof(frame));
            frame[0] = 0xFF; frame[1] = 0xF3; frame[2] = 0x80; frame[3] = 0x00;
            memcpy(frame + 21, "Xing", 4);
            frame[28] = 1;
            frame[29] = 0; frame[30] = 0;
            frame[31] = 1000 >> 8; frame[32] = 1000 & 0xFF;
            fwrite(frame, 1, sizeof(frame), f);
            fclose(f);
        }
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              pi.samples == 1000L * 576 && pi.rate == 22050 &&
              audio_mp3_duration_sec(&pi) == 26,
              "probe xing mpeg2: 1000x576 @22050 -> 26 s");

        /* VBRI at fixed offset 36: frames BE32 at +50. */
        snprintf(pp, sizeof(pp), "%s/vbri.mp3", mp3dir);
        {
            FILE *f = fopen(pp, "wb");
            unsigned char frame[MP3_FRAME_BYTES];
            memset(frame, 0, sizeof(frame));
            frame[0] = 0xFF; frame[1] = 0xFB; frame[2] = 0x90; frame[3] = 0x00;
            memcpy(frame + 36, "VBRI", 4);
            frame[36 + 14] = 0; frame[36 + 15] = 0;
            frame[36 + 16] = 500 >> 8; frame[36 + 17] = 500 & 0xFF;
            fwrite(frame, 1, sizeof(frame), f);
            fclose(f);
        }
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              pi.samples == 500L * 1152,
              "probe vbri: 500 frames exact");

        /* CBR estimate vs full scan: 1000 crafted frames
         * (seek.mp3 from (n)); durations must agree within 1 s,
         * samples within 2%. */
        snprintf(pp, sizeof(pp), "%s/seek.mp3", mp3dir);
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              audio_mp3_scan_file(pp, &si) == 0,
              "probe cbr: probe + full scan both ok");
        {
            long pd = audio_mp3_duration_sec(&pi);
            long sd = audio_mp3_duration_sec(&si);
            long diff = pd > sd ? pd - sd : sd - pd;
            long sdiff = pi.samples > si.samples
                             ? pi.samples - si.samples
                             : si.samples - pi.samples;
            printf("[probe] cbr 1000 frames: probe %ld s / %ld samples, "
                   "full scan %ld s / %ld samples\n",
                   pd, pi.samples, sd, si.samples);
            CHECK(diff <= 1, "probe cbr: duration within 1 s of full scan");
            CHECK(sdiff * 50 <= si.samples,
                  "probe cbr: samples within 2% of full scan");
        }
        /* ID3v1 tail deducted: same file + 128-byte TAG. */
        snprintf(pp, sizeof(pp), "%s/cbr_tag.mp3", mp3dir);
        {
            char cmd[1200];
            snprintf(cmd, sizeof(cmd), "cp '%s/seek.mp3' '%s'",
                     mp3dir, pp);
            CHECK(system(cmd) == 0, "probe fixture: cbr_tag copied");
            FILE *f = fopen(pp, "ab");
            unsigned char tag[128];
            memset(tag, 0, sizeof(tag));
            memcpy(tag, "TAG", 3);
            fwrite(tag, 1, sizeof(tag), f);
            fclose(f);
        }
        CHECK(audio_mp3_probe_file(pp, &pi) == 0 &&
              audio_mp3_duration_sec(&pi) == 26,
              "probe cbr: ID3v1 tail deducted, still 26 s");
        snprintf(pp, sizeof(pp), "%s/garbage.mp3", mp3dir);
        CHECK(audio_mp3_probe_file(pp, &pi) == -1,
              "probe: garbage -> -1");
        CHECK(audio_mp3_probe_file("/tmp/does_not_exist_xyz.mp3",
                                   &pi) == -1,
              "probe: missing file -> -1");

        /* Big file (~14 MB, 34000 frames): probe reads head
         * only, full scan reads everything. Timing is the
         * observable proxy on host; print both. */
        snprintf(pp, sizeof(pp), "%s/big.mp3", mp3dir);
        write_mp3_frames(pp, 34000);
        {
            struct timespec ta, tb;
            clock_gettime(CLOCK_MONOTONIC, &ta);
            int prc = audio_mp3_probe_file(pp, &pi);
            clock_gettime(CLOCK_MONOTONIC, &tb);
            double probe_ms = (tb.tv_sec - ta.tv_sec) * 1000.0 +
                              (tb.tv_nsec - ta.tv_nsec) / 1e6;
            clock_gettime(CLOCK_MONOTONIC, &ta);
            int src = audio_mp3_scan_file(pp, &si);
            clock_gettime(CLOCK_MONOTONIC, &tb);
            double scan_ms = (tb.tv_sec - ta.tv_sec) * 1000.0 +
                             (tb.tv_nsec - ta.tv_nsec) / 1e6;
            printf("[probe] big 14MB file: probe %.2f ms, "
                   "full scan %.2f ms, durations %ld vs %ld s\n",
                   probe_ms, scan_ms,
                   audio_mp3_duration_sec(&pi),
                   audio_mp3_duration_sec(&si));
            {
                long pd = audio_mp3_duration_sec(&pi);
                long sd = audio_mp3_duration_sec(&si);
                long diff = pd > sd ? pd - sd : sd - pd;
                CHECK(prc == 0 && src == 0 && diff * 50 <= sd,
                      "probe big: duration within 2% of full scan");
            }
            CHECK(probe_ms * 5 < scan_ms,
                  "probe big: head probe >>5x faster than full scan");
        }

        /* ADTS estimate: 1000 frames x 100 B (sampled head is
         * 128 frames, scaled): 1000*1024/44100 = 23 s. Seek
         * stays frame-exact deep into the file. */
        char adir2[] = "/tmp/adts_big_XXXXXX";
        CHECK(mkdtemp(adir2) != NULL, "mkdtemp adts big dir");
        char ap2[512];
        snprintf(ap2, sizeof(ap2), "%s/big.aac", adir2);
        {
            unsigned char h[7] = { 0xFF, 0xF1, 0x50, 0x80, 12, 0x9F, 0xFC };
            FILE *f = fopen(ap2, "wb");
            static const char z[93];
            for (int i = 0; i < 1000; i++) {
                fwrite(h, 1, 7, f);
                fwrite(z, 1, 93, f);
            }
            fclose(f);
        }
        CHECK(audio_adts_scan_duration(ap2) == 23,
              "adts estimate: 1000 frames -> 23 s");
        /* first frame at/after 10 s: ceil(10*44100/1024)=431 */
        CHECK(audio_adts_seek_offset(ap2, 10) == 43100,
              "adts seek big: 10 s -> frame 431 exact");
    }

    printf(failures ? "FAILURES: %d\n" : "ALL AUDIO REC/MP3 TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
