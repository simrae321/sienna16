/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The strings editor: see pluck_ui.h. (Made after the analogue editor, analog_ui.c.) */
#include "pluck_ui.h"
#include "pluck.h"
#include "synth.h"
#include "bank.h"
#include "fm.h"
#include "ui_kit.h"
#include <stdio.h>
#include <string.h>

/* The KeyLab: knobs 1-9 the string (brightness, position, decay, damping, release), the second string
 * and the body, and the bow's attack; faders 1 and 2 velocity and level. */
static const uint8_t KNOB_CC[9] = { 74, 71, 76, 77, 93, 18, 19, 16, 17 };
static const uint8_t KNOB_P[9] = { PK_BRIGHT, PK_POSITION, PK_DECAY, PK_DAMP, PK_RELEASE, PK_DETUNE, PK_BODY, PK_BODY_SIZE, PK_ATTACK };
static const uint8_t FADER_CC[2] = { 73, 75 };
static const uint8_t FADER_P[2] = { PK_VELOCITY, PK_LEVEL };

/* settings chosen from a few: the values stored (each the middle of its band), and names */
typedef struct { uint8_t p; int n; uint8_t raw[4]; const char *name[4]; uint8_t w[4]; } choice_t;   /* w: the buttons' widths */
static const choice_t CHOICES[] = {
    { PK_EXCITE, 4, { 0, 40, 72, 104 }, { "Pluck", "Pick", "Hammer", "Bow" }, { 52, 44, 78, 44 } },
    { PK_COURSES, 3, { 0, 64, 110 }, { "Single", "Double", "Octave" }, { 74, 74, 74 } },
};
#define NCHOICE (int)(sizeof(CHOICES) / sizeof(CHOICES[0]))

/* (the page's own tables in PSRAM: only the screen's task touches them, and internal RAM is scarce) */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define UI_RAM EXT_RAM_BSS_ATTR
#else
#define UI_RAM
#endif
static lv_obj_t *s_page, *s_overlay, *s_name, *s_cmp_btn, *s_pic, *s_pic_note, *s_pic_line[3], *s_pic_dot;
static lv_point_precise_t s_pic_pts[3][2];
static UI_RAM lv_obj_t *s_sl[PK_COUNT], *s_val[PK_COUNT], *s_ch[NCHOICE][4];
static uint8_t *s_v;                                    /* the sound (the main screen's copy) */
static UI_RAM uint8_t s_orig[FM_VOICE_SIZE];            /* as it was when the page opened, or last saved */
static editor_hooks_t s_hooks;
static const uint8_t *s_pending;                        /* a whole sound for the synth, waiting to be taken */
static bool s_comparing;

static void send_whole(const uint8_t *v) { s_pending = v; pkedit_tick(); }
void pkedit_tick(void) { if (s_pending && synth_set_patch(s_pending)) s_pending = NULL; }
bool pkedit_is_open(void) { return s_page != NULL; }

static void show(void);
static void set_value(int off, int v)
{
    if (off < 0 || off >= FM_VOICE_SIZE || s_v[off] == v) return;
    if (s_comparing) {                                  /* an edit ends the comparison */
        s_comparing = false;
        lv_obj_remove_state(s_cmp_btn, LV_STATE_CHECKED);
        send_whole(s_v);
    }
    s_v[off] = (uint8_t)v;
    if (!synth_edit(off, v)) send_whole(s_v);           /* (a full queue: the whole sound instead) */
}

static int choice_index(const choice_t *c)              /* which of its choices the setting is on (read in bands, as the engine reads it) */
{
    const int k = s_v[c->p] * c->n / 128;
    return k < c->n ? k : c->n - 1;
}

static void show_name(void)
{
    char b[PK_NAME_LEN + 8];
    pk_patch_name(s_v, b, sizeof(b));
    if (memcmp(s_v, s_orig, FM_VOICE_SIZE)) strcat(b, " *");
    lv_label_set_text(s_name, b);
}

#define COL_W 230

