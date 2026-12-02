/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The screen: see ui.h. Everything here runs on the screen's (LVGL's) task, apart from ui_midi(). */
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include "lvgl.h"
#include "board.h"
#include "usb_midi.h"
#include "audio_out.h"
#include "synth.h"
#include "sd.h"
#include "fm.h"
#include "patches.h"
#include "bank.h"
#include "syx.h"
#include <stdlib.h>
#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define APP_VERSION() (esp_app_get_description()->version)
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()   taskENTER_CRITICAL(&s_mux)
#define UNLOCK() taskEXIT_CRITICAL(&s_mux)
/* A watchdog for the screen. If its task stops running (no refresh for 4 s), another task writes
 * every task's state and CPU use to the log, so a frozen screen says what it's waiting for. */
static volatile uint32_t s_ui_beat;
static void ui_watch_task(void *arg)
{
    (void)arg;
    uint32_t last = 0;
    int still = 0;
    bool told = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint32_t b = s_ui_beat;
        if (b != last) {
            if (told) ESP_LOGW("ui", "the screen is running again");
            last = b; still = 0; told = false;
            continue;
        }
        if (++still < 4 || told) continue;
        told = true;
        ESP_LOGE("ui", "the screen has stopped (no refresh for %d s); the tasks:", still);
        char *buf = heap_caps_malloc(3072, MALLOC_CAP_SPIRAM);
        if (buf) {
            vTaskList(buf);
            printf("Name          State Prio Stack  # Core\n%s\n", buf);
            vTaskGetRunTimeStats(buf);
            printf("Task            Run time     %%\n%s\n", buf);
            heap_caps_free(buf);
        }
    }
}
#define UI_BEAT() (s_ui_beat++)
#else
#define APP_VERSION() "0.1"
#define LOCK()
#define UNLOCK()
#define UI_BEAT()
#endif

#define KEY_LO 36                               /* C2 ... */
#define KEY_HI 96                               /* ... C7: the KeyLab 49's range, with an octave to spare */

/* ------------------------------------------------------------ what the keyboard has sent */
typedef struct {
    uint8_t vel[128];                           /* held notes' velocities, 0 = up */
    int bend;                                   /* -8192 .. 8191 */
    uint8_t mod, pedal;
    uint8_t volume;                             /* CC 7 or fader 9 (CC 85), for the slider */
    unsigned vol_moves;                         /* goes up when it moves */
    int program;                                /* a program change waiting for the screen, -1 none */
    unsigned changes;                           /* goes up with every message */
} mon_t;

static mon_t s_m;                               /* written by the USB task, under the lock */

void ui_midi(const midi_msg_t *m)
{
    if (m->status >= 0xF8 || m->cable != 0) return;   /* clock, and the KeyLab's DAW port */
    LOCK();
    switch (MIDI_TYPE(m)) {
    case MIDI_NOTE_ON:
        if (m->d2) { s_m.vel[m->d1] = m->d2; break; }
        __attribute__((fallthrough));
    case MIDI_NOTE_OFF:
        s_m.vel[m->d1] = 0;
        break;
    case MIDI_CC:
        if (m->d1 == 1) s_m.mod = m->d2;
        else if (m->d1 == 64) s_m.pedal = m->d2;
        else if (m->d1 == 7 || m->d1 == 85) { s_m.volume = m->d2; s_m.vol_moves++; }
        else if (m->d1 == 120 || m->d1 == 123) memset(s_m.vel, 0, sizeof(s_m.vel));
        break;
    case MIDI_BEND:
        s_m.bend = ((m->d2 << 7) | m->d1) - 8192;
        break;
    case MIDI_PROGRAM:
        s_m.program = m->d1;
        break;
    }
    s_m.changes++;
    UNLOCK();
}

/* ------------------------------------------------------------ building blocks */
#define C_BG      0x101418
#define C_PANEL   0x1A2026
#define C_LINE    0x2C343C
#define C_KEY     0x262D34
#define C_TEXT    0xE6EAEE
#define C_DIM     0x8A949E
#define C_ACCENT  0xE8794A                     /* sienna */
#define C_OK      0x4CD08A
#define C_BLUE    0x6AB7FF

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, int x, int y, const lv_font_t *f, uint32_t col, const char *s)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, s);
    return l;
}

static lv_obj_t *centred(lv_obj_t *parent, int y, int w, const lv_font_t *f, uint32_t col, const char *s)
{
    lv_obj_t *l = text(parent, 0, y, f, col, s);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    return l;
}

static lv_obj_t *bar(lv_obj_t *parent, int x, int y, int w, int h, int lo, int hi, uint32_t col)
{
    lv_obj_t *b = lv_bar_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_bar_set_range(b, lo, hi);
    lv_obj_set_style_radius(b, 3, 0);
    lv_obj_set_style_radius(b, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), LV_PART_INDICATOR);
    lv_obj_set_style_anim_duration(b, 0, 0);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    return b;
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, const char *label, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_KEY), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_LINE), LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C_TEXT), 0);
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, arg);
    return b;
}

static lv_obj_t *slider(lv_obj_t *parent, int x, int y, int w, int lo, int hi, int v, lv_event_cb_t cb)
{
    lv_obj_t *s = lv_slider_create(parent);
    lv_obj_set_pos(s, x, y);
    lv_obj_set_size(s, w, 14);
    lv_slider_set_range(s, lo, hi);
    lv_slider_set_value(s, v, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_ext_click_area(s, 16);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return s;
}

/* a panel with a heading, and room for two lines of text */
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, const char *title, lv_obj_t **line1, lv_obj_t **line2)
{
    lv_obj_t *p = box(parent, x, y, w, h, C_PANEL);
    lv_obj_set_style_radius(p, 10, 0);
    text(p, 16, 12, &lv_font_montserrat_12, C_DIM, title);
    *line1 = text(p, 16, 34, &lv_font_montserrat_22, C_TEXT, "");
    lv_obj_set_width(*line1, w - 32);
    lv_label_set_long_mode(*line1, LV_LABEL_LONG_DOT);
    *line2 = text(p, 16, 66, &lv_font_montserrat_16, C_DIM, "");
    lv_obj_set_width(*line2, w - 32);
    lv_label_set_long_mode(*line2, LV_LABEL_LONG_DOT);
    return p;
}

