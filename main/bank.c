/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The patch banks: see bank.h. */
#include "bank.h"
#include "patches.h"
#include "sd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#define BIG_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)     /* the file list and buffer: in PSRAM */
#define LOGW(...) ESP_LOGW("bank", __VA_ARGS__)
#else
#define BIG_ALLOC(n) malloc(n)
#define LOGW(...) ((void)0)
#endif

#define PATH_LEN 192
#define FILE_MAX (64 * 1024)                    /* a bank is 4104 bytes; read no more than this */

typedef struct {
    char path[PATH_LEN];                        /* from the top of the card, e.g. "sienna/brass/ROM2A.syx" */
    char name[64];                              /* shown: "brass/ROM2A" */
} entry_t;

static entry_t *s_files;
static int s_n;
static uint8_t *s_buf;
static bool s_mounted;

static bool is_syx(const char *n)
{
    size_t l = strlen(n);
    return n[0] != '.' && l > 4 && !strcasecmp(n + l - 4, ".syx");    /* not macOS's "._" copies */
}

static void add(const char *dir, const char *file)
{
    if (s_n >= BANK_MAX_FILES) return;
    entry_t *e = &s_files[s_n];
    int l = snprintf(e->path, PATH_LEN, "%s%s%s", dir, dir[0] ? "/" : "", file);
    if (l <= 0 || l >= PATH_LEN) return;        /* too long a path: leave it out */
    const char *shown = e->path;
    if (!strncmp(shown, "sienna/", 7)) shown += 7;
    snprintf(e->name, sizeof(e->name), "%.*s", (int)(strlen(shown) - 4), shown);
    s_n++;
}

/* the .syx files in dir (relative to the top of the card); and, if deeper, those in its folders */
static void scan_dir(const char *dir, bool deeper)
{
    char full[PATH_LEN + 16];
    snprintf(full, sizeof(full), "%s%s%s", SD_ROOT, dir[0] ? "/" : "", dir);
    DIR *d = opendir(full);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR) {
            if (deeper) {
                char sub[PATH_LEN];
                if (snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name) < PATH_LEN) scan_dir(sub, false);
            }
        } else if (is_syx(e->d_name)) add(dir, e->d_name);
    }
    closedir(d);
}

static int by_name(const void *a, const void *b)
{
    return strcasecmp(((const entry_t *)a)->name, ((const entry_t *)b)->name);
}

static bool mount(char *msg, int cap)
{
    if (s_mounted) return true;
    s_mounted = sd_mount(msg, cap);
    return s_mounted;
}

static void unmount(void)
{
    if (s_mounted) sd_unmount();
    s_mounted = false;
}

int bank_scan(char *msg, int cap)
{
    if (!s_files) s_files = BIG_ALLOC(sizeof(entry_t) * BANK_MAX_FILES);
    if (!s_buf) s_buf = BIG_ALLOC(FILE_MAX);
    s_n = 0;
    if (!s_files || !s_buf) { snprintf(msg, (size_t)cap, "Out of memory"); return 0; }
    unmount();                                  /* a fresh look: the card may have been changed */
    if (!mount(msg, cap)) return 0;
    scan_dir("", false);
    scan_dir("sienna", true);
    qsort(s_files, (size_t)s_n, sizeof(entry_t), by_name);
    snprintf(msg, (size_t)cap, "%d bank%s", s_n, s_n == 1 ? "" : "s");
    return s_n;
}

int bank_count(void) { return 1 + s_n; }
const char *bank_name(int i) { return i <= 0 || i > s_n ? "Built-in" : s_files[i - 1].name; }
const char *bank_path(int i) { return i <= 0 || i > s_n ? "" : s_files[i - 1].path; }

int bank_find(const char *path)
{
    if (!path || !path[0]) return 0;
    for (int i = 0; i < s_n; i++) if (!strcmp(s_files[i].path, path)) return i + 1;
    return -1;
}

static long read_file(const char *path)
{
    char full[PATH_LEN + 16];
    snprintf(full, sizeof(full), "%s/%s", SD_ROOT, path);
    FILE *f = fopen(full, "rb");
    if (!f) return -1;
    long n = (long)fread(s_buf, 1, FILE_MAX, f);
    fclose(f);
    return n;
}

bool bank_load(int i, bank_t *b)
{
    memset(b, 0, sizeof(*b));
    if (i <= 0 || i > s_n) {                    /* the built-in sounds */
        int n = patches_count();
        if (n > SYX_BANK_VOICES) n = SYX_BANK_VOICES;
        for (int k = 0; k < n; k++) patches_get(k, b->voice[k]);
        b->voices = n;
        b->info.kind = SYX_BANK;
        b->info.checksum_ok = true;
        return true;
    }
    const char *path = s_files[i - 1].path;
    char msg[48];
    long n = mount(msg, sizeof(msg)) ? read_file(path) : -1;
    if (n < 0) {                                /* once more, with the card mounted afresh */
        LOGW("couldn't read %s: mounting the card again", path);
        unmount();
        n = mount(msg, sizeof(msg)) ? read_file(path) : -1;
    }
    if (n < 0) { snprintf(b->problem, sizeof(b->problem), "Couldn't read the file"); return false; }
    b->info = syx_parse(s_buf, (size_t)n, b->voice, SYX_BANK_VOICES);
    b->voices = b->info.voices;
    if (b->info.kind == SYX_BAD) { snprintf(b->problem, sizeof(b->problem), "Not a DX7 bank or voice"); return false; }
    if (!b->info.checksum_ok) snprintf(b->problem, sizeof(b->problem), "Checksum doesn't match (loaded anyway)");
    else if (b->info.kind == SYX_VOICE) snprintf(b->problem, sizeof(b->problem), "A single voice");
    return true;
}