/* the string from the bridge to the nut, drawn as the excitation leaves it, and where it's played */
static void draw_string(void)
{
    if (!s_pic) return;
    const int w = COL_W - 40, x0 = 20, y = 50;
    const float pos = 0.03f + 0.47f * s_v[PK_POSITION] / 127.0f;
    const int px = x0 + (int)(pos * (float)w);
    const int ex = pk_excite_of(s_v);
    const int lift = ex == PK_PICK ? 26 : ex == PK_HAMMER ? 14 : 0;   /* pulled aside, or struck */
    s_pic_pts[0][0] = (lv_point_precise_t){ x0, y };
    s_pic_pts[0][1] = (lv_point_precise_t){ px, y - lift };
    s_pic_pts[1][0] = (lv_point_precise_t){ px, y - lift };
    s_pic_pts[1][1] = (lv_point_precise_t){ x0 + w, y };
    s_pic_pts[2][0] = (lv_point_precise_t){ x0, y - 22 };            /* the bridge */
    s_pic_pts[2][1] = (lv_point_precise_t){ x0, y + 22 };
    for (int i = 0; i < 3; i++) {
        if (!s_pic_line[i]) {
            s_pic_line[i] = lv_line_create(s_pic);
            lv_obj_set_style_line_width(s_pic_line[i], i == 2 ? 4 : 2, 0);
            lv_obj_set_style_line_color(s_pic_line[i], lv_color_hex(i == 2 ? C_DIM : C_TEXT), 0);
        }
        lv_line_set_points(s_pic_line[i], s_pic_pts[i], 2);
    }
    if (!s_pic_dot) {
        s_pic_dot = kit_box(s_pic, 0, 0, 12, 12, C_ACCENT);
        lv_obj_set_style_radius(s_pic_dot, 6, 0);
    }
    lv_obj_set_pos(s_pic_dot, px - 6, y - lift - 6);
    static const char *const how[PK_EXCITES] = { "plucked by a finger", "pulled aside by a pick", "struck by a hammer", "bowed while the key is held" };
    char b[64];
    snprintf(b, sizeof(b), "%s, %d %% along", how[ex], (int)(pos * 100.0f + 0.5f));
    lv_label_set_text(s_pic_note, b);
}

static void show(void)
{
    draw_string();
    for (int p = 0; p < PK_COUNT; p++) {
        if (!s_val[p]) continue;
        char b[24];
        pk_param_text(p, s_v, b, sizeof(b));
        lv_label_set_text(s_val[p], b);
        if (s_sl[p] && !lv_obj_has_state(s_sl[p], LV_STATE_PRESSED) && lv_slider_get_value(s_sl[p]) != s_v[p])
            lv_slider_set_value(s_sl[p], s_v[p], LV_ANIM_OFF);
    }
    for (int i = 0; i < NCHOICE; i++) {
        const int on = choice_index(&CHOICES[i]);
        for (int k = 0; k < CHOICES[i].n; k++) {
            lv_obj_set_style_bg_color(s_ch[i][k], lv_color_hex(k == on ? C_ACCENT : C_KEY), 0);
            lv_obj_set_style_text_color(s_ch[i][k], lv_color_hex(k == on ? C_BG : C_TEXT), 0);
        }
    }
    show_name();
}

static void slider_cb(lv_event_t *e)
{
    set_value((int)(intptr_t)lv_event_get_user_data(e), lv_slider_get_value(lv_event_get_target_obj(e)));
    show();
}
static void choice_cb(lv_event_t *e)
{
    const int x = (int)(intptr_t)lv_event_get_user_data(e), i = x >> 4, k = x & 15;
    set_value(CHOICES[i].p, CHOICES[i].raw[k]);
    show();
}

/* ------------------------------------------------------------ building the page */
static const char *short_name(int p) { return pk_param_name(p); }

static void control(int p, int x, int y)
{
    char b[16] = "";
    for (int k = 0; k < 9; k++) if (KNOB_P[k] == p) snprintf(b, sizeof(b), "K%d", k + 1);
    for (int k = 0; k < 2; k++) if (FADER_P[k] == p) snprintf(b, sizeof(b), "F%d", k + 1);
    lv_obj_t *l = kit_text(s_page, x, y, &lv_font_montserrat_16, C_TEXT, short_name(p));
    if (b[0]) {
        lv_obj_update_layout(l);
        kit_text(s_page, x + lv_obj_get_width(l) + 6, y + 3, &lv_font_montserrat_12, C_DIM, b);
    }
    s_val[p] = kit_text(s_page, x, y, &lv_font_montserrat_16, C_ACCENT, "");
    lv_obj_set_width(s_val[p], COL_W);
    lv_obj_set_style_text_align(s_val[p], LV_TEXT_ALIGN_RIGHT, 0);
    s_sl[p] = kit_slider(s_page, x + 6, y + 30, COL_W - 12, 0, 127, s_v[p], slider_cb);
    lv_obj_remove_event_cb(s_sl[p], slider_cb);         /* (kit_slider() adds it without the setting) */
    lv_obj_add_event_cb(s_sl[p], slider_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)p);
}