/* ------------------------------------------------------------ the keyboard picture */
static lv_obj_t *s_key[128];
static uint8_t s_shown_vel[128];

static bool is_black(int n) { int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }

static const char *note_name(int n, char *buf, size_t cap)
{
    static const char *names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    snprintf(buf, cap, "%s%d", names[n % 12], n / 12 - 1);      /* MIDI 60 = C4 */
    return buf;
}

static void key_colour(int n, uint8_t vel)
{
    if (!s_key[n]) return;
    uint32_t c = vel ? C_ACCENT : is_black(n) ? 0x15181B : 0xF2F2EE;
    lv_obj_set_style_bg_color(s_key[n], lv_color_hex(c), 0);
    lv_obj_set_style_bg_opa(s_key[n], vel ? (lv_opa_t)(130 + vel) : LV_OPA_COVER, 0);   /* brighter for harder */
}

static void build_keyboard(lv_obj_t *scr, int x, int y0, int w, int h)
{
    int whites = 0;
    for (int n = KEY_LO; n <= KEY_HI; n++) whites += !is_black(n);
    const int kw = (w - 4) / whites, left = x + (w - kw * whites) / 2, bw = kw * 6 / 10, bh = h * 6 / 10;
    lv_obj_t *kbd = box(scr, left - 2, y0 - 2, kw * whites + 4, h + 4, 0x000000);
    int wx = 0;
    for (int n = KEY_LO; n <= KEY_HI; n++)          /* white keys first, so the black ones sit on top */
        if (!is_black(n)) {
            s_key[n] = box(kbd, 2 + wx * kw, 2, kw - 2, h, 0xF2F2EE);
            lv_obj_set_style_radius(s_key[n], 3, 0);
            if (n % 12 == 0) {
                char nn[8];
                centred(s_key[n], h - 18, kw - 2, &lv_font_montserrat_12, 0x60666C, note_name(n, nn, sizeof(nn)));
            }
            wx++;
        }
    wx = 0;
    for (int n = KEY_LO; n <= KEY_HI; n++) {
        if (!is_black(n)) { wx++; continue; }
        s_key[n] = box(kbd, 2 + wx * kw - bw / 2 - 1, 2, bw, bh, 0x15181B);
        lv_obj_set_style_radius(s_key[n], 2, 0);
    }
}

/* ------------------------------------------------------------ the microSD card */
static lv_obj_t *s_sd1, *s_sd2;

/* ------------------------------------------------------------ the name, at start-up */
static lv_obj_t *s_splash;
static void splash_gone(lv_timer_t *t)
{
    (void)t;
    if (s_splash) { lv_obj_delete_async(s_splash); s_splash = NULL; }
}
static void splash_tap(lv_event_t *e) { (void)e; splash_gone(NULL); }
static void splash_fade(lv_timer_t *t)
{
    (void)t;
    if (s_splash) lv_obj_fade_out(s_splash, 400, 0);
    lv_timer_t *g = lv_timer_create(splash_gone, 450, NULL);
    lv_timer_set_repeat_count(g, 1);
}
static void build_splash(void)
{
    s_splash = box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_splash, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_splash, splash_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_t *name = lv_label_create(s_splash);
    lv_label_set_text(name, "SIENNA 16");
    lv_obj_set_style_text_font(name, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_text_letter_space(name, 4, 0);
    lv_obj_set_style_transform_scale(name, 3 * 256, 0);         /* three times the largest font */
    lv_obj_update_layout(name);
    lv_obj_set_style_transform_pivot_x(name, lv_obj_get_width(name) / 2, 0);
    lv_obj_set_style_transform_pivot_y(name, lv_obj_get_height(name) / 2, 0);
    lv_obj_align(name, LV_ALIGN_CENTER, 0, -60);
    box(s_splash, 312, 330, 400, 3, C_ACCENT);                  /* a sienna rule */
    lv_obj_t *sub = lv_label_create(s_splash);
    lv_label_set_text(sub, "FM synthesiser");
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(C_TEXT), 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 70);
    char b[64];
    snprintf(b, sizeof(b), "S. Rae   |   2026   |   version %s", APP_VERSION());
    lv_obj_t *by = lv_label_create(s_splash);
    lv_label_set_text(by, b);
    lv_obj_set_style_text_font(by, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(by, lv_color_hex(C_DIM), 0);
    lv_obj_align(by, LV_ALIGN_CENTER, 0, 110);
    lv_timer_t *t = lv_timer_create(splash_fade, 2200, NULL);
    lv_timer_set_repeat_count(t, 1);
}

/* ------------------------------------------------------------ the patch: a voice from a bank (steps 2 and 3)
 * s_bank / s_patch: the bank (0 = built-in, then the card's .syx files) and the voice in it that's
 * playing. The browser looks at another bank (s_view) without changing the sound until a voice in
 * it is tapped. The choice is kept in NVS a few seconds after it last changes, and comes back at
 * start-up. */
static bank_t *s_cur, *s_viewed;                /* in PSRAM: about 5 KB each */
static int s_bank, s_patch, s_view = -1;
static uint8_t s_voice[FM_VOICE_SIZE];
static bool s_voice_waiting;                    /* chosen, but not yet taken by the synth */
static lv_obj_t *s_pname, *s_pnum, *s_palg, *s_bname, *s_op_role[FM_OPS], *s_op_freq[FM_OPS], *s_op_lvl[FM_OPS], *s_op_box[FM_OPS];
static lv_timer_t *s_save_timer;

static void *ps_alloc(size_t n)
{
#ifdef ESP_PLATFORM
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
#else
    void *p = malloc(n);
#endif
    if (p) memset(p, 0, n);
    return p;
}

#ifdef ESP_PLATFORM
#define NVS_NS "sienna"
static void save_choice(lv_timer_t *t)
{
    (void)t;
    s_save_timer = NULL;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "bank", bank_path(s_bank));
    nvs_set_u8(h, "voice", (uint8_t)s_patch);
    nvs_commit(h);
    nvs_close(h);
}
static void load_choice(char *path, size_t cap, int *voice)
{
    nvs_handle_t h;
    path[0] = 0;
    *voice = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = cap;
    if (nvs_get_str(h, "bank", path, &n) != ESP_OK) path[0] = 0;
    uint8_t v;
    if (nvs_get_u8(h, "voice", &v) == ESP_OK) *voice = v;
    nvs_close(h);
}
#else
static void save_choice(lv_timer_t *t) { (void)t; s_save_timer = NULL; }
static void load_choice(char *path, size_t cap, int *voice) { (void)cap; path[0] = 0; *voice = 0; }
#endif

