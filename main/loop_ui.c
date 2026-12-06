/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Loop page: the transport (Record, Play/Stop, Undo, Clear), where the loop is, what's in it (a
 * picture of its notes), and its settings (tempo, bars, beats, quantise, the metronome). The Loop
 * button on the main page shows the loop's state and opens it. */
#include "loop_ui.h"
#include "looper.h"
#include "loopfile.h"
#include "ui_kit.h"
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "nvs.h"
#endif

#define C_REC   0xD9534F                        /* recording */
#define C_PLAY  0x3E9B63                        /* playing */

static lv_obj_t *s_btn, *s_btn_lbl;             /* the main page's button */
static lv_obj_t *s_page, *s_state, *s_where, *s_info, *s_roll, *s_head;
static lv_obj_t *s_rec, *s_rec_dot, *s_play, *s_clear, *s_tempo_val, *s_tempo_sl, *s_bars, *s_beats, *s_quant, *s_metro, *s_click;
static lv_draw_buf_t *s_roll_buf;
static loop_event_t *s_copy;                    /* the recording, copied for drawing */
static unsigned s_drawn_version = ~0u;
static uint32_t s_drawn_length;
static uint32_t s_clear_armed_at;
static bool s_clear_armed;
static uint32_t s_taps[5];
static loop_state_t s_page_shown = (loop_state_t)-1;   /* the state the page's buttons show (-1: none yet) */
static int s_ntaps;

#define ROLL_X 16
#define ROLL_Y 118
#define ROLL_W 992
#define ROLL_H 176

/* ------------------------------------------------------------ the settings, kept in NVS */
#define LOOP_NVS_NS "sienna"
static bool s_dirty;
static uint32_t s_dirty_at;

static uint8_t s_saved[6];                      /* the settings as last saved or loaded */

static void settings_now(uint8_t v[6])
{
    v[0] = (uint8_t)(looper_tempo() + 0.5f);
    v[1] = (uint8_t)looper_bars();
    v[2] = (uint8_t)looper_beats();
    v[3] = (uint8_t)looper_quantise();
    v[4] = looper_metronome() ? 1 : 0;
    v[5] = (uint8_t)looper_click_level();
}

static void settings_changed(void) { s_dirty = true; s_dirty_at = lv_tick_get(); }

void loop_ui_load(void)
{
#ifdef ESP_PLATFORM
    uint8_t v[6];
    size_t n = sizeof(v);
    nvs_handle_t h;
    if (nvs_open(LOOP_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "loop", v, &n) == ESP_OK && n == sizeof(v)) {
        looper_set_tempo((float)v[0]);
        looper_set_bars(v[1]);
        looper_set_beats(v[2]);
        looper_set_quantise(v[3]);
        looper_set_metronome(v[4] != 0);
        looper_set_click_level(v[5]);
    }
    nvs_close(h);
#endif
    settings_now(s_saved);
}

