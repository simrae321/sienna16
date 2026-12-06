/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Step pattern sets: see patset.h. */
#include "patset.h"
#include "bank.h"
#include "sd.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_attr.h"
#define BIG_ALLOC(n) heap_caps_calloc(1, (n), MALLOC_CAP_SPIRAM)   /* 32 sets: in PSRAM */
#define PS_BSS EXT_RAM_BSS_ATTR                         /* (a set is 1.6 KB: not internal RAM) */
#else
#define PS_BSS
#define BIG_ALLOC(n) calloc(1, (n))
#endif

#define HEADER "# Sienna 16 step pattern sets"
static patset_t *s_s;
static PS_BSS patset_t s_empty;

const patset_t *patset_get(int slot) { return s_s && slot >= 0 && slot < PATSET_SLOTS ? &s_s[slot] : &s_empty; }

static const char *const NAMES[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
void patset_note_name(int n, char *b, int cap) { snprintf(b, (size_t)cap, "%s%d", NAMES[((n % 12) + 12) % 12], n / 12 - 1); }
int patset_note_parse(const char *s, const char **end)
{
    static const int base[7] = { 9, 11, 0, 2, 4, 5, 7 };   /* A B C D E F G */
    const char c = (char)toupper((unsigned char)s[0]);
    if (c < 'A' || c > 'G') return -1;
    int n = base[c - 'A'], i = 1;
    if (s[i] == '#') { n++; i++; } else if (s[i] == 'b') { n--; i++; }
    char *e;
    const long oct = strtol(s + i, &e, 10);
    if (e == s + i) return -1;
    n += 12 * ((int)oct + 1);
    if (end) *end = e;
    return n < 0 || n > 127 ? -1 : n;
}

static void empty_pattern(pattern_t *p)
{
    memset(p, 0, sizeof(*p));
    p->len = 16;
    p->gate = 50;
    p->swing = 50;
    for (int i = 0; i < STEPS_MAX; i++) p->s[i].note = 48;
}

static char *trim(char *t)
{
    while (*t && isspace((unsigned char)*t)) t++;
    char *e = t + strlen(t);
    while (e > t && isspace((unsigned char)e[-1])) *--e = 0;
    return t;
}

bool patset_load(void)
{
    if (!s_s) s_s = BIG_ALLOC(sizeof(patset_t) * PATSET_SLOTS);
    if (!s_s) return false;
    memset(s_s, 0, sizeof(patset_t) * PATSET_SLOTS);
    char msg[48];
    if (!bank_card(msg, sizeof(msg))) return false;
    FILE *f = fopen(SD_ROOT "/" PATSET_PATH, "r");
    if (!f) return false;
    char line[400];                                 /* (32 steps: up to about 200 characters) */
    bool ok = fgets(line, sizeof(line), f) && !strncmp(line, HEADER, strlen(HEADER));
    patset_t *ps = NULL;
    while (ok && fgets(line, sizeof(line), f)) {
        char *l = trim(line);
        if (!*l || *l == '#') continue;
        int n;
        if (*l == '[') {
            ps = sscanf(l, "[set %d]", &n) == 1 && n >= 1 && n <= PATSET_SLOTS ? &s_s[n - 1] : NULL;
            if (ps) { ps->used = true; for (int k = 0; k < STEPS_PATTERNS; k++) empty_pattern(&ps->p[k]); }
            continue;
        }
        char *eq = strchr(l, '=');
        if (!ps || !eq) continue;
        *eq = 0;
        char *k = trim(l), *v = trim(eq + 1);
        if (!strcmp(k, "name")) { snprintf(ps->name, sizeof(ps->name), "%s", v); continue; }
        int pi;
        char what[16] = "";
        if (sscanf(k, "p%d_%15s", &pi, what) < 1 || pi < 1 || pi > STEPS_PATTERNS) continue;
        pattern_t *p = &ps->p[pi - 1];
        char *s = v;
        if (!what[0]) {                                 /* length, note length, swing */
            const long a = strtol(s, &s, 10), b = strtol(s, &s, 10), c = strtol(s, &s, 10);
            p->len = (uint8_t)(a < 1 ? 1 : a > STEPS_MAX ? STEPS_MAX : a);
            p->gate = (uint8_t)(b < 10 ? 10 : b > 100 ? 100 : b);
            p->swing = (uint8_t)(c < 50 ? 50 : c > 75 ? 75 : c);
        } else if (!strcmp(what, "notes")) {
            for (int i = 0; i < STEPS_MAX && *s; i++) {
                while (*s == ' ') s++;
                if (*s == '-') { p->s[i].flags = 0; s++; }
                else {
                    const char *e;
                    const int note = patset_note_parse(s, &e);
                    if (note < 0) break;
                    p->s[i].note = (uint8_t)note;
                    p->s[i].flags = ST_ON;
                    while (*e && *e != ' ') { if (*e == 'a') p->s[i].flags |= ST_ACCENT; if (*e == 't') p->s[i].flags |= ST_TIE; e++; }
                    s = (char *)e;
                }
                while (*s && *s != ' ') s++;
            }
        } else if (!strcmp(what, "drums") || !strcmp(what, "accents")) {
            uint16_t *d = what[0] == 'd' ? p->drums : p->drum_acc;
            for (int i = 0; i < STEPS_MAX && *s; i++) d[i] = (uint16_t)strtoul(s, &s, 16);
        }
    }
    fclose(f);
    for (int i = 0; i < PATSET_SLOTS; i++)          /* (accents only where there are hits) */
        for (int k = 0; k < STEPS_PATTERNS; k++)
            for (int j = 0; j < STEPS_MAX; j++) s_s[i].p[k].drum_acc[j] &= s_s[i].p[k].drums[j];
    return ok;
}

static bool write_all(char *msg, int cap)
{
    if (!bank_card(msg, cap)) return false;
    const char *full = SD_ROOT "/" PATSET_PATH, *tmp = SD_ROOT "/" PATSET_PATH ".new";
    FILE *f = fopen(tmp, "w");
    if (!f) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    bool ok = fprintf(f, "%s\n# A section a set of the step sequencer's 8 patterns. Made by Sienna 16.\n", HEADER) > 0;
    for (int i = 0; i < PATSET_SLOTS && ok; i++) {
        const patset_t *ps = &s_s[i];
        if (!ps->used) continue;
        ok = fprintf(f, "\n[set %d]\nname = %s\n", i + 1, ps->name) > 0;
        for (int k = 0; k < STEPS_PATTERNS && ok; k++) {
            const pattern_t *p = &ps->p[k];
            ok = fprintf(f, "p%d = %d %d %d\np%d_notes =", k + 1, p->len, p->gate, p->swing, k + 1) > 0;
            int steps = 16;                             /* (the second bar only if it's used or has something in it) */
            for (int j = 16; j < STEPS_MAX; j++) if (p->len > 16 || (p->s[j].flags & ST_ON) || p->drums[j]) steps = STEPS_MAX;
            for (int j = 0; j < steps && ok; j++) {
                const step_t *st = &p->s[j];
                if (!(st->flags & ST_ON)) { ok = fprintf(f, " -") > 0; continue; }
                char nb[8];
                patset_note_name(st->note, nb, sizeof(nb));
                ok = fprintf(f, " %s%s%s", nb, st->flags & ST_ACCENT ? "a" : "", st->flags & ST_TIE ? "t" : "") > 0;
            }
            bool drums = false;
            for (int j = 0; j < steps; j++) if (p->drums[j]) drums = true;
            if (ok && drums) {
                ok = fprintf(f, "\np%d_drums =", k + 1) > 0;
                for (int j = 0; j < steps && ok; j++) ok = fprintf(f, " %04x", p->drums[j]) > 0;
                if (ok) ok = fprintf(f, "\np%d_accents =", k + 1) > 0;
                for (int j = 0; j < steps && ok; j++) ok = fprintf(f, " %04x", p->drum_acc[j]) > 0;
            }
            if (ok) ok = fprintf(f, "\n") > 0;
        }
    }
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    remove(full);                                       /* (FAT can't rename over a file) */
    if (rename(tmp, full) != 0) { snprintf(msg, (size_t)cap, "Couldn't write to the card"); return false; }
    return true;
}

void patset_apply(int slot)
{
    const patset_t *ps = patset_get(slot);
    if (!ps->used) return;
    for (int k = 0; k < STEPS_PATTERNS; k++) { *steps_pattern(k) = ps->p[k]; steps_edited(k); }
}

bool patset_store(int slot, const char *name, char *msg, int cap)
{
    if (!s_s) patset_load();
    if (!s_s || slot < 0 || slot >= PATSET_SLOTS) { snprintf(msg, (size_t)cap, "No such slot"); return false; }
    static PS_BSS patset_t keep;                               /* (static: not on the screen task's stack) */
    keep = s_s[slot];
    patset_t *ps = &s_s[slot];
    ps->used = true;
    if (name && name[0]) snprintf(ps->name, sizeof(ps->name), "%s", name);
    else if (!keep.used) snprintf(ps->name, sizeof(ps->name), "Set %d", slot + 1);
    for (int k = 0; k < STEPS_PATTERNS; k++) ps->p[k] = *steps_pattern(k);
    if (!write_all(msg, cap)) { s_s[slot] = keep; return false; }
    snprintf(msg, (size_t)cap, "Saved %s in slot %d", ps->name, slot + 1);
    return true;
}

bool patset_rename(int slot, const char *name, char *msg, int cap)
{
    if (!s_s || slot < 0 || slot >= PATSET_SLOTS || !s_s[slot].used) { snprintf(msg, (size_t)cap, "Nothing in that slot"); return false; }
    char keep[sizeof(s_s[slot].name)];
    memcpy(keep, s_s[slot].name, sizeof(keep));
    snprintf(s_s[slot].name, sizeof(s_s[slot].name), "%s", name);
    if (!write_all(msg, cap)) { memcpy(s_s[slot].name, keep, sizeof(keep)); return false; }
    snprintf(msg, (size_t)cap, "Renamed %s", s_s[slot].name);
    return true;
}

bool patset_clear(int slot, char *msg, int cap)
{
    if (!s_s || slot < 0 || slot >= PATSET_SLOTS || !s_s[slot].used) { snprintf(msg, (size_t)cap, "Nothing in that slot"); return false; }
    static patset_t keep;
    keep = s_s[slot];
    memset(&s_s[slot], 0, sizeof(s_s[slot]));
    if (!write_all(msg, cap)) { s_s[slot] = keep; return false; }
    snprintf(msg, (size_t)cap, "Slot %d cleared", slot + 1);
    return true;
}
