/* audio_rec.c -- v2.18: recorder pure logic (see audio_rec.h).
 * No LVGL, no ALSA, no fork: the host test drives all of it against
 * temp directories. The UI layer (ui_rec.c) owns the arecord child
 * process and calls these helpers for naming / listing / pruning. */
#include "audio_rec.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

long audio_wav_duration_sec(long file_size)
{
    if (file_size <= 44) return 0;
    return (file_size - 44) / REC_BYTES_PER_SEC;
}

void audio_fmt_mmss(char *out, size_t n, long seconds)
{
    if (!out || n == 0) return;
    if (seconds < 0) seconds = 0;
    snprintf(out, n, "%02ld:%02ld", seconds / 60, seconds % 60);
}

int audio_rec_name_is_wav(const char *name)
{
    size_t n = strlen(name);
    if (n < 4) return 0;
    const char *e = name + n - 4;
    return e[0] == '.' &&
           (e[1] == 'w' || e[1] == 'W') &&
           (e[2] == 'a' || e[2] == 'A') &&
           (e[3] == 'v' || e[3] == 'V');
}

static int rec_cmp_name(const void *a, const void *b)
{
    return strcmp(((const rec_item_t *)a)->name,
                  ((const rec_item_t *)b)->name);
}

int audio_rec_scan(const char *dir, rec_list_t *list)
{
    if (!dir || !list) return -1;
    list->n = 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;   /* "." / ".." / hidden */
        if (!audio_rec_name_is_wav(e->d_name)) continue;
        if (list->n >= REC_LIST_MAX) break;
        char full[512];
        if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full))
            continue;
        /* lstat, not stat: never follow a symlink out of the dir. */
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;
        rec_item_t *it = &list->items[list->n];
        snprintf(it->name, sizeof(it->name), "%s", e->d_name);
        snprintf(it->path, sizeof(it->path), "%s", full);
        it->duration_sec = audio_wav_duration_sec((long)st.st_size);
        list->n++;
    }
    closedir(d);
    /* rec_ timestamps sort chronologically, so name order == age
     * order and items[0] is the oldest. */
    qsort(list->items, (size_t)list->n, sizeof(rec_item_t), rec_cmp_name);
    return list->n;
}

int audio_rec_prune(const char *dir, int keep)
{
    if (keep < 0) keep = 0;
    rec_list_t list;
    if (audio_rec_scan(dir, &list) < 0) return -1;
    int deleted = 0;
    while (list.n - deleted > keep) {
        /* Oldest first (list is name-sorted); skip one that cannot
         * be deleted instead of aborting -- it stays, the next
         * oldest is tried. */
        int idx = -1;
        for (int i = 0; i < list.n; i++) {
            if (list.items[i].path[0]) { idx = i; break; }
        }
        if (idx < 0) break;
        if (unlink(list.items[idx].path) == 0) {
            deleted++;
            list.items[idx].path[0] = 0;   /* mark gone, keep slot */
        } else {
            /* Cannot delete: mark it so we do not retry forever,
             * and count it as kept (the loop still ends: the
             * remaining undeletable entries are bounded). */
            list.items[idx].path[0] = 0;
            /* Recompute: if every remaining entry is undeletable,
             * the loop would spin -- break out when no deletable
             * entry is left. */
            int any = 0;
            for (int i = 0; i < list.n; i++)
                if (list.items[i].path[0]) { any = 1; break; }
            if (!any) break;
        }
    }
    return deleted;
}

/* mkdir -p for a single level under an existing parent (the board
 * path /usr/create_by_E/ already exists; the host test uses /tmp
 * dirs whose parent exists). Returns 0 when the dir exists
 * afterwards, -1 otherwise. */
static int rec_mkdir_p(const char *dir)
{
    struct stat st;
    if (stat(dir, &st) == 0) return S_ISDIR(st.st_mode) ? 0 : -1;
    if (mkdir(dir, 0777) == 0) return 0;
    return errno == EEXIST ? 0 : -1;
}

int audio_rec_new_path(const char *dir, char *out, size_t n)
{
    if (!dir || !out || n == 0) return -1;
    if (rec_mkdir_p(dir) != 0) return -1;
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char base[128];
    snprintf(base, sizeof(base), "rec_%04d%02d%02d_%02d%02d%02d.wav",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    for (int try = 0; try < 100; try++) {
        char name[160];
        if (try == 0) snprintf(name, sizeof(name), "%s", base);
        else snprintf(name, sizeof(name), "rec_%04d%02d%02d_%02d%02d%02d_%d.wav",
                      tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                      tmv.tm_hour, tmv.tm_min, tmv.tm_sec, try + 1);
        char full[512];
        if (snprintf(full, sizeof(full), "%s/%s", dir, name) >= (int)sizeof(full))
            return -1;
        struct stat st;
        if (stat(full, &st) != 0) {   /* free name */
            snprintf(out, n, "%s", full);
            return 0;
        }
    }
    return -1;
}
