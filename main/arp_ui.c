/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Arp page: see arp_ui.h. */
#include "arp_ui.h"
#include "arp.h"
#include "synth.h"
#include "looper.h"
#include "ui_kit.h"
#include <stdio.h>
#include <string.h>

static lv_obj_t *s_btn_lbl, *s_page, *s_mode[ARP_MODES], *s_div[ARP_DIVS], *s_oct[4], *s_latch, *s_gate, *s_gate_v;
static lv_obj_t *s_tempo, *s_now;
static int s_shown_note = -2, s_shown_step = -1, s_shown_len = -1, s_shown_bpm = -1;
static unsigned s_seen;

static void lit(lv_obj_t *b, bool on)
{
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? C_ACCENT : C_KEY), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(on ? C_BG : C_TEXT), 0);
}

static void show(void)
{
    if (!s_page) return;
    for (int k = 0; k < ARP_MODES; k++) lit(s_mode[k], synth_get(SET_ARP_MODE) == k);
    for (int k = 0; k < ARP_DIVS; k++) lit(s_div[k], synth_get(SET_ARP_DIV) == k);
    for (int k = 0; k < 4; k++) lit(s_oct[k], synth_get(SET_ARP_OCT) == k + 1);
    const bool l = synth_get(SET_ARP_LATCH) != 0;
    if (l != lv_obj_has_state(s_latch, LV_STATE_CHECKED)) {
        if (l) lv_obj_add_state(s_latch, LV_STATE_CHECKED); else lv_obj_remove_state(s_latch, LV_STATE_CHECKED);
    }
    char b[24];
    synth_set_text(SET_ARP_GATE, b, sizeof(b));
    lv_label_set_text(s_gate_v, b);
    if (!lv_obj_has_state(s_gate, LV_STATE_PRESSED)) lv_slider_set_value(s_gate, synth_get(SET_ARP_GATE), LV_ANIM_OFF);
}

static void mode_cb(lv_event_t *e) { synth_set(SET_ARP_MODE, (int)(intptr_t)lv_event_get_user_data(e)); show(); }
static void div_cb(lv_event_t *e) { synth_set(SET_ARP_DIV, (int)(intptr_t)lv_event_get_user_data(e)); show(); }
static void oct_cb(lv_event_t *e) { synth_set(SET_ARP_OCT, (int)(intptr_t)lv_event_get_user_data(e)); show(); }
static void gate_cb(lv_event_t *e) { synth_set(SET_ARP_GATE, lv_slider_get_value(lv_event_get_target_obj(e))); show(); }
static void latch_cb(lv_event_t *e) { synth_set(SET_ARP_LATCH, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED) ? 127 : 0); }

static void heading(int x, int y, int w, const char *t)
{
    kit_text(s_page, x, y, &lv_font_montserrat_12, C_DIM, t);
    kit_box(s_page, x, y + 18, w, 1, C_LINE);
}

static void done_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_delete(s_page);
    s_page = s_tempo = s_now = s_latch = s_gate = s_gate_v = NULL;
    memset(s_mode, 0, sizeof(s_mode));
    memset(s_div, 0, sizeof(s_div));
    memset(s_oct, 0, sizeof(s_oct));
}