static void save(void)
{
    s_dirty = false;
    uint8_t v[6];
    settings_now(v);
    memcpy(s_saved, v, sizeof(v));
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (nvs_open(LOOP_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "loop", v, sizeof(v));
    nvs_commit(h);
    nvs_close(h);
#endif
}

/* ------------------------------------------------------------ the picture of the loop's notes */
static void roll_draw(void)
{
    loop_status_t st;
    looper_status(&st);
    s_drawn_version = st.version;
    s_drawn_length = st.length;
    if (!s_copy) s_copy = lv_malloc(sizeof(loop_event_t) * LOOP_EVENTS);
    const int n = s_copy ? looper_copy(s_copy, LOOP_EVENTS) : 0;

    lv_canvas_fill_bg(s_roll, lv_color_hex(C_BG), LV_OPA_COVER);
    lv_layer_t layer;
    lv_canvas_init_layer(s_roll, &layer);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    const uint32_t len = st.length ? st.length : 1;
    const int beats = looper_beats(), bars = (int)(len / (uint32_t)(beats * LOOP_PPQ));
    for (int b = 0; b < bars * beats; b++) {    /* the beats, the bars brighter */
        const int x = (int)((int64_t)b * LOOP_PPQ * ROLL_W / len);
        d.bg_color = lv_color_hex(b % beats ? 0x1C2329 : C_LINE);
        lv_area_t a = { x, 0, x + (b % beats ? 0 : 1), ROLL_H - 1 };
        lv_draw_rect(&layer, &d, &a);
    }
    int lo = 127, hi = 0;                       /* the notes' range, at least an octave */
    for (int i = 0; i < n; i++)
        if ((s_copy[i].status & 0xF0) == MIDI_NOTE_ON && s_copy[i].d2 && (s_copy[i].status & 0x0F) != LOOP_DRUM_CHANNEL) {
            if (s_copy[i].d1 < lo) lo = s_copy[i].d1;
            if (s_copy[i].d1 > hi) hi = s_copy[i].d1;
        }
    if (lo <= hi) {
        if (hi - lo < 12) { int mid = (lo + hi) / 2; lo = mid - 6; hi = mid + 6; }
        lo -= 1; hi += 1;
        const float rowh = (float)ROLL_H / (float)(hi - lo + 1);
        int32_t start[128];
        uint8_t vel[128];
        for (int k = 0; k < 128; k++) start[k] = -1;
        for (int pass = 0; pass < 2; pass++)    /* twice round: a note on near the end, off after the top */
            for (int i = 0; i < n; i++) {
                const loop_event_t *e = &s_copy[i];
                if ((e->status & 0x0F) == LOOP_DRUM_CHANNEL) continue;   /* (the drums: below) */
                const int t = e->status & 0xF0, k = e->d1 & 127;
                if (t == MIDI_NOTE_ON && e->d2) { if (pass == 0) { start[k] = (int32_t)e->tick; vel[k] = e->d2; } }
                else if ((t == MIDI_NOTE_OFF || t == MIDI_NOTE_ON) && start[k] >= 0) {
                    uint32_t a0 = (uint32_t)start[k], a1 = e->tick;
                    start[k] = -1;
                    if (a1 < a0 && pass == 0) { start[k] = (int32_t)a0; continue; }   /* wraps: in the second pass */
                    d.bg_color = lv_color_hex(C_ACCENT);
                    d.bg_opa = (lv_opa_t)(120 + vel[k]);
                    d.radius = 2;
                    const int y = (int)((float)(hi - k) * rowh);
                    if (a1 < a0) {              /* round the end: two pieces */
                        lv_area_t r1 = { (int)((int64_t)a0 * ROLL_W / len), y, ROLL_W - 1, y + (int)rowh - 1 };
                        lv_area_t r2 = { 0, y, (int)((int64_t)a1 * ROLL_W / len), y + (int)rowh - 1 };
                        lv_draw_rect(&layer, &d, &r1);
                        lv_draw_rect(&layer, &d, &r2);
                    } else {
                        int x0 = (int)((int64_t)a0 * ROLL_W / len), x1 = (int)((int64_t)a1 * ROLL_W / len);
                        if (x1 < x0 + 2) x1 = x0 + 2;
                        lv_area_t r = { x0, y, x1, y + (int)(rowh > 3 ? rowh - 1 : rowh) };
                        lv_draw_rect(&layer, &d, &r);
                    }
                    d.bg_opa = LV_OPA_COVER;
                    d.radius = 0;
                }
            }
    }
    d.bg_color = lv_color_hex(C_OK);                /* the drum hits: short marks along the bottom */
    for (int i = 0; i < n; i++) {
        const loop_event_t *e = &s_copy[i];
        if ((e->status & 0x0F) != LOOP_DRUM_CHANNEL) continue;
        const int x = (int)((int64_t)e->tick * ROLL_W / len);
        d.bg_opa = (lv_opa_t)(120 + e->d2);
        lv_area_t a = { x, ROLL_H - 8, x + 2, ROLL_H - 1 };
        lv_draw_rect(&layer, &d, &a);
    }
    d.bg_opa = LV_OPA_COVER;
    lv_canvas_finish_layer(s_roll, &layer);
}

/* ------------------------------------------------------------ the controls */
static void show_settings(void)
{
    if (!s_page) return;
    char b[32];
    snprintf(b, sizeof(b), "%.0f BPM", (double)looper_tempo());
    lv_label_set_text(s_tempo_val, b);
    if (!lv_obj_has_state(s_tempo_sl, LV_STATE_PRESSED)) lv_slider_set_value(s_tempo_sl, (int)(looper_tempo() + 0.5f), LV_ANIM_OFF);
    snprintf(b, sizeof(b), "%d", looper_bars());
    lv_label_set_text(s_bars, b);
    snprintf(b, sizeof(b), "%d", looper_beats());
    lv_label_set_text(s_beats, b);
    static const char *q[3] = { "Off", "1/8", "1/16" };
    lv_label_set_text(s_quant, q[looper_quantise()]);
}

static void rec_cb(lv_event_t *e) { (void)e; looper_record(); }
static void play_cb(lv_event_t *e) { (void)e; looper_play_stop(); }
static void undo_cb(lv_event_t *e) { (void)e; looper_undo(); }
static void clear_cb(lv_event_t *e)
{
    (void)e;
    if (s_clear_armed && lv_tick_elaps(s_clear_armed_at) < 3000) {
        looper_clear();
        s_clear_armed = false;
        lv_label_set_text(lv_obj_get_child(s_clear, 0), "Clear");
        return;
    }
    s_clear_armed = true;
    s_clear_armed_at = lv_tick_get();
    lv_label_set_text(lv_obj_get_child(s_clear, 0), "Clear: sure?");
}

static void tempo_cb(lv_event_t *e)
{
    looper_set_tempo((float)lv_slider_get_value(lv_event_get_target_obj(e)));
    settings_changed();
    show_settings();
}

void loop_ui_tap(uint32_t now)                  /* the tempo from the last few taps */
{
    if (s_ntaps && now - s_taps[s_ntaps - 1] > 2000) s_ntaps = 0;
    if (s_ntaps == 5) { memmove(s_taps, s_taps + 1, 4 * sizeof(s_taps[0])); s_ntaps = 4; }
    s_taps[s_ntaps++] = now;
    if (s_ntaps < 2) return;
    const float ms = (float)(s_taps[s_ntaps - 1] - s_taps[0]) / (float)(s_ntaps - 1);
    if (ms < 1.0f) return;
    looper_set_tempo(60000.0f / ms);
    settings_changed();
    show_settings();
}

static void tap_cb(lv_event_t *e) { (void)e; loop_ui_tap(lv_tick_get()); }

static void bars_cb(lv_event_t *e)
{
    (void)e;
    const int b = looper_bars();
    looper_set_bars(b >= 8 ? 1 : b * 2);
    settings_changed();
    show_settings();
}

static void beats_cb(lv_event_t *e)
{
    (void)e;
    looper_set_beats(looper_beats() >= 7 ? 2 : looper_beats() + 1);
    settings_changed();
    show_settings();
}

static void quant_cb(lv_event_t *e)
{
    (void)e;
    looper_set_quantise((looper_quantise() + 1) % 3);
    settings_changed();
    show_settings();
}

static void metro_cb(lv_event_t *e)
{
    looper_set_metronome(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
    settings_changed();
}

static void click_cb(lv_event_t *e)
{
    looper_set_click_level(lv_slider_get_value(lv_event_get_target_obj(e)));
    settings_changed();
}

/* ------------------------------------------------------------ the loop on the card (loopfile.h) */
static void show_settings(void);
static lv_obj_t *s_note, *s_ov, *s_ta;
static char (*s_names)[LOOPFILE_NAME];
static char s_asked[LOOPFILE_NAME];             /* a name already on the card: ticked once, to save over it */
static void note(const char *t, bool warn)
{
    if (!s_note) return;
    lv_label_set_text(s_note, t);
    lv_obj_set_style_text_color(s_note, lv_color_hex(warn ? C_ACCENT : C_OK), 0);
}
static void ov_close(void) { if (s_ov) { lv_obj_delete(s_ov); s_ov = s_ta = NULL; } }
static void ov_cancel(lv_event_t *e) { (void)e; ov_close(); }
static lv_obj_t *ov_open(const char *title, const char *sub)
{
    ov_close();
    s_ov = kit_box(s_page, 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_ov, LV_OBJ_FLAG_CLICKABLE);
    kit_text(s_ov, 16, 16, &lv_font_montserrat_28, C_ACCENT, title);
    lv_obj_t *s = kit_text(s_ov, 16, 56, &lv_font_montserrat_16, C_DIM, sub);
    lv_obj_set_width(s, 860);
    kit_button(s_ov, 1024 - 12 - 120, 10, 120, 44, "Cancel", ov_cancel, NULL);
    return s;
}

static void save_done(lv_event_t *e)
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_CANCEL) { ov_close(); return; }
    if (c != LV_EVENT_READY) return;
    char name[LOOPFILE_NAME];
    snprintf(name, sizeof(name), "%s", lv_textarea_get_text(s_ta));
    if (loopfile_exists(name) && strcmp(name, s_asked)) {   /* already there: once more to save over it */
        snprintf(s_asked, sizeof(s_asked), "%s", name);
        lv_label_set_text(lv_obj_get_child(s_ov, 1), "That name is on the card already: the tick again saves over it.");
        lv_obj_set_style_text_color(lv_obj_get_child(s_ov, 1), lv_color_hex(C_ACCENT), 0);
        return;
    }
    char msg[96];
    const bool ok = loopfile_save(name, msg, sizeof(msg));
    ov_close();
    note(msg, !ok);
}
static void save_cb(lv_event_t *e)
{
    (void)e;
    loop_status_t st;
    looper_status(&st);
    if (!st.events) { note("Nothing recorded yet", true); return; }
    ov_open("SAVE THE LOOP", "As a MIDI file in sienna/Loops on the card (a DAW can open it). The tick saves; the cross doesn't.");
    s_asked[0] = 0;
    char name[LOOPFILE_NAME];
    for (int i = 1; i < 1000; i++) { snprintf(name, sizeof(name), "Loop %d", i); if (!loopfile_exists(name)) break; }
    s_ta = lv_textarea_create(s_ov);
    lv_obj_set_pos(s_ta, 212, 90);
    lv_obj_set_size(s_ta, 600, 56);
    lv_textarea_set_one_line(s_ta, true);
    lv_textarea_set_max_length(s_ta, 32);
    lv_obj_set_style_text_font(s_ta, &lv_font_montserrat_28, 0);
    lv_textarea_set_text(s_ta, name);
    lv_obj_t *kb = lv_keyboard_create(s_ov);
    lv_obj_set_size(kb, 1024, 420);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, s_ta);
    lv_obj_add_event_cb(kb, save_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, save_done, LV_EVENT_CANCEL, NULL);
}