static void save_later(void)
{
    if (s_save_timer) lv_timer_reset(s_save_timer);
    else {
        s_save_timer = lv_timer_create(save_choice, 3000, NULL);
        lv_timer_set_repeat_count(s_save_timer, 1);
    }
}

static void op_freq_text(const uint8_t *v, int op, char *b, size_t cap)
{
    const uint8_t *o = v + fm_op_offset(op, 0);
    if (o[FM_OP_MODE]) {
        double hz = pow(10.0, (o[FM_OP_FC] & 3) + o[FM_OP_FF] * 0.01);
        if (hz >= 1000) snprintf(b, cap, "%.2f kHz", hz / 1000);
        else snprintf(b, cap, "%.*f Hz", hz < 10 ? 2 : hz < 100 ? 1 : 0, hz);
    } else {
        double r = (o[FM_OP_FC] ? o[FM_OP_FC] : 0.5) * (1 + o[FM_OP_FF] * 0.01);
        snprintf(b, cap, "x %.2f", r);
    }
    int d = o[FM_OP_DET] - 7;
    if (d) snprintf(b + strlen(b), cap - strlen(b), "  %+d", d);
}

static void show_patch(void)
{
    char b[48];
    fm_patch_name(s_voice, b, sizeof(b));
    lv_label_set_text(s_pname, b[0] ? b : "(no name)");
    if (s_cur->problem[0] && s_cur->info.kind == SYX_BANK) snprintf(b, sizeof(b), "%d / %d    %s", s_patch + 1, s_cur->voices, "checksum off");
    else snprintf(b, sizeof(b), "%d / %d", s_patch + 1, s_cur->voices);
    lv_label_set_text(s_pnum, b);
    lv_label_set_text(s_bname, bank_name(s_bank));
    const int alg = s_voice[FM_ALG] & 31;
    int c = 0;
    for (int op = 1; op <= FM_OPS; op++) c += fm_alg_carrier(alg, op);
    snprintf(b, sizeof(b), "Algorithm %d   Feedback %d   %d carrier%s", alg + 1, s_voice[FM_FB] & 7, c, c == 1 ? "" : "s");
    lv_label_set_text(s_palg, b);
    for (int op = 1; op <= FM_OPS; op++) {
        const bool car = fm_alg_carrier(alg, op);
        const int ol = s_voice[fm_op_offset(op, FM_OP_OL)];
        if (car) snprintf(b, sizeof(b), "OP%d  carrier", op);
        else {
            unsigned targets = 0;                       /* which operators it modulates */
            for (int t = 1; t <= FM_OPS; t++) if (fm_alg_mods(alg, t) & (1u << (op - 1))) targets |= 1u << t;
            int n = snprintf(b, sizeof(b), "OP%d  to", op);
            for (int t = 1; t <= FM_OPS; t++) if (targets & (1u << t)) n += snprintf(b + n, sizeof(b) - n, " %d", t);
        }
        if (fm_alg_fb_op(alg) == op && (s_voice[FM_FB] & 7)) snprintf(b + strlen(b), sizeof(b) - strlen(b), fm_alg_fb_src(alg) == op ? "  fb" : "  fb loop");
        lv_label_set_text(s_op_role[op - 1], b);
        op_freq_text(s_voice, op, b, sizeof(b));
        lv_label_set_text(s_op_freq[op - 1], b);
        snprintf(b, sizeof(b), "%d", ol);
        lv_label_set_text(s_op_lvl[op - 1], b);
        lv_obj_set_style_border_color(s_op_box[op - 1], lv_color_hex(car ? C_ACCENT : C_LINE), 0);
        lv_obj_set_style_text_color(s_op_lvl[op - 1], lv_color_hex(ol ? (car ? C_ACCENT : C_TEXT) : C_DIM), 0);
    }
}

static void choose_voice(int i)
{
    const int n = s_cur->voices > 0 ? s_cur->voices : 1;
    s_patch = ((i % n) + n) % n;
    memcpy(s_voice, s_cur->voice[s_patch], FM_VOICE_SIZE);
    s_voice_waiting = !synth_set_patch(s_voice);
    show_patch();
    save_later();
}

/* Make bank i the one playing, with voice v. False (and nothing changed) if it can't be read. */
static bool set_bank(int i, int v)
{
    if (i == s_view && s_viewed->voices) memcpy(s_cur, s_viewed, sizeof(bank_t));   /* already read */
    else if (!bank_load(i, s_cur) || !s_cur->voices) {
        bank_load(s_bank, s_cur);               /* put back the one that was playing */
        return false;
    }
    s_bank = i;
    choose_voice(v);
    return true;
}

static void step_patch(lv_event_t *e) { choose_voice(s_patch + (int)(intptr_t)lv_event_get_user_data(e)); }

/* the next bank that can be read, that way */
static void step_bank(lv_event_t *e)
{
    const int d = (int)(intptr_t)lv_event_get_user_data(e), n = bank_count();
    for (int k = 1; k < n; k++)
        if (set_bank(((s_bank + d * k) % n + n) % n, 0)) return;
}

/* the card: look again, and keep to the bank playing if it's still there */
static void show_card(bool found, const char *msg)
{
    char b[64];
    lv_label_set_text(s_sd1, found ? "Card found" : msg);
    lv_obj_set_style_text_color(s_sd1, lv_color_hex(found ? C_OK : C_ACCENT), 0);
    int n = bank_count() - 1;
    if (!found) snprintf(b, sizeof(b), "Put in a FAT card, then Check");
    else if (!n) snprintf(b, sizeof(b), "No .syx banks on it yet");
    else snprintf(b, sizeof(b), "%d bank%s found", n, n == 1 ? "" : "s");
    lv_label_set_text(s_sd2, b);
}

