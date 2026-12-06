/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Effects kept with a sound: see soundfx.h. */
#include "soundfx.h"
#include "bank.h"
#include "sd.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BIG_ALLOC(n) heap_caps_calloc(1, (n), MALLOC_CAP_SPIRAM)   /* the list: in PSRAM */
#else
#define BIG_ALLOC(n) calloc(1, (n))
#endif

#define HEADER "# Sienna 16 sounds' effects"
#define KEY_LEN 232                             /* "path slot name" */

static const char *const s_key[SET_COUNT] = {
    [SET_BRIGHT] = "brightness", [SET_ATTACK] = "attack", [SET_RELEASE] = "release", [SET_DECAY] = "decay",
    [SET_VIBRATO] = "vibrato", [SET_VIB_SPEED] = "vibrato_speed", [SET_DETUNE] = "detune",
    [SET_VELOCITY] = "velocity", [SET_WIDTH] = "stereo_width",
    [SET_CHORUS] = "chorus", [SET_CHORUS_RATE] = "chorus_rate",
    [SET_DLY_LEVEL] = "delay_level", [SET_DLY_TIME] = "delay_time", [SET_DLY_FB] = "delay_repeats",
    [SET_DLY_SYNC] = "delay_sync",
    [SET_REV_TYPE] = "reverb_type", [SET_REV_LEVEL] = "reverb_level", [SET_REV_TIME] = "reverb_time",
    [SET_REV_TONE] = "reverb_tone",
    [SET_COL_TYPE] = "colour", [SET_COL_AMOUNT] = "colour_amount", [SET_COL_TONE] = "colour_tone",
    [SET_MOT_TYPE] = "motion", [SET_MOT_RATE] = "motion_rate", [SET_MOT_DEPTH] = "motion_depth",
    [SET_ROT_FAST] = "rotary_fast",
};

bool sfx_is_kept(int id) { return id >= 0 && id < SET_COUNT && s_key[id] != NULL; }
const char *sfx_key(int id) { return sfx_is_kept(id) ? s_key[id] : NULL; }

typedef struct {
    char key[KEY_LEN];
    uint8_t v[SET_COUNT];
    bool given[SET_COUNT];
    uint8_t filt[FP_COUNT];
    bool has_filt;
} entry_t;
static const char *const s_fkey[FP_COUNT] = {
    [FP_TYPE] = "filter_type", [FP_CUTOFF] = "filter_cutoff", [FP_RESO] = "filter_resonance",
    [FP_ENV] = "filter_envelope", [FP_ATTACK] = "filter_attack", [FP_DECAY] = "filter_decay",
    [FP_SUSTAIN] = "filter_sustain", [FP_RELEASE] = "filter_release", [FP_KEY] = "filter_keytrack",
    [FP_VEL] = "filter_velocity",
};
static entry_t *s_e;
static int s_n;

static char *trim(char *t)
{
    while (*t && isspace((unsigned char)*t)) t++;
    char *e = t + strlen(t);
    while (e > t && isspace((unsigned char)e[-1])) *--e = 0;
    return t;
}

/* the section's name: the bank's path (the built-in sounds "*built-in"), the 1-based place, the name */
static void make_key(char *k, const char *bank, int slot, const char *name)
{
    snprintf(k, KEY_LEN, "%.180s %d %.20s", bank && bank[0] ? bank : "*built-in", slot + 1, name ? name : "");
    char *t = trim(k);
    if (t != k) memmove(k, t, strlen(t) + 1);
}

int sfx_count(void) { return s_n; }

void sfx_load(void)
{
    if (!s_e) s_e = BIG_ALLOC(sizeof(entry_t) * SFX_MAX);
    s_n = 0;
    if (!s_e) return;
    char msg[48];
    if (!bank_card(msg, sizeof(msg))) return;
    FILE *f = fopen(SD_ROOT "/" SFX_PATH, "r");
    if (!f) return;
    char line[KEY_LEN + 16];
    bool ok = fgets(line, sizeof(line), f) && !strncmp(line, HEADER, strlen(HEADER));
    entry_t *e = NULL;
    while (ok && fgets(line, sizeof(line), f)) {
        char *l = trim(line);
        if (!*l || *l == '#') continue;
        if (*l == '[') {
            char *end = strrchr(l, ']');
            if (!end || s_n >= SFX_MAX) { e = NULL; continue; }
            *end = 0;
            e = &s_e[s_n++];
            memset(e, 0, sizeof(*e));
            snprintf(e->key, KEY_LEN, "%s", trim(l + 1));
            continue;
        }
        char *eq = strchr(l, '=');
        if (!e || !eq) continue;
        *eq = 0;
        const char *k = trim(l);
        const long x = strtol(trim(eq + 1), NULL, 10);
        const uint8_t xv = (uint8_t)(x < 0 ? 0 : x > 127 ? 127 : x);
        for (int id = 0; id < SET_COUNT; id++)
            if (s_key[id] && !strcmp(k, s_key[id])) { e->v[id] = xv; e->given[id] = true; }
        for (int i = 0; i < FP_COUNT; i++)                  /* (a filter given: all of it, defaults for any left out) */
            if (!strcmp(k, s_fkey[i])) {
                if (!e->has_filt) { memcpy(e->filt, FILT_DEFAULTS, FP_COUNT); e->has_filt = true; }
                e->filt[i] = xv;
            }
    }
    fclose(f);
}

