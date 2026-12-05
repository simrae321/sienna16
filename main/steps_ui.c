/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Steps page, after Amber 16's Seq page: 16 cells for the pattern's steps (tap one to choose it),
 * the transport (shared with the loop recorder), Steps on/off, Rec, Transpose, the 8 patterns and
 * Clear; the step at the cursor edited with Rest, Accent, Tie, -1, +1, Oct- and Oct+; and dials for
 * the tempo (the loop's), the pattern's length, note length and swing, dragged up or down.
 * Drums shows the pattern's drum part instead, a drum at a time (< > or a pad chooses it): a tap on a
 * step puts the drum there or takes it off, and the edit buttons give way to the drum's own row.
 * The patterns, which one is chosen and whether the steps are on are kept in NVS ("steps"). */
#include "steps_ui.h"
#include "steps.h"
#include "looper.h"
#include "drums.h"
#include "patset_ui.h"
#include "ui_kit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "nvs.h"
#endif

#define C_PLAY 0x3E9B63
#define C_REC  0xD9534F

static lv_obj_t *s_btn, *s_btn_lbl;
static lv_obj_t *s_page, *s_state, *s_cell[STEPS_MAX], *s_cell_num[STEPS_MAX], *s_cell_note[STEPS_MAX], *s_cell_flag[STEPS_MAX];
static lv_obj_t *s_play, *s_on, *s_rec, *s_trans, *s_pat[STEPS_PATTERNS], *s_clear, *s_dial_val[4];
static lv_obj_t *s_ed[7], *s_mode_notes, *s_mode_drums, *s_dr_row, *s_dr_name, *s_dr_hint, *s_dr_clear;
static bool s_drums;                            /* the cells show a drum's part, not the notes */
static int s_drum = DRUM_KICK;                  /* the drum they show */
static unsigned s_pad_seen;
static int s_shown_drum = -3;
static uint32_t s_dr_clear_armed;
static unsigned s_shown = ~0u;
static int s_shown_pos = -2;
static loop_state_t s_shown_tr = (loop_state_t)-1;
static uint32_t s_clear_armed;

/* ------------------------------------------------------------ keeping them */
#define NVS_KEY "steps"
typedef struct { uint8_t format, sel, enabled, spare; pattern_t p[STEPS_PATTERNS]; } stored_t;
#define STORED_FORMAT 2                         /* 1: before the drums (patterns of STEPS_PATTERN_V1_SIZE) */
static bool s_dirty;
static uint32_t s_dirty_at;
static unsigned s_saved_changes;
static int s_saved_sel = -1;
static bool s_saved_on;

void steps_ui_load(void)
{
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (nvs_open("sienna", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = 0;
    uint8_t *b = NULL;
    if (nvs_get_blob(h, NVS_KEY, NULL, &n) == ESP_OK && n >= 4 && n <= sizeof(stored_t) && (b = malloc(n)) != NULL
        && nvs_get_blob(h, NVS_KEY, b, &n) == ESP_OK) {
        const stored_t *st = (const stored_t *)b;
        if (b[0] == STORED_FORMAT && n == sizeof(stored_t)) {
            for (int i = 0; i < STEPS_PATTERNS; i++) *steps_pattern(i) = st->p[i];
            steps_select(st->sel);
            steps_enable(st->enabled != 0);
        } else if (b[0] == 1 && n == 4 + STEPS_PATTERNS * STEPS_PATTERN_V1_SIZE) {   /* kept before the drums */
            for (int i = 0; i < STEPS_PATTERNS; i++) {
                pattern_t *p = steps_pattern(i);
                const bool same = steps_default_notes(i, (const pattern_t *)(b + 4 + i * STEPS_PATTERN_V1_SIZE));
                memcpy(p, b + 4 + i * STEPS_PATTERN_V1_SIZE, STEPS_PATTERN_V1_SIZE);
                if (!same) {                    /* (a starting pattern left as it was keeps its beat) */
                    memset(p->drums, 0, sizeof(p->drums));
                    memset(p->drum_acc, 0, sizeof(p->drum_acc));
                }
            }
            steps_select(b[1]);
            steps_enable(b[2] != 0);
        }
    }
    free(b);
    nvs_close(h);
#endif
    steps_clean(~0u);
    s_saved_changes = steps_changes();
    s_saved_sel = steps_selected();
    s_saved_on = steps_enabled();
}

static void save(void)
{
    s_dirty = false;
    steps_clean(~0u);
    s_saved_sel = steps_selected();
    s_saved_on = steps_enabled();
#ifdef ESP_PLATFORM
    stored_t *st = malloc(sizeof(*st));         /* (800 bytes: for the moment it takes, not kept) */
    if (!st) return;
    st->format = STORED_FORMAT;
    st->sel = (uint8_t)steps_selected();
    st->enabled = steps_enabled();
    st->spare = 0;
    for (int i = 0; i < STEPS_PATTERNS; i++) st->p[i] = *steps_pattern(i);
    nvs_handle_t h;
    if (nvs_open("sienna", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, NVS_KEY, st, sizeof(*st));
        nvs_commit(h);
        nvs_close(h);
    }
    free(st);
#endif
}

/* ------------------------------------------------------------ the controls */
static const char *note_name(int n, char *b, size_t cap)
{
    static const char *names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    snprintf(b, cap, "%s%d", names[((n % 12) + 12) % 12], n / 12 - 1);     /* MIDI 60 = C4 */
    return b;
}

static void lit(lv_obj_t *b, bool on, uint32_t col)
{
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? col : C_KEY), 0);
}

enum { DIAL_BPM, DIAL_LEN, DIAL_GATE, DIAL_SWING };
static int dial_get(int d)
{
    const pattern_t *p = steps_pattern(steps_selected());
    return d == DIAL_BPM ? (int)(looper_tempo() + 0.5f) : d == DIAL_LEN ? p->len : d == DIAL_GATE ? p->gate : p->swing;
}
static void dial_set(int d, int v)
{
    static const int lo[4] = { 40, 1, 10, 50 }, hi[4] = { 240, 16, 100, 75 };
    v = v < lo[d] ? lo[d] : v > hi[d] ? hi[d] : v;
    if (d == DIAL_BPM) { looper_set_tempo((float)v); s_shown = ~0u; return; }   /* (the loop's: the Loop page keeps it) */
    pattern_t *p = steps_pattern(steps_selected());
    uint8_t *f = d == DIAL_LEN ? &p->len : d == DIAL_GATE ? &p->gate : &p->swing;
    if (*f != v) { *f = (uint8_t)v; steps_edited(steps_selected()); }
}
static void dial_touch(lv_event_t *e)           /* drag up or down */
{
    static int y0, v0;
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(), &pt);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) { y0 = pt.y; v0 = dial_get(d); return; }
    static const int px[4] = { 2, 8, 2, 4 };    /* pixels a unit */
    dial_set(d, v0 + (y0 - pt.y) / px[d]);
}