static void check_card(lv_event_t *e)
{
    (void)e;
    char path[200], msg[64];
    snprintf(path, sizeof(path), "%s", bank_path(s_bank));
    bool found = bank_scan(msg, sizeof(msg)) > 0 || strcmp(msg, "0 banks") == 0;
    show_card(found, msg);
    s_view = -1;
    int i = bank_find(path);
    if (i != s_bank && !set_bank(i < 0 ? 0 : i, i < 0 ? 0 : s_patch)) set_bank(0, 0);
    else if (i == s_bank) show_patch();
}

/* ------------------------------------------------------------ the bank browser (step 3)
 * Full screen: the banks down the left, the chosen bank's voices on the right. Tapping a bank shows
 * its voices; tapping a voice plays it (and makes that bank the one playing). The keyboard plays
 * all the while, so voices can be tried one after another. */
#define GRID_COLS 4
static lv_obj_t *s_browser, *s_blist, *s_vhead, *s_vbtn[SYX_BANK_VOICES], **s_bbtn;

static void style_pick(lv_obj_t *b, bool picked)
{
    lv_obj_set_style_bg_color(b, lv_color_hex(picked ? C_ACCENT : C_KEY), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(picked ? 0x101418 : C_TEXT), 0);
}

static void browser_show(void)
{
    char b[96];
    const int n = bank_count();
    for (int i = 0; i < n && s_bbtn; i++) style_pick(s_bbtn[i], i == s_view);
    const bool ok = s_viewed->voices > 0;
    if (!ok) snprintf(b, sizeof(b), "%s:  %s", bank_name(s_view), s_viewed->problem);
    else if (s_viewed->problem[0]) snprintf(b, sizeof(b), "%s  (%d voice%s; %s)", bank_name(s_view), s_viewed->voices, s_viewed->voices == 1 ? "" : "s", s_viewed->problem);
    else snprintf(b, sizeof(b), "%s  (%d voice%s)", bank_name(s_view), s_viewed->voices, s_viewed->voices == 1 ? "" : "s");
    lv_label_set_text(s_vhead, b);
    lv_obj_set_style_text_color(s_vhead, lv_color_hex(ok ? C_TEXT : C_ACCENT), 0);
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        if (k >= s_viewed->voices) { lv_obj_add_flag(s_vbtn[k], LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(s_vbtn[k], LV_OBJ_FLAG_HIDDEN);
        char nm[16];
        fm_patch_name(s_viewed->voice[k], nm, sizeof(nm));
        snprintf(b, sizeof(b), "%2d  %s", k + 1, nm);
        lv_label_set_text(lv_obj_get_child(s_vbtn[k], 0), b);
        style_pick(s_vbtn[k], s_view == s_bank && k == s_patch);
    }
}

static void view_bank(int i)
{
    s_view = i;
    bank_load(i, s_viewed);
    browser_show();
}

static void bank_tap(lv_event_t *e) { view_bank((int)(intptr_t)lv_event_get_user_data(e)); }

static void voice_tap(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_view != s_bank) {
        memcpy(s_cur, s_viewed, sizeof(bank_t));
        s_bank = s_view;
    }
    choose_voice(k);
    browser_show();
}

static void browser_close(lv_event_t *e)
{
    (void)e;
    if (!s_browser) return;
    lv_obj_delete(s_browser);
    s_browser = NULL;
    free(s_bbtn);
    s_bbtn = NULL;
}

static void browser_open(lv_event_t *e)
{
    (void)e;
    if (s_browser) return;
    s_browser = box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_browser, LV_OBJ_FLAG_CLICKABLE);      /* nothing underneath is touched */
    lv_obj_t *t = text(s_browser, 16, 16, &lv_font_montserrat_28, C_ACCENT, "PATCH BANKS");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    char b[64];
    const int n = bank_count();
    snprintf(b, sizeof(b), "%d bank%s on the card, and the built-in sounds", n - 1, n - 1 == 1 ? "" : "s");
    text(s_browser, 280, 24, &lv_font_montserrat_16, C_DIM, b);
    button(s_browser, 1024 - 12 - 120, 10, 120, 44, "Done", browser_close, NULL);

    s_blist = lv_obj_create(s_browser);                     /* the banks: a scrolling column */
    lv_obj_remove_style_all(s_blist);
    lv_obj_set_pos(s_blist, 12, 66);
    lv_obj_set_size(s_blist, 330, 600 - 66 - 12);
    lv_obj_set_flex_flow(s_blist, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_blist, 6, 0);
    lv_obj_set_style_pad_right(s_blist, 10, 0);
    lv_obj_set_scrollbar_mode(s_blist, LV_SCROLLBAR_MODE_ACTIVE);
    s_bbtn = calloc((size_t)n, sizeof(lv_obj_t *));
    for (int i = 0; i < n && s_bbtn; i++) {
        lv_obj_t *bt = button(s_blist, 0, 0, 316, 46, "", bank_tap, (void *)(intptr_t)i);
        lv_obj_t *l = lv_obj_get_child(bt, 0);
        lv_label_set_text(l, bank_name(i));
        lv_obj_set_width(l, 290);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        s_bbtn[i] = bt;
    }

    const int gx = 356, gy = 100, gw = 1024 - 12 - gx;      /* the voices: 4 across, 8 down */
    s_vhead = text(s_browser, gx, 70, &lv_font_montserrat_16, C_TEXT, "");
    lv_obj_set_width(s_vhead, gw);
    lv_label_set_long_mode(s_vhead, LV_LABEL_LONG_DOT);
    const int cw = (gw - (GRID_COLS - 1) * 8) / GRID_COLS, ch = (600 - gy - 12 - 7 * 6) / 8;
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        int c = k / 8, r = k % 8;                           /* down the columns, as the DX7 numbers them */
        lv_obj_t *bt = button(s_browser, gx + c * (cw + 8), gy + r * (ch + 6), cw, ch, "", voice_tap, (void *)(intptr_t)k);
        lv_obj_t *l = lv_obj_get_child(bt, 0);
        lv_obj_set_width(l, cw - 16);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        s_vbtn[k] = bt;
    }
    view_bank(s_bank);
    lv_obj_update_layout(s_blist);                      /* so the list knows where its buttons are */
    if (s_bbtn) lv_obj_scroll_to_view(s_bbtn[s_bank], LV_ANIM_OFF);
}

