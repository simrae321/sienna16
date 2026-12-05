/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* Amber 16's backup files (analog.h, bank.c): found on the card, read as analogue sounds 32 to a bank,
 * with what Amber does for what a file leaves out. */
#include "bank.h"
#include "analog.h"
#include "pluck.h"
#include "sd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)

/* (the card: a folder on the PC) */
bool sd_mount(char *msg, int cap) { (void)msg; (void)cap; return true; }
void sd_unmount(void) {}

static const char *const KEYS[AN_COUNT] = {           /* in Amber's order, as its backup writes them */
    "cutoff", "resonance", "filter_env", "key_track", "osc_mix", "detune", "lfo_rate", "lfo_filter", "glide",
    "amp_attack", "amp_decay", "amp_sustain", "amp_release", "filter_attack", "filter_decay", "filter_sustain",
    "filter_release", "volume", "lfo_shape", "bend_range", "vel_loudness", "vel_filter", "osc2_octave", "wheel_vibrato",
    "chorus", "chorus_rate", "delay_time", "delay_repeats", "delay_level", "reverb_time", "reverb_tone", "reverb_level",
    "osc1_wave", "osc2_wave", "pulse_width", "lfo_width", "sub_osc", "noise", "filter_type", "wheel_filter", "wheel_wah",
    "touch_vibrato", "touch_filter", "touch_wah", "arp", "arp_tempo", "arp_note_value", "arp_octaves", "arp_note_length",
    "arp_latch", "arp_sync", "voices", "unison", "unison_detune", "patch_level", "lfo2_rate", "lfo2_shape", "lfo2_start",
    "lfo2_fade_in", "mod1_from", "mod1_to", "mod1_amount", "mod2_from", "mod2_to", "mod2_amount", "mod3_from", "mod3_to",
    "mod3_amount", "mod4_from", "mod4_to", "mod4_amount", "mod5_from", "mod5_to", "mod5_amount", "mod6_from", "mod6_to",
    "mod6_amount", "osc2_sync", "ring_mod", "drive", "drive_type" };

