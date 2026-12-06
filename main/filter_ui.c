/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Filter page (filter_ui.h): the filter of one part at a time (the part chosen on the main screen
 * when it opens), its type, nine settings on the KeyLab's nine knobs, and pictures of its response
 * and its envelope. The settings are kept in NVS, a couple of seconds after the last change. */
#include "filter_ui.h"
#include "filter.h"
#include "synth.h"
#include "ui_kit.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#ifdef ESP_PLATFORM
#include "nvs.h"
#endif

static const char *const PART_NAME[SYNTH_PARTS] = { "Keys", "Loop", "Steps" };
static const uint32_t PART_COLOUR[SYNTH_PARTS] = { C_ACCENT, C_BLUE, 0xC79BFF };   /* (as on the main screen) */

/* the knobs, in order, and what each works here */
static const uint8_t KNOB_CC[9] = { 74, 71, 76, 77, 93, 18, 19, 16, 17 };
static const uint8_t KNOB_P[9] = { FP_CUTOFF, FP_RESO, FP_ENV, FP_ATTACK, FP_DECAY, FP_SUSTAIN, FP_RELEASE, FP_KEY, FP_VEL };
static const char *const P_NAME[FP_COUNT] = { "Type", "Cutoff", "Resonance", "Amount", "Attack", "Decay", "Sustain",
                                              "Release", "Key tracking", "Velocity" };

static lv_obj_t *s_btn, *s_btn_lbl;             /* the main page's button */
static lv_obj_t *s_page, *s_tab[SYNTH_PARTS], *s_type[FILT_TYPES], *s_sl[FP_COUNT], *s_val[FP_COUNT];
static lv_obj_t *s_resp, *s_envl, *s_off_note;
static int s_part;                              /* the part on show */
static int s_followed;                          /* the main screen's part, as last seen (CC 24 moves it) */
#define GW 470
#define GH 150
#define RESP_N 64
static lv_point_precise_t s_rp[RESP_N], s_ep[24];

/* ------------------------------------------------------------ kept in NVS */
#define FILT_NVS_NS "sienna"
typedef struct { uint8_t format, spare[3]; uint8_t p[SYNTH_PARTS][FP_COUNT]; } stored_t;
static unsigned s_saved_changes, s_seen_changes;
static uint32_t s_changed_at;

void filter_ui_load(void)
{
#ifdef ESP_PLATFORM
    stored_t st;
    size_t n = sizeof(st);
    nvs_handle_t h;
    if (nvs_open(FILT_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "filter", &st, &n) == ESP_OK && n == sizeof(st) && st.format == 1)
            for (int pt = 0; pt < SYNTH_PARTS; pt++)
                for (int p = 0; p < FP_COUNT; p++) synth_filter_set(pt, p, st.p[pt][p]);
        nvs_close(h);
    }
#endif
    s_saved_changes = s_seen_changes = synth_filter_changes();
}