static void build_patch_panel(lv_obj_t *scr, int x, int y, int w, int h)
{
    lv_obj_t *p = box(scr, x, y, w, h, C_PANEL);
    lv_obj_set_style_radius(p, 10, 0);
    text(p, 16, 12, &lv_font_montserrat_12, C_DIM, "VOICE");
    lv_obj_t *bt = button(p, 16, 34, 56, 52, LV_SYMBOL_LEFT, step_patch, (void *)(intptr_t)-1);
    lv_obj_set_style_text_font(lv_obj_get_child(bt, 0), &lv_font_montserrat_22, 0);
    s_pname = text(p, 88, 34, &lv_font_montserrat_28, C_ACCENT, "");
    lv_obj_set_width(s_pname, 260);
    lv_label_set_long_mode(s_pname, LV_LABEL_LONG_DOT);
    s_pnum = text(p, 88, 68, &lv_font_montserrat_16, C_DIM, "");
    lv_obj_set_width(s_pnum, 260);
    lv_label_set_long_mode(s_pnum, LV_LABEL_LONG_CLIP);
    bt = button(p, 356, 34, 56, 52, LV_SYMBOL_RIGHT, step_patch, (void *)(intptr_t)1);
    lv_obj_set_style_text_font(lv_obj_get_child(bt, 0), &lv_font_montserrat_22, 0);
    /* the bank: its name, the steppers and the browser */
    text(p, 440, 12, &lv_font_montserrat_12, C_DIM, "BANK");
    s_bname = text(p, 440, 30, &lv_font_montserrat_22, C_TEXT, "");
    lv_obj_set_width(s_bname, 300);
    lv_label_set_long_mode(s_bname, LV_LABEL_LONG_DOT);
    s_palg = text(p, 440, 64, &lv_font_montserrat_16, C_DIM, "");
    bt = button(p, w - 16 - 120 - 8 - 52 - 8 - 52, 30, 52, 50, LV_SYMBOL_LEFT, step_bank, (void *)(intptr_t)-1);
    bt = button(p, w - 16 - 120 - 8 - 52, 30, 52, 50, LV_SYMBOL_RIGHT, step_bank, (void *)(intptr_t)1);
    button(p, w - 16 - 120, 30, 120, 50, "Browse", browser_open, NULL);
    /* the operators, 6 on the left as in the DX7's diagrams: what each does, its frequency, its level */
    const int ow = (w - 32 - 5 * 8) / FM_OPS, oy = 98;
    for (int k = 0; k < FM_OPS; k++) {
        int op = FM_OPS - k;
        lv_obj_t *o = box(p, 16 + k * (ow + 8), oy, ow, h - oy - 12, C_BG);
        lv_obj_set_style_radius(o, 6, 0);
        lv_obj_set_style_border_width(o, 2, 0);
        s_op_box[op - 1] = o;
        s_op_role[op - 1] = text(o, 10, 5, &lv_font_montserrat_12, C_DIM, "");
        lv_obj_set_width(s_op_role[op - 1], ow - 20);
        lv_label_set_long_mode(s_op_role[op - 1], LV_LABEL_LONG_CLIP);
        s_op_freq[op - 1] = text(o, 10, 22, &lv_font_montserrat_16, C_TEXT, "");
        lv_obj_set_width(s_op_freq[op - 1], ow - 60);
        lv_label_set_long_mode(s_op_freq[op - 1], LV_LABEL_LONG_CLIP);
        s_op_lvl[op - 1] = text(o, 0, 14, &lv_font_montserrat_22, C_TEXT, "");
        lv_obj_set_width(s_op_lvl[op - 1], ow - 12);
        lv_obj_set_style_text_align(s_op_lvl[op - 1], LV_TEXT_ALIGN_RIGHT, 0);
    }
}

/* ------------------------------------------------------------ the effects page (step 5)
 * The macros and effects, the same for every patch: sliders in three columns. The KeyLab's knobs
 * 1-9 move them too (the synth takes the knobs; this page follows). They're kept in NVS a few
 * seconds after the last change, and come back at start-up. */
static lv_obj_t *s_fxpage, *s_fx_sl[SET_COUNT], *s_fx_val[SET_COUNT], *s_guard_sw;
static unsigned s_fx_seen, s_fx_saved;
static lv_timer_t *s_fx_timer;

#ifdef ESP_PLATFORM
static void fx_save(lv_timer_t *t)
{
    (void)t;
    s_fx_timer = NULL;
    uint8_t v[SET_COUNT];
    for (int i = 0; i < SET_COUNT; i++) v[i] = (uint8_t)synth_get(i);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "fx", v, sizeof(v));
    nvs_commit(h);
    nvs_close(h);
}
static void fx_load(void)
{
    uint8_t v[SET_COUNT];
    size_t n = sizeof(v);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "fx", v, &n) == ESP_OK)
        for (int i = 0; i < (int)n && i < SET_COUNT; i++) synth_set(i, v[i]);   /* (an older, shorter list: the rest as they are) */
    nvs_close(h);
}
#else
static void fx_save(lv_timer_t *t) { (void)t; s_fx_timer = NULL; }
static void fx_load(void) {}
#endif

static void fx_show(int id)
{
    if (!s_fxpage) return;
    if (id == SET_CLICK_GUARD) {                    /* a switch, not a slider */
        bool on = synth_get(id) != 0;
        if (s_guard_sw && on != lv_obj_has_state(s_guard_sw, LV_STATE_CHECKED)) {
            if (on) lv_obj_add_state(s_guard_sw, LV_STATE_CHECKED);
            else lv_obj_remove_state(s_guard_sw, LV_STATE_CHECKED);
        }
        return;
    }
    char b[32];
    synth_set_text(id, b, sizeof(b));
    lv_label_set_text(s_fx_val[id], b);
    if (!lv_obj_has_state(s_fx_sl[id], LV_STATE_PRESSED) && lv_slider_get_value(s_fx_sl[id]) != synth_get(id))
        lv_slider_set_value(s_fx_sl[id], synth_get(id), LV_ANIM_OFF);
}

