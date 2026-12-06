/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Performances: see perf.h. */
#include "perf.h"
#include "soundfx.h"
#include "bank.h"
#include "looper.h"
#include "sd.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BIG_ALLOC(n) heap_caps_calloc(1, (n), MALLOC_CAP_SPIRAM)   /* 32 of them: in PSRAM */
#else
#define BIG_ALLOC(n) calloc(1, (n))
#endif

#define HEADER "# Sienna 16 performances"
static const char *const PART_KEY[SYNTH_PARTS] = { "keys", "loop", "steps" };

static perf_t *s_p;
static perf_t s_empty;

/* the settings' names: those kept with a sound (soundfx.h), and the rest */
const char *perf_set_key(int id)
{
    const char *k = sfx_key(id);
    if (k) return k;
    switch (id) {
    case SET_CLICK_GUARD: return "click_guard";
    case SET_LVL_KEYS: return "level_keys";
    case SET_LVL_LOOP: return "level_loop";
    case SET_LVL_STEPS: return "level_steps";
    case SET_LVL_DRUMS: return "level_drums";
    case SET_ARP_MODE: return "arp_pattern";
    case SET_ARP_DIV: return "arp_note_value";
    case SET_ARP_OCT: return "arp_octaves";
    case SET_ARP_GATE: return "arp_note_length";
    case SET_ARP_LATCH: return "arp_latch";
    default: return NULL;
    }
}

static char *trim(char *t)
{
    while (*t && isspace((unsigned char)*t)) t++;
    char *e = t + strlen(t);
    while (e > t && isspace((unsigned char)e[-1])) *--e = 0;
    return t;
}

const perf_t *perf_get(int slot) { return s_p && slot >= 0 && slot < PERF_SLOTS ? &s_p[slot] : &s_empty; }

/* "keys = <bank path> <place> <name>": the path may have spaces, so the place is the last number
 * before the name ... and the name may have spaces too. Written with a tab between the three. */
