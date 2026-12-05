/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The patch banks: see bank.h. */
#include "bank.h"
#include "patches.h"
#include "analog.h"
#include "pluck.h"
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
#define VOICE_FILE_MAX 1024                     /* a single voice is 163 bytes: anything this small is one */
#define FOLDER_MAX 1024                         /* single voices read from one folder */

/* A bank is either a .syx file holding a bank, or the single-voice .syx files in one folder, 32 at a
 * time: a folder of more than 32 makes "Organ (1)", "Organ (2)" and so on; or Amber 16's backup of
 * its analogue sounds (a text file, analog.h), 32 at a time likewise; or a file of strings sounds
 * (a text file too, pluck.h), likewise. */
typedef struct {
    char path[PATH_LEN];                        /* a file, "sienna/brass/ROM2A.syx"; or a folder and part, "sienna/Organ" + "/\*0";
                                                   or a backup and part, "synth/patches.txt" + "#0" */
    char name[64];                              /* shown: "brass/ROM2A", or "Organ" */
    bool folder, amber;                         /* amber: a text file of sounds, Amber's backup ... */
    bool strings;                               /* ... or (with amber set) a file of strings sounds */
    uint8_t part;                               /* a folder's or backup's: voices from part * 32 */
} entry_t;
_Static_assert(FM_VOICE_SIZE == 161, "analog.h's backup reader writes 161-byte patches");

static entry_t *s_files;
static int s_n;
static uint8_t *s_buf;
static bool s_mounted;
static char (*s_names)[PATH_LEN];               /* a folder's single-voice files, while one is read */

static bool is_syx(const char *n)
{
    size_t l = strlen(n);
    return n[0] != '.' && l > 4 && !strcasecmp(n + l - 4, ".syx");    /* not macOS's "._" copies */
}

static void add(const char *dir, const char *file)
{
    if (s_n >= BANK_MAX_FILES) return;
    entry_t *e = &s_files[s_n];
    e->folder = e->amber = e->strings = false;
    e->part = 0;
    int l = snprintf(e->path, PATH_LEN, "%s%s%s", dir, dir[0] ? "/" : "", file);
    if (l <= 0 || l >= PATH_LEN) return;        /* too long a path: leave it out */
    const char *shown = e->path;
    if (!strncmp(shown, "sienna/", 7)) shown += 7;
    snprintf(e->name, sizeof(e->name), "%.*s", (int)(strlen(shown) - 4), shown);
    s_n++;
}

static bool is_single(const char *dir, const char *file)
{
    char full[PATH_LEN + 16];
    struct stat st;
    snprintf(full, sizeof(full), "%s/%s%s%s", SD_ROOT, dir, dir[0] ? "/" : "", file);
    return stat(full, &st) == 0 && st.st_size < VOICE_FILE_MAX;
}

static bool is_txt(const char *n)
{
    size_t l = strlen(n);
    return n[0] != '.' && l > 4 && !strcasecmp(n + l - 4, ".txt");
}

/* Amber 16's backup at path (from the top of the card), or a file of strings sounds, if that's what
 * it is: banks of 32, named shown ("Amber 16"), or after the file */
static void add_amber(const char *path, const char *shown)
{
    char full[PATH_LEN + 16];
    snprintf(full, sizeof(full), "%s/%s", SD_ROOT, path);
    FILE *f = fopen(full, "r");
    if (!f) return;
    int got;
    const bool strings = pk_file_is(f);
    const int n = strings ? pk_file_read(f, 0, 0, NULL, &got) : an_backup_is(f) ? an_backup_read(f, 0, 0, NULL, &got) : 0;
    fclose(f);
    char name[64];
    if (shown) snprintf(name, sizeof(name), "%s", shown);
    else {
        const char *b = !strncmp(path, "sienna/", 7) ? path + 7 : path;
        snprintf(name, sizeof(name), "%.*s", (int)(strlen(b) - 4), b);
    }
    const int parts = (n + SYX_BANK_VOICES - 1) / SYX_BANK_VOICES;
    for (int p = 0; p < parts && p < 8 && s_n < BANK_MAX_FILES; p++) {
        entry_t *e = &s_files[s_n];
        if (snprintf(e->path, PATH_LEN, "%s#%d", path, p) >= PATH_LEN) return;
        if (parts > 1) snprintf(e->name, sizeof(e->name), "%.56s (%c)", name, (char)('1' + p));   /* (8 at most) */
        else snprintf(e->name, sizeof(e->name), "%s", name);
        e->folder = false;
        e->amber = true;
        e->strings = strings;
        e->part = (uint8_t)p;
        s_n++;
    }
}