/* from refresh(): the knobs may have moved something; keep it a few seconds after the last change */
static void fx_follow(void)
{
    unsigned c = synth_settings_changed();
    if (c == s_fx_seen) return;
    s_fx_seen = c;
    for (int i = 0; i < SET_COUNT; i++) fx_show(i);
    if (c == s_fx_saved) return;
    s_fx_saved = c;
    if (s_fx_timer) lv_timer_reset(s_fx_timer);
    else {
        s_fx_timer = lv_timer_create(fx_save, 3000, NULL);
        lv_timer_set_repeat_count(s_fx_timer, 1);
    }
}

static void fx_slider_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    synth_set(id, lv_slider_get_value(lv_event_get_target_obj(e)));
    fx_show(id);
}

static void fx_guard_cb(lv_event_t *e)
{
    synth_set(SET_CLICK_GUARD, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED) ? 127 : 0);
}

static void fx_reset_macros(lv_event_t *e)
{
    (void)e;
    for (int i = SET_BRIGHT; i <= SET_RELEASE; i++) synth_set(i, 64);
}

static void fx_close(lv_event_t *e)
{
    (void)e;
    if (!s_fxpage) return;
    lv_obj_delete(s_fxpage);
    s_fxpage = NULL;
    s_guard_sw = NULL;
}

static void fx_control(lv_obj_t *p, int id, const char *label, int x, int y)
{
    char b[48];
    int k = 0;
    static const int knob_order[9] = { SET_BRIGHT, SET_ATTACK, SET_RELEASE, SET_CHORUS, SET_DLY_LEVEL, SET_DLY_TIME, SET_DLY_FB, SET_REV_LEVEL, SET_REV_TIME };
    for (int i = 0; i < 9; i++) if (knob_order[i] == id) k = i + 1;
    if (k) snprintf(b, sizeof(b), "%s   #%d", label, k);
    else snprintf(b, sizeof(b), "%s", label);
    text(p, x, y, &lv_font_montserrat_16, C_TEXT, b);
    s_fx_val[id] = text(p, x, y, &lv_font_montserrat_16, C_ACCENT, "");
    lv_obj_set_width(s_fx_val[id], 300);
    lv_obj_set_style_text_align(s_fx_val[id], LV_TEXT_ALIGN_RIGHT, 0);
    s_fx_sl[id] = slider(p, x + 6, y + 32, 288, 0, 127, synth_get(id), fx_slider_cb);
    lv_obj_remove_event_cb(s_fx_sl[id], fx_slider_cb);         /* (slider() adds it without the id) */
    lv_obj_add_event_cb(s_fx_sl[id], fx_slider_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);
    fx_show(id);
}

static void fx_heading(lv_obj_t *p, int x, int y, const char *t)
{
    text(p, x, y, &lv_font_montserrat_12, C_DIM, t);
    box(p, x, y + 18, 300, 1, C_LINE);
}

static void fx_open(lv_event_t *e)
{
    (void)e;
    if (s_fxpage) return;
    s_fxpage = box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_fxpage, LV_OBJ_FLAG_CLICKABLE);       /* nothing underneath is touched */
    lv_obj_t *t = text(s_fxpage, 16, 16, &lv_font_montserrat_28, C_ACCENT, "EFFECTS & MACROS");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    text(s_fxpage, 380, 24, &lv_font_montserrat_16, C_DIM, "The same for every patch");
    button(s_fxpage, 1024 - 12 - 120, 10, 120, 44, "Done", fx_close, NULL);
    const int c1 = 24, c2 = 362, c3 = 700, y0 = 76, row = 74;
    fx_heading(s_fxpage, c1, y0, "MACROS: CENTRE IS AS THE PATCH");
    fx_control(s_fxpage, SET_BRIGHT, "Brightness", c1, y0 + 30);
    fx_control(s_fxpage, SET_ATTACK, "Attack", c1, y0 + 30 + row);
    fx_control(s_fxpage, SET_RELEASE, "Release", c1, y0 + 30 + 2 * row);
    button(s_fxpage, c1, y0 + 30 + 3 * row, 300, 44, "Back to the patch", fx_reset_macros, NULL);
    fx_heading(s_fxpage, c1, y0 + 30 + 4 * row, "CLICK GUARD");
    lv_obj_t *cg = text(s_fxpage, c1, y0 + 30 + 4 * row + 30, &lv_font_montserrat_16, C_DIM,
                        "Notes start and stop over\nat least 3 ms, without a click");
    lv_obj_set_style_text_line_space(cg, 4, 0);
    s_guard_sw = lv_switch_create(s_fxpage);
    lv_obj_set_pos(s_guard_sw, c1 + 300 - 64, y0 + 30 + 4 * row + 34);
    lv_obj_set_size(s_guard_sw, 64, 34);
    lv_obj_set_style_bg_color(s_guard_sw, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s_guard_sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(s_guard_sw, 12);
    if (synth_get(SET_CLICK_GUARD)) lv_obj_add_state(s_guard_sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_guard_sw, fx_guard_cb, LV_EVENT_VALUE_CHANGED, NULL);
    fx_heading(s_fxpage, c2, y0, "CHORUS");
    fx_control(s_fxpage, SET_CHORUS, "Amount", c2, y0 + 30);
    fx_control(s_fxpage, SET_CHORUS_RATE, "Rate", c2, y0 + 30 + row);
    fx_heading(s_fxpage, c2, y0 + 30 + 2 * row + 8, "DELAY");
    fx_control(s_fxpage, SET_DLY_LEVEL, "Level", c2, y0 + 30 + 2 * row + 38);
    fx_control(s_fxpage, SET_DLY_TIME, "Time", c2, y0 + 30 + 3 * row + 38);
    fx_control(s_fxpage, SET_DLY_FB, "Repeats", c2, y0 + 30 + 4 * row + 38);
    fx_heading(s_fxpage, c3, y0, "REVERB");
    fx_control(s_fxpage, SET_REV_LEVEL, "Level", c3, y0 + 30);
    fx_control(s_fxpage, SET_REV_TIME, "Time", c3, y0 + 30 + row);
    fx_control(s_fxpage, SET_REV_TONE, "Tone", c3, y0 + 30 + 2 * row);
    lv_obj_t *n = text(s_fxpage, c3, y0 + 30 + 3 * row + 4, &lv_font_montserrat_16, C_DIM,
                       "#1 to #9: the KeyLab's knobs.\nThe delay and reverb are sends:\nturned down, their tails ring on.");
    lv_obj_set_style_text_line_space(n, 6, 0);
}

