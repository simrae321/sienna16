/* SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 * PC test of reading DX7 .syx files (syx.c) and finding banks on a card (bank.c), the card being
 * a folder here:
 *   cc -O2 -I../main -DSD_ROOT='"/tmp/sienna_sd"' syx_test.c ../main/syx.c ../main/bank.c \
 *      ../main/patches.c ../main/fm.c -lm -o syx_test && ./syx_test */
#include "syx.h"
#include "bank.h"
#include "analog.h"
#include "pluck.h"
#include "patches.h"
#include "sd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* the card, for bank.c */
static bool s_card = true;
bool sd_mount(char *msg, int cap) { if (!s_card) snprintf(msg, (size_t)cap, "No card in the slot"); return s_card; }
void sd_unmount(void) {}

static uint8_t V[SYX_BANK_VOICES][FM_VOICE_SIZE], W[SYX_BANK_VOICES][FM_VOICE_SIZE];
static uint8_t file[SYX_BANK_FILE + 64];

static void random_voice(uint8_t *v)
{
    for (int i = 0; i < FM_VOICE_SIZE; i++) v[i] = (uint8_t)(rand() & 0x7F);
    syx_sanitise(v);
}

static void write_file(const char *path, const uint8_t *d, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(d, 1, n, f); fclose(f); }
}