int main(void)
{
    if (system("rm -rf " SD_ROOT " && mkdir -p " SD_ROOT "/synth " SD_ROOT "/sienna/Amber")) printf("(couldn't make the card)\n");
    /* Amber's own backup: 40 patches (so two banks), each as Amber writes it, with performances and
     * patterns in among them; slot 3 gives only a name and two settings, slot 40 is from an older
     * Amber (a volume, no patch level) */
    FILE *f = fopen(SD_ROOT "/synth/patches.txt", "w");
    fprintf(f, "# Amber 16 patches, format 1\n# One [slot N] section per patch.\n");
    for (int s = 1; s <= 40; s++) {
        fprintf(f, "\n[slot %d]\n", s);
        if (s == 3) { fprintf(f, "name = Few Lines\ncutoff = 11\nvoices = 64\n"); continue; }
        if (s == 40) { fprintf(f, "name = Old One\nvolume = 90\n"); continue; }
        fprintf(f, "name = Mine %d\n", s);
        for (int k = 0; k < AN_COUNT; k++) fprintf(f, "%s = %d\n", KEYS[k], (s * 7 + k * 3) % 128);
        if (s == 20) fprintf(f, "\n[performance 1]\nname = Split\nmode = split\npatch_a = 1\n\n[pattern 1]\nbpm = 120\nsteps = A1 - C2a\n");
    }
    fprintf(f, "future_setting = 5\n");                 /* (in the last patch: a later Amber's, passed over) */
    fclose(f);
    /* one in /sienna too, and a text file that isn't one */
    f = fopen(SD_ROOT "/sienna/Amber/Leads.txt", "w");
    fprintf(f, "# Amber 16 patches, format 1\n\n[slot 6]\nname = Lead Copy\n");
    fclose(f);
    f = fopen(SD_ROOT "/sienna/notes.txt", "w");
    fprintf(f, "Just some notes\n[slot 1]\nname = no\n");
    fclose(f);

    char msg[64];
    bank_scan(msg, sizeof msg);
    for (int i = 0; i < bank_count(); i++) printf("  %d  %-20s %s\n", i, bank_name(i), bank_path(i));
    int a1 = -1, a2 = -1, leads = -1, notes = -1;
    for (int i = BANK_BUILT_IN; i < bank_count(); i++) {
        if (!strcmp(bank_name(i), "Amber 16 (1)")) a1 = i;
        if (!strcmp(bank_name(i), "Amber 16 (2)")) a2 = i;
        if (!strcmp(bank_name(i), "Amber/Leads")) leads = i;
        if (strstr(bank_name(i), "notes")) notes = i;
    }
    CHECK(a1 > 1 && a2 > 1 && leads > 1 && notes < 0);
    CHECK(bank_find(bank_path(a2)) == a2);

    static bank_t b;
    char nm[AN_NAME_LEN + 1];
    CHECK(bank_load(a1, &b) && b.voices == 32);
    int an = 0;
    for (int k = 0; k < b.voices; k++) an += an_patch_is(b.voice[k]);
    CHECK(an == 32);
    an_patch_name(b.voice[0], nm, sizeof nm);
    CHECK(!strcmp(nm, "Mine 1"));
    {
        int same = 1;                                   /* every setting as written */
        for (int k = 0; k < AN_COUNT; k++) same &= b.voice[1][k] == (2 * 7 + k * 3) % 128;
        CHECK(same);
    }
    /* slot 3: what it leaves out is slot 3's factory sound's (Soft Pad) */
    {
        static uint8_t pad[161];
        an_factory_get(2, pad, sizeof pad);
        an_patch_name(pad, nm, sizeof nm);
        CHECK(!strcmp(nm, "Soft Pad"));
        int same = 1;
        for (int k = 0; k < AN_COUNT; k++) if (k != AN_CUTOFF && k != AN_VOICE_MODE) same &= b.voice[2][k] == pad[k];
        an_patch_name(b.voice[2], nm, sizeof nm);
        printf("slot 3: \"%s\", cutoff %d, voices %d, the rest Soft Pad's: %s\n", nm, b.voice[2][AN_CUTOFF], b.voice[2][AN_VOICE_MODE], same ? "yes" : "no");
        CHECK(same && b.voice[2][AN_CUTOFF] == 11 && b.voice[2][AN_VOICE_MODE] == 64 && !strcmp(nm, "Few Lines"));
    }
    CHECK(bank_load(a2, &b) && b.voices == 8);
    an_patch_name(b.voice[0], nm, sizeof nm);
    CHECK(!strcmp(nm, "Mine 33"));
    an_patch_name(b.voice[7], nm, sizeof nm);
    printf("slot 40: \"%s\", level %d (from its volume)\n", nm, b.voice[7][AN_LEVEL]);
    CHECK(!strcmp(nm, "Old One") && b.voice[7][AN_LEVEL] == 90);

    CHECK(bank_load(leads, &b) && b.voices == 1);
    an_patch_name(b.voice[0], nm, sizeof nm);
    CHECK(!strcmp(nm, "Lead Copy") && b.voice[0][AN_GLIDE] == 45);   /* slot 6: Lead's glide */

    /* ---- the user's analogue sounds (the analogue editor's Save): made with 32 slots when first saved
     * to, slots kept, readable by Amber 16 (the same format), found by the scan */
    {
        char m[80];
        static bank_t u;
        static uint8_t mine[161];
        an_factory_get(5, mine, sizeof mine);           /* Lead, renamed and changed */
        uint8_t raw[AN_COUNT];
        memcpy(raw, mine, AN_COUNT);
        raw[AN_CUTOFF] = 3;
        an_patch_make(mine, sizeof mine, raw, "Sienna Lead");
        CHECK(!bank_read_analogue(BANK_ANALOGUE_USER_PATH, &u));
        CHECK(bank_save_analogue(BANK_ANALOGUE_USER_PATH, 4, mine, m, sizeof m));
        printf("%s\n", m);
        CHECK(bank_read_analogue(BANK_ANALOGUE_USER_PATH, &u) && u.voices == 32);
        CHECK(!memcmp(u.voice[4], mine, 161));          /* every byte back as it went */
        an_patch_name(u.voice[0], nm, sizeof nm);
        CHECK(!strcmp(nm, "Init"));
        an_factory_get(0, mine, sizeof mine);
        CHECK(bank_save_analogue(BANK_ANALOGUE_USER_PATH, 31, mine, m, sizeof m));
        CHECK(bank_read_analogue(BANK_ANALOGUE_USER_PATH, &u) && u.voices == 32 && !memcmp(u.voice[31], mine, 161));
        an_patch_name(u.voice[4], nm, sizeof nm);
        CHECK(!strcmp(nm, "Sienna Lead") && u.voice[4][AN_CUTOFF] == 3);
        bank_scan(m, sizeof m);
        const int ui = bank_find(BANK_ANALOGUE_USER_PATH "#0");
        CHECK(ui >= BANK_BUILT_IN && !strcmp(bank_name(ui), "User analogue"));
        CHECK(!bank_save_analogue(BANK_ANALOGUE_USER_PATH, 32, mine, m, sizeof m));
        static uint8_t fm[161];                           /* an FM sound can't go in */
        memset(fm, 0, sizeof fm);
        CHECK(!bank_save_analogue(BANK_ANALOGUE_USER_PATH, 0, fm, m, sizeof m));
        f = fopen(SD_ROOT "/sienna/Other.txt", "w");      /* something else at that path is never written over */
        fprintf(f, "my shopping list\n");
        fclose(f);
        CHECK(!bank_save_analogue("sienna/Other.txt", 0, mine, m, sizeof m));
        printf("saving over a text file: %s\n", m);
    }

    /* ---- the user's strings sounds (the strings editor's Save): the same, in a file of their own kind */
    {
        char m[80];
        static bank_t u;
        static uint8_t mine[161], an[161];
        pk_factory_get(3, mine, sizeof mine);           /* Harp, changed and renamed */
        uint8_t raw[PK_COUNT];
        memcpy(raw, mine, PK_COUNT);
        raw[PK_DECAY] = 9;
        pk_patch_make(mine, sizeof mine, raw, "Short Harp");
        CHECK(!bank_read_strings(BANK_STRINGS_USER_PATH, &u));
        CHECK(bank_save_strings(BANK_STRINGS_USER_PATH, 7, mine, m, sizeof m));
        printf("%s\n", m);
        CHECK(bank_read_strings(BANK_STRINGS_USER_PATH, &u) && u.voices == 32 && !memcmp(u.voice[7], mine, 161));
        an_factory_get(0, an, sizeof an);
        CHECK(!bank_save_strings(BANK_STRINGS_USER_PATH, 0, an, m, sizeof m));   /* an analogue sound can't go in ... */
        CHECK(!bank_save_analogue(BANK_STRINGS_USER_PATH, 0, an, m, sizeof m));  /* ... nor an analogue backup over it */
        CHECK(!bank_save_strings(BANK_ANALOGUE_USER_PATH, 0, mine, m, sizeof m)); /* ... nor strings over a backup */
        CHECK(!bank_save_strings("sienna/Other.txt", 0, mine, m, sizeof m));
        bank_scan(m, sizeof m);
        const int us = bank_find(BANK_STRINGS_USER_PATH "#0");
        CHECK(us >= BANK_BUILT_IN && !strcmp(bank_name(us), "User strings"));
        CHECK(bank_load(us, &b) && b.voices == 32 && !memcmp(b.voice[7], mine, 161) && pk_patch_is(b.voice[0]));
        char nm[20];
        fm_patch_name(b.voice[7], nm, sizeof nm);
        printf("the scan: \"%s\", slot 8 \"%s\"\n", bank_name(us), nm);
        CHECK(!strcmp(nm, "Short Harp"));
    }

    remove(SD_ROOT "/synth/patches.txt");           /* gone since the scan */
    CHECK(!bank_load(a1, &b));
    printf("gone: %s\n", b.problem);
    if (system("rm -rf " SD_ROOT)) printf("(couldn't tidy up)\n");
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