static void save(void)
{
    s_saved_changes = synth_filter_changes();
#ifdef ESP_PLATFORM
    stored_t st = { .format = 1 };
    for (int pt = 0; pt < SYNTH_PARTS; pt++)
        for (int p = 0; p < FP_COUNT; p++) st.p[pt][p] = (uint8_t)synth_filter_get(pt, p);
    nvs_handle_t h;
    if (nvs_open(FILT_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "filter", &st, sizeof(st));
    nvs_commit(h);
    nvs_close(h);
#endif
}

/* ------------------------------------------------------------ the pictures */
/* the response at rest (no envelope, C4), from the analogue prototype of each type, in dB */
static float response_db(const int *p, float hz)
{
    const float fc = filter_cutoff_hz(p[FP_CUTOFF]);
    const float w = hz / fc, w2 = w * w;
    const float k = 2.0f * (1.0f - 0.985f * (float)p[FP_RESO] / 127.0f), k0 = 1.41421356f;
    const float d = sqrtf((1.0f - w2) * (1.0f - w2) + k * k * w2);
    float m;
    switch (p[FP_TYPE]) {
    case FILT_LP24: m = 1.0f / (d * sqrtf((1.0f - w2) * (1.0f - w2) + k0 * k0 * w2)); break;
    case FILT_LP12: m = 1.0f / d; break;
    case FILT_BP:   m = k * w / d; break;
    case FILT_HP:   m = w2 / d; break;
    default:        m = 1.0f; break;
    }
    return 20.0f * log10f(m + 1e-9f);
}

static void draw(void)
{
    if (!s_page) return;
    int p[FP_COUNT];
    for (int i = 0; i < FP_COUNT; i++) p[i] = synth_filter_get(s_part, i);
    /* response: 20 Hz .. 20 kHz across, +24 .. -36 dB down */
    for (int i = 0; i < RESP_N; i++) {
        const float hz = 20.0f * powf(1000.0f, (float)i / (RESP_N - 1));
        float db = response_db(p, hz);
        if (db > 24.0f) db = 24.0f;
        if (db < -36.0f) db = -36.0f;
        s_rp[i].x = (lv_value_precise_t)(i * (GW - 1) / (RESP_N - 1));
        s_rp[i].y = (lv_value_precise_t)((24.0f - db) * (GH - 1) / 60.0f);
    }
    lv_line_set_points(s_resp, s_rp, RESP_N);
    /* the envelope: attack, decay to the sustain, a held part, the release (widths grow with the times) */
    const float wa = 8 + 100 * p[FP_ATTACK] / 127.0f, wd = 8 + 100 * p[FP_DECAY] / 127.0f, wr = 8 + 100 * p[FP_RELEASE] / 127.0f;
    const float s = p[FP_SUSTAIN] / 127.0f, hold = GW - wa - wd - wr;
    const bool down = p[FP_ENV] < 64;            /* (a negative amount: drawn falling) */
    int n = 0;
#define EP(px, pv) (s_ep[n].x = (lv_value_precise_t)(px), s_ep[n].y = (lv_value_precise_t)((down ? (pv) : 1.0f - (pv)) * (GH - 1)), n++)
    EP(0, 0.0f);
    EP(wa, 1.0f);
    for (int k = 1; k <= 8; k++) EP(wa + wd * k / 8.0f, s + (1.0f - s) * expf(-4.0f * k / 8.0f));
    EP(wa + wd + hold, s + (1.0f - s) * expf(-4.0f));
    for (int k = 1; k <= 8; k++) EP(wa + wd + hold + wr * k / 8.0f, (s + (1.0f - s) * expf(-4.0f)) * expf(-5.0f * k / 8.0f));
#undef EP
    lv_line_set_points(s_envl, s_ep, (uint32_t)n);
    const uint32_t col = PART_COLOUR[s_part];
    lv_obj_set_style_line_color(s_resp, lv_color_hex(col), 0);
    lv_obj_set_style_line_color(s_envl, lv_color_hex(col), 0);
    lv_obj_set_style_opa(s_resp, p[FP_TYPE] == FILT_OFF ? LV_OPA_40 : LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_envl, p[FP_TYPE] == FILT_OFF ? LV_OPA_40 : LV_OPA_COVER, 0);
}

/* ------------------------------------------------------------ the page */
static void show(void)
{
    if (!s_page) return;
    for (int k = 0; k < SYNTH_PARTS; k++) {
        lv_obj_set_style_bg_color(s_tab[k], lv_color_hex(k == s_part ? PART_COLOUR[k] : C_KEY), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_tab[k], 0), lv_color_hex(k == s_part ? C_BG : C_TEXT), 0);
    }
    const int type = synth_filter_get(s_part, FP_TYPE);
    for (int t = 0; t < FILT_TYPES; t++) {
        lv_obj_set_style_bg_color(s_type[t], lv_color_hex(t == type ? C_ACCENT : C_KEY), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_type[t], 0), lv_color_hex(t == type ? C_BG : C_TEXT), 0);
    }
    if (type == FILT_OFF) lv_obj_remove_flag(s_off_note, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_off_note, LV_OBJ_FLAG_HIDDEN);
    for (int p = 1; p < FP_COUNT; p++) {
        if (!s_sl[p]) continue;
        const int v = synth_filter_get(s_part, p);
        char b[24];
        filter_text(p, v, b, sizeof(b));
        lv_label_set_text(s_val[p], b);
        if (!lv_obj_has_state(s_sl[p], LV_STATE_PRESSED) && lv_slider_get_value(s_sl[p]) != v)
            lv_slider_set_value(s_sl[p], v, LV_ANIM_OFF);
    }
    draw();
}