static void cell_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    steps_set_cursor(i);
    if (!s_drums) return;
    const int sel = steps_selected();           /* showing a drum: a tap puts it on this step, or takes it off */
    pattern_t *p = steps_pattern(sel);
    if (i >= p->len) return;
    const uint16_t bit = (uint16_t)(1u << s_drum);
    p->drums[i] ^= bit;
    p->drum_acc[i] &= p->drums[i];
    steps_edited(sel);
}
static void play_cb(lv_event_t *e) { (void)e; if (!steps_enabled()) steps_enable(true); looper_play_stop(); }
static void on_cb(lv_event_t *e) { (void)e; steps_enable(!steps_enabled()); }
static void rec_cb(lv_event_t *e) { (void)e; steps_record(!steps_recording()); }
static void trans_cb(lv_event_t *e) { (void)e; steps_transpose_mode(!steps_transposing()); }
static void pat_cb(lv_event_t *e) { steps_select((int)(intptr_t)lv_event_get_user_data(e)); }
static void edit_cb(lv_event_t *e)              /* the step at the cursor */
{
    int what = (int)(intptr_t)lv_event_get_user_data(e);
    int i = steps_cursor(), sel = steps_selected();
    step_t *st = &steps_pattern(sel)->s[i];
    int n = st->note;
    switch (what) {
    case 0: st->flags ^= ST_ON; break;                                  /* note / rest */
    case 1: st->flags ^= ST_ACCENT; st->flags |= ST_ON; break;
    case 2: st->flags ^= ST_TIE; st->flags |= ST_ON; break;
    case 3: n -= 1; break;
    case 4: n += 1; break;
    case 5: n -= 12; break;
    case 6: n += 12; break;
    }
    if (what >= 3) { st->note = (uint8_t)(n < 12 ? 12 : n > 108 ? 108 : n); st->flags |= ST_ON; }
    steps_edited(sel);
}
/* the drum row: choose the drum, accent it on the cursor's step, take it off every step */
static void dr_disarm(void)
{
    s_dr_clear_armed = 0;
    if (s_dr_clear) lv_label_set_text(lv_obj_get_child(s_dr_clear, 0), "Clear drum");
}
static void dr_step_cb(lv_event_t *e)
{
    s_drum = (s_drum + (int)(intptr_t)lv_event_get_user_data(e) + DRUM_COUNT) % DRUM_COUNT;
    dr_disarm();
    s_shown = ~0u;
}
static void dr_acc_cb(lv_event_t *e)
{
    (void)e;
    const int i = steps_cursor(), sel = steps_selected();
    pattern_t *p = steps_pattern(sel);
    if (i >= p->len) return;
    const uint16_t bit = (uint16_t)(1u << s_drum);
    if (!(p->drums[i] & bit)) { p->drums[i] |= bit; p->drum_acc[i] |= bit; }   /* not there: in, accented */
    else p->drum_acc[i] ^= bit;
    steps_edited(sel);
}
static void dr_clear_cb(lv_event_t *e)          /* twice within 3 s: this drum off every step */
{
    (void)e;
    const uint32_t now = lv_tick_get();
    if (!s_dr_clear_armed || now - s_dr_clear_armed > 3000) {
        s_dr_clear_armed = now ? now : 1;
        lv_label_set_text(lv_obj_get_child(s_dr_clear, 0), "Sure?");
        return;
    }
    dr_disarm();
    const int sel = steps_selected();
    pattern_t *p = steps_pattern(sel);
    const uint16_t keep = (uint16_t)~(1u << s_drum);
    for (int i = 0; i < STEPS_MAX; i++) { p->drums[i] &= keep; p->drum_acc[i] &= keep; }
    steps_edited(sel);
}
static void show_mode(void)                     /* the edit buttons, or the drum row in their place */
{
    for (int i = 0; i < 7; i++) {
        if (s_drums) lv_obj_add_flag(s_ed[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(s_ed[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (s_drums) lv_obj_remove_flag(s_dr_row, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_dr_row, LV_OBJ_FLAG_HIDDEN);
    lit(s_mode_notes, !s_drums, C_ACCENT);
    lit(s_mode_drums, s_drums, C_ACCENT);
    s_shown = ~0u;
}
static void mode_cb(lv_event_t *e)              /* Notes / Drums */
{
    s_drums = lv_event_get_user_data(e) != NULL;
    dr_disarm();
    show_mode();
}

static void clear_cb(lv_event_t *e)             /* twice within 3 s: every step a rest (showing the drums: every drum off) */
{
    (void)e;
    uint32_t now = lv_tick_get();
    if (!s_clear_armed || now - s_clear_armed > 3000) {
        s_clear_armed = now ? now : 1;
        lv_label_set_text(lv_obj_get_child(s_clear, 0), "Sure?");
        return;
    }
    s_clear_armed = 0;
    lv_label_set_text(lv_obj_get_child(s_clear, 0), "Clear");
    int sel = steps_selected();
    pattern_t *p = steps_pattern(sel);
    if (s_drums) { memset(p->drums, 0, sizeof(p->drums)); memset(p->drum_acc, 0, sizeof(p->drum_acc)); }
    else for (int i = 0; i < STEPS_MAX; i++) p->s[i].flags = 0;
    steps_set_cursor(0);
    steps_edited(sel);
}

static void done_cb(lv_event_t *e)
{
    (void)e;
    if (!s_page) return;
    lv_obj_delete(s_page);
    s_page = NULL;                              /* (everything below was on it) */
    s_dr_clear = NULL;
    s_clear_armed = 0;
    s_dr_clear_armed = 0;
}

static void page_open(lv_event_t *e)
{
    (void)e;
    if (s_page) return;
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = kit_text(s_page, 16, 16, &lv_font_montserrat_28, C_ACCENT, "STEPS");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    s_state = kit_text(s_page, 150, 26, &lv_font_montserrat_16, C_TEXT, "");   /* (16: room for Sets beside it) */
    kit_button(s_page, 1024 - 12 - 120, 10, 120, 44, "Done", done_cb, NULL);
    kit_button(s_page, 512, 10, 104, 44, "Sets", patset_ui_open, NULL);   /* (patset_ui.h: the 8 patterns on the card) */
    s_mode_notes = kit_button(s_page, 628, 10, 112, 44, "Notes", mode_cb, NULL);
    s_mode_drums = kit_button(s_page, 746, 10, 112, 44, "Drums", mode_cb, (void *)1);

    char b[8];
    for (int i = 0; i < STEPS_MAX; i++) {       /* the cells */
        lv_obj_t *c = kit_box(s_page, 16 + i * 62, 66, 58, 132, C_PANEL);
        lv_obj_set_style_radius(c, 6, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(C_TEXT), 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, cell_cb, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        snprintf(b, sizeof(b), "%d", i + 1);
        s_cell_num[i] = kit_centred(c, 6, 58, &lv_font_montserrat_12, C_DIM, b);
        s_cell_note[i] = kit_centred(c, 48, 58, &lv_font_montserrat_22, C_TEXT, "");
        s_cell_flag[i] = kit_centred(c, 102, 58, &lv_font_montserrat_12, C_ACCENT, "");
        s_cell[i] = c;
    }
    int y = 212, x = 16;                        /* the transport, the modes, the patterns */
    s_play = kit_button(s_page, x, y, 120, 64, "", play_cb, NULL); x += 126;
    s_on = kit_button(s_page, x, y, 124, 64, "", on_cb, NULL); x += 130;
    s_rec = kit_button(s_page, x, y, 84, 64, "Rec", rec_cb, NULL); x += 90;
    s_trans = kit_button(s_page, x, y, 148, 64, "", trans_cb, NULL); x += 154;
    for (int i = 0; i < STEPS_PATTERNS; i++) {
        snprintf(b, sizeof(b), "%d", i + 1);
        s_pat[i] = kit_button(s_page, x, y, 42, 64, b, pat_cb, (void *)(intptr_t)i);
        x += 46;
    }
    s_clear = kit_button(s_page, x + 4, y, 1008 - x - 4, 64, "Clear", clear_cb, NULL);
    y = 290; x = 16;                            /* editing the step at the cursor */
    static const char *const ed[7] = { "Rest", "Accent", "Tie", "-1", "+1", "Oct -", "Oct +" };
    static const int ew[7] = { 80, 92, 70, 52, 52, 68, 68 };
    for (int i = 0; i < 7; i++) { s_ed[i] = kit_button(s_page, x, y, ew[i], 76, ed[i], edit_cb, (void *)(intptr_t)i); x += ew[i] + 6; }
    {                                           /* in their place, showing the drums: < the drum >, Accent, Clear drum */
        const int w = x - 16 - 6;
        s_dr_row = kit_box(s_page, 16, y, w, 76, C_BG);
        int dx = 0;
        kit_button(s_dr_row, dx, 0, 56, 76, LV_SYMBOL_LEFT, dr_step_cb, (void *)(intptr_t)-1); dx += 62;
        lv_obj_t *nb = kit_box(s_dr_row, dx, 0, 178, 76, C_PANEL);
        lv_obj_set_style_radius(nb, 8, 0);
        s_dr_name = kit_centred(nb, 12, 178, &lv_font_montserrat_22, C_ACCENT, "");
        s_dr_hint = kit_centred(nb, 46, 178, &lv_font_montserrat_12, C_DIM, "");
        dx += 184;
        kit_button(s_dr_row, dx, 0, 56, 76, LV_SYMBOL_RIGHT, dr_step_cb, (void *)(intptr_t)1); dx += 62;
        kit_button(s_dr_row, dx, 0, 92, 76, "Accent", dr_acc_cb, NULL); dx += 98;
        s_dr_clear = kit_button(s_dr_row, dx, 0, w - dx, 76, "Clear drum", dr_clear_cb, NULL);
    }
    static const char *const dn[4] = { "Tempo", "Length", "Note length", "Swing" };
    for (int d = 0; d < 4; d++) {               /* the dials */
        int w = (1008 - x - 6 * (3 - d)) / (4 - d);
        lv_obj_t *t2 = kit_box(s_page, x, y, w, 76, C_PANEL);
        lv_obj_set_style_radius(t2, 8, 0);
        lv_obj_add_flag(t2, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t2, dial_touch, LV_EVENT_PRESSED, (void *)(intptr_t)d);
        lv_obj_add_event_cb(t2, dial_touch, LV_EVENT_PRESSING, (void *)(intptr_t)d);
        kit_centred(t2, 6, w, &lv_font_montserrat_12, C_DIM, dn[d]);
        s_dial_val[d] = kit_centred(t2, 32, w, &lv_font_montserrat_22, C_TEXT, "");
        x += w + 6;
    }
    lv_obj_t *n = kit_text(s_page, 16, 386, &lv_font_montserrat_12, C_DIM,
        "Tap a step to choose it, then play a key with Rec on, or use Rest, Accent, Tie and the pitch buttons. With Rec on,\n"
        "keys fill the steps one after another; while it plays, a key goes into the step playing. Accent plays a step harder;\n"
        "Tie holds it into the next step. Transpose: while it plays, a key moves the whole pattern (C4 plays it as written).\n"
        "Drag a dial up or down. The steps share the loop recorder's tempo and Play/Stop, so they always line up with a loop:\n"
        "Play here starts both. Choosing another pattern while one plays starts it at the top of the next time round.\n"
        "Drums shows the pattern's beat a drum at a time (a pad chooses it): tap a step to put the drum there or take it off.\n"
        "With Rec on, the pads play into it: while it plays, into the nearest step; stopped, into the chosen step.\n"
        "Sets keeps all 8 patterns together on the card (sienna/Step patterns.txt) under a name, and loads them back.");
    lv_obj_set_style_text_line_space(n, 6, 0);
    s_shown = ~0u;
    s_shown_pos = -2;
    s_shown_tr = (loop_state_t)-1;
    show_mode();
    steps_ui_tick();
}

/* ------------------------------------------------------------ following the steps */
bool steps_ui_is_open(void) { return s_page != NULL; }

lv_obj_t *steps_ui_button(lv_obj_t *parent, int x, int y, int w, int h)
{
    s_btn = kit_button(parent, x, y, w, h, "Steps", page_open, NULL);
    s_btn_lbl = lv_obj_get_child(s_btn, 0);
    return s_btn;
}

void steps_ui_tick(void)
{
    loop_status_t lst;
    looper_status(&lst);
    const int pos = steps_pos();
    const unsigned ch = steps_changes();
    static int btn_shown = -1;
    const int btn = pos >= 0 ? 2 : steps_enabled() ? 1 : 0;
    if (s_btn && btn != btn_shown) {            /* the main page's button: green while the steps play */
        btn_shown = btn;
        lv_label_set_text(s_btn_lbl, btn == 2 ? LV_SYMBOL_PLAY " Steps" : "Steps");
        lit(s_btn, btn == 2, C_PLAY);
    }
    if (ch != s_saved_changes || steps_selected() != s_saved_sel || steps_enabled() != s_saved_on) {
        if (steps_dirty() || steps_selected() != s_saved_sel || steps_enabled() != s_saved_on) {
            if (!s_dirty) s_dirty_at = lv_tick_get();
            s_dirty = true;
        }
        s_saved_changes = ch;
    }
    if (s_dirty && lv_tick_elaps(s_dirty_at) > 2000) save();
    if (!s_page) return;
    if (s_clear_armed && lv_tick_get() - s_clear_armed > 3000) {
        s_clear_armed = 0;
        lv_label_set_text(lv_obj_get_child(s_clear, 0), "Clear");
    }
    if (s_dr_clear_armed && lv_tick_get() - s_dr_clear_armed > 3000) dr_disarm();
    int pad;
    const unsigned hits = steps_pad_hits(&pad);
    if (hits != s_pad_seen) {                   /* a pad hit chooses the drum shown */
        s_pad_seen = hits;
        if (pad >= 0 && pad < DRUM_COUNT && pad != s_drum) { s_drum = pad; dr_disarm(); }
    }
    const int drum_key = s_drums ? s_drum : -2;
    static int bpm_shown = -1;                  /* (the tempo can change elsewhere: the Loop page, the KeyLab's Tap) */
    const int bpm = (int)(looper_tempo() + 0.5f);
    if (ch == s_shown && pos == s_shown_pos && lst.state == s_shown_tr && bpm == bpm_shown && drum_key == s_shown_drum) return;
    s_shown_drum = drum_key;
    bpm_shown = bpm;
    s_shown = ch;
    s_shown_pos = pos;
    s_shown_tr = lst.state;
    const pattern_t *p = steps_pattern(steps_selected());
    const int cur = steps_cursor();
    char b[64], nb[8];
    if (s_drums) {                              /* the drum shown: a coloured cell where it plays */
        const uint16_t bit = (uint16_t)(1u << s_drum);
        int nhits = 0;
        for (int i = 0; i < STEPS_MAX; i++) {
            const bool used = i < p->len, hit = used && (p->drums[i] & bit), acc = hit && (p->drum_acc[i] & bit);
            const int others = used ? __builtin_popcount(p->drums[i] & (uint16_t)~bit) : 0;
            nhits += hit;
            lv_label_set_text(s_cell_note[i], "");
            if (acc && others) snprintf(b, sizeof(b), "ACC +%d", others);
            else if (acc) snprintf(b, sizeof(b), "ACC");
            else if (others) snprintf(b, sizeof(b), "+%d", others);     /* how many other drums play here */
            else b[0] = 0;
            lv_label_set_text(s_cell_flag[i], b);
            const uint32_t bg = !used ? C_BG
                              : hit ? (i == pos ? 0xFFD27A : acc ? 0xE0962A : 0x8A5E18)
                              : i == pos ? 0x3A4652 : (i / 4) % 2 ? 0x1E252C : C_PANEL;
            lv_obj_set_style_bg_color(s_cell[i], lv_color_hex(bg), 0);
            lv_obj_set_style_border_width(s_cell[i], i == cur ? 3 : 0, 0);
            lv_obj_set_style_text_color(s_cell_num[i], lv_color_hex(hit ? 0x101418 : C_DIM), 0);
            lv_obj_set_style_text_color(s_cell_flag[i], lv_color_hex(hit ? 0x101418 : C_DIM), 0);
        }
        lv_label_set_text(s_dr_name, drum_name(s_drum));
        snprintf(b, sizeof(b), "%d of %d  -  %d hit%s", s_drum + 1, DRUM_COUNT, nhits, nhits == 1 ? "" : "s");
        lv_label_set_text(s_dr_hint, b);
    }
    for (int i = 0; i < STEPS_MAX && !s_drums; i++) {
        lv_obj_set_style_text_color(s_cell_num[i], lv_color_hex(C_DIM), 0);
        lv_obj_set_style_text_color(s_cell_flag[i], lv_color_hex(C_ACCENT), 0);
        const step_t *st = &p->s[i];
        const bool used = i < p->len;
        if (!used) lv_label_set_text(s_cell_note[i], "");
        else if (!(st->flags & ST_ON)) lv_label_set_text(s_cell_note[i], "-");
        else lv_label_set_text(s_cell_note[i], note_name(st->note, nb, sizeof(nb)));
        const bool on = used && (st->flags & ST_ON);
        snprintf(b, sizeof(b), "%s%s%s", on && (st->flags & ST_ACCENT) ? "ACC" : "",
                 on && (st->flags & ST_ACCENT) && (st->flags & ST_TIE) ? " " : "", on && (st->flags & ST_TIE) ? "TIE" : "");
        lv_label_set_text(s_cell_flag[i], b);
        const uint32_t bg = !used ? C_BG : i == pos ? 0x5A3E10 : (i / 4) % 2 ? 0x1E252C : C_PANEL;
        lv_obj_set_style_bg_color(s_cell[i], lv_color_hex(bg), 0);
        lv_obj_set_style_border_width(s_cell[i], i == cur ? 3 : 0, 0);
    }
    const bool running = lst.state != LOOP_STOPPED;
    if (lst.state == LOOP_COUNT_IN) snprintf(b, sizeof(b), "%d ...", lst.beat);
    lv_label_set_text(lv_obj_get_child(s_play, 0), lst.state == LOOP_COUNT_IN ? b : running ? LV_SYMBOL_STOP "  Stop" : LV_SYMBOL_PLAY "  Play");
    lit(s_play, running, C_PLAY);
    lv_label_set_text(lv_obj_get_child(s_on, 0), steps_enabled() ? "Steps: on" : "Steps: off");
    lit(s_on, steps_enabled(), C_PLAY);
    lit(s_rec, steps_recording(), C_REC);
    if (steps_transposing()) snprintf(b, sizeof(b), "Transpose %+d", steps_transpose());
    else snprintf(b, sizeof(b), "Transpose");
    lv_label_set_text(lv_obj_get_child(s_trans, 0), b);
    lit(s_trans, steps_transposing(), C_ACCENT);
    for (int i = 0; i < STEPS_PATTERNS; i++) lit(s_pat[i], i == steps_selected(), C_ACCENT);
    snprintf(b, sizeof(b), "Pattern %d%s%s", steps_selected() + 1, pos >= 0 ? "   playing" : "", steps_recording() ? "   recording" : "");
    lv_label_set_text(s_state, b);
    snprintf(b, sizeof(b), "%d BPM", (int)(looper_tempo() + 0.5f)); lv_label_set_text(s_dial_val[DIAL_BPM], b);
    snprintf(b, sizeof(b), "%d steps", p->len); lv_label_set_text(s_dial_val[DIAL_LEN], b);
    snprintf(b, sizeof(b), "%d %%", p->gate); lv_label_set_text(s_dial_val[DIAL_GATE], b);
    if (p->swing <= 50) snprintf(b, sizeof(b), "Off"); else snprintf(b, sizeof(b), "%d %%", p->swing);
    lv_label_set_text(s_dial_val[DIAL_SWING], b);
}