/* ------------------------------------------------------------ the page */
static lv_obj_t *s_kb1, *s_kb2, *s_dac1, *s_dac2;
static lv_obj_t *s_bend, *s_bend_v, *s_mod, *s_mod_v, *s_pedal;
static lv_obj_t *s_vol, *s_vol_v, *s_spk_v, *s_lim;
enum { ST_VOICES, ST_QUEUE, ST_AUDIO, ST_LATE, ST_N };
static lv_obj_t *s_stat[ST_N];
static const int16_t s_stat_x[ST_N] = { 500, 642, 790, 940 };
static const int16_t s_stat_w[ST_N] = { 120, 130, 135, 80 };
static unsigned s_vol_seen;

static void show_volume(int v)
{
    char b[16];
    snprintf(b, sizeof(b), "%d", v);
    lv_label_set_text(s_vol_v, b);
}

static void volume_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    synth_set_master(v);
    show_volume(v);
}

static void speaker_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    audio_out_volume(v);
    char b[16];
    snprintf(b, sizeof(b), "%d %%", v);
    lv_label_set_text(s_spk_v, b);
}

static void refresh(lv_timer_t *t)
{
    (void)t;
    UI_BEAT();
    static unsigned seen = ~0u;
    if (s_voice_waiting) s_voice_waiting = !synth_set_patch(s_voice);   /* the synth hadn't taken the last one */
    fx_follow();                                    /* the knobs, and keeping the effects */
    mon_t m;
    LOCK();
    if (s_m.changes == seen) { UNLOCK(); return; }
    m = s_m;
    s_m.program = -1;
    UNLOCK();
    if (m.program >= 0) choose_voice(m.program);    /* a program change: that voice in the bank */
    seen = m.changes;
    for (int n = KEY_LO; n <= KEY_HI; n++)
        if (m.vel[n] != s_shown_vel[n]) { s_shown_vel[n] = m.vel[n]; key_colour(n, m.vel[n]); }
    char b[24];
    lv_bar_set_value(s_bend, m.bend, LV_ANIM_OFF);
    snprintf(b, sizeof(b), "%+.2f", m.bend * 2.0 / 8192);
    lv_label_set_text(s_bend_v, b);
    lv_bar_set_value(s_mod, m.mod, LV_ANIM_OFF);
    snprintf(b, sizeof(b), "%d %%", m.mod * 100 / 127);
    lv_label_set_text(s_mod_v, b);
    lv_obj_set_style_bg_color(s_pedal, lv_color_hex(m.pedal >= 64 ? C_ACCENT : C_LINE), 0);
    if (m.vol_moves != s_vol_seen) {                    /* the keyboard's volume moves the slider */
        s_vol_seen = m.vol_moves;
        lv_slider_set_value(s_vol, m.volume, LV_ANIM_OFF);
        show_volume(m.volume);
    }
}

static void refresh_slow(lv_timer_t *t)
{
    (void)t;
    char buf[160];
    usb_midi_status_t st;
    usb_midi_status(&st);
    if (st.connected) {
        lv_label_set_text(s_kb1, st.name);
        lv_obj_set_style_text_color(s_kb1, lv_color_hex(C_OK), 0);
        snprintf(buf, sizeof(buf), "%s speed, %u port%s, %lu messages", st.high_speed ? "High" : "Full",
                 st.cables, st.cables == 1 ? "" : "s", st.packets);
    } else {
        lv_label_set_text(s_kb1, "Plug in the keyboard");
        lv_obj_set_style_text_color(s_kb1, lv_color_hex(C_ACCENT), 0);
        snprintf(buf, sizeof(buf), "%s", st.problem[0] ? st.problem : "In the USB-A port");
    }
    lv_label_set_text(s_kb2, buf);

    audio_stats_t a;
    audio_out_stats(&a);
    lv_label_set_text(s_dac1, audio_out_dac_name());
    snprintf(buf, sizeof(buf), "and the board's speaker  |  %d kHz", 48);
    lv_label_set_text(s_dac2, buf);
    float lim = synth_limiting();               /* how far the limiter turned the sound down */
    if (lim < 0.98f) snprintf(buf, sizeof(buf), "Limiting %.0f dB", 20.0 * log10(lim));
    else buf[0] = 0;
    if (strcmp(lv_label_get_text(s_lim), buf)) lv_label_set_text(s_lim, buf);
    char sb[ST_N][40];
    snprintf(sb[ST_VOICES], sizeof sb[0], "Voices %d/%d", synth_active_voices(), SYNTH_VOICES);
    snprintf(sb[ST_QUEUE], sizeof sb[0], "Queue %.1f ms", (double)a.latency_ms);
    snprintf(sb[ST_AUDIO], sizeof sb[0], "Audio %d %% (%d)", (int)(a.load * 100 + 0.5f), (int)(a.load_peak * 100 + 0.5f));
    snprintf(sb[ST_LATE], sizeof sb[0], "Late %lu", (unsigned long)a.late);
    for (int i = 0; i < ST_N; i++)
        if (strcmp(lv_label_get_text(s_stat[i]), sb[i])) lv_label_set_text(s_stat[i], sb[i]);   /* only what changed */
}