static void choices(int i, const char *label, int x, int y)
{
    const choice_t *c = &CHOICES[i];
    kit_text(s_page, x, y, &lv_font_montserrat_12, C_DIM, label);
    for (int k = 0, at = 0; k < c->n; k++) {
        const int w = c->w[k];
        s_ch[i][k] = kit_button(s_page, x + at, y + 18, w, 36, c->name[k], choice_cb, (void *)(intptr_t)(i << 4 | k));
        lv_obj_set_style_pad_hor(s_ch[i][k], 2, 0);    /* ("Hammer" fits) */
        at += w + 4;
    }
}

static void heading(int x, int y, const char *t)
{
    kit_text(s_page, x, y, &lv_font_montserrat_12, C_DIM, t);
    kit_box(s_page, x, y + 18, COL_W, 1, C_LINE);
}

/* ------------------------------------------------------------ the top */
static void close_overlay(void) { if (s_overlay) { lv_obj_delete(s_overlay); s_overlay = NULL; } }

static void compare_cb(lv_event_t *e)
{
    s_comparing = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    send_whole(s_comparing ? s_orig : s_v);
}

static void revert_cb(lv_event_t *e)
{
    (void)e;
    memcpy(s_v, s_orig, FM_VOICE_SIZE);
    s_comparing = false;
    lv_obj_remove_state(s_cmp_btn, LV_STATE_CHECKED);
    send_whole(s_v);
    show();
}

static void done_cb(lv_event_t *e)
{
    (void)e;
    close_overlay();
    const bool changed = memcmp(s_v, s_orig, FM_VOICE_SIZE) != 0;
    if (s_comparing) send_whole(s_v);                   /* leave the edited sound playing */
    lv_obj_delete(s_page);
    s_page = NULL;
    memset(s_sl, 0, sizeof(s_sl));
    memset(s_val, 0, sizeof(s_val));
    memset(s_ch, 0, sizeof(s_ch));
    s_pic = s_pic_note = s_pic_dot = NULL;
    memset(s_pic_line, 0, sizeof(s_pic_line));
    synth_knobs_elsewhere(false);
    if (s_hooks.closed) s_hooks.closed(changed);
}

/* ------------------------------------------------------------ rename: 16 characters */
static lv_obj_t *s_ta;
static void rename_done(lv_event_t *e)
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) {
        const char *t = lv_textarea_get_text(s_ta);
        for (int i = 0; i < PK_NAME_LEN; i++) {
            const char ch = i < (int)strlen(t) ? t[i] : ' ';
            set_value(PK_NAME_OFF + i, ch >= 32 && ch < 127 ? ch : ' ');
            if (i < FM_NAME_LEN) set_value(FM_NAME + i, ch >= 32 && ch < 127 ? ch : ' ');   /* (as pk_patch_make keeps it) */
        }
        show_name();
    }
    if (c == LV_EVENT_READY || c == LV_EVENT_CANCEL) close_overlay();
}

static void rename_open(lv_event_t *e)
{
    (void)e;
    close_overlay();
    s_overlay = kit_box(s_page, 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    kit_text(s_overlay, 16, 16, &lv_font_montserrat_28, C_ACCENT, "RENAME");
    kit_text(s_overlay, 180, 24, &lv_font_montserrat_16, C_DIM, "Up to 16 characters. The tick keeps it; the cross leaves it as it was.");
    s_ta = lv_textarea_create(s_overlay);
    lv_obj_set_pos(s_ta, 212, 70);
    lv_obj_set_size(s_ta, 600, 56);
    lv_textarea_set_one_line(s_ta, true);
    lv_textarea_set_max_length(s_ta, PK_NAME_LEN);
    lv_obj_set_style_text_font(s_ta, &lv_font_montserrat_28, 0);
    char b[PK_NAME_LEN + 1];
    pk_patch_name(s_v, b, sizeof(b));
    lv_textarea_set_text(s_ta, b);
    lv_obj_t *kb = lv_keyboard_create(s_overlay);
    lv_obj_set_size(kb, 1024, 440);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, s_ta);
    lv_obj_add_event_cb(kb, rename_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, rename_done, LV_EVENT_CANCEL, NULL);
}

/* ------------------------------------------------------------ save: a slot of the user's strings sounds */
static bank_t *s_user;
static int s_slot = -1;
static lv_obj_t *s_slot_btn[SYX_BANK_VOICES], *s_save_msg, *s_save_go;