static void file_tap(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    char msg[120];
    const bool ok = loopfile_load(s_names[i], msg, sizeof(msg));
    ov_close();
    note(msg, !ok);
    if (ok) { settings_changed(); show_settings(); }   /* (its bars, beats and tempo: shown and kept) */
}
static void open_cb(lv_event_t *e)
{
    (void)e;
    if (!s_names) s_names = lv_malloc(sizeof(*s_names) * LOOPFILE_MAX);
    const int n = s_names ? loopfile_list(s_names, LOOPFILE_MAX) : 0;
    char sub[120];
    if (n) snprintf(sub, sizeof(sub), "The .mid files in sienna/Loops: tap one to load it in place of the loop (and its tempo, bars and beats).");
    else snprintf(sub, sizeof(sub), "No .mid files in sienna/Loops on the card yet: Save puts the loop there, and a DAW's can go there too.");
    ov_open("OPEN A LOOP", sub);
    lv_obj_t *list = lv_obj_create(s_ov);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, 12, 90);
    lv_obj_set_size(list, 1000, 500);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    const int cw = (1000 - 3 * 8) / 4, ch = 50;
    for (int i = 0; i < n; i++) {
        lv_obj_t *bt = kit_button(list, (i % 4) * (cw + 8), (i / 4) * (ch + 6), cw, ch, s_names[i], file_tap, (void *)(intptr_t)i);
        lv_obj_t *l = lv_obj_get_child(bt, 0);
        lv_obj_set_width(l, cw - 16);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
}