void ui_start(void)
{
    memset(&s_m, 0, sizeof(s_m));
    s_m.program = -1;
    memset(s_shown_vel, 0, sizeof(s_shown_vel));

    fx_load();                                      /* the effects and macros as they were left */
    s_fx_seen = s_fx_saved = synth_settings_changed();
    ui_lock(-1);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* top: the name, and what this build is */
    lv_obj_t *n = text(scr, 16, 14, &lv_font_montserrat_28, C_ACCENT, "SIENNA 16");
    lv_obj_set_style_text_letter_space(n, 3, 0);
    char b[64];
    snprintf(b, sizeof(b), "version %s", APP_VERSION());
    lv_obj_t *v = text(scr, 0, 22, &lv_font_montserrat_16, C_DIM, b);
    lv_obj_set_width(v, 1008);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    text(scr, 220, 20, &lv_font_montserrat_16, C_TEXT, "Step 5: effects and macros.");
    button(scr, 1024 - 16 - 110 - 140, 10, 140, 44, "Effects", fx_open, NULL);

    /* what's connected */
    panel(scr, 12, 64, 328, 104, "KEYBOARD", &s_kb1, &s_kb2);
    panel(scr, 348, 64, 328, 104, "SOUND OUT", &s_dac1, &s_dac2);
    lv_obj_t *sd = panel(scr, 684, 64, 328, 104, "MICROSD CARD", &s_sd1, &s_sd2);
    lv_obj_set_width(s_sd1, 200);
    lv_obj_set_width(s_sd2, 296);
    lv_obj_set_height(s_sd2, 22);
    button(sd, 328 - 16 - 92, 26, 92, 40, "Check", check_card, NULL);

    /* the sound: the bank and voice chosen last time, if they're still there */
    build_patch_panel(scr, 12, 176, 1000, 162);
    s_cur = ps_alloc(sizeof(bank_t));
    s_viewed = ps_alloc(sizeof(bank_t));
    char msg[64], path[200];
    int saved_voice;
    bool found = bank_scan(msg, sizeof(msg)) > 0 || strcmp(msg, "0 banks") == 0;
    show_card(found, msg);
    load_choice(path, sizeof(path), &saved_voice);
    int i = bank_find(path);
    s_bank = -1;                                    /* nothing yet: set_bank mustn't fall back to it */
    if (i < 0 || !set_bank(i, saved_voice)) { bank_load(0, s_cur); s_bank = 0; choose_voice(0); }

    /* the keys as they're played */
    build_keyboard(scr, 12, 350, 1000, 84);

    /* the wheels and pedal */
    int yb = 452;
    text(scr, 16, yb, &lv_font_montserrat_12, C_DIM, "PITCH BEND");
    s_bend = bar(scr, 16, yb + 20, 200, 14, -8192, 8191, C_BLUE);
    lv_bar_set_mode(s_bend, LV_BAR_MODE_SYMMETRICAL);
    s_bend_v = text(scr, 16, yb, &lv_font_montserrat_12, C_TEXT, "+0.00");
    lv_obj_set_width(s_bend_v, 200);
    lv_obj_set_style_text_align(s_bend_v, LV_TEXT_ALIGN_RIGHT, 0);
    text(scr, 240, yb, &lv_font_montserrat_12, C_DIM, "MOD WHEEL");
    s_mod = bar(scr, 240, yb + 20, 200, 14, 0, 127, C_BLUE);
    s_mod_v = text(scr, 240, yb, &lv_font_montserrat_12, C_TEXT, "0 %");
    lv_obj_set_width(s_mod_v, 200);
    lv_obj_set_style_text_align(s_mod_v, LV_TEXT_ALIGN_RIGHT, 0);
    text(scr, 464, yb, &lv_font_montserrat_12, C_DIM, "SUSTAIN");
    s_pedal = box(scr, 464, yb + 20, 64, 14, C_LINE);
    lv_obj_set_style_radius(s_pedal, 7, 0);

    /* the volumes: the synth's (fader 9 or CC 7 move it too) and the speaker's */
    text(scr, 560, yb, &lv_font_montserrat_12, C_DIM, "VOLUME  (fader 9)");
    s_vol = slider(scr, 560, yb + 20, 200, 0, 127, synth_master(), volume_cb);
    s_vol_v = text(scr, 560, yb, &lv_font_montserrat_12, C_TEXT, "");
    lv_obj_set_width(s_vol_v, 200);
    lv_obj_set_style_text_align(s_vol_v, LV_TEXT_ALIGN_RIGHT, 0);
    show_volume(synth_master());
    s_lim = text(scr, 560, yb + 44, &lv_font_montserrat_12, C_ACCENT, "");     /* the limiter, when it's working */
    text(scr, 796, yb, &lv_font_montserrat_12, C_DIM, "SPEAKER");
    slider(scr, 796, yb + 20, 200, 0, 100, 60, speaker_cb);
    s_spk_v = text(scr, 796, yb, &lv_font_montserrat_12, C_TEXT, "60 %");
    lv_obj_set_width(s_spk_v, 200);
    lv_obj_set_style_text_align(s_spk_v, LV_TEXT_ALIGN_RIGHT, 0);

    /* bottom: how the sound is doing, each figure in its own place */
    box(scr, 12, 540, 1000, 1, C_LINE);
    text(scr, 16, 556, &lv_font_montserrat_16, C_DIM, "Sienna 16  |  S. Rae 2026");
    for (int i = 0; i < ST_N; i++) {
        s_stat[i] = text(scr, s_stat_x[i], 556, &lv_font_montserrat_16, C_DIM, "");
        lv_obj_set_width(s_stat[i], s_stat_w[i]);
        lv_label_set_long_mode(s_stat[i], LV_LABEL_LONG_CLIP);
        text(scr, s_stat_x[i] - 13, 556, &lv_font_montserrat_16, 0x5A646E, "|");
    }

    s_m.changes = 1;                                    /* draw it all once */
    lv_timer_create(refresh, 16, NULL);
#ifdef ESP_PLATFORM
    xTaskCreatePinnedToCore(ui_watch_task, "uiwatch", 4096, NULL, 2, NULL, 1);   /* the other core: it must run when the screen can't */
#endif
    lv_timer_create(refresh_slow, 200, NULL);
    refresh(NULL);
    refresh_slow(NULL);
    build_splash();
    ui_unlock();
}