int main(void)
{
    srand(3);
    /* ---- packing and unpacking keep every value: the built-in sounds, then random voices */
    for (int i = 0; i < SYX_BANK_VOICES; i++) {
        if (i < patches_count()) patches_get(i, V[i]);
        else random_voice(V[i]);
    }
    for (int i = 0; i < SYX_BANK_VOICES; i++) {
        uint8_t packed[SYX_PACKED_SIZE], back[FM_VOICE_SIZE];
        syx_pack(V[i], packed);
        syx_unpack(packed, back);
        if (memcmp(back, V[i], FM_VOICE_SIZE)) { printf("FAIL: voice %d changed on the way through\n", i); fails++; }
        for (int k = 0; k < SYX_PACKED_SIZE; k++) CHECK(packed[k] < 0x80);    /* SysEx data bytes */
    }

    /* ---- a whole bank file: header, checksum, F7; read back the same */
    syx_make_bank((const uint8_t (*)[FM_VOICE_SIZE])V, file);
    CHECK(file[0] == 0xF0 && file[SYX_BANK_FILE - 1] == 0xF7);
    syx_result_t r = syx_parse(file, SYX_BANK_FILE, W, SYX_BANK_VOICES);
    CHECK(r.kind == SYX_BANK && r.voices == 32 && r.checksum_ok && r.wrapped);
    CHECK(!memcmp(V, W, sizeof(V)));
    char nm[16];
    fm_patch_name(W[0], nm, sizeof nm);
    CHECK(!strcmp(nm, "TINE PIANO"));

    /* a wrong checksum: still read, but reported */
    file[6 + 200] ^= 1;
    r = syx_parse(file, SYX_BANK_FILE, W, SYX_BANK_VOICES);
    CHECK(r.kind == SYX_BANK && !r.checksum_ok && r.voices == 32);
    file[6 + 200] ^= 1;

    /* something before the header; and the bank on its own, unwrapped */
    static uint8_t odd[SYX_BANK_FILE + 64];
    memset(odd, 0x55, 64);
    memcpy(odd + 64, file, SYX_BANK_FILE);
    r = syx_parse(odd, sizeof(odd), W, SYX_BANK_VOICES);
    CHECK(r.kind == SYX_BANK && r.checksum_ok && !memcmp(V, W, sizeof(V)));
    r = syx_parse(file + 6, SYX_BANK_DATA, W, SYX_BANK_VOICES);
    CHECK(r.kind == SYX_BANK && !r.wrapped && !memcmp(V, W, sizeof(V)));
    /* the MIDI channel in the header doesn't matter */
    file[2] = 0x05;
    CHECK(syx_parse(file, SYX_BANK_FILE, W, SYX_BANK_VOICES).kind == SYX_BANK);
    file[2] = 0x00;

    /* cut short, empty, or something else altogether: not a bank */
    CHECK(syx_parse(file, 2000, W, SYX_BANK_VOICES).kind == SYX_BAD);
    CHECK(syx_parse(file, 0, W, SYX_BANK_VOICES).kind == SYX_BAD);
    static uint8_t junk[5000];
    for (size_t i = 0; i < sizeof(junk); i++) junk[i] = (uint8_t)rand();
    junk[0] = 0x00;
    CHECK(syx_parse(junk, sizeof(junk), W, SYX_BANK_VOICES).kind == SYX_BAD);

    /* a single voice (unpacked, with its own header) */
    uint8_t one[6 + FM_DX7_SIZE + 2] = { 0xF0, 0x43, 0x00, 0x00, 0x01, 0x1B };   /* (the DX7's 155 bytes) */
    memcpy(one + 6, V[2], FM_DX7_SIZE);
    unsigned s = 0;
    for (int i = 0; i < FM_DX7_SIZE; i++) s += one[6 + i];
    one[6 + FM_DX7_SIZE] = (uint8_t)((128 - (s & 0x7F)) & 0x7F);
    one[7 + FM_DX7_SIZE] = 0xF7;
    r = syx_parse(one, sizeof(one), W, SYX_BANK_VOICES);
    CHECK(r.kind == SYX_VOICE && r.voices == 1 && r.checksum_ok && !memcmp(W[0], V[2], FM_DX7_SIZE));

    /* ---- every bit set: values kept in range, and the engine plays them safely */
    static uint8_t ff[SYX_BANK_FILE];
    memcpy(ff, file, 6);
    memset(ff + 6, 0x7F, SYX_BANK_DATA);
    r = syx_parse(ff, sizeof(ff), W, SYX_BANK_VOICES);
    CHECK(r.kind == SYX_BANK);
    CHECK(W[0][FM_ALG] == 31 && W[0][FM_FB] == 7 && W[0][fm_op_offset(1, FM_OP_DET)] == 14 && W[0][FM_TRNSP] == 48 && W[0][FM_LFW] == 5);
    fm_init(48000);
    fm_voice_t fv;
    memset(&fv, 0, sizeof(fv));
    fm_voice_on(&fv, W[0], 60, 100);
    static float out[FM_BLOCK];
    float pk = 0;
    for (int b = 0; b < 3000; b++) {
        memset(out, 0, sizeof(out));
        fm_voice_render(&fv, out);
        for (int i = 0; i < FM_BLOCK; i++) { CHECK(isfinite(out[i])); if (fabsf(out[i]) > pk) pk = fabsf(out[i]); }
    }
    CHECK(pk < 1);

    /* ---- the card: banks at the top, in /sienna and one folder down, sorted; others left out */
    if (system("rm -rf " SD_ROOT " && mkdir -p " SD_ROOT "/sienna/strings/old " SD_ROOT "/other")) printf("FAIL: making the folders\n");
    write_file(SD_ROOT "/ROM1A.syx", file, SYX_BANK_FILE);
    write_file(SD_ROOT "/._ROM1A.syx", junk, 4096);              /* macOS's shadow copy */
    write_file(SD_ROOT "/notes.txt", junk, 100);
    write_file(SD_ROOT "/sienna/brass.SYX", file, SYX_BANK_FILE);
    write_file(SD_ROOT "/sienna/strings/Analog.syx", file + 6, SYX_BANK_DATA);
    write_file(SD_ROOT "/sienna/strings/broken.syx", junk, 3000);
    write_file(SD_ROOT "/sienna/strings/old/deep.syx", file, SYX_BANK_FILE);   /* two levels down: no */
    write_file(SD_ROOT "/other/elsewhere.syx", file, SYX_BANK_FILE);           /* not in /sienna: no */
    char msg[64];
    int n = bank_scan(msg, sizeof(msg));
    printf("scan: %s\n", msg);
    for (int i = 0; i < bank_count(); i++) printf("  %d  %-20s %s\n", i, bank_name(i), bank_path(i));
    const int B = BANK_BUILT_IN;                                 /* (three built in: FM, analogue and strings) */
    CHECK(n == 4 && bank_count() == B + 4);
    CHECK(!strcmp(bank_name(0), "Built-in") && !strcmp(bank_name(1), "Analogue") && !strcmp(bank_name(BANK_STRINGS), "Strings"));
    CHECK(!strcmp(bank_name(B), "brass") && !strcmp(bank_name(B + 1), "ROM1A"));
    CHECK(!strcmp(bank_name(B + 2), "strings/Analog") && !strcmp(bank_name(B + 3), "strings/broken"));
    CHECK(bank_find("sienna/brass.SYX") == B && bank_find("ROM1A.syx") == B + 1 && bank_find("gone.syx") == -1 && bank_find("") == 0);
    CHECK(bank_find(bank_path(BANK_ANALOGUE)) == BANK_ANALOGUE && bank_path(BANK_ANALOGUE)[0]);
    CHECK(bank_find(bank_path(BANK_STRINGS)) == BANK_STRINGS && bank_path(BANK_STRINGS)[0]);

    static bank_t b;
    CHECK(bank_load(0, &b) && b.voices == patches_count());
    CHECK(bank_load(BANK_STRINGS, &b) && b.voices == pk_factory_count());   /* the strings: all strings */
    {
        bool all = true;
        for (int i = 0; i < b.voices; i++) all = all && pk_patch_is(b.voice[i]) && !an_patch_is(b.voice[i]);
        char nm[20], msg[80];
        fm_patch_name(b.voice[0], nm, sizeof(nm));
        printf("strings bank: %d sounds, the first \"%s\"\n", b.voices, nm);
        CHECK(all && !strcmp(nm, "Nylon Guitar"));
        CHECK(!bank_save_voice("sienna/User.syx", 0, b.voice[0], msg, sizeof(msg)) && strstr(msg, "strings"));
    }
    CHECK(bank_load(BANK_ANALOGUE, &b) && b.voices == 32);       /* Amber 16's sounds: analogue, named */
    {
        int an = 0;
        char nm[AN_NAME_LEN + 1];
        for (int k = 0; k < b.voices; k++) an += an_patch_is(b.voice[k]);
        fm_patch_name(b.voice[0], nm, sizeof nm);
        printf("analogue bank: %d of %d analogue, the first \"%s\"\n", an, b.voices, nm);
        CHECK(an == 32 && !strcmp(nm, "Warm Saw"));
        fm_patch_name(b.voice[10], nm, sizeof nm);
        CHECK(!strcmp(nm, "Breathy Flute"));
        char m[80];
        CHECK(!bank_save_voice(BANK_USER_PATH, 0, b.voice[0], m, sizeof m));   /* not into a DX7 bank */
        for (int k = 0; k < 32; k++) CHECK(!an_patch_is(V[k]));           /* and no DX7 voice looks like one */
    }
    CHECK(bank_load(B, &b) && b.voices == 32 && !memcmp(b.voice, V, sizeof(V)) && !b.problem[0]);
    CHECK(bank_load(B + 2, &b) && b.voices == 32 && !memcmp(b.voice, V, sizeof(V)));
    CHECK(!bank_load(B + 3, &b) && b.voices == 0);
    printf("broken bank: %s\n", b.problem);
    remove(SD_ROOT "/ROM1A.syx");                                /* gone since the scan */
    CHECK(!bank_load(B + 1, &b));
    printf("missing bank: %s\n", b.problem);
    /* ---- folders of single voices: one bank per folder, 32 at a time, voices sorted by file */
    if (system("rm -rf " SD_ROOT " && mkdir -p " SD_ROOT "/sienna/Organ " SD_ROOT "/sienna/Piano")) printf("FAIL: folders\n");
    {
        char p[256];
        static const char *org[3] = { "E.ORGAN 2A", "E.ORGAN 1A", "e.organ 1B" };    /* sorted: 1A, 1B, 2A */
        for (int k = 0; k < 3; k++) {
            memcpy(one + 6, V[k], FM_DX7_SIZE);
            snprintf(p, sizeof p, SD_ROOT "/sienna/Organ/%s.syx", org[k]);
            write_file(p, one, sizeof(one));
        }
        write_file(SD_ROOT "/sienna/Organ/Full bank.syx", file, SYX_BANK_FILE);   /* a bank there too */
        write_file(SD_ROOT "/sienna/Organ/bad.syx", junk, 100);                    /* small, but not a voice */
        for (int k = 0; k < 40; k++) {                                              /* more than 32 */
            memcpy(one + 6, V[k % 32], FM_DX7_SIZE);
            snprintf(p, sizeof p, SD_ROOT "/sienna/Piano/P%02d.syx", k);
            write_file(p, one, sizeof(one));
        }
        write_file(SD_ROOT "/sienna/PERC.syx", one, sizeof(one));                    /* in /sienna itself */
        write_file(SD_ROOT "/TOP.syx", one, sizeof(one));                            /* at the top */
    }
    s_card = true;
    n = bank_scan(msg, sizeof(msg));
    printf("scan with folders: %s\n", msg);
    for (int i = 0; i < bank_count(); i++) printf("  %d  %-20s %s\n", i, bank_name(i), bank_path(i));
    CHECK(bank_count() == BANK_BUILT_IN + 6);
    int org = -1, full = -1, p1 = -1, p2 = -1, sv = -1, top = -1;
    for (int i = BANK_BUILT_IN; i < bank_count(); i++) {
        if (!strcmp(bank_name(i), "Organ")) org = i;
        if (!strcmp(bank_name(i), "Organ/Full bank")) full = i;
        if (!strcmp(bank_name(i), "Piano (1)")) p1 = i;
        if (!strcmp(bank_name(i), "Piano (2)")) p2 = i;
        if (!strcmp(bank_name(i), "Single voices")) sv = i;
        if (!strcmp(bank_name(i), "Card")) top = i;
    }
    CHECK(org > 0 && full > 0 && p1 > 0 && p2 > 0 && sv > 0 && top > 0);
    CHECK(bank_load(org, &b) && b.voices == 3);
    CHECK(!memcmp(b.voice[0], V[1], FM_DX7_SIZE) && !memcmp(b.voice[1], V[2], FM_DX7_SIZE) && !memcmp(b.voice[2], V[0], FM_DX7_SIZE));
    printf("Organ: %d voices, \"%s\"\n", b.voices, b.problem);
    CHECK(strstr(b.problem, "1 file") != NULL);                                     /* bad.syx */
    CHECK(bank_load(full, &b) && b.voices == 32);
    CHECK(bank_load(p1, &b) && b.voices == 32 && !memcmp(b.voice[0], V[0], FM_DX7_SIZE));
    CHECK(bank_load(p2, &b) && b.voices == 8 && !memcmp(b.voice[0], V[0], FM_DX7_SIZE));   /* P32 is V[0] */
    CHECK(bank_load(sv, &b) && b.voices == 1);
    CHECK(bank_load(top, &b) && b.voices == 1);
    CHECK(bank_find("sienna/Piano/*1") == p2 && bank_find("sienna/Organ/*0") == org);

    /* ---- the user bank: made when first saved to, slots kept, found by the scan */
    {
        char m[80];
        static bank_t u;
        CHECK(!bank_read_path(BANK_USER_PATH, &u));
        CHECK(bank_save_voice(BANK_USER_PATH, 4, V[2], m, sizeof m));
        printf("%s\n", m);
        CHECK(bank_read_path(BANK_USER_PATH, &u) && u.voices == 32 && u.info.checksum_ok);
        CHECK(!memcmp(u.voice[4], V[2], FM_VOICE_SIZE));
        char nm[16];
        fm_patch_name(u.voice[0], nm, sizeof nm);
        CHECK(!strcmp(nm, "INIT VOICE"));
        CHECK(bank_save_voice(BANK_USER_PATH, 31, V[3], m, sizeof m));
        CHECK(bank_read_path(BANK_USER_PATH, &u) && !memcmp(u.voice[4], V[2], FM_VOICE_SIZE) && !memcmp(u.voice[31], V[3], FM_VOICE_SIZE));
        bank_scan(m, sizeof m);
        int ui = bank_find(BANK_USER_PATH);
        CHECK(ui > 0 && !strcmp(bank_name(ui), "User"));
        /* something at that path that isn't a bank is never overwritten */
        write_file(SD_ROOT "/sienna/Other.syx", junk, 5000);
        CHECK(!bank_save_voice("sienna/Other.syx", 0, V[0], m, sizeof m));
        printf("saving over junk: %s\n", m);
        FILE *f = fopen(SD_ROOT "/sienna/Other.syx", "rb");
        static uint8_t back[5000];
        CHECK(f && fread(back, 1, 5000, f) == 5000 && !memcmp(back, junk, 5000));
        if (f) fclose(f);
        CHECK(!bank_save_voice(BANK_USER_PATH, 32, V[0], m, sizeof m));
    }

    s_card = false;
    CHECK(bank_scan(msg, sizeof(msg)) == 0 && bank_count() == BANK_BUILT_IN);
    printf("no card: %s\n", msg);
    if (system("rm -rf " SD_ROOT)) printf("(couldn't tidy up)\n");

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