static void read_part(perf_part_t *pp, char *v)
{
    memset(pp, 0, sizeof(*pp));
    char *t1 = strchr(v, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
    if (!t1 || !t2) return;
    *t1 = *t2 = 0;
    snprintf(pp->bank, sizeof(pp->bank), "%s", strcmp(v, "*built-in") ? v : "");
    pp->slot = atoi(t1 + 1) - 1;
    snprintf(pp->name, sizeof(pp->name), "%s", t2 + 1);
}

bool perf_load(void)
{
    if (!s_p) s_p = BIG_ALLOC(sizeof(perf_t) * PERF_SLOTS);
    if (!s_p) return false;
    memset(s_p, 0, sizeof(perf_t) * PERF_SLOTS);
    char msg[48];
    if (!bank_card(msg, sizeof(msg))) return false;
    FILE *f = fopen(SD_ROOT "/" PERF_PATH, "r");
    if (!f) return false;
    char line[256];
    bool ok = fgets(line, sizeof(line), f) && !strncmp(line, HEADER, strlen(HEADER));
    perf_t *p = NULL;
    while (ok && fgets(line, sizeof(line), f)) {
        char *l = line;                             /* (not trimmed yet: a part's tabs matter) */
        l[strcspn(l, "\r\n")] = 0;
        char *lt = trim(l);
        if (!*lt || *lt == '#') continue;
        int n;
        if (*lt == '[') { p = sscanf(lt, "[performance %d]", &n) == 1 && n >= 1 && n <= PERF_SLOTS ? &s_p[n - 1] : NULL; if (p) p->used = true; continue; }
        char *eq = strchr(lt, '=');
        if (!p || !eq) continue;
        *eq = 0;
        char *k = trim(lt), *v = eq + 1;
        while (*v == ' ') v++;
        if (!strcmp(k, "name")) { snprintf(p->name, sizeof(p->name), "%s", trim(v)); continue; }
        if (!strcmp(k, "tempo")) { p->tempo = (float)atof(v); continue; }
        if (!strcmp(k, "chord")) {
            v = trim(v);
            p->has_chord = true;
            p->chord_on = !strncmp(v, "on", 2);
            p->chord_n = 0;
            char *s = strchr(v, ' ');
            while (s && p->chord_n < CHORDMEM_MAX) { p->chord[p->chord_n++] = (int8_t)strtol(s, &s, 10); while (*s == ' ') s++; if (!*s) break; }
            continue;
        }
        for (int q = 0; q < SYNTH_PARTS; q++) {
            if (!strcmp(k, PART_KEY[q])) { read_part(&p->part[q], v); p->has_part[q] = p->part[q].name[0] != 0; }
            char fk[24];
            snprintf(fk, sizeof(fk), "filter_%s", PART_KEY[q]);
            if (!strcmp(k, fk)) {
                char *s = v;
                for (int i = 0; i < FP_COUNT; i++) p->filt[q][i] = (uint8_t)strtol(s, &s, 10);
                p->has_filt[q] = true;
            }
        }
        for (int id = 0; id < SET_COUNT; id++) {
            const char *sk = perf_set_key(id);
            if (sk && !strcmp(k, sk)) { const long x = strtol(v, NULL, 10); p->set[id] = (uint8_t)(x < 0 ? 0 : x > 127 ? 127 : x); p->has_set[id] = true; }
        }
    }
    fclose(f);
    return ok;
}

void perf_capture(perf_t *p)
{
    for (int id = 0; id < SET_COUNT; id++) { p->set[id] = (uint8_t)synth_get(id); p->has_set[id] = perf_set_key(id) != NULL; }
    for (int q = 0; q < SYNTH_PARTS; q++) {
        for (int i = 0; i < FP_COUNT; i++) p->filt[q][i] = (uint8_t)synth_filter_get(q, i);
        p->has_filt[q] = true;
    }
    p->chord_n = chordmem_get(p->chord, &p->chord_on);
    p->has_chord = true;
    p->tempo = looper_tempo();
}

void perf_apply(const perf_t *p)
{
    for (int id = 0; id < SET_COUNT; id++) if (p->has_set[id]) synth_set(id, p->set[id]);
    for (int q = 0; q < SYNTH_PARTS; q++)
        if (p->has_filt[q]) for (int i = 0; i < FP_COUNT; i++) synth_filter_set(q, i, p->filt[q][i]);
    if (p->has_chord) {
        if (p->chord_n >= 2) chordmem_set(p->chord, p->chord_n, p->chord_on);
        else chordmem_set(NULL, 0, false);
    }
    if (p->tempo >= 40.0f) looper_set_tempo(p->tempo);
}

static bool write_all(char *msg, int cap)
{
    if (!bank_card(msg, cap)) return false;
    const char *full = SD_ROOT "/" PERF_PATH, *tmp = SD_ROOT "/" PERF_PATH ".new";
    FILE *f = fopen(tmp, "w");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    bool ok = fprintf(f, "%s\n# A section a performance. Made by Sienna 16.\n", HEADER) > 0;
    for (int s = 0; s < PERF_SLOTS && ok; s++) {
        const perf_t *p = &s_p[s];
        if (!p->used) continue;
        ok = fprintf(f, "\n[performance %d]\nname = %s\n", s + 1, p->name) > 0;
        for (int q = 0; q < SYNTH_PARTS && ok; q++)
            if (p->has_part[q])
                ok = fprintf(f, "%s = %s\t%d\t%s\n", PART_KEY[q], p->part[q].bank[0] ? p->part[q].bank : "*built-in",
                             p->part[q].slot + 1, p->part[q].name) > 0;
        for (int id = 0; id < SET_COUNT && ok; id++)
            if (p->has_set[id] && perf_set_key(id)) ok = fprintf(f, "%s = %d\n", perf_set_key(id), p->set[id]) > 0;
        for (int q = 0; q < SYNTH_PARTS && ok; q++) {
            if (!p->has_filt[q]) continue;
            ok = fprintf(f, "filter_%s =", PART_KEY[q]) > 0;
            for (int i = 0; i < FP_COUNT && ok; i++) ok = fprintf(f, " %d", p->filt[q][i]) > 0;
            if (ok) ok = fprintf(f, "\n") > 0;
        }
        if (ok && p->has_chord) {
            ok = fprintf(f, "chord = %s", p->chord_on ? "on" : "off") > 0;
            for (int i = 0; i < p->chord_n && ok; i++) ok = fprintf(f, " %d", p->chord[i]) > 0;
            if (ok) ok = fprintf(f, "\n") > 0;
        }
        if (ok && p->tempo >= 40.0f) ok = fprintf(f, "tempo = %.1f\n", (double)p->tempo) > 0;
    }
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    remove(full);                                       /* (FAT can't rename over a file) */
    if (rename(tmp, full) != 0) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    return true;
}

bool perf_store(int slot, const perf_t *p, char *msg, int cap)
{
    if (!s_p) perf_load();
    if (!s_p || slot < 0 || slot >= PERF_SLOTS) { snprintf(msg, (size_t)cap, "No such slot"); return false; }
    const perf_t keep = s_p[slot];
    s_p[slot] = *p;
    s_p[slot].used = true;
    if (!s_p[slot].name[0]) snprintf(s_p[slot].name, sizeof(s_p[slot].name), "Performance %d", slot + 1);
    if (!write_all(msg, cap)) { s_p[slot] = keep; return false; }
    snprintf(msg, (size_t)cap, "Saved %s in slot %d", s_p[slot].name, slot + 1);
    return true;
}

bool perf_rename(int slot, const char *name, char *msg, int cap)
{
    if (!s_p || slot < 0 || slot >= PERF_SLOTS || !s_p[slot].used) { snprintf(msg, (size_t)cap, "Nothing in that slot"); return false; }
    char keep[sizeof(s_p[slot].name)];
    memcpy(keep, s_p[slot].name, sizeof(keep));
    snprintf(s_p[slot].name, sizeof(s_p[slot].name), "%s", name);
    if (!write_all(msg, cap)) { memcpy(s_p[slot].name, keep, sizeof(keep)); return false; }
    snprintf(msg, (size_t)cap, "Renamed %s", s_p[slot].name);
    return true;
}

bool perf_clear(int slot, char *msg, int cap)
{
    if (!s_p || slot < 0 || slot >= PERF_SLOTS || !s_p[slot].used) { snprintf(msg, (size_t)cap, "Nothing in that slot"); return false; }
    const perf_t keep = s_p[slot];
    memset(&s_p[slot], 0, sizeof(s_p[slot]));
    if (!write_all(msg, cap)) { s_p[slot] = keep; return false; }
    snprintf(msg, (size_t)cap, "Slot %d cleared", slot + 1);
    return true;
}