static void changed(void) { s_changed_at = lv_tick_get(); show(); }

static void slider_cb(lv_event_t *e)
{
    const int p = (int)(intptr_t)lv_event_get_user_data(e);
    synth_filter_set(s_part, p, lv_slider_get_value(lv_event_get_target_obj(e)));
    changed();
}
static void type_cb(lv_event_t *e) { synth_filter_set(s_part, FP_TYPE, (int)(intptr_t)lv_event_get_user_data(e)); changed(); }
static void tab_cb(lv_event_t *e) { s_part = (int)(intptr_t)lv_event_get_user_data(e); show(); }

static void control(lv_obj_t *pg, int p, int x, int y, int knob)
{
    char b[40];
    snprintf(b, sizeof(b), "%s", P_NAME[p]);
    lv_obj_t *l = kit_text(pg, x, y, &lv_font_montserrat_16, C_TEXT, b);
    lv_obj_update_layout(l);
    snprintf(b, sizeof(b), "K%d", knob);
    kit_text(pg, x + lv_obj_get_width(l) + 8, y + 3, &lv_font_montserrat_12, C_DIM, b);
    s_val[p] = kit_text(pg, x, y, &lv_font_montserrat_16, C_ACCENT, "");
    lv_obj_set_width(s_val[p], 226);
    lv_obj_set_style_text_align(s_val[p], LV_TEXT_ALIGN_RIGHT, 0);
    s_sl[p] = kit_slider(pg, x + 6, y + 30, 214, 0, 127, synth_filter_get(s_part, p), slider_cb);
    lv_obj_remove_event_cb(s_sl[p], slider_cb);         /* (kit_slider() adds it without the parameter) */
    lv_obj_add_event_cb(s_sl[p], slider_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)p);
}

static void heading(lv_obj_t *pg, int x, int y, int w, const char *t)
{
    kit_text(pg, x, y, &lv_font_montserrat_12, C_DIM, t);
    kit_box(pg, x, y + 18, w, 1, C_LINE);
}

static lv_obj_t *graph(lv_obj_t *pg, int x, int y)
{
    lv_obj_t *box = kit_box(pg, x, y, GW + 16, GH + 16, C_PANEL);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_t *ln = lv_line_create(box);
    lv_obj_set_pos(ln, 8, 8);
    lv_obj_set_style_line_width(ln, 3, 0);
    lv_obj_set_style_line_rounded(ln, true, 0);
    return ln;
}

static void done_cb(lv_event_t *e)
{
    (void)e;
    synth_knobs_elsewhere(false);                   /* the knobs are the sound controls' again */
    lv_obj_delete(s_page);
    s_page = s_resp = s_envl = s_off_note = NULL;
    memset(s_tab, 0, sizeof(s_tab));
    memset(s_type, 0, sizeof(s_type));
    memset(s_sl, 0, sizeof(s_sl));
    memset(s_val, 0, sizeof(s_val));
}