static int find(const char *key)
{
    for (int i = 0; i < s_n; i++) if (!strcmp(s_e[i].key, key)) return i;
    return -1;
}

bool sfx_find(const char *bank, int slot, const char *name, uint8_t v[SET_COUNT], bool given[SET_COUNT],
              uint8_t filt[FP_COUNT], bool *has_filt)
{
    char k[KEY_LEN];
    make_key(k, bank, slot, name);
    const int i = find(k);
    if (i < 0) return false;
    if (v) memcpy(v, s_e[i].v, SET_COUNT);
    if (given) memcpy(given, s_e[i].given, sizeof(s_e[i].given));
    if (filt) memcpy(filt, s_e[i].filt, FP_COUNT);
    if (has_filt) *has_filt = s_e[i].has_filt;
    return true;
}

static bool write_all(char *msg, int cap)
{
    if (!bank_card(msg, cap)) return false;
    const char *full = SD_ROOT "/" SFX_PATH, *tmp = SD_ROOT "/" SFX_PATH ".new";
    FILE *f = fopen(tmp, "w");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    bool ok = fprintf(f, "%s\n# A section a sound: its bank, its place and its name. Made by Sienna 16.\n", HEADER) > 0;
    for (int i = 0; i < s_n && ok; i++) {
        ok = fprintf(f, "\n[%s]\n", s_e[i].key) > 0;
        for (int id = 0; id < SET_COUNT && ok; id++)
            if (s_key[id] && s_e[i].given[id]) ok = fprintf(f, "%s = %d\n", s_key[id], s_e[i].v[id]) > 0;
        for (int k = 0; k < FP_COUNT && ok && s_e[i].has_filt; k++) ok = fprintf(f, "%s = %d\n", s_fkey[k], s_e[i].filt[k]) > 0;
    }
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    remove(full);                                       /* (FAT can't rename over a file) */
    if (rename(tmp, full) != 0) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    return true;
}

bool sfx_keep(const char *bank, int slot, const char *name, const uint8_t v[SET_COUNT], const uint8_t filt[FP_COUNT],
              char *msg, int cap)
{
    if (!s_e) sfx_load();
    if (!s_e) { snprintf(msg, (size_t)cap, "No room"); return false; }
    char k[KEY_LEN];
    make_key(k, bank, slot, name);
    int i = find(k);
    if (i < 0) {
        if (s_n >= SFX_MAX) { snprintf(msg, (size_t)cap, "Kept for %d sounds already: forget one first", SFX_MAX); return false; }
        i = s_n++;
        memset(&s_e[i], 0, sizeof(s_e[i]));
        snprintf(s_e[i].key, KEY_LEN, "%s", k);
    }
    for (int id = 0; id < SET_COUNT; id++)
        if (s_key[id]) { s_e[i].v[id] = v[id]; s_e[i].given[id] = true; }
    if (filt) { memcpy(s_e[i].filt, filt, FP_COUNT); s_e[i].has_filt = true; }
    if (!write_all(msg, cap)) return false;
    snprintf(msg, (size_t)cap, "Kept with %s", name);
    return true;
}

bool sfx_forget(const char *bank, int slot, const char *name, char *msg, int cap)
{
    char k[KEY_LEN];
    make_key(k, bank, slot, name);
    const int i = s_e ? find(k) : -1;
    if (i < 0) { snprintf(msg, (size_t)cap, "Nothing kept with %s", name); return false; }
    memmove(&s_e[i], &s_e[i + 1], sizeof(entry_t) * (size_t)(s_n - i - 1));
    s_n--;
    if (!write_all(msg, cap)) return false;
    snprintf(msg, (size_t)cap, "%s's effects forgotten", name);
    return true;
}