static void done_cb(lv_event_t *e)
{
    (void)e;
    if (!s_page) return;
    lv_obj_delete(s_page);
    s_page = s_roll = s_head = s_state = s_where = s_info = NULL;   /* (all on the page) */
    s_note = s_ov = s_ta = NULL;
    if (s_roll_buf) { lv_draw_buf_destroy(s_roll_buf); s_roll_buf = NULL; }
    s_clear_armed = false;
}

/* a small tile: a name, a value, and a button that steps it on */
static lv_obj_t *step_tile(lv_obj_t *p, int x, int y, int w, const char *name, lv_event_cb_t cb)
{
    lv_obj_t *t = kit_box(p, x, y, w, 70, C_PANEL);
    lv_obj_set_style_radius(t, 8, 0);
    kit_text(t, 10, 6, &lv_font_montserrat_12, C_DIM, name);
    lv_obj_t *v = kit_text(t, 0, 4, &lv_font_montserrat_16, C_ACCENT, "");
    lv_obj_set_width(v, w - 10);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    kit_button(t, 10, 30, w - 20, 32, "Change", cb, NULL);
    return v;
}

static void page_open(lv_event_t *e)
{
    (void)e;
    if (s_page) return;
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = kit_text(s_page, 16, 16, &lv_font_montserrat_28, C_ACCENT, "LOOP");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    s_state = kit_text(s_page, 120, 22, &lv_font_montserrat_22, C_TEXT, "");
    s_where = kit_text(s_page, 420, 22, &lv_font_montserrat_22, C_TEXT, "");
    kit_button(s_page, 1024 - 12 - 120, 10, 120, 44, "Done", done_cb, NULL);
    kit_button(s_page, 1024 - 12 - 120 - 8 - 110, 10, 110, 44, "Save", save_cb, NULL);
    kit_button(s_page, 1024 - 12 - 120 - 8 - 110 - 8 - 110, 10, 110, 44, "Open", open_cb, NULL);
    s_note = kit_text(s_page, 16, 52, &lv_font_montserrat_12, C_OK, "");
    lv_obj_set_width(s_note, 640);
    lv_label_set_long_mode(s_note, LV_LABEL_LONG_DOT);
    s_info = kit_text(s_page, 16, 72, &lv_font_montserrat_16, C_DIM, "");
    lv_obj_set_width(s_info, 992);
    lv_label_set_long_mode(s_info, LV_LABEL_LONG_CLIP);

    /* the picture: the loop's notes across, beats and bars as lines, the playhead */
    lv_obj_t *frame = kit_box(s_page, ROLL_X - 2, ROLL_Y - 2, ROLL_W + 4, ROLL_H + 4, C_LINE);
    lv_obj_set_style_radius(frame, 4, 0);
    s_roll_buf = lv_draw_buf_create(ROLL_W, ROLL_H, LV_COLOR_FORMAT_RGB565, 0);
    s_roll = lv_canvas_create(s_page);
    lv_obj_set_pos(s_roll, ROLL_X, ROLL_Y);
    if (s_roll_buf) lv_canvas_set_draw_buf(s_roll, s_roll_buf);
    s_head = kit_box(s_page, ROLL_X, ROLL_Y, 2, ROLL_H, C_TEXT);
    s_drawn_version = ~0u;                      /* a new page: draw everything afresh */
    s_page_shown = (loop_state_t)-1;

    /* the transport */
    const int ty = 312;
    s_rec = kit_button(s_page, 16, ty, 232, 64, "Record", rec_cb, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(s_rec, 0), &lv_font_montserrat_22, 0);
    lv_obj_align(lv_obj_get_child(s_rec, 0), LV_ALIGN_LEFT_MID, 50, 0);
    s_rec_dot = kit_box(s_rec, 0, 0, 18, 18, C_REC);     /* a record button's red dot */
    lv_obj_set_style_radius(s_rec_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(s_rec_dot, LV_ALIGN_LEFT_MID, 16, 0);
    s_play = kit_button(s_page, 264, ty, 232, 64, LV_SYMBOL_PLAY "  Play", play_cb, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(s_play, 0), &lv_font_montserrat_22, 0);
    lv_obj_t *u = kit_button(s_page, 512, ty, 232, 64, "Undo last layer", undo_cb, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(u, 0), &lv_font_montserrat_16, 0);
    s_clear = kit_button(s_page, 760, ty, 248, 64, "Clear", clear_cb, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(s_clear, 0), &lv_font_montserrat_16, 0);

    /* the settings */
    const int sy = 396;
    lv_obj_t *tt = kit_box(s_page, 16, sy, 360, 70, C_PANEL);
    lv_obj_set_style_radius(tt, 8, 0);
    kit_text(tt, 10, 6, &lv_font_montserrat_12, C_DIM, "Tempo");
    s_tempo_val = kit_text(tt, 0, 4, &lv_font_montserrat_16, C_ACCENT, "");
    lv_obj_set_width(s_tempo_val, 270);
    lv_obj_set_style_text_align(s_tempo_val, LV_TEXT_ALIGN_RIGHT, 0);
    s_tempo_sl = kit_slider(tt, 14, 42, 256, 40, 240, (int)looper_tempo(), tempo_cb);
    kit_button(tt, 290, 10, 60, 50, "Tap", tap_cb, NULL);
    s_bars = step_tile(s_page, 392, sy, 140, "Bars", bars_cb);
    s_beats = step_tile(s_page, 544, sy, 140, "Beats to a bar", beats_cb);
    s_quant = step_tile(s_page, 696, sy, 140, "Quantise", quant_cb);

    lv_obj_t *mt = kit_box(s_page, 848, sy, 160, 70, C_PANEL);
    lv_obj_set_style_radius(mt, 8, 0);
    kit_text(mt, 10, 6, &lv_font_montserrat_12, C_DIM, "Metronome");
    s_metro = lv_switch_create(mt);
    lv_obj_set_pos(s_metro, 10, 28);
    lv_obj_set_size(s_metro, 64, 34);
    lv_obj_set_style_bg_color(s_metro, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s_metro, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (looper_metronome()) lv_obj_add_state(s_metro, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_metro, metro_cb, LV_EVENT_VALUE_CHANGED, NULL);
    kit_text(mt, 86, 30, &lv_font_montserrat_12, C_DIM, "Level");
    s_click = kit_slider(mt, 86, 50, 62, 0, 127, looper_click_level(), click_cb);

    lv_obj_t *n = kit_text(s_page, 16, 486, &lv_font_montserrat_12, C_DIM,
        "Record: one bar of count-in, then the first time round makes the loop; after that it plays. Record while it plays\n"
        "adds a layer on top, until you press Record again. Play on its own is a click track. Undo takes off the last layer.\n"
        "Quantise moves the notes you record to the nearest eighth or sixteenth. The loop keeps playing when this page is closed.\n"
        "Save keeps the loop as a MIDI file in sienna/Loops on the card (a DAW can open it); Open brings one back, a DAW's too.");
    lv_obj_set_style_text_line_space(n, 6, 0);
    show_settings();
    loop_ui_tick();
}

/* ------------------------------------------------------------ following the loop */
bool loop_ui_is_open(void) { return s_page != NULL; }

lv_obj_t *loop_ui_button(lv_obj_t *parent, int x, int y, int w, int h)
{
    s_btn = kit_button(parent, x, y, w, h, "Loop", page_open, NULL);
    s_btn_lbl = lv_obj_get_child(s_btn, 0);
    return s_btn;
}

void loop_ui_tick(void)
{
    loop_status_t st;
    looper_status(&st);
    static loop_state_t shown = (loop_state_t)-1;
    static int shown_beat = -1;
    const bool rec = st.state == LOOP_RECORDING || st.state == LOOP_OVERDUB || st.state == LOOP_COUNT_IN;
    if (s_btn && (st.state != shown || (st.state == LOOP_COUNT_IN && st.beat != shown_beat))) {
        char b[24];
        switch (st.state) {
        case LOOP_STOPPED: snprintf(b, sizeof(b), "Loop"); break;
        case LOOP_COUNT_IN: snprintf(b, sizeof(b), "Count %d", st.beat); break;
        case LOOP_RECORDING: snprintf(b, sizeof(b), "Recording"); break;
        case LOOP_OVERDUB: snprintf(b, sizeof(b), "Overdub"); break;
        case LOOP_PLAYING: snprintf(b, sizeof(b), LV_SYMBOL_PLAY " Loop"); break;
        }
        lv_label_set_text(s_btn_lbl, b);
        lv_obj_set_style_bg_color(s_btn, lv_color_hex(rec ? C_REC : st.state == LOOP_PLAYING ? C_PLAY : C_KEY), 0);
    }
    if (s_page) {
        static const char *names[] = { "Stopped", "Count-in", "Recording", "Playing", "Recording on top" };
        if (st.state != s_page_shown) {
            s_page_shown = st.state;
            lv_label_set_text(s_state, names[st.state]);
            lv_obj_set_style_text_color(s_state, lv_color_hex(rec ? C_REC : st.state == LOOP_PLAYING ? C_PLAY : C_TEXT), 0);
            lv_label_set_text(lv_obj_get_child(s_play, 0), st.state == LOOP_STOPPED ? LV_SYMBOL_PLAY "  Play" : LV_SYMBOL_STOP "  Stop");
            lv_obj_set_style_bg_color(s_rec, lv_color_hex(rec ? C_REC : C_KEY), 0);
            lv_obj_set_style_bg_color(s_rec_dot, lv_color_hex(rec ? C_TEXT : C_REC), 0);
            lv_label_set_text(lv_obj_get_child(s_rec, 0), st.state == LOOP_PLAYING ? "Record on top"
                                                          : st.state == LOOP_COUNT_IN ? "Cancel" : rec ? "Stop recording" : "Record");
        }
        char b[64];
        if (st.state == LOOP_COUNT_IN) snprintf(b, sizeof(b), "Count-in: %d", st.beat);
        else if (st.state == LOOP_STOPPED) snprintf(b, sizeof(b), "Bar 1 of %d", looper_bars());
        else snprintf(b, sizeof(b), "Bar %d of %d   Beat %d", st.bar, looper_bars(), st.beat);
        static char where_shown[64];
        if (strcmp(b, where_shown) || !lv_label_get_text(s_where)[0]) {
            snprintf(where_shown, sizeof(where_shown), "%s", b);
            lv_label_set_text(s_where, b);
        }
        int notes = 0;
        if (st.version != s_drawn_version || st.length != s_drawn_length) {
            roll_draw();
            for (int i = 0; s_copy && i < st.events; i++) notes += (s_copy[i].status & 0xF0) == MIDI_NOTE_ON && s_copy[i].d2;
            if (st.events >= LOOP_EVENTS) snprintf(b, sizeof(b), "%d notes in %d layer%s: full", notes, st.passes, st.passes == 1 ? "" : "s");
            else if (st.events) snprintf(b, sizeof(b), "%d note%s in %d layer%s", notes, notes == 1 ? "" : "s", st.passes, st.passes == 1 ? "" : "s");
            else snprintf(b, sizeof(b), "Empty: press Record to make a loop");
            lv_label_set_text(s_info, b);
        }
        const int x = st.state == LOOP_STOPPED || st.state == LOOP_COUNT_IN ? 0
                    : (int)((int64_t)st.tick * ROLL_W / (st.length ? st.length : 1));
        lv_obj_set_x(s_head, ROLL_X + x);
        if (s_clear_armed && lv_tick_elaps(s_clear_armed_at) >= 3000) {
            s_clear_armed = false;
            lv_label_set_text(lv_obj_get_child(s_clear, 0), "Clear");
        }
    }
    shown = st.state;
    shown_beat = st.beat;
    uint8_t now[6];                             /* a setting changed from elsewhere (the Steps page, the KeyLab) */
    settings_now(now);
    static uint8_t page_set[6];
    if (s_page && memcmp(now, page_set, sizeof(now))) {   /* ... and the page shows it */
        memcpy(page_set, now, sizeof(now));
        show_settings();
        if (looper_metronome() != lv_obj_has_state(s_metro, LV_STATE_CHECKED)) {
            if (looper_metronome()) lv_obj_add_state(s_metro, LV_STATE_CHECKED);
            else lv_obj_remove_state(s_metro, LV_STATE_CHECKED);
        }
    }
    if (!s_dirty && memcmp(now, s_saved, sizeof(now))) settings_changed();
    if (s_dirty && lv_tick_elaps(s_dirty_at) > 3000) save();
}