static void save_show(void)
{
    char b[80], nm[PK_NAME_LEN + 1];
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        if (s_user && k < s_user->voices) pk_patch_name(s_user->voice[k], nm, sizeof(nm));
        else snprintf(nm, sizeof(nm), "(empty)");
        snprintf(b, sizeof(b), "%2d  %s", k + 1, nm);
        lv_label_set_text(lv_obj_get_child(s_slot_btn[k], 0), b);
        lv_obj_set_style_bg_color(s_slot_btn[k], lv_color_hex(k == s_slot ? C_ACCENT : C_KEY), 0);
        lv_obj_set_style_text_color(s_slot_btn[k], lv_color_hex(k == s_slot ? C_BG : C_TEXT), 0);
    }
    if (s_slot < 0) lv_label_set_text(s_save_msg, "Choose a slot");
    else {
        char me[PK_NAME_LEN + 1];
        pk_patch_name(s_v, me, sizeof(me));
        if (s_user && s_slot < s_user->voices) pk_patch_name(s_user->voice[s_slot], nm, sizeof(nm));
        else snprintf(nm, sizeof(nm), "nothing");
        snprintf(b, sizeof(b), "%s into slot %d, in place of %s", me, s_slot + 1, nm);
        lv_label_set_text(s_save_msg, b);
    }
    if (s_slot < 0) lv_obj_add_state(s_save_go, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_save_go, LV_STATE_DISABLED);
}

static void slot_tap(lv_event_t *e) { s_slot = (int)(intptr_t)lv_event_get_user_data(e); save_show(); }
static void save_cancel(lv_event_t *e) { (void)e; close_overlay(); }

static void save_go(lv_event_t *e)
{
    (void)e;
    if (s_slot < 0) return;
    char msg[80];
    if (!bank_save_strings(BANK_STRINGS_USER_PATH, s_slot, s_v, msg, sizeof(msg))) {
        lv_label_set_text(s_save_msg, msg);
        lv_obj_set_style_text_color(s_save_msg, lv_color_hex(C_ACCENT), 0);
        return;
    }
    memcpy(s_orig, s_v, FM_VOICE_SIZE);                 /* saved: this is the sound now */
    const int slot = s_slot;
    close_overlay();
    show_name();
    if (s_hooks.saved) s_hooks.saved(BANK_STRINGS_USER_PATH "#0", slot);   /* (its bank, as the scan names it) */
}

