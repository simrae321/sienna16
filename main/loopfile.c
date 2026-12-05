/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The loop on the card: see loopfile.h. */
#include "loopfile.h"
#include "smf.h"
#include "looper.h"
#include "bank.h"
#include "sd.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#define BIG_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)     /* the events and the file: in PSRAM */
#else
#define BIG_ALLOC(n) malloc(n)
#include <unistd.h>
#endif

#define FILE_MAX (256 * 1024)                   /* a .mid file read whole: no bigger */

static loop_event_t *s_ev;                      /* the loop: copied out to write, or read in to load */

/* the last load taken up by the audio task (it uses s_ev until then): false if it never is */
static bool load_done(void)
{
    for (int i = 0; i < 200 && looper_loading(); i++) {
#ifdef ESP_PLATFORM
        vTaskDelay(1);
#else
        usleep(1000);
#endif
    }
    return !looper_loading();
}

static bool ready(char *msg, int cap)
{
    if (!s_ev) s_ev = BIG_ALLOC(sizeof(loop_event_t) * LOOP_EVENTS);
    if (!s_ev) { snprintf(msg, (size_t)cap, "No room"); return false; }
    return bank_card(msg, cap);
}

static void path_of(char *b, size_t cap, const char *name) { snprintf(b, cap, "%s/%s/%s.mid", SD_ROOT, LOOPS_DIR, name); }

bool loopfile_exists(const char *name)
{
    char p[200];
    path_of(p, sizeof(p), name);
    struct stat st;
    return stat(p, &st) == 0;
}

bool loopfile_save(const char *name, char *msg, int cap)
{
    if (!name || !name[0] || strchr(name, '/') || strchr(name, '\\')) { snprintf(msg, (size_t)cap, "Give it a name"); return false; }
    if (!ready(msg, cap)) return false;
    if (!load_done()) { snprintf(msg, (size_t)cap, "Busy: try again"); return false; }
    const int n = looper_copy(s_ev, LOOP_EVENTS);
    loop_status_t st;
    looper_status(&st);
    if (!st.events) { snprintf(msg, (size_t)cap, "Nothing recorded yet"); return false; }
    mkdir(SD_ROOT "/sienna", 0777);
    mkdir(SD_ROOT "/" LOOPS_DIR, 0777);
    char p[200], tmp[210];
    path_of(p, sizeof(p), name);
    snprintf(tmp, sizeof(tmp), "%s.new", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    bool ok = smf_write(f, s_ev, n, looper_bars(), looper_beats(), looper_tempo());
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    remove(p);                                  /* (FAT can't rename over a file) */
    if (rename(tmp, p) != 0) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    snprintf(msg, (size_t)cap, "Saved %s.mid in sienna/Loops", name);
    return true;
}

static int by_name(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

int loopfile_list(char (*names)[LOOPFILE_NAME], int max)
{
    char msg[48];
    if (!bank_card(msg, sizeof(msg))) return 0;
    DIR *d = opendir(SD_ROOT "/" LOOPS_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        const size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || l - 4 >= LOOPFILE_NAME || strcasecmp(e->d_name + l - 4, ".mid")) continue;
        snprintf(names[n++], LOOPFILE_NAME, "%.*s", (int)(l - 4), e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, LOOPFILE_NAME, by_name);
    return n;
}

bool loopfile_load(const char *name, char *msg, int cap)
{
    if (!ready(msg, cap)) return false;
    char p[200];
    path_of(p, sizeof(p), name);
    FILE *f = fopen(p, "rb");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't open %s", name); return false; }
    uint8_t *buf = BIG_ALLOC(FILE_MAX);
    if (!buf) { fclose(f); snprintf(msg, (size_t)cap, "No room"); return false; }
    const size_t len = fread(buf, 1, FILE_MAX, f);
    const bool big = !feof(f) && fgetc(f) != EOF;
    fclose(f);
    smf_info_t info;
    char why[80];
    if (!load_done()) { free(buf); snprintf(msg, (size_t)cap, "Busy: try again"); return false; }
    const int n = big ? -1 : smf_read(buf, len, s_ev, LOOP_EVENTS, &info, why, sizeof(why));
    free(buf);
    if (big) { snprintf(msg, (size_t)cap, "%s is too big to read", name); return false; }
    if (n < 0) { snprintf(msg, (size_t)cap, "%s: %s", name, why); return false; }
    looper_set_beats(info.beats);
    looper_set_bars(info.bars);
    if (info.bpm >= 40.0f && info.bpm <= 240.0f) looper_set_tempo(info.bpm);
    looper_load(s_ev, n);
    snprintf(msg, (size_t)cap, "%s: %s", name, why);
    return true;
}