/* a folder's single voices, as banks of 32: named after the folder */
static void add_folder(const char *dir, int voices)
{
    const char *base = strrchr(dir, '/');
    base = !dir[0] ? "Card" : !strcmp(dir, "sienna") ? "Single voices" : base ? base + 1 : dir;
    const int parts = (voices + SYX_BANK_VOICES - 1) / SYX_BANK_VOICES;
    for (int p = 0; p < parts && p < 256 && s_n < BANK_MAX_FILES; p++) {
        entry_t *e = &s_files[s_n];
        if (snprintf(e->path, PATH_LEN, "%s/*%d", dir, p) >= PATH_LEN) return;
        if (parts > 1) snprintf(e->name, sizeof(e->name), "%s (%d)", base, p + 1);
        else snprintf(e->name, sizeof(e->name), "%s", base);
        e->folder = true;
        e->amber = e->strings = false;
        e->part = (uint8_t)p;
        s_n++;
    }
}

/* the .syx files in dir (relative to the top of the card); and, if deeper, those in its folders */
static void scan_dir(const char *dir, bool deeper)
{
    char full[PATH_LEN + 16];
    snprintf(full, sizeof(full), "%s%s%s", SD_ROOT, dir[0] ? "/" : "", dir);
    DIR *d = opendir(full);
    if (!d) return;
    struct dirent *e;
    int singles = 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR) {
            if (deeper) {
                char sub[PATH_LEN];
                if (snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name) < PATH_LEN) scan_dir(sub, false);
            }
        } else if (is_syx(e->d_name)) {
            if (is_single(dir, e->d_name)) singles++;
            else add(dir, e->d_name);
        } else if (dir[0] && is_txt(e->d_name)) {   /* (in /sienna and its folders) an Amber 16 backup? */
            char path[PATH_LEN];
            if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < PATH_LEN) add_amber(path, NULL);
        }
    }
    closedir(d);
    if (singles) add_folder(dir, singles);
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

bool bank_card(char *msg, int cap) { return mount(msg, cap); }

static void unmount(void)
{
    if (s_mounted) sd_unmount();
    s_mounted = false;
}

int bank_scan(char *msg, int cap)
{
    if (!s_files) s_files = BIG_ALLOC(sizeof(entry_t) * BANK_MAX_FILES);
    if (!s_buf) s_buf = BIG_ALLOC(FILE_MAX);
    if (!s_names) s_names = BIG_ALLOC(sizeof(*s_names) * FOLDER_MAX);
    s_n = 0;
    if (!s_files || !s_buf || !s_names) { snprintf(msg, (size_t)cap, "Out of memory"); return 0; }
    unmount();                                  /* a fresh look: the card may have been changed */
    if (!mount(msg, cap)) return 0;
    scan_dir("", false);
    scan_dir("sienna", true);
    add_amber("synth/patches.txt", "Amber 16");    /* Amber 16's own backup, where it makes it (its card in this board) */
    qsort(s_files, (size_t)s_n, sizeof(entry_t), by_name);
    snprintf(msg, (size_t)cap, "%d bank%s", s_n, s_n == 1 ? "" : "s");
    return s_n;
}

/* The banks: the built-in FM sounds (0), the built-in analogue sounds (1, BANK_ANALOGUE), the built-in
 * strings sounds (2, BANK_STRINGS), then the card's */
#define BUILT_IN BANK_BUILT_IN
int bank_count(void) { return BUILT_IN + s_n; }
const char *bank_name(int i)
{
    if (i == BANK_ANALOGUE) return "Analogue";
    if (i == BANK_STRINGS) return "Strings";
    return i <= 0 || i >= BUILT_IN + s_n ? "Built-in" : s_files[i - BUILT_IN].name;
}
const char *bank_path(int i)
{
    if (i == BANK_ANALOGUE) return BANK_ANALOGUE_PATH;
    if (i == BANK_STRINGS) return BANK_STRINGS_PATH;
    return i <= 0 || i >= BUILT_IN + s_n ? "" : s_files[i - BUILT_IN].path;
}