static void page_open(lv_event_t *e)
{
    (void)e;
    if (s_page) return;
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = kit_text(s_page, 16, 16, &lv_font_montserrat_28, C_ACCENT, "ARPEGGIATOR");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    kit_button(s_page, 1024 - 12 - 120, 10, 120, 44, "Done", done_cb, NULL);
    kit_text(s_page, 16, 66, &lv_font_montserrat_12, C_DIM,
             "Hold a chord and it plays the notes one at a time, on the part the keyboard plays. "
             "The loop records what it plays.");

    const int x = 16, w = 992;
    heading(x, 96, w, "PATTERN");
    static const char *const modes[ARP_MODES] = { "Off", "Up", "Down", "Up & down", "Random", "As played" };
    for (int k = 0; k < ARP_MODES; k++)
        s_mode[k] = kit_button(s_page, x + k * (w + 8) / ARP_MODES, 122, (w + 8) / ARP_MODES - 8, 48, modes[k], mode_cb, (void *)(intptr_t)k);
    heading(x, 186, w, "NOTE VALUE   a step");
    static const char *const divs[ARP_DIVS] = { "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" };
    for (int k = 0; k < ARP_DIVS; k++)
        s_div[k] = kit_button(s_page, x + k * (w + 8) / ARP_DIVS, 212, (w + 8) / ARP_DIVS - 8, 48, divs[k], div_cb, (void *)(intptr_t)k);
    heading(x, 276, 480, "OCTAVES");
    for (int k = 0; k < 4; k++) {
        char b[4];
        snprintf(b, sizeof(b), "%d", k + 1);
        s_oct[k] = kit_button(s_page, x + k * 122, 302, 114, 48, b, oct_cb, (void *)(intptr_t)(k + 1));
    }
    heading(x + 512, 276, 480, "NOTE LENGTH   of a step");
    s_gate_v = kit_text(s_page, x + 512, 302, &lv_font_montserrat_22, C_ACCENT, "");
    s_gate = kit_slider(s_page, x + 512 + 100, 316, 360, 10, 100, synth_get(SET_ARP_GATE), gate_cb);
    heading(x, 366, 480, "LATCH");
    kit_text(s_page, x, 400, &lv_font_montserrat_16, C_TEXT, "Keeps playing when you let go;\nthe next chord replaces it.");
    s_latch = lv_switch_create(s_page);
    lv_obj_set_pos(s_latch, x + 330, 402);
    lv_obj_set_size(s_latch, 72, 38);
    lv_obj_set_style_bg_color(s_latch, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s_latch, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(s_latch, 12);
    lv_obj_add_event_cb(s_latch, latch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    heading(x + 512, 366, 480, "TEMPO   the loop's: set it on the Loop page, or with Tap");
    s_tempo = kit_text(s_page, x + 512, 398, &lv_font_montserrat_22, C_TEXT, "");
    heading(x, 470, w, "PLAYING");
    s_now = kit_text(s_page, x, 500, &lv_font_montserrat_28, C_ACCENT, "");
    s_shown_note = -2;
    s_shown_bpm = -1;
    show();
    arp_ui_tick();
}

void arp_ui_button(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *b = kit_button(parent, x, y, w, h, "Arp", page_open, NULL);
    s_btn_lbl = lv_obj_get_child(b, 0);
}

bool arp_ui_is_open(void) { return s_page != NULL; }

void arp_ui_tick(void)
{
    if (s_btn_lbl) lv_obj_set_style_text_color(s_btn_lbl, lv_color_hex(synth_get(SET_ARP_MODE) != ARP_OFF ? C_ACCENT : C_TEXT), 0);
    if (!s_page) return;
    const unsigned c = synth_settings_changed();
    if (c != s_seen) { s_seen = c; show(); }
    const int bpm = (int)(looper_tempo() + 0.5f);
    if (bpm != s_shown_bpm) {
        char b[24];
        snprintf(b, sizeof(b), "%d BPM", bpm);
        lv_label_set_text(s_tempo, b);
        s_shown_bpm = bpm;
    }
    const int n = arp_note(), st = arp_step(), len = arp_length();
    if (n == s_shown_note && st == s_shown_step && len == s_shown_len) return;
    s_shown_note = n; s_shown_step = st; s_shown_len = len;
    if (synth_get(SET_ARP_MODE) == ARP_OFF) { lv_label_set_text(s_now, "Off: the keys play as usual"); return; }
    if (len <= 0 || n < 0) { lv_label_set_text(s_now, "Hold a chord"); return; }
    static const char *const nm[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    char b[48];
    snprintf(b, sizeof(b), "%s%d     step %d of %d", nm[n % 12], n / 12 - 1, st, len);
    lv_label_set_text(s_now, b);
}