static void save_open(lv_event_t *e)
{
    (void)e;
    close_overlay();
    if (!s_user) s_user = lv_malloc(sizeof(bank_t));
    if (s_user && !bank_read_strings(BANK_STRINGS_USER_PATH, s_user)) s_user->voices = 0;   /* not there yet: made on saving */
    s_overlay = kit_box(s_page, 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    kit_text(s_overlay, 16, 16, &lv_font_montserrat_28, C_ACCENT, "SAVE A STRINGS SOUND");
    kit_text(s_overlay, 480, 24, &lv_font_montserrat_16, C_DIM, "sienna/User strings.txt on the card");
    kit_button(s_overlay, 1024 - 12 - 120, 10, 120, 44, "Cancel", save_cancel, NULL);
    const int gx = 12, gy = 70, gw = 1000, cw = (gw - 3 * 8) / 4, ch = 50;
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        const int c = k / 8, r = k % 8;
        lv_obj_t *bt = kit_button(s_overlay, gx + c * (cw + 8), gy + r * (ch + 5), cw, ch, "", slot_tap, (void *)(intptr_t)k);
        lv_obj_t *l = lv_obj_get_child(bt, 0);
        lv_obj_set_width(l, cw - 16);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        s_slot_btn[k] = bt;
    }
    s_save_msg = kit_text(s_overlay, 16, 520 + 18, &lv_font_montserrat_16, C_TEXT, "");
    lv_obj_set_width(s_save_msg, 800);
    s_save_go = kit_button(s_overlay, 1024 - 12 - 160, 524, 160, 56, "Save", save_go, NULL);
    lv_obj_set_style_bg_color(s_save_go, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_bg_color(s_save_go, lv_color_hex(C_LINE), LV_STATE_DISABLED);
    save_show();
}

/* ------------------------------------------------------------ opening, and the KeyLab */
void pkedit_open(uint8_t *voice, const editor_hooks_t *hooks)
{
    if (s_page || !pk_patch_is(voice)) return;
    s_v = voice;
    memcpy(s_orig, voice, FM_VOICE_SIZE);
    s_hooks = *hooks;
    s_comparing = false;
    s_pending = NULL;
    s_slot = -1;
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);    /* nothing underneath is touched */
    synth_knobs_elsewhere(true);                    /* the knobs and faders are this page's now */

    lv_obj_t *t = kit_text(s_page, 16, 14, &lv_font_montserrat_28, C_ACCENT, "EDIT");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    s_name = kit_text(s_page, 110, 18, &lv_font_montserrat_22, C_TEXT, "");
    lv_obj_set_width(s_name, 340);
    lv_label_set_long_mode(s_name, LV_LABEL_LONG_CLIP);
    lv_obj_add_flag(s_name, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_name, rename_open, LV_EVENT_CLICKED, NULL);
    s_cmp_btn = kit_button(s_page, 1024 - 12 - 4 * 112 - 30, 10, 140, 44, "Compare", compare_cb, NULL);
    lv_obj_add_flag(s_cmp_btn, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_remove_event_cb(s_cmp_btn, compare_cb);
    lv_obj_add_event_cb(s_cmp_btn, compare_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_set_style_bg_color(s_cmp_btn, lv_color_hex(C_BLUE), LV_STATE_CHECKED);
    kit_button(s_page, 1024 - 12 - 3 * 112 + 8, 10, 104, 44, "Revert", revert_cb, NULL);
    lv_obj_t *sv = kit_button(s_page, 1024 - 12 - 2 * 112 + 8, 10, 104, 44, "Save", save_open, NULL);
    lv_obj_set_style_bg_color(sv, lv_color_hex(0x3A2A22), 0);
    kit_button(s_page, 1024 - 12 - 104, 10, 104, 44, "Done", done_cb, NULL);
    kit_text(s_page, 16, 60, &lv_font_montserrat_12, C_DIM,
             "Tap the name to rename it.  K1-K9: the KeyLab's knobs, F1-F2 its faders.  Play as you go: every change is heard on the next note.");

    const int x1 = 16, x2 = 268, x3 = 520, x4 = 772, y0 = 86, row = 58;
    heading(x1, y0, "HOW IT'S PLAYED");
    choices(0, "EXCITE", x1, y0 + 26);
    control(PK_BRIGHT, x1, y0 + 26 + 66);
    control(PK_POSITION, x1, y0 + 26 + 66 + row);
    s_pic = kit_box(s_page, x1, y0 + 26 + 66 + 2 * row + 8, COL_W, 120, C_PANEL);   /* the string, and where it's played */
    lv_obj_set_style_radius(s_pic, 8, 0);
    s_pic_note = kit_text(s_pic, 10, 92, &lv_font_montserrat_12, C_DIM, "");
    draw_string();

    heading(x2, y0, "THE STRING");
    control(PK_DECAY, x2, y0 + 30);
    control(PK_DAMP, x2, y0 + 30 + row);
    control(PK_RELEASE, x2, y0 + 30 + 2 * row);
    control(PK_ATTACK, x2, y0 + 30 + 3 * row);
    kit_text(s_page, x2, y0 + 30 + 4 * row + 4, &lv_font_montserrat_12, C_DIM,
             "Decay is at middle C: higher notes\nring shorter, lower ones longer.\nBow attack: how slowly a bowed\nstring speaks (Bow only).");

    heading(x3, y0, "COURSES AND BODY");
    choices(1, "STRINGS A NOTE", x3, y0 + 26);
    control(PK_DETUNE, x3, y0 + 26 + 66);
    control(PK_BODY, x3, y0 + 26 + 66 + row);
    control(PK_BODY_SIZE, x3, y0 + 26 + 66 + 2 * row);
    kit_text(s_page, x3, y0 + 26 + 66 + 3 * row + 4, &lv_font_montserrat_12, C_DIM,
             "Double: a second string a little out\nof tune (Detune). Octave: one an\noctave up. Body: a box's resonances.");

    heading(x4, y0, "LEVEL");
    control(PK_VELOCITY, x4, y0 + 30);
    control(PK_LEVEL, x4, y0 + 30 + row);
    show();
}

bool pkedit_control(int cc, int v)
{
    if (!s_page || s_overlay) return false;
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    for (int k = 0; k < 9; k++) if (KNOB_CC[k] == cc) { set_value(KNOB_P[k], v); show(); return true; }
    for (int k = 0; k < 2; k++) if (FADER_CC[k] == cc) { set_value(FADER_P[k], v); show(); return true; }
    return false;
}