int bank_find(const char *path)
{
    if (!path || !path[0]) return 0;
    if (!strcmp(path, BANK_ANALOGUE_PATH)) return BANK_ANALOGUE;
    if (!strcmp(path, BANK_STRINGS_PATH)) return BANK_STRINGS;
    for (int i = 0; i < s_n; i++) if (!strcmp(s_files[i].path, path)) return i + BUILT_IN;
    return -1;
}

static int by_path(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

static long read_file(const char *path)
{
    char full[PATH_LEN * 2 + 16];
    snprintf(full, sizeof(full), "%s/%s", SD_ROOT, path);
    FILE *f = fopen(full, "rb");
    if (!f) return -1;
    long n = (long)fread(s_buf, 1, FILE_MAX, f);
    fclose(f);
    return n;
}

/* A folder's single voices, part p: its .syx files of a single voice, sorted by name, from p * 32. */
static int list_singles(const char *dir)
{
    char full[PATH_LEN + 16];
    snprintf(full, sizeof(full), "%s%s%s", SD_ROOT, dir[0] ? "/" : "", dir);
    DIR *d = opendir(full);
    if (!d) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < FOLDER_MAX)
        if (e->d_type != DT_DIR && is_syx(e->d_name) && is_single(dir, e->d_name))
            snprintf(s_names[n++], PATH_LEN, "%s", e->d_name);
    closedir(d);
    qsort(s_names, (size_t)n, sizeof(*s_names), by_path);
    return n;
}

static bool load_folder(const entry_t *en, bank_t *b)
{
    char dir[PATH_LEN], msg[48];
    snprintf(dir, sizeof(dir), "%.*s", (int)(strrchr(en->path, '/') - en->path), en->path);
    int n = mount(msg, sizeof(msg)) ? list_singles(dir) : -1;
    if (n < 0) {                                /* once more, with the card mounted afresh */
        unmount();
        n = mount(msg, sizeof(msg)) ? list_singles(dir) : -1;
    }
    if (n < 0) { snprintf(b->problem, sizeof(b->problem), "Couldn't read the folder"); return false; }
    int bad = 0;
    for (int k = en->part * SYX_BANK_VOICES; k < n && b->voices < SYX_BANK_VOICES; k++) {
        char path[PATH_LEN * 2];
        snprintf(path, sizeof(path), "%s%s%s", dir, dir[0] ? "/" : "", s_names[k]);
        long len = read_file(path);
        syx_result_t r = len > 0 ? syx_parse(s_buf, (size_t)len, &b->voice[b->voices], 1) : (syx_result_t){ 0 };
        if (r.voices == 1) b->voices++;
        else bad++;
    }
    b->info.kind = SYX_BANK;
    b->info.voices = b->voices;
    b->info.checksum_ok = true;
    if (!b->voices) { snprintf(b->problem, sizeof(b->problem), "No voices could be read"); return false; }
    if (bad) snprintf(b->problem, sizeof(b->problem), "%d file%s couldn't be read", bad, bad == 1 ? "" : "s");
    return true;
}

/* Amber 16's backup, part p: its patches from p * 32 */
static bool read_amber(const entry_t *en, bank_t *b)
{
    char full[PATH_LEN * 2 + 16];
    snprintf(full, sizeof(full), "%s/%.*s", SD_ROOT, (int)(strrchr(en->path, '#') - en->path), en->path);
    FILE *f = fopen(full, "r");
    if (!f) return false;
    int got = 0;
    if (en->strings) pk_file_read(f, en->part * SYX_BANK_VOICES, SYX_BANK_VOICES, b->voice, &got);
    else an_backup_read(f, en->part * SYX_BANK_VOICES, SYX_BANK_VOICES, b->voice, &got);
    fclose(f);
    b->voices = got;
    return true;
}
static bool load_amber(const entry_t *en, bank_t *b)
{
    char msg[48];
    bool ok = mount(msg, sizeof(msg)) && read_amber(en, b);
    if (!ok) {                                  /* once more, with the card mounted afresh */
        unmount();
        ok = mount(msg, sizeof(msg)) && read_amber(en, b);
    }
    if (!ok) { snprintf(b->problem, sizeof(b->problem), "Couldn't read the file"); return false; }
    b->info.kind = SYX_BANK;
    b->info.voices = b->voices;
    b->info.checksum_ok = true;
    if (!b->voices) { snprintf(b->problem, sizeof(b->problem), "No patches in it"); return false; }
    return true;
}