static void page_open(lv_event_t *e)
{
    (void)e;
    if (s_page) return;
    s_part = s_followed = synth_selected_part();
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_t *t = kit_text(s_page, 16, 16, &lv_font_montserrat_28, C_ACCENT, "FILTER");
    lv_obj_set_style_text_letter_space(t, 3, 0);
    for (int k = 0; k < SYNTH_PARTS; k++)
        s_tab[k] = kit_button(s_page, 200 + k * 120, 12, 110, 44, PART_NAME[k], tab_cb, (void *)(intptr_t)k);
    kit_button(s_page, 1024 - 12 - 120, 10, 120, 44, "Done", done_cb, NULL);
    kit_text(s_page, 16, 66, &lv_font_montserrat_12, C_DIM,
             "Each note has a filter of its own, after its operators. Each part has its own settings. "
             "While this page is open, the KeyLab's knobs work it.");

    heading(s_page, 16, 92, 478, "TYPE");
    for (int k = 0; k < FILT_TYPES; k++) {
        char b[16];
        filter_text(FP_TYPE, k, b, sizeof(b));
        s_type[k] = kit_button(s_page, 16 + k * 98, 118, 90, 40, b, type_cb, (void *)(intptr_t)k);
    }
    s_off_note = kit_text(s_page, 16, 164, &lv_font_montserrat_12, C_DIM, "Off: the sound as the DX7 makes it. Choose a type to hear the filter.");

    heading(s_page, 16, 188, 226, "FILTER");
    control(s_page, FP_CUTOFF, 16, 218, 1);
    control(s_page, FP_RESO, 16, 288, 2);
    control(s_page, FP_KEY, 16, 358, 8);
    control(s_page, FP_VEL, 16, 428, 9);
    heading(s_page, 268, 188, 226, "ENVELOPE");
    control(s_page, FP_ENV, 268, 218, 3);
    control(s_page, FP_ATTACK, 268, 288, 4);
    control(s_page, FP_DECAY, 268, 358, 5);
    control(s_page, FP_SUSTAIN, 268, 428, 6);
    control(s_page, FP_RELEASE, 268, 498, 7);

    heading(s_page, 522, 92, GW + 16, "RESPONSE   20 Hz to 20 kHz, at C4 with the envelope at rest");
    s_resp = graph(s_page, 522, 118);
    lv_obj_t *z = kit_box(lv_obj_get_parent(s_resp), 8, 8 + 24 * (GH - 1) / 60, GW, 1, C_LINE);   /* 0 dB */
    lv_obj_move_to_index(z, 0);
    kit_text(lv_obj_get_parent(s_resp), GW - 30, 8 + 24 * (GH - 1) / 60 - 16, &lv_font_montserrat_12, C_DIM, "0 dB");
    heading(s_page, 522, 312, GW + 16, "ENVELOPE   attack, decay to sustain, release");
    s_envl = graph(s_page, 522, 338);
    kit_text(s_page, 522, 520, &lv_font_montserrat_12, C_DIM,
             "Amount moves the cutoff up to 6 octaves either way (the centre is none).\n"
             "Velocity: how much playing harder opens the envelope.");
    synth_knobs_elsewhere(true);                    /* the knobs are this page's now */
    show();
}

/* ------------------------------------------------------------ outside */
void filter_ui_button(lv_obj_t *parent, int x, int y, int w, int h)
{
    s_btn = kit_button(parent, x, y, w, h, "Filter", page_open, NULL);
    s_btn_lbl = lv_obj_get_child(s_btn, 0);
}

bool filter_ui_is_open(void) { return s_page != NULL; }

bool filter_ui_control(int cc, int v)
{
    if (!s_page) return false;
    for (int k = 0; k < 9; k++) {
        if (KNOB_CC[k] != cc) continue;
        synth_filter_set(s_part, KNOB_P[k], v);
        changed();
        return true;
    }
    return false;
}

void filter_ui_tick(void)
{
    const unsigned c = synth_filter_changes();
    if (c != s_seen_changes) {
        s_seen_changes = c;
        s_changed_at = lv_tick_get();
        if (s_page) show();                     /* (changed from elsewhere too: a new sound, a performance) */
    }
    if (c != s_saved_changes && lv_tick_elaps(s_changed_at) > 2000) save();
    const int sel = synth_selected_part();
    if (s_page && sel != s_followed) { s_followed = s_part = sel; show(); }   /* (the KeyLab's part button) */
    if (s_btn_lbl) {                                /* the button lit while the chosen part's filter is on */
        const bool on = synth_filter_get(sel, FP_TYPE) != FILT_OFF;
        lv_obj_set_style_text_color(s_btn_lbl, lv_color_hex(on ? C_ACCENT : C_TEXT), 0);
    }
}
