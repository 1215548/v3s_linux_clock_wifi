/* audio_m4a.h -- v2.20: M4A (MP4 container) AAC demuxer + ADTS
 * header helpers. Pure logic (file IO only, no FAAD, no ALSA), so
 * the host test drives it directly on a real .m4a fixture.
 *
 * Why: the music dir can hold AAC audio -- proper .m4a files and
 * M4A files renamed .mp3 (the user's 14.mp3 is exactly that: ftyp
 * M4A header, AAC-LC inside). minimp3 cannot decode those (0
 * samples). Format is sniffed by file header, never by suffix:
 * bytes 4..7 == "ftyp" -> this demuxer + FAAD2; ADTS sync -> raw
 * AAC stream + FAAD2; anything else -> the MP3 path.
 *
 * Demux: walk moov/trak/mdia/minf/stbl boxes, pick the audio
 * track (hdlr 'soun', stsd 'mp4a'), take the AudioSpecificConfig
 * from esds (DecoderSpecificInfo) for NeAACDecInit2, and build a
 * frame table (file offset + size + start time) from
 * stsz/stsc/stco/co64/stts. 64-bit box sizes and co64 chunk
 * offsets are handled. Duration for the list screen comes from
 * mdhd (box parse only, no decode, stays fast).
 */
#ifndef AUDIO_M4A_H
#define AUDIO_M4A_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    long duration_sec;     /* mdhd duration / timescale (0 = unknown) */
    uint32_t timescale;    /* mdhd timescale (usually == sample rate) */
    int sample_rate;       /* from mp4a stsd entry (0 = unknown) */
    int channels;          /* from mp4a stsd entry (0 = unknown) */
    uint8_t asc[64];       /* AudioSpecificConfig from esds */
    int asc_len;           /* 0 = not found */
    int n_frames;
    uint64_t *frame_offset;  /* [n_frames] absolute file offsets */
    uint32_t *frame_size;    /* [n_frames] bytes per AAC frame */
    uint64_t *frame_time;    /* [n_frames] start time, timescale units */
    uint32_t max_frame_size;
} m4a_demux_t;

/* 1 if the file starts with an MP4 ftyp box (bytes 4..7 "ftyp"),
 * 0 otherwise (including unreadable). Header sniff only. */
int audio_m4a_is_ftyp_file(const char *path);

/* List-screen probe: parse boxes only (no frame table, no decode)
 * and report duration/rate/channels. Any output may be NULL.
 * Returns 0 on success (audio track found), -1 otherwise. */
int audio_m4a_probe(const char *path, long *duration_sec,
                    int *sample_rate, int *channels);

/* Full demux: fill *d including the frame table (heap arrays,
 * release with audio_m4a_close). Returns 0 on success, -1 on
 * error (not MP4, no audio track, truncated tables, ...). */
int audio_m4a_open(const char *path, m4a_demux_t *d);
void audio_m4a_close(m4a_demux_t *d);

/* First frame whose start time is >= start_sec (seek target).
 * start_sec <= 0 -> 0. Past the end -> n_frames (nothing to play).
 * Pure logic over the frame table. */
int audio_m4a_frame_at_time(const m4a_demux_t *d, long start_sec);

/* ---- raw ADTS AAC stream helpers ---- */

/* Parse one ADTS header at p (needs >= 7 readable bytes). On
 * success fills frame_bytes (whole frame incl. header), rate,
 * channels, samples_per_frame (1024 * raw blocks) and returns 1;
 * otherwise 0. Any output may be NULL. */
int audio_adts_parse_header(const uint8_t *p, int *frame_bytes,
                            int *rate, int *channels, int *samples);

/* 1 if the file looks like a raw ADTS stream (sync at offset 0,
 * or right after an ID3v2 tag), 0 otherwise. */
int audio_adts_is_file(const char *path);

/* Duration in whole seconds, estimated from the first <=128
 * frame headers + file size (v2.21 head-only; exact for CBR
 * and short files). -1 if no valid frame found. */
long audio_adts_scan_duration(const char *path);

/* Byte offset of the first ADTS frame starting at or after
 * start_sec. Past the end -> file size. -1 if no valid frame. */
long audio_adts_seek_offset(const char *path, long start_sec);

#endif /* AUDIO_M4A_H */