bool bank_load(int i, bank_t *b)
{
    memset(b, 0, sizeof(*b));
    if (i == BANK_ANALOGUE) {                   /* Amber 16's sounds (analog.h) */
        int n = an_factory_count();
        if (n > SYX_BANK_VOICES) n = SYX_BANK_VOICES;
        for (int k = 0; k < n; k++) an_factory_get(k, b->voice[k], FM_VOICE_SIZE);
        b->voices = n;
        b->info.kind = SYX_BANK;
        b->info.checksum_ok = true;
        return true;
    }
    if (i == BANK_STRINGS) {                    /* the strings (pluck.h) */
        int n = pk_factory_count();
        if (n > SYX_BANK_VOICES) n = SYX_BANK_VOICES;
        for (int k = 0; k < n; k++) pk_factory_get(k, b->voice[k], FM_VOICE_SIZE);
        b->voices = n;
        b->info.kind = SYX_BANK;
        b->info.checksum_ok = true;
        return true;
    }
    if (i <= 0 || i >= BUILT_IN + s_n) {        /* the built-in sounds */
        int n = patches_count();
        if (n > SYX_BANK_VOICES) n = SYX_BANK_VOICES;
        for (int k = 0; k < n; k++) patches_get(k, b->voice[k]);
        b->voices = n;
        b->info.kind = SYX_BANK;
        b->info.checksum_ok = true;
        return true;
    }
    const entry_t *en = &s_files[i - BUILT_IN];
    if (en->folder) return load_folder(en, b);
    if (en->amber) return load_amber(en, b);
    const char *path = en->path;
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

/* ------------------------------------------------------------ the user bank (step 6) */
bool bank_read_path(const char *path, bank_t *b)
{
    memset(b, 0, sizeof(*b));
    char msg[48];
    if (!s_buf && !(s_buf = BIG_ALLOC(FILE_MAX))) { snprintf(b->problem, sizeof(b->problem), "Out of memory"); return false; }
    long n = mount(msg, sizeof(msg)) ? read_file(path) : -1;
    if (n < 0) { snprintf(b->problem, sizeof(b->problem), "Not there yet"); return false; }
    b->info = syx_parse(s_buf, (size_t)n, b->voice, SYX_BANK_VOICES);
    b->voices = b->info.voices;
    if (b->info.kind != SYX_BANK) { snprintf(b->problem, sizeof(b->problem), "Not a DX7 bank"); return false; }
    return true;
}

bool bank_save_voice(const char *path, int slot, const uint8_t *voice, char *msg, int cap)
{
    if (slot < 0 || slot >= SYX_BANK_VOICES) { snprintf(msg, (size_t)cap, "No such slot"); return false; }
    if (an_patch_is(voice)) { snprintf(msg, (size_t)cap, "An analogue sound can't go in a DX7 bank"); return false; }
    if (pk_patch_is(voice)) { snprintf(msg, (size_t)cap, "A strings sound can't go in a DX7 bank"); return false; }
    static bank_t b;                            /* (static: 5 KB) */
    if (!bank_read_path(path, &b) || b.voices != SYX_BANK_VOICES) {
        if (b.info.kind == SYX_BAD && b.problem[0] && strcmp(b.problem, "Not there yet")) {
            snprintf(msg, (size_t)cap, "%s isn't a bank: not changed", path);   /* never overwrite something else */
            return false;
        }
        for (int k = 0; k < SYX_BANK_VOICES; k++) fm_init_voice(b.voice[k]);   /* a new user bank */
    }
    memcpy(b.voice[slot], voice, FM_VOICE_SIZE);
    syx_sanitise(b.voice[slot]);
    uint8_t *out = s_buf;                       /* the file: 4104 bytes */
    syx_make_bank((const uint8_t (*)[FM_VOICE_SIZE])b.voice, out);
    char full[PATH_LEN * 2 + 16], tmp[PATH_LEN * 2 + 20];
    snprintf(full, sizeof(full), "%s/%s", SD_ROOT, path);
    snprintf(tmp, sizeof(tmp), "%s.new", full);
    if (!mount(msg, cap)) return false;
    FILE *f = fopen(tmp, "wb");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    size_t w = fwrite(out, 1, SYX_BANK_FILE, f);
    int c = fclose(f);
    if (w != SYX_BANK_FILE || c != 0) { remove(tmp); snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    remove(full);                               /* (FAT can't rename over a file) */
    if (rename(tmp, full) != 0) { snprintf(msg, (size_t)cap, "Saved as %s.new", path); return false; }
    char nm[FM_NAME_LEN + 1];
    fm_patch_name(voice, nm, sizeof(nm));
    snprintf(msg, (size_t)cap, "Saved %s to User, slot %d", nm, slot + 1);
    return true;
}

/* ------------------------------------------------------------ the user's analogue and strings sounds
 * Text files of 32 slots: an analogue backup of Amber 16's kind, or a file of strings sounds. */
static bool read_text(const char *path, bank_t *b, bool strings)
{
    memset(b, 0, sizeof(*b));
    char msg[48], full[PATH_LEN * 2 + 16];
    if (!mount(msg, sizeof(msg))) { snprintf(b->problem, sizeof(b->problem), "No card"); return false; }
    snprintf(full, sizeof(full), "%s/%s", SD_ROOT, path);
    FILE *f = fopen(full, "r");
    if (!f) { snprintf(b->problem, sizeof(b->problem), "Not there yet"); return false; }
    const bool is = strings ? pk_file_is(f) : an_backup_is(f);
    int got = 0;
    if (is && strings) pk_file_read(f, 0, SYX_BANK_VOICES, b->voice, &got);
    else if (is) an_backup_read(f, 0, SYX_BANK_VOICES, b->voice, &got);
    fclose(f);
    b->voices = got;
    if (!is) { snprintf(b->problem, sizeof(b->problem), strings ? "Not a strings file" : "Not an analogue backup"); return false; }
    b->info.kind = SYX_BANK;
    b->info.voices = got;
    b->info.checksum_ok = true;
    return true;
}
bool bank_read_analogue(const char *path, bank_t *b) { return read_text(path, b, false); }
bool bank_read_strings(const char *path, bank_t *b) { return read_text(path, b, true); }

static bool save_text(const char *path, int slot, const uint8_t *voice, char *msg, int cap, bool strings)
{
    if (slot < 0 || slot >= SYX_BANK_VOICES) { snprintf(msg, (size_t)cap, "No such slot"); return false; }
    if (strings ? !pk_patch_is(voice) : !an_patch_is(voice)) {
        snprintf(msg, (size_t)cap, strings ? "Not a strings sound" : "Not an analogue sound");
        return false;
    }
    static bank_t b;                            /* (static: 5 KB) */
    if (!read_text(path, &b, strings)) {
        if (!strcmp(b.problem, "Not an analogue backup") || !strcmp(b.problem, "Not a strings file")) {
            snprintf(msg, (size_t)cap, "%s isn't %s: not changed", path, strings ? "a strings file" : "an analogue backup");   /* never overwrite something else */
            return false;
        }
        b.voices = 0;
    }
    for (int k = b.voices; k < SYX_BANK_VOICES; k++) {          /* new slots */
        if (strings) pk_init_sound(b.voice[k], FM_VOICE_SIZE);
        else {
            uint8_t raw[AN_COUNT];
            for (int p = 0; p < AN_COUNT; p++) raw[p] = an_param_initial(p);
            an_patch_make(b.voice[k], FM_VOICE_SIZE, raw, "Init");
        }
    }
    memcpy(b.voice[slot], voice, FM_VOICE_SIZE);
    char full[PATH_LEN * 2 + 16], tmp[PATH_LEN * 2 + 20];
    snprintf(full, sizeof(full), "%s/%s", SD_ROOT, path);
    snprintf(tmp, sizeof(tmp), "%s.new", full);
    if (!mount(msg, cap)) return false;
    FILE *f = fopen(tmp, "w");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    bool ok = strings ? pk_file_write(f, (const uint8_t (*)[161])b.voice, SYX_BANK_VOICES)
                      : an_backup_write(f, (const uint8_t (*)[161])b.voice, SYX_BANK_VOICES);
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    remove(full);                               /* (FAT can't rename over a file) */
    if (rename(tmp, full) != 0) { snprintf(msg, (size_t)cap, "Saved as %s.new", path); return false; }
    char nm[AN_NAME_LEN + 1];
    fm_patch_name(voice, nm, sizeof(nm));
    snprintf(msg, (size_t)cap, "Saved %s to User %s, slot %d", nm, strings ? "strings" : "analogue", slot + 1);
    return true;
}
bool bank_save_analogue(const char *path, int slot, const uint8_t *voice, char *msg, int cap) { return save_text(path, slot, voice, msg, cap, false); }
bool bank_save_strings(const char *path, int slot, const uint8_t *voice, char *msg, int cap) { return save_text(path, slot, voice, msg, cap, true); }
