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
#include "ui_kit.h"
#include "board.h"
#include "usb_midi.h"
#include "audio_out.h"
#include "synth.h"
#include "sd.h"
#include "fm.h"
#include "patches.h"
#include "bank.h"
#include "syx.h"
#include "editor.h"
#include "loop_ui.h"
#include "steps_ui.h"
#include "filter_ui.h"
#include "looper.h"
#include "fx.h"
#include "mixfx.h"
#include "analog.h"
#include "analog_ui.h"
#include "pluck.h"
#include "pluck_ui.h"
#include "chordmem.h"
#include "soundfx.h"
#include "perf_ui.h"
#include "kbmap.h"
#include "arp_ui.h"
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
    uint8_t cc[128];                            /* controllers' last values ... */
    uint32_t cc_moved[4];                       /* ... and which have moved since the screen looked */
    unsigned changes;                           /* goes up with every message */
    int enc;                                    /* the main encoder's steps since the screen looked (+ clockwise) */
    unsigned enc_press;                         /* and its presses */
    unsigned tr_play, tr_stop, tr_rec, tr_metro;   /* the transport buttons' presses since the screen looked */
    unsigned part_next;                         /* CC 24's presses: the next part */
    uint32_t taps[4];                           /* Tap: when the last few came (ms), oldest first ... */
    unsigned ntaps;                             /* ... and how many since the screen looked */
    midi_msg_t last;                            /* the last controller or program change, on any port ... */
    unsigned last_n;                            /* ... and how many there have been (for the readout) */
} mon_t;

/* The KeyLab's main encoder (in its Arturia mode): turning sends CC 114 relative to 64, pressing CC 115 */
#define ENC_CC 114
#define ENC_PRESS_CC 115
/* and its transport buttons (Arturia mode), each sending 127 when pressed */
#define TR_STOP_CC 20
#define TR_PLAY_CC 21
#define TR_REC_CC 22
#define TR_TAP_CC 23
#define TR_METRO_CC 27
#define PART_CC 24                              /* another of its buttons: the next part (Keys, Loop, Steps) */

static mon_t s_m;                               /* written by the USB task, under the lock */

/* The KeyLab's transport buttons: the loop recorder's (and so the steps') transport, wherever the screen is */
static void transport_buttons(const mon_t *m)
{
    loop_status_t st;
    looper_status(&st);
    bool stopped = st.state == LOOP_STOPPED;
    if (m->tr_stop && !stopped) { looper_play_stop(); stopped = true; }   /* Stop: only ever stops */
    else if (m->tr_play && stopped) { looper_play_stop(); stopped = false; }   /* Play: only ever starts */
    if (m->tr_rec) looper_record();             /* Record: as the Loop page's button */
    if (m->tr_metro & 1) looper_set_metronome(!looper_metronome());
    for (unsigned i = 0; i < m->ntaps; i++) loop_ui_tap(m->taps[i]);
}

void ui_midi(const midi_msg_t *m)
{
    if (m->status >= 0xF8) return;                  /* clock */
    if (MIDI_TYPE(m) == MIDI_CC || MIDI_TYPE(m) == MIDI_PROGRAM      /* for the readout: any port, and */
        || (m->cable != 0 && (MIDI_TYPE(m) == MIDI_NOTE_ON || MIDI_TYPE(m) == MIDI_NOTE_OFF))) {   /* buttons sending notes */
        LOCK();
        s_m.last = *m;
        s_m.last_n++;
        UNLOCK();
    }
    if (m->cable != 0) return;                      /* the KeyLab's DAW port: nothing else */
    LOCK();
    switch (MIDI_TYPE(m)) {
    case MIDI_NOTE_ON:
        if (MIDI_CHAN(m) == 9) break;               /* (the pads, on channel 10: the drums', not keys) */
        if (m->d2) { s_m.vel[m->d1] = m->d2; break; }
        __attribute__((fallthrough));
    case MIDI_NOTE_OFF:
        if (MIDI_CHAN(m) == 9) break;
        s_m.vel[m->d1] = 0;
        break;
    case MIDI_CC:
        if (m->d1 == 1) s_m.mod = m->d2;
        else if (m->d1 == 64) s_m.pedal = m->d2;
        else if (m->d1 == 7 || m->d1 == 85) { s_m.volume = m->d2; s_m.vol_moves++; }
        else if (m->d1 == 120 || m->d1 == 123) memset(s_m.vel, 0, sizeof(s_m.vel));
        else if (m->d1 == ENC_CC) s_m.enc += m->d2 - 64;            /* relative: 65 one step on, 63 one back */
        else if (m->d1 == ENC_PRESS_CC && m->d2 >= 64) s_m.enc_press++;
        else if (m->d2 >= 64 && m->d1 == TR_PLAY_CC) s_m.tr_play++;
        else if (m->d2 >= 64 && m->d1 == TR_STOP_CC) s_m.tr_stop++;
        else if (m->d2 >= 64 && m->d1 == TR_REC_CC) s_m.tr_rec++;
        else if (m->d2 >= 64 && m->d1 == TR_METRO_CC) s_m.tr_metro++;
        else if (m->d2 >= 64 && m->d1 == PART_CC) s_m.part_next++;
        else if (m->d2 >= 64 && m->d1 == TR_TAP_CC) {     /* the time now: the screen may look a little later */
            if (s_m.ntaps == 4) { memmove(s_m.taps, s_m.taps + 1, 3 * sizeof(s_m.taps[0])); s_m.ntaps = 3; }
            s_m.taps[s_m.ntaps++] = lv_tick_get();
        }
        s_m.cc[m->d1 & 127] = m->d2;               /* for the editor: knobs and faders */
        s_m.cc_moved[(m->d1 & 127) >> 5] |= 1u << (m->d1 & 31);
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

/* ------------------------------------------------------------ building blocks: ui_kit.c */

/* a panel with a heading, and room for two lines of text */
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, const char *title, lv_obj_t **line1, lv_obj_t **line2)
{
    lv_obj_t *p = kit_box(parent, x, y, w, h, C_PANEL);
    lv_obj_set_style_radius(p, 10, 0);
    kit_text(p, 16, 12, &lv_font_montserrat_12, C_DIM, title);
    *line1 = kit_text(p, 16, 34, &lv_font_montserrat_22, C_TEXT, "");
    lv_obj_set_width(*line1, w - 32);
    lv_label_set_long_mode(*line1, LV_LABEL_LONG_DOT);
    *line2 = kit_text(p, 16, 66, &lv_font_montserrat_16, C_DIM, "");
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
    lv_obj_t *kbd = kit_box(scr, left - 2, y0 - 2, kw * whites + 4, h + 4, 0x000000);
    int wx = 0;
    for (int n = KEY_LO; n <= KEY_HI; n++)          /* white keys first, so the black ones sit on top */
        if (!is_black(n)) {
            s_key[n] = kit_box(kbd, 2 + wx * kw, 2, kw - 2, h, 0xF2F2EE);
            lv_obj_set_style_radius(s_key[n], 3, 0);
            if (n % 12 == 0) {
                char nn[8];
                kit_centred(s_key[n], h - 18, kw - 2, &lv_font_montserrat_12, 0x60666C, note_name(n, nn, sizeof(nn)));
            }
            wx++;
        }
    wx = 0;
    for (int n = KEY_LO; n <= KEY_HI; n++) {
        if (!is_black(n)) { wx++; continue; }
        s_key[n] = kit_box(kbd, 2 + wx * kw - bw / 2 - 1, 2, bw, bh, 0x15181B);
        lv_obj_set_style_radius(s_key[n], 2, 0);
    }
}

/* ------------------------------------------------------------ the microSD card (shown on the System page) */
static lv_obj_t *s_sd1, *s_sd2;
static bool s_card_found;
static char s_card_msg[64];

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
    s_splash = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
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
    kit_box(s_splash, 312, 330, 400, 3, C_ACCENT);                  /* a sienna rule */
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
/* Each part (Keys, Loop, Steps: synth.h) has its own bank and voice; the panel shows the selected
 * part's, and the steppers, the browser, the encoder, program changes and the editor change it. */
typedef struct {
    bank_t *cur;                                /* in PSRAM: about 5 KB */
    int bank, patch;
    uint8_t voice[FM_VOICE_SIZE];
    bool waiting;                               /* chosen, but not yet taken by the synth */
    bool edited;                                /* changed in the editor since it was chosen */
} ui_part_t;
static ui_part_t s_up[SYNTH_PARTS];
static int s_sel = SYNTH_KEYS;                  /* the part on show */
#define s_cur (s_up[s_sel].cur)
#define s_bank (s_up[s_sel].bank)
#define s_patch (s_up[s_sel].patch)
#define s_voice (s_up[s_sel].voice)
#define s_voice_waiting (s_up[s_sel].waiting)
#define s_edited (s_up[s_sel].edited)
static const char *const PART_NAME[SYNTH_PARTS] = { "Keys", "Loop", "Steps" };
static const uint32_t PART_COLOUR[SYNTH_PARTS] = { C_ACCENT, C_BLUE, 0xC79BFF };
static bank_t *s_viewed;
static int s_view = -1;
static lv_obj_t *s_pname, *s_pnum, *s_palg, *s_bname;
static lv_obj_t *s_ptab[SYNTH_PARTS], *s_ptab_part[SYNTH_PARTS], *s_ptab_snd[SYNTH_PARTS];   /* the parts row */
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
static const char *const NVS_BANK[SYNTH_PARTS] = { "bank", "bank1", "bank2" };     /* (Keys: as before parts) */
static const char *const NVS_VOICE[SYNTH_PARTS] = { "voice", "voice1", "voice2" };
static void save_choice(lv_timer_t *t)
{
    (void)t;
    s_save_timer = NULL;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    for (int p = 0; p < SYNTH_PARTS; p++) {
        if (s_up[p].bank < 0) continue;
        nvs_set_str(h, NVS_BANK[p], bank_path(s_up[p].bank));
        nvs_set_u8(h, NVS_VOICE[p], (uint8_t)s_up[p].patch);
    }
    nvs_commit(h);
    nvs_close(h);
}
static bool load_choice(int part, char *path, size_t cap, int *voice)   /* false: none kept */
{
    nvs_handle_t h;
    path[0] = 0;
    *voice = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = cap;
    bool ok = nvs_get_str(h, NVS_BANK[part], path, &n) == ESP_OK;
    if (!ok) path[0] = 0;
    uint8_t v;
    if (nvs_get_u8(h, NVS_VOICE[part], &v) == ESP_OK) *voice = v;
    nvs_close(h);
    return ok;
}
#else
static void save_choice(lv_timer_t *t) { (void)t; s_save_timer = NULL; }
static bool load_choice(int part, char *path, size_t cap, int *voice) { (void)part; (void)cap; path[0] = 0; *voice = 0; return false; }
#endif

static void save_later(void)
{
    if (s_save_timer) lv_timer_reset(s_save_timer);
    else {
        s_save_timer = lv_timer_create(save_choice, 3000, NULL);
        lv_timer_set_repeat_count(s_save_timer, 1);
    }
}

static void show_patch(void)
{
    char b[48];
    fm_patch_name(s_voice, b, sizeof(b));
    if (s_edited) strcat(b, " *");                  /* edited, not saved */
    lv_label_set_text(s_pname, b[0] ? b : "(no name)");
    lv_obj_set_style_text_color(s_pname, lv_color_hex(PART_COLOUR[s_sel]), 0);
    for (int p = 0; p < SYNTH_PARTS; p++) {         /* the parts row: the one on show lit in its colour */
        if (!s_ptab[p]) continue;
        const bool on = p == s_sel;
        lv_obj_set_style_bg_color(s_ptab[p], lv_color_hex(on ? PART_COLOUR[p] : C_KEY), 0);
        lv_obj_set_style_text_color(s_ptab_part[p], lv_color_hex(on ? 0x101418 : PART_COLOUR[p]), 0);
        lv_obj_set_style_text_color(s_ptab_snd[p], lv_color_hex(on ? 0x101418 : C_TEXT), 0);
        char nm[AN_NAME_LEN + 4];
        fm_patch_name(s_up[p].voice, nm, sizeof(nm));
        if (p == s_sel && s_edited) strcat(nm, " *");
        if (strcmp(lv_label_get_text(s_ptab_snd[p]), nm[0] ? nm : "-")) lv_label_set_text(s_ptab_snd[p], nm[0] ? nm : "-");
    }
    if (s_cur->problem[0] && s_cur->info.kind == SYX_BANK) snprintf(b, sizeof(b), "%d / %d    %s", s_patch + 1, s_cur->voices, "checksum off");
    else snprintf(b, sizeof(b), "%d / %d", s_patch + 1, s_cur->voices);
    lv_label_set_text(s_pnum, b);
    lv_label_set_text(s_bname, bank_name(s_bank));
    lv_obj_set_style_text_color(s_palg, lv_color_hex(C_DIM), 0);
    if (an_patch_is(s_voice)) {                     /* an analogue sound: its oscillators, filter and voices */
        char d[80];
        an_patch_describe(s_voice, d, sizeof(d));
        lv_label_set_text(s_palg, d);
        return;
    }
    if (pk_patch_is(s_voice)) {                     /* a strings sound: how it's played, its courses, its body */
        char d[80];
        pk_patch_describe(s_voice, d, sizeof(d));
        lv_label_set_text(s_palg, d);
        return;
    }
    const int alg = s_voice[FM_ALG] & 31;
    int c = 0;
    for (int op = 1; op <= FM_OPS; op++) c += fm_alg_carrier(alg, op);
    snprintf(b, sizeof(b), "Algorithm %d   Feedback %d   %d carrier%s", alg + 1, s_voice[FM_FB] & 7, c, c == 1 ? "" : "s");
    lv_label_set_text(s_palg, b);
}

/* the sound controls (the knobs' Brightness, Attack, Release ...) back to the patch as it is */
static void controls_to_patch(void)
{
    static const int8_t macros[] = { SET_BRIGHT, SET_ATTACK, SET_RELEASE, SET_VIBRATO, SET_VIB_SPEED, SET_DECAY, SET_DETUNE, SET_VELOCITY };
    for (size_t i = 0; i < sizeof(macros); i++) synth_set(macros[i], synth_default(macros[i]));
}

/* the part's filter back to how it starts: off, its settings the defaults */
static void filter_to_patch(int part)
{
    for (int i = 0; i < FP_COUNT; i++) synth_filter_set(part, i, FILT_DEFAULTS[i]);
}

/* Choosing a sound puts the sound controls and the part's filter back to the patch as it is, then
 * brings back any effects (controls, filter) kept with it (soundfx.h). Not at start-up, where they
 * come back as they were left. */
static bool s_recall_fx;
static void recall_effects(void)
{
    char nm[AN_NAME_LEN + 4];
    uint8_t v[SET_COUNT], filt[FP_COUNT];
    bool given[SET_COUNT], has_filt;
    fm_patch_name(s_voice, nm, sizeof(nm));
    if (!sfx_find(bank_path(s_bank), s_patch, nm, v, given, filt, &has_filt)) return;
    for (int id = 0; id < SET_COUNT; id++) if (given[id]) synth_set(id, v[id]);
    if (has_filt) for (int i = 0; i < FP_COUNT; i++) synth_filter_set(s_sel, i, filt[i]);
}

static void choose_voice(int i)
{
    const int n = s_cur->voices > 0 ? s_cur->voices : 1;
    s_patch = ((i % n) + n) % n;
    memcpy(s_voice, s_cur->voice[s_patch], FM_VOICE_SIZE);
    s_edited = false;
    s_voice_waiting = !synth_set_patch_part(s_sel, s_voice);
    if (s_recall_fx) { controls_to_patch(); filter_to_patch(s_sel); recall_effects(); }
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
    const int d = e ? (int)(intptr_t)lv_event_get_user_data(e) : 1, n = bank_count();   /* (no event: the encoder, forward) */
    for (int k = 1; k < n; k++)
        if (set_bank(((s_bank + d * k) % n + n) % n, 0)) return;
}

/* the card: look again, and keep to the bank playing if it's still there */
static void card_lines(void);
static void show_card(bool found, const char *msg)
{
    s_card_found = found;
    snprintf(s_card_msg, sizeof(s_card_msg), "%s", msg);
    card_lines();
}
static void card_lines(void)                        /* (the System page, while it's open) */
{
    if (!s_sd1) return;
    const bool found = s_card_found;
    char b[64];
    lv_label_set_text(s_sd1, found ? "Card found" : s_card_msg);
    lv_obj_set_style_text_color(s_sd1, lv_color_hex(found ? C_OK : C_ACCENT), 0);
    int n = bank_count() - BANK_BUILT_IN;           /* (not the ones built in) */
    if (!found) snprintf(b, sizeof(b), "Put in a FAT card, then Check");
    else if (!n) snprintf(b, sizeof(b), "No .syx banks on it yet");
    else snprintf(b, sizeof(b), "%d bank%s found", n, n == 1 ? "" : "s");
    lv_label_set_text(s_sd2, b);
}

static void check_card(lv_event_t *e)
{
    sfx_load();                                     /* (the effects kept with sounds: perhaps another card's) */
    (void)e;
    char path[200], msg[64];
    snprintf(path, sizeof(path), "%s", bank_path(s_bank));
    bool found = bank_scan(msg, sizeof(msg)) > 0 || strcmp(msg, "0 banks") == 0;
    show_card(found, msg);
    s_view = -1;
    (void)path;
    const int sel = s_sel;
    for (int p = 0; p < SYNTH_PARTS; p++) {         /* each part keeps to its bank, if it's still there */
        s_sel = p;
        char pp[200];
        snprintf(pp, sizeof(pp), "%s", bank_path(s_bank));
        int i = bank_find(pp);
        if (i != s_bank && !set_bank(i < 0 ? 0 : i, i < 0 ? 0 : s_patch)) set_bank(0, 0);
    }
    s_sel = sel;
    show_patch();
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
        char nm[AN_NAME_LEN + 4];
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
    s_browser = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_browser, LV_OBJ_FLAG_CLICKABLE);      /* nothing underneath is touched */
    lv_obj_t *t = kit_text(s_browser, 16, 16, &lv_font_montserrat_28, C_ACCENT, "PATCH BANKS");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    char b[64];
    const int n = bank_count();
    snprintf(b, sizeof(b), "for the %s part", PART_NAME[s_sel]);
    kit_text(s_browser, 280, 24, &lv_font_montserrat_16, PART_COLOUR[s_sel], b);
    snprintf(b, sizeof(b), "%d bank%s on the card, and the built-in sounds", n - BANK_BUILT_IN, n - BANK_BUILT_IN == 1 ? "" : "s");   /* (FM, analogue and strings built in) */
    kit_text(s_browser, 440, 24, &lv_font_montserrat_16, C_DIM, b);
    kit_button(s_browser, 1024 - 12 - 120, 10, 120, 44, "Done", browser_close, NULL);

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
        lv_obj_t *bt = kit_button(s_blist, 0, 0, 316, 46, "", bank_tap, (void *)(intptr_t)i);
        lv_obj_t *l = lv_obj_get_child(bt, 0);
        lv_label_set_text(l, bank_name(i));
        lv_obj_set_width(l, 290);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        s_bbtn[i] = bt;
    }

    const int gx = 356, gy = 100, gw = 1024 - 12 - gx;      /* the voices: 4 across, 8 down */
    s_vhead = kit_text(s_browser, gx, 70, &lv_font_montserrat_16, C_TEXT, "");
    lv_obj_set_width(s_vhead, gw);
    lv_label_set_long_mode(s_vhead, LV_LABEL_LONG_DOT);
    const int cw = (gw - (GRID_COLS - 1) * 8) / GRID_COLS, ch = (600 - gy - 12 - 7 * 6) / 8;
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        int c = k / 8, r = k % 8;                           /* down the columns, as the DX7 numbers them */
        lv_obj_t *bt = kit_button(s_browser, gx + c * (cw + 8), gy + r * (ch + 6), cw, ch, "", voice_tap, (void *)(intptr_t)k);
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

/* ------------------------------------------------------------ the knob strip
 * The KeyLab's nine knobs, left to right: each one's setting, to see and to drag. The tile of the one
 * that moved last lights up for a moment. */
static const int8_t STRIP_SET[9] = { SET_BRIGHT, SET_ATTACK, SET_RELEASE, SET_VIBRATO, SET_VIB_SPEED,
                                     SET_DECAY, SET_DETUNE, SET_VELOCITY, SET_WIDTH };
static const char *const STRIP_NAME[9] = { "Brightness", "Attack", "Release", "Vibrato", "Vib. speed",
                                           "Decay", "Detune", "Velocity", "Width" };
static lv_obj_t *s_kt[9], *s_kt_val[9], *s_kt_sl[9];
static int s_kt_last[9];
static uint32_t s_kt_lit_at[9];
static bool s_kt_lit[9];
#define STRIP_LIT_MS 1200

static void strip_show(int k)
{
    const int id = STRIP_SET[k], v = synth_get(id);
    char b[24];
    synth_set_short(id, b, sizeof(b));
    lv_label_set_text(s_kt_val[k], b);
    if (!lv_obj_has_state(s_kt_sl[k], LV_STATE_PRESSED) && lv_slider_get_value(s_kt_sl[k]) != v)
        lv_slider_set_value(s_kt_sl[k], v, LV_ANIM_OFF);
    if (v != s_kt_last[k]) {                        /* moved: light it up */
        s_kt_last[k] = v;
        s_kt_lit_at[k] = lv_tick_get();
        s_kt_lit[k] = true;
        lv_obj_set_style_border_color(s_kt[k], lv_color_hex(C_ACCENT), 0);
    }
}

static void strip_fade(void)                        /* from refresh(): put out the lights in time */
{
    for (int k = 0; k < 9; k++)
        if (s_kt_lit[k] && lv_tick_elaps(s_kt_lit_at[k]) > STRIP_LIT_MS) {
            s_kt_lit[k] = false;
            lv_obj_set_style_border_color(s_kt[k], lv_color_hex(C_LINE), 0);
        }
}

static void strip_cb(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    synth_set(STRIP_SET[k], lv_slider_get_value(lv_event_get_target_obj(e)));
    strip_show(k);
}

static void knob_strip(lv_obj_t *p, int x, int y, int w, int h)
{
    const int gap = 8, tw = (w - 8 * gap) / 9;
    for (int k = 0; k < 9; k++) {
        lv_obj_t *t = kit_box(p, x + k * (tw + gap), y, tw, h, C_BG);
        lv_obj_set_style_radius(t, 6, 0);
        lv_obj_set_style_border_width(t, 2, 0);
        lv_obj_set_style_border_color(t, lv_color_hex(C_LINE), 0);
        s_kt[k] = t;
        lv_obj_t *n = kit_text(t, 8, 3, &lv_font_montserrat_12, C_DIM, STRIP_NAME[k]);
        lv_obj_set_width(n, tw - 30);
        lv_label_set_long_mode(n, LV_LABEL_LONG_CLIP);
        char kn[4];
        snprintf(kn, sizeof(kn), "%d", k + 1);      /* the knob's number */
        lv_obj_t *num = kit_text(t, 0, 3, &lv_font_montserrat_12, C_DIM, kn);
        lv_obj_set_width(num, tw - 8);
        lv_obj_set_style_text_align(num, LV_TEXT_ALIGN_RIGHT, 0);
        s_kt_val[k] = kit_text(t, 8, 17, &lv_font_montserrat_16, C_TEXT, "");
        lv_obj_set_width(s_kt_val[k], tw - 12);
        lv_label_set_long_mode(s_kt_val[k], LV_LABEL_LONG_CLIP);
        lv_obj_t *sl = kit_slider(t, 10, h - 12, tw - 20, 0, 127, synth_get(STRIP_SET[k]), strip_cb);
        lv_obj_set_height(sl, 5);
        lv_obj_set_style_pad_all(sl, 3, LV_PART_KNOB);
        lv_obj_set_ext_click_area(sl, 24);           /* the whole tile, near enough */
        lv_obj_remove_event_cb(sl, strip_cb);       /* (added without the tile's number) */
        lv_obj_add_event_cb(sl, strip_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        s_kt_sl[k] = sl;
        s_kt_last[k] = synth_get(STRIP_SET[k]);
        strip_show(k);
    }
}

static void part_select(int p)
{
    s_sel = p;
    synth_select_part(s_sel);                       /* the editor's changes go to it */
    s_view = -1;
    show_patch();
}
static void part_tap(lv_event_t *e) { part_select((int)(intptr_t)lv_event_get_user_data(e)); }

/* ------------------------------------------------------------ performances' side (perf_ui.h) */
static lv_obj_t *s_perf_name;                  /* the Performance button's second line */
static void chord_save(void);
static void chord_show(void);
void ui_part_now(int part, perf_part_t *out)
{
    memset(out, 0, sizeof(*out));
    if (part < 0 || part >= SYNTH_PARTS || s_up[part].bank < 0) return;
    snprintf(out->bank, sizeof(out->bank), "%s", bank_path(s_up[part].bank));
    out->slot = s_up[part].patch;
    fm_patch_name(s_up[part].voice, out->name, sizeof(out->name));
}
bool ui_part_recall(int part, const perf_part_t *pp)
{
    if (part < 0 || part >= SYNTH_PARTS) return false;
    const int keep_sel = s_sel;
    const bool keep_fx = s_recall_fx;
    s_sel = part;
    s_recall_fx = false;                            /* (the performance brings its own effects) */
    const int was_bank = s_bank, was_patch = s_patch;
    bool ok = false;
    const int i = bank_find(pp->bank);
    s_view = -1;
    if (i >= 0 && set_bank(i, pp->slot)) {
        char nm[AN_NAME_LEN + 4];
        fm_patch_name(s_voice, nm, sizeof(nm));
        ok = !strcmp(nm, pp->name);
        for (int k = 0; !ok && k < s_cur->voices; k++) {  /* moved in its bank: found by name */
            fm_patch_name(s_cur->voice[k], nm, sizeof(nm));
            if (!strcmp(nm, pp->name)) { choose_voice(k); ok = true; }
        }
        if (!ok && was_bank >= 0) set_bank(was_bank, was_patch);   /* not there: as it was */
    }
    s_recall_fx = keep_fx;
    s_sel = keep_sel;
    synth_select_part(s_sel);
    return ok;
}
void ui_recalled(void)
{
    s_view = -1;
    show_patch();
    chord_save();
    chord_show();
    save_later();
    if (s_perf_name) lv_label_set_text(s_perf_name, perf_ui_current()[0] ? perf_ui_current() : "None chosen");
}

/* a tall button: a small heading, and a larger line under it (the parts, the performance) */
static lv_obj_t *two_line_button(lv_obj_t *scr, int x, int y, int w, int h, const char *head, uint32_t col,
                                 lv_event_cb_t cb, void *arg, lv_obj_t **line)
{
    lv_obj_t *b = kit_button(scr, x, y, w, h, head, cb, arg);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 4, -4);
    *line = lv_label_create(b);
    lv_label_set_text(*line, "");
    lv_obj_set_style_text_font(*line, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(*line, lv_color_hex(C_TEXT), 0);
    lv_obj_set_width(*line, w - 24);
    lv_label_set_long_mode(*line, LV_LABEL_LONG_DOT);
    lv_obj_align(*line, LV_ALIGN_BOTTOM_LEFT, 4, 2);
    return b;
}

/* the parts (which one's sound the panel below shows and changes), and the performance */
static void build_parts_row(lv_obj_t *scr, int y, int h)
{
    static const char *const HEAD[SYNTH_PARTS] = { "KEYS", "LOOP", "STEPS" };
    for (int k = 0; k < SYNTH_PARTS; k++) {
        s_ptab[k] = two_line_button(scr, 12 + k * 248, y, 240, h, HEAD[k], PART_COLOUR[k], part_tap,
                                    (void *)(intptr_t)k, &s_ptab_snd[k]);
        s_ptab_part[k] = lv_obj_get_child(s_ptab[k], 0);
    }
    two_line_button(scr, 12 + 3 * 248, y, 1012 - (12 + 3 * 248), h, "PERFORMANCE", C_DIM, perf_ui_open, NULL, &s_perf_name);
    lv_label_set_text(s_perf_name, "None chosen");                                  /* (perf_ui.h) */
}

static void build_patch_panel(lv_obj_t *scr, int x, int y, int w, int h)
{
    lv_obj_t *p = kit_box(scr, x, y, w, h, C_PANEL);
    lv_obj_set_style_radius(p, 10, 0);
    lv_obj_t *bt = kit_button(p, 16, 12, 56, 52, LV_SYMBOL_LEFT, step_patch, (void *)(intptr_t)-1);
    lv_obj_set_style_text_font(lv_obj_get_child(bt, 0), &lv_font_montserrat_22, 0);
    s_pname = kit_text(p, 88, 12, &lv_font_montserrat_28, C_ACCENT, "");
    lv_obj_set_width(s_pname, 260);
    lv_label_set_long_mode(s_pname, LV_LABEL_LONG_DOT);
    s_pnum = kit_text(p, 88, 46, &lv_font_montserrat_16, C_DIM, "");
    lv_obj_set_width(s_pnum, 260);
    lv_label_set_long_mode(s_pnum, LV_LABEL_LONG_CLIP);
    bt = kit_button(p, 356, 12, 56, 52, LV_SYMBOL_RIGHT, step_patch, (void *)(intptr_t)1);
    lv_obj_set_style_text_font(lv_obj_get_child(bt, 0), &lv_font_montserrat_22, 0);
    /* the bank: its name, the steppers and the browser */
    kit_text(p, 440, 8, &lv_font_montserrat_12, C_DIM, "BANK");
    s_bname = kit_text(p, 440, 24, &lv_font_montserrat_22, C_TEXT, "");
    lv_obj_set_width(s_bname, 300);
    lv_label_set_long_mode(s_bname, LV_LABEL_LONG_DOT);
    s_palg = kit_text(p, 440, 52, &lv_font_montserrat_16, C_DIM, "");
    lv_obj_set_width(s_palg, w - 16 - 120 - 8 - 52 - 8 - 52 - 440 - 8);   /* (up to the steppers) */
    lv_label_set_long_mode(s_palg, LV_LABEL_LONG_DOT);
    bt = kit_button(p, w - 16 - 120 - 8 - 52 - 8 - 52, 12, 52, 50, LV_SYMBOL_LEFT, step_bank, (void *)(intptr_t)-1);
    bt = kit_button(p, w - 16 - 120 - 8 - 52, 12, 52, 50, LV_SYMBOL_RIGHT, step_bank, (void *)(intptr_t)1);
    kit_button(p, w - 16 - 120, 12, 120, 50, "Browse", browser_open, NULL);
    /* the knob strip: the KeyLab's nine knobs, in their order (built by knob_strip(), below) */
    knob_strip(p, 16, 78, w - 32, h - 78 - 12);
}

/* ------------------------------------------------------------ the editor (step 6): editor.c */
static void edit_closed(bool changed)
{
    if (changed) s_edited = true;
    show_patch();
}

/* saved into the user bank: look at the card again, and play it from there */
static void edit_saved(const char *path, int slot)
{
    char msg[64];
    bool found = bank_scan(msg, sizeof(msg)) > 0 || strcmp(msg, "0 banks") == 0;
    show_card(found, msg);
    s_view = -1;
    int i = bank_find(path);
    if (i > 0) set_bank(i, slot);
    s_edited = false;
    show_patch();
}

/* ------------------------------------------------------------ chord memory (chordmem.h)
 * Chord: holding two or more keys, it learns them and turns on; then every key plays that chord.
 * With no keys down it turns the chord off and on again. The chord is kept in NVS. */
static lv_obj_t *s_chord_btn, *s_chord_lbl;
#ifdef ESP_PLATFORM
static void chord_save(void)
{
    uint8_t b[2 + CHORDMEM_MAX];
    bool on;
    b[0] = (uint8_t)chordmem_get((int8_t *)(b + 2), &on);
    b[1] = on;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "chord", b, sizeof(b));
    nvs_commit(h);
    nvs_close(h);
}
static void chord_load(void)
{
    uint8_t b[2 + CHORDMEM_MAX];
    size_t n = sizeof(b);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "chord", b, &n) == ESP_OK && n == sizeof(b) && b[0] >= 2 && b[0] <= CHORDMEM_MAX)
        chordmem_set((const int8_t *)(b + 2), b[0], b[1] != 0);
    nvs_close(h);
}
#else
static void chord_save(void) {}
static void chord_load(void) {}
#endif
static void chord_show(void)
{
    static int shown = -2;
    int8_t iv[CHORDMEM_MAX];
    bool on;
    const int n = chordmem_get(iv, &on);
    const int key = n * 2 + on;
    if (!s_chord_btn || key == shown) return;
    shown = key;
    char b[24];
    const char *nm = chordmem_name(iv, n);
    if (n < 2) snprintf(b, sizeof(b), "Chord");
    else if (nm[0]) snprintf(b, sizeof(b), "Chord %s", nm);
    else snprintf(b, sizeof(b), "Chord (%d)", n);
    lv_label_set_text(s_chord_lbl, b);
    lv_obj_set_style_bg_color(s_chord_btn, lv_color_hex(on ? C_ACCENT : C_KEY), 0);
    lv_obj_set_style_text_color(s_chord_lbl, lv_color_hex(on ? C_BG : C_TEXT), 0);
}
static void chord_cb(lv_event_t *e)
{
    (void)e;
    uint8_t vel[128];
    LOCK();
    memcpy(vel, s_m.vel, sizeof(vel));
    UNLOCK();
    if (!chordmem_learn(vel)) {                     /* no chord held: on and off, if there's one */
        bool on;
        if (chordmem_get(NULL, &on) >= 2) chordmem_set(NULL, 0, !on);
        else {
            lv_label_set_text(s_palg, "Hold a chord, then tap Chord");
            lv_obj_set_style_text_color(s_palg, lv_color_hex(C_ACCENT), 0);
        }
    }
    chord_save();
    chord_show();
}

static void edit_open(lv_event_t *e)
{
    (void)e;
    static const editor_hooks_t hooks = { edit_closed, edit_saved };
    if (an_patch_is(s_voice)) anedit_open(s_voice, &hooks);   /* an analogue sound: its own editor */
    else if (pk_patch_is(s_voice)) pkedit_open(s_voice, &hooks);   /* a strings sound: its own */
    else editor_open(s_voice, &hooks);
}

/* ------------------------------------------------------------ the effects page (step 5)
 * The macros and effects, the same for every patch: sliders in three columns. The KeyLab's knobs
 * 1-9 move them too (the synth takes the knobs; this page follows). They're kept in NVS a few
 * seconds after the last change, and come back at start-up. */
static lv_obj_t *s_fxpage, *s_fx_sl[SET_COUNT], *s_fx_val[SET_COUNT], *s_guard_sw, *s_sync_sw;
static lv_obj_t *s_rtype_bt[FX_REV_TYPES];          /* the reverb's types */
static lv_obj_t *s_mixpage, *s_col_bt[COL_TYPES], *s_mot_bt[MOT_TYPES], *s_rot_sw, *s_col_about, *s_mot_about;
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
    if (id == SET_REV_TYPE) {                       /* buttons: the type chosen lit */
        for (int k = 0; k < FX_REV_TYPES; k++) {
            if (!s_rtype_bt[k]) continue;
            const bool on = synth_get(id) == k;
            lv_obj_set_style_bg_color(s_rtype_bt[k], lv_color_hex(on ? C_ACCENT : C_KEY), 0);
            lv_obj_set_style_text_color(s_rtype_bt[k], lv_color_hex(on ? 0x101418 : C_TEXT), 0);
        }
        return;
    }
    if (id == SET_COL_TYPE || id == SET_MOT_TYPE) { /* Colour & Motion: the type chosen lit, and a line about it */
        static const char *const col_about[COL_TYPES] = {
            "Off: the sound as it is.",
            "Warmth to grit: Amount drives it harder,\nTone takes the top off what it adds.",
            "Fewer bits and a lower sample rate:\nAmount crushes it further, Tone darkens it.",
        };
        static const char *const mot_about[MOT_TYPES] = {
            "Off: the sound as it is.",
            "A string-machine shimmer from three moving voices.\nRate: how quickly they move.  Depth: how far.",
            "Six-stage sweeping notches.\nRate: the sweep's speed.  Depth: how deep and how much it rings.",
            "A jet-like comb sweep, left and right opposite ways.\nRate: the sweep's speed.  Depth: how far, and its feedback.",
            "A spinning-speaker cabinet: horn and drum.\nSlow and fast ramp like the real motor.  Depth: its swirl.",
        };
        lv_obj_t **bt = id == SET_COL_TYPE ? s_col_bt : s_mot_bt;
        const int n = id == SET_COL_TYPE ? COL_TYPES : MOT_TYPES, v = synth_get(id);
        for (int k = 0; k < n; k++) {
            if (!bt[k]) continue;
            const bool on = v == k;
            lv_obj_set_style_bg_color(bt[k], lv_color_hex(on ? C_ACCENT : C_KEY), 0);
            lv_obj_set_style_text_color(bt[k], lv_color_hex(on ? 0x101418 : C_TEXT), 0);
        }
        lv_obj_t *about = id == SET_COL_TYPE ? s_col_about : s_mot_about;
        if (about && v < n) lv_label_set_text(about, (id == SET_COL_TYPE ? col_about : mot_about)[v]);
        return;
    }
    if (id == SET_ROT_FAST) {
        bool on = synth_get(id) != 0;
        if (s_rot_sw && on != lv_obj_has_state(s_rot_sw, LV_STATE_CHECKED)) {
            if (on) lv_obj_add_state(s_rot_sw, LV_STATE_CHECKED);
            else lv_obj_remove_state(s_rot_sw, LV_STATE_CHECKED);
        }
        return;
    }
    if (id == SET_DLY_SYNC) {
        bool on = synth_get(id) != 0;
        if (s_sync_sw && on != lv_obj_has_state(s_sync_sw, LV_STATE_CHECKED)) {
            if (on) lv_obj_add_state(s_sync_sw, LV_STATE_CHECKED);
            else lv_obj_remove_state(s_sync_sw, LV_STATE_CHECKED);
        }
        return;
    }
    if (id == SET_CLICK_GUARD) {                    /* a switch, not a slider */
        bool on = synth_get(id) != 0;
        if (s_guard_sw && on != lv_obj_has_state(s_guard_sw, LV_STATE_CHECKED)) {
            if (on) lv_obj_add_state(s_guard_sw, LV_STATE_CHECKED);
            else lv_obj_remove_state(s_guard_sw, LV_STATE_CHECKED);
        }
        return;
    }
    if (!s_fx_val[id]) return;
    char b[32];
    synth_set_short(id, b, sizeof(b));
    lv_label_set_text(s_fx_val[id], b);
    if (!lv_obj_has_state(s_fx_sl[id], LV_STATE_PRESSED) && lv_slider_get_value(s_fx_sl[id]) != synth_get(id))
        lv_slider_set_value(s_fx_sl[id], synth_get(id), LV_ANIM_OFF);
}

/* the parts' levels on the main screen, and the drums' */
#define LEVELS (SYNTH_PARTS + 1)
static int level_id(int k) { return k < SYNTH_PARTS ? SET_LVL_KEYS + k : SET_LVL_DRUMS; }
static lv_obj_t *s_lvl_sl[LEVELS], *s_lvl_v[LEVELS];
static void level_show(int k)
{
    if (!s_lvl_sl[k]) return;
    char b[16];
    synth_set_text(level_id(k), b, sizeof(b));
    lv_label_set_text(s_lvl_v[k], b);
    const int v = synth_get(level_id(k));
    if (!lv_obj_has_state(s_lvl_sl[k], LV_STATE_PRESSED) && lv_slider_get_value(s_lvl_sl[k]) != v)
        lv_slider_set_value(s_lvl_sl[k], v, LV_ANIM_OFF);
}
static void level_cb(lv_event_t *e)
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    synth_set(level_id(k), lv_slider_get_value(lv_event_get_target_obj(e)));
    level_show(k);
}

/* from refresh(): the knobs may have moved something; keep it a few seconds after the last change */
static lv_obj_t *s_keep_btn, *s_forget_btn, *s_keep_lbl;   /* (the Effects page's Keep with sound) */
static void fx_keep_show(const char *msg);
static void fx_follow(void)
{
    static float tempo;                             /* (a synced delay's time follows the tempo) */
    if (looper_tempo() != tempo) { tempo = looper_tempo(); fx_show(SET_DLY_TIME); }
    unsigned c = synth_settings_changed();
    if (c == s_fx_seen) return;
    s_fx_seen = c;
    fx_keep_show(NULL);                             /* (kept, or changed since?) */
    for (int i = 0; i < SET_COUNT; i++) fx_show(i);
    for (int k = 0; k < 9; k++) strip_show(k);
    for (int k = 0; k < LEVELS; k++) level_show(k);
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

static void fx_rtype_cb(lv_event_t *e)
{
    synth_set(SET_REV_TYPE, (int)(intptr_t)lv_event_get_user_data(e));
    fx_show(SET_REV_TYPE);
}
static void fx_sync_cb(lv_event_t *e)
{
    synth_set(SET_DLY_SYNC, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED) ? 127 : 0);
    fx_show(SET_DLY_TIME);
}

static void fx_guard_cb(lv_event_t *e)
{
    synth_set(SET_CLICK_GUARD, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED) ? 127 : 0);
}

static void fx_reset_macros(lv_event_t *e)
{
    (void)e;
    controls_to_patch();
}

static void fx_close(lv_event_t *e)
{
    (void)e;
    if (!s_fxpage) return;
    if (s_mixpage) { lv_obj_delete(s_mixpage); s_mixpage = NULL; }
    s_rot_sw = s_col_about = s_mot_about = NULL;
    memset(s_col_bt, 0, sizeof(s_col_bt));
    memset(s_mot_bt, 0, sizeof(s_mot_bt));
    lv_obj_delete(s_fxpage);
    s_fxpage = NULL;
    s_guard_sw = s_sync_sw = NULL;
    s_keep_btn = s_forget_btn = s_keep_lbl = NULL;
    memset(s_rtype_bt, 0, sizeof(s_rtype_bt));
    memset(s_fx_val, 0, sizeof(s_fx_val));
    memset(s_fx_sl, 0, sizeof(s_fx_sl));
}

/* which KeyLab control moves a setting: "K3" (knob 3), "F5" (fader 5), or "" */
static void control_tag(int id, char *b, size_t cap)
{
    static const uint8_t knobs[9] = { 74, 71, 76, 77, 93, 18, 19, 16, 17 }, faders[8] = { 73, 75, 79, 72, 80, 81, 82, 83 };
    const int cc = synth_set_cc(id);
    b[0] = 0;
    for (int i = 0; cc && i < 9; i++) if (knobs[i] == cc) snprintf(b, cap, "K%d", i + 1);
    for (int i = 0; cc && i < 8; i++) if (faders[i] == cc) snprintf(b, cap, "F%d", i + 1);
}

#define FX_W 226                                    /* a control's width on the Effects page */

static void fx_control(lv_obj_t *p, int id, const char *label, int x, int y)
{
    char b[48], tag[8];
    control_tag(id, tag, sizeof(tag));
    snprintf(b, sizeof(b), "%s", label);
    lv_obj_t *l = kit_text(p, x, y, &lv_font_montserrat_16, C_TEXT, b);
    if (tag[0]) {
        lv_obj_update_layout(l);
        kit_text(p, x + lv_obj_get_width(l) + 8, y + 3, &lv_font_montserrat_12, C_DIM, tag);
    }
    s_fx_val[id] = kit_text(p, x, y, &lv_font_montserrat_16, C_ACCENT, "");
    lv_obj_set_width(s_fx_val[id], FX_W);
    lv_obj_set_style_text_align(s_fx_val[id], LV_TEXT_ALIGN_RIGHT, 0);
    s_fx_sl[id] = kit_slider(p, x + 6, y + 30, FX_W - 12, 0, 127, synth_get(id), fx_slider_cb);
    lv_obj_remove_event_cb(s_fx_sl[id], fx_slider_cb);         /* (kit_slider() adds it without the id) */
    lv_obj_add_event_cb(s_fx_sl[id], fx_slider_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);
    fx_show(id);
}

static void fx_heading(lv_obj_t *p, int x, int y, const char *t)
{
    kit_text(p, x, y, &lv_font_montserrat_12, C_DIM, t);
    kit_box(p, x, y + 18, FX_W, 1, C_LINE);
}

/* Colour & Motion: a page over the Effects page. Colour (drive, lo-fi) and then motion (ensemble,
 * phaser, flanger, rotary) work on the whole mix, before the delay and reverb. Touch only: the
 * KeyLab's knobs and faders keep working the macros and effects underneath. */
static void mix_type_cb(lv_event_t *e)
{
    const int v = (int)(intptr_t)lv_event_get_user_data(e);
    const int id = v >= 100 ? SET_MOT_TYPE : SET_COL_TYPE;
    synth_set(id, v % 100);
    fx_show(id);
}
static void mix_rot_cb(lv_event_t *e)
{
    synth_set(SET_ROT_FAST, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED) ? 127 : 0);
}
static void mix_close(lv_event_t *e)
{
    (void)e;
    if (!s_mixpage) return;
    static const int8_t ids[] = { SET_COL_AMOUNT, SET_COL_TONE, SET_MOT_RATE, SET_MOT_DEPTH };
    for (size_t i = 0; i < sizeof(ids); i++) s_fx_val[ids[i]] = s_fx_sl[ids[i]] = NULL;
    s_rot_sw = s_col_about = s_mot_about = NULL;
    memset(s_col_bt, 0, sizeof(s_col_bt));
    memset(s_mot_bt, 0, sizeof(s_mot_bt));
    lv_obj_delete(s_mixpage);
    s_mixpage = NULL;
}
static void mix_open(lv_event_t *e)
{
    (void)e;
    if (s_mixpage || !s_fxpage) return;
    s_mixpage = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_mixpage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = kit_text(s_mixpage, 16, 16, &lv_font_montserrat_28, C_ACCENT, "COLOUR & MOTION");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    kit_text(s_mixpage, 380, 24, &lv_font_montserrat_16, C_DIM, "On the whole mix, before the delay and reverb");
    kit_button(s_mixpage, 1024 - 12 - 120, 10, 120, 44, "Back", mix_close, NULL);
    const int c1 = 16, c2 = 268 + 126, y0 = 76, row = 70, wm = 1024 - 16 - c2;
    fx_heading(s_mixpage, c1, y0, "COLOUR");
    for (int k = 0, x = c1; k < COL_TYPES; k++) {
        static const char *const names[COL_TYPES] = { "Off", "Drive", "Lo-fi" };
        const int w = (FX_W - 8) / 3;
        s_col_bt[k] = kit_button(s_mixpage, x, y0 + 28, w, 40, names[k], mix_type_cb, (void *)(intptr_t)k);
        x += w + 4;
    }
    fx_control(s_mixpage, SET_COL_AMOUNT, "Amount", c1, y0 + 84);
    fx_control(s_mixpage, SET_COL_TONE, "Tone", c1, y0 + 84 + row);
    s_col_about = kit_text(s_mixpage, c1, y0 + 84 + 2 * row + 10, &lv_font_montserrat_12, C_DIM, "");
    lv_obj_set_style_text_line_space(s_col_about, 4, 0);
    fx_show(SET_COL_TYPE);
    lv_obj_t *h = kit_text(s_mixpage, c2, y0, &lv_font_montserrat_12, C_DIM, "MOTION");
    (void)h;
    kit_box(s_mixpage, c2, y0 + 18, wm, 1, C_LINE);
    for (int k = 0, x = c2; k < MOT_TYPES; k++) {
        static const char *const names[MOT_TYPES] = { "Off", "Ensemble", "Phaser", "Flanger", "Rotary" };
        const int w = (wm - 4 * (MOT_TYPES - 1)) / MOT_TYPES;
        s_mot_bt[k] = kit_button(s_mixpage, x, y0 + 28, w, 40, names[k], mix_type_cb, (void *)(intptr_t)(100 + k));
        x += w + 4;
    }
    fx_control(s_mixpage, SET_MOT_RATE, "Rate", c2, y0 + 84);
    fx_control(s_mixpage, SET_MOT_DEPTH, "Depth", c2 + wm - FX_W, y0 + 84);
    kit_text(s_mixpage, c2, y0 + 84 + row + 8, &lv_font_montserrat_16, C_TEXT, "Rotary speed");
    kit_text(s_mixpage, c2 + 150, y0 + 84 + row + 11, &lv_font_montserrat_12, C_DIM, "SLOW");
    s_rot_sw = lv_switch_create(s_mixpage);         /* on: fast; it ramps there like the motor */
    lv_obj_set_pos(s_rot_sw, c2 + 196, y0 + 84 + row + 4);
    lv_obj_set_size(s_rot_sw, 64, 34);
    lv_obj_set_style_bg_color(s_rot_sw, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s_rot_sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(s_rot_sw, 12);
    if (synth_get(SET_ROT_FAST)) lv_obj_add_state(s_rot_sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_rot_sw, mix_rot_cb, LV_EVENT_VALUE_CHANGED, NULL);
    kit_text(s_mixpage, c2 + 272, y0 + 84 + row + 11, &lv_font_montserrat_12, C_DIM, "FAST");
    s_mot_about = kit_text(s_mixpage, c2, y0 + 84 + 2 * row + 10, &lv_font_montserrat_12, C_DIM, "");
    lv_obj_set_style_text_line_space(s_mot_about, 4, 0);
    fx_show(SET_MOT_TYPE);
    lv_obj_t *n = kit_text(s_mixpage, c1, 600 - 44, &lv_font_montserrat_12, C_DIM,
                       "A new type fades in over a few tens of milliseconds, so changing it while you play doesn't click.  "
                       "Both off: they take no time at all.");
    lv_obj_set_style_text_line_space(n, 6, 0);
}

/* Keep with sound: these settings kept with the sound the part shows, on the card (soundfx.h) */
static void fx_keep_show(const char *msg)
{
    if (!s_keep_lbl) return;
    char nm[AN_NAME_LEN + 4], b[240];
    fm_patch_name(s_voice, nm, sizeof(nm));
    uint8_t v[SET_COUNT], filt[FP_COUNT];
    bool given[SET_COUNT], has_filt = false;
    const bool kept = sfx_find(bank_path(s_bank), s_patch, nm, v, given, filt, &has_filt);
    bool same = kept;
    for (int id = 0; id < SET_COUNT && same; id++) if (given[id] && synth_get(id) != v[id]) same = false;
    for (int i = 0; i < FP_COUNT && same && has_filt; i++) if (synth_filter_get(s_sel, i) != filt[i]) same = false;
    if (msg) snprintf(b, sizeof(b), "%s", msg);
    else if (!kept) snprintf(b, sizeof(b), "Choosing a sound puts the sound controls and the part's filter back to its patch; the effects stay. Keep with sound: all these (and the filter) come back whenever %s is chosen.", nm);
    else if (same) snprintf(b, sizeof(b), "Kept with %s: they come back whenever it's chosen.", nm);
    else snprintf(b, sizeof(b), "Kept with %s, but changed since: Keep with sound again to keep these.", nm);
    lv_label_set_text(s_keep_lbl, b);
    lv_obj_set_style_text_color(s_keep_lbl, lv_color_hex(kept && same ? C_ACCENT : C_DIM), 0);
    if (kept) lv_obj_remove_state(s_forget_btn, LV_STATE_DISABLED);
    else lv_obj_add_state(s_forget_btn, LV_STATE_DISABLED);
    lv_obj_set_style_bg_color(s_keep_btn, lv_color_hex(kept && same ? C_ACCENT : C_KEY), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_keep_btn, 0), lv_color_hex(kept && same ? C_BG : C_TEXT), 0);
}
static void fx_keep_cb(lv_event_t *e)
{
    (void)e;
    char nm[AN_NAME_LEN + 4], msg[96];
    fm_patch_name(s_voice, nm, sizeof(nm));
    uint8_t v[SET_COUNT];
    for (int id = 0; id < SET_COUNT; id++) v[id] = (uint8_t)synth_get(id);
    uint8_t filt[FP_COUNT];                         /* (and the part's filter) */
    for (int i = 0; i < FP_COUNT; i++) filt[i] = (uint8_t)synth_filter_get(s_sel, i);
    const bool ok = sfx_keep(bank_path(s_bank), s_patch, nm, v, filt, msg, sizeof(msg));
    fx_keep_show(ok ? NULL : msg);
}
static void fx_forget_cb(lv_event_t *e)
{
    (void)e;
    char nm[AN_NAME_LEN + 4], msg[96];
    fm_patch_name(s_voice, nm, sizeof(nm));
    const bool ok = sfx_forget(bank_path(s_bank), s_patch, nm, msg, sizeof(msg));
    fx_keep_show(ok ? NULL : msg);
}

static void fx_open(lv_event_t *e)
{
    (void)e;
    if (s_fxpage) return;
    s_fxpage = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_fxpage, LV_OBJ_FLAG_CLICKABLE);       /* nothing underneath is touched */
    lv_obj_t *t = kit_text(s_fxpage, 16, 16, &lv_font_montserrat_28, C_ACCENT, "SOUND & EFFECTS");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    s_keep_btn = kit_button(s_fxpage, 360, 10, 150, 44, "Keep with sound", fx_keep_cb, NULL);
    s_forget_btn = kit_button(s_fxpage, 516, 10, 96, 44, "Forget", fx_forget_cb, NULL);
    s_keep_lbl = kit_text(s_fxpage, 16, 52, &lv_font_montserrat_12, C_DIM, "");
    lv_obj_set_width(s_keep_lbl, 1000);
    fx_keep_show(NULL);
    kit_button(s_fxpage, 1024 - 12 - 120, 10, 120, 44, "Done", fx_close, NULL);
    kit_button(s_fxpage, 1024 - 12 - 120 - 10 - 190, 10, 190, 44, "Colour & Motion", mix_open, NULL);
    const int c1 = 16, c2 = 268, c3 = 520, c4 = 772, y0 = 76, row = 70;
    fx_heading(s_fxpage, c1, y0, "SHAPE: CENTRE IS AS THE PATCH");
    fx_control(s_fxpage, SET_BRIGHT, "Brightness", c1, y0 + 30);
    fx_control(s_fxpage, SET_ATTACK, "Attack", c1, y0 + 30 + row);
    fx_control(s_fxpage, SET_RELEASE, "Release", c1, y0 + 30 + 2 * row);
    fx_control(s_fxpage, SET_DECAY, "Decay", c1, y0 + 30 + 3 * row);
    kit_button(s_fxpage, c1, y0 + 30 + 4 * row + 4, FX_W, 44, "Back to the patch", fx_reset_macros, NULL);
    fx_heading(s_fxpage, c2, y0, "PLAYING");
    fx_control(s_fxpage, SET_VIBRATO, "Vibrato", c2, y0 + 30);
    fx_control(s_fxpage, SET_VIB_SPEED, "Vibrato speed", c2, y0 + 30 + row);
    fx_control(s_fxpage, SET_DETUNE, "Detune", c2, y0 + 30 + 2 * row);
    fx_control(s_fxpage, SET_VELOCITY, "Velocity", c2, y0 + 30 + 3 * row);
    fx_control(s_fxpage, SET_WIDTH, "Stereo width", c2, y0 + 30 + 4 * row);
    fx_heading(s_fxpage, c3, y0, "CHORUS");
    fx_control(s_fxpage, SET_CHORUS, "Amount", c3, y0 + 30);
    fx_control(s_fxpage, SET_CHORUS_RATE, "Rate", c3, y0 + 30 + row);
    fx_heading(s_fxpage, c3, y0 + 30 + 2 * row + 8, "DELAY");
    kit_text(s_fxpage, c3 + FX_W - 158, y0 + 30 + 2 * row + 8, &lv_font_montserrat_12, C_DIM, "SYNC TO TEMPO");
    s_sync_sw = lv_switch_create(s_fxpage);         /* on: the time is a note at the loop's tempo */
    lv_obj_set_pos(s_sync_sw, c3 + FX_W - 50, y0 + 30 + 2 * row + 2);
    lv_obj_set_size(s_sync_sw, 50, 24);
    lv_obj_set_style_bg_color(s_sync_sw, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s_sync_sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(s_sync_sw, 12);
    if (synth_get(SET_DLY_SYNC)) lv_obj_add_state(s_sync_sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_sync_sw, fx_sync_cb, LV_EVENT_VALUE_CHANGED, NULL);
    fx_control(s_fxpage, SET_DLY_LEVEL, "Level", c3, y0 + 30 + 2 * row + 38);
    fx_control(s_fxpage, SET_DLY_TIME, "Time", c3, y0 + 30 + 3 * row + 38);
    fx_control(s_fxpage, SET_DLY_FB, "Repeats", c3, y0 + 30 + 4 * row + 38);
    fx_heading(s_fxpage, c4, y0, "REVERB");
    for (int k = 0, x = c4; k < FX_REV_TYPES; k++) {    /* its types: one lit */
        static const char *const names[FX_REV_TYPES] = { "Room", "Plate", "Hall", "Shimmer" };
        static const int w[FX_REV_TYPES] = { 50, 50, 44, 70 };   /* (226 with the gaps) */
        s_rtype_bt[k] = kit_button(s_fxpage, x, y0 + 28, w[k], 32, names[k], fx_rtype_cb, (void *)(intptr_t)k);
        x += w[k] + 4;
        lv_obj_set_style_text_font(lv_obj_get_child(s_rtype_bt[k], 0), &lv_font_montserrat_12, 0);
    }
    fx_show(SET_REV_TYPE);
    const int yr = y0 + 40;                         /* (the rest of the column, below the types) */
    fx_control(s_fxpage, SET_REV_LEVEL, "Level", c4, yr + 30);
    fx_control(s_fxpage, SET_REV_TIME, "Time", c4, yr + 30 + row);
    fx_control(s_fxpage, SET_REV_TONE, "Tone", c4, yr + 30 + 2 * row);
    fx_heading(s_fxpage, c4, yr + 30 + 3 * row + 8, "CLICK GUARD");
    lv_obj_t *cg = kit_text(s_fxpage, c4, yr + 30 + 3 * row + 38, &lv_font_montserrat_12, C_DIM,
                        "Notes start and stop\nover at least 3 ms");
    lv_obj_set_style_text_line_space(cg, 4, 0);
    s_guard_sw = lv_switch_create(s_fxpage);
    lv_obj_set_pos(s_guard_sw, c4 + FX_W - 64, yr + 30 + 3 * row + 38);
    lv_obj_set_size(s_guard_sw, 64, 34);
    lv_obj_set_style_bg_color(s_guard_sw, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_color(s_guard_sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(s_guard_sw, 12);
    if (synth_get(SET_CLICK_GUARD)) lv_obj_add_state(s_guard_sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_guard_sw, fx_guard_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *n = kit_text(s_fxpage, c1, 600 - 44, &lv_font_montserrat_12, C_DIM,
                       "K1-K9: the KeyLab's knobs.  F1-F8: its faders (fader 9 is the volume).  "
                       "The delay and reverb are sends: turned down, their tails ring on.");
    lv_obj_set_style_text_line_space(n, 6, 0);
}

/* ------------------------------------------------------------ the page */
static lv_obj_t *s_bend, *s_bend_v, *s_mod, *s_mod_v, *s_pedal;
static lv_obj_t *s_vol, *s_vol_v, *s_lim;
static lv_obj_t *s_bottom;                          /* the bottom line: the keyboard and the card, in a few words */
static unsigned s_vol_seen;

/* The System page: what's connected (the keyboard, the sound out, the card), how the sound is doing,
 * the memory and the version. Built when it opens and taken down when it closes, so its labels are
 * NULL the rest of the time (refresh_slow() fills them in while it's open). */
static lv_obj_t *s_sys, *s_kb1, *s_kb2, *s_dac1, *s_dac2, *s_mem1, *s_mem2;
enum { ST_VOICES, ST_QUEUE, ST_LATE, ST_AUDIO, ST_CORE0, ST_N };
static lv_obj_t *s_stat[ST_N];
static void refresh_slow(lv_timer_t *t);

static void sys_close(lv_event_t *e)
{
    (void)e;
    if (!s_sys) return;
    lv_obj_delete(s_sys);
    s_sys = NULL;
    s_kb1 = s_kb2 = s_dac1 = s_dac2 = s_sd1 = s_sd2 = s_mem1 = s_mem2 = NULL;
    for (int i = 0; i < ST_N; i++) s_stat[i] = NULL;
}

static void sys_open(lv_event_t *e)
{
    (void)e;
    if (s_sys) return;
    s_sys = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_sys, LV_OBJ_FLAG_CLICKABLE);                 /* (nothing under it takes a tap) */
    lv_obj_t *t = kit_text(s_sys, 16, 14, &lv_font_montserrat_28, C_ACCENT, "SYSTEM");
    lv_obj_set_style_text_letter_space(t, 3, 0);
    kit_button(s_sys, 1024 - 12 - 120, 10, 120, 44, "Done", sys_close, NULL);

    panel(s_sys, 12, 72, 496, 104, "KEYBOARD", &s_kb1, &s_kb2);
    panel(s_sys, 516, 72, 496, 104, "SOUND OUT", &s_dac1, &s_dac2);
    lv_obj_t *sd = panel(s_sys, 12, 188, 496, 104, "MICROSD CARD", &s_sd1, &s_sd2);
    lv_obj_set_width(s_sd1, 496 - 32 - 100);
    lv_obj_set_width(s_sd2, 496 - 32 - 100);
    kit_button(sd, 496 - 16 - 92, 26, 92, 50, "Check", check_card, NULL);
    panel(s_sys, 516, 188, 496, 104, "MEMORY", &s_mem1, &s_mem2);

    /* how the sound is doing: five figures, in two rows */
    lv_obj_t *a = kit_box(s_sys, 12, 304, 1000, 104, C_PANEL);
    lv_obj_set_style_radius(a, 10, 0);
    kit_text(a, 16, 12, &lv_font_montserrat_12, C_DIM, "THE SOUND");
    static const int16_t X[ST_N] = { 16, 266, 516, 16, 266 }, Y[ST_N] = { 34, 34, 34, 66, 66 };
    for (int i = 0; i < ST_N; i++) {
        s_stat[i] = kit_text(a, X[i], Y[i], i < ST_AUDIO ? &lv_font_montserrat_22 : &lv_font_montserrat_16, C_TEXT, "");
        lv_obj_set_width(s_stat[i], 240);
        lv_label_set_long_mode(s_stat[i], LV_LABEL_LONG_CLIP);
    }
    lv_obj_t *n = kit_text(a, 516, 66, &lv_font_montserrat_12, C_DIM,
                           "Audio: the main core's share (and its peak).  Core 0: the voices' helper.");
    lv_obj_set_width(n, 468);

    char b[80];
    snprintf(b, sizeof(b), "Sienna 16   |   S. Rae 2026   |   version %s", APP_VERSION());
    kit_text(s_sys, 16, 428, &lv_font_montserrat_16, C_DIM, b);
    card_lines();
    refresh_slow(NULL);                             /* (filled in now, not in a moment) */
}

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

/* the main encoder: a turn steps through the bank's voices (as Voice < >), a press goes to the next
 * bank (as Bank >); the browser, if open, follows */
static void encoder_voice(int steps)
{
    choose_voice(s_patch + steps);
    if (!s_browser) return;
    if (s_view != s_bank) view_bank(s_bank);
    else browser_show();
}

static void encoder_bank(void)
{
    step_bank((lv_event_t *)NULL);
    if (s_browser) view_bank(s_bank);
}

static void refresh(lv_timer_t *t)
{
    (void)t;
    UI_BEAT();
    static unsigned seen = ~0u;
    for (int p = 0; p < SYNTH_PARTS; p++)           /* the synth hadn't taken the last one */
        if (s_up[p].waiting) s_up[p].waiting = !synth_set_patch_part(p, s_up[p].voice);
    anedit_tick();                                  /* the analogue editor: a whole sound still to hand over */
    pkedit_tick();                                  /* (and the strings editor) */
    chord_show();
    fx_follow();                                    /* the knobs, and keeping the effects */
    strip_fade();
    loop_ui_tick();                                 /* the loop: its button, its page, its settings */
    filter_ui_tick();                               /* the filter: its button, its page, its settings */
    arp_ui_tick();                                  /* the arpeggiator: its button, its page */
    steps_ui_tick();                                /* the steps: the same */
    kbmap_layout(anedit_is_open() ? KB_ANALOG : KB_MAIN);   /* (an MPK Mini Play's knobs: kbmap.h) */
    mon_t m;
    LOCK();
    if (s_m.changes == seen) { UNLOCK(); return; }
    m = s_m;
    s_m.program = -1;
    memset(s_m.cc_moved, 0, sizeof(s_m.cc_moved));
    s_m.enc = 0;
    s_m.enc_press = 0;
    s_m.tr_play = s_m.tr_stop = s_m.tr_rec = s_m.tr_metro = 0;
    s_m.part_next = 0;
    s_m.ntaps = 0;
    UNLOCK();
    transport_buttons(&m);
    /* the knobs and faders, while the editor or the Filter page has them: the page's, or else the effects' */
    const bool editing = editor_is_open() || anedit_is_open() || pkedit_is_open();
    if (editing || filter_ui_is_open())
        for (int c = 0; c < 128; c++) {
            if (!(m.cc_moved[c >> 5] & (1u << (c & 31)))) continue;
            if (editor_is_open() ? editor_control(c, m.cc[c]) : anedit_is_open() ? anedit_control(c, m.cc[c])
                : pkedit_is_open() ? pkedit_control(c, m.cc[c]) : filter_ui_control(c, m.cc[c])) continue;
            int id = synth_set_for_cc(c);
            if (id >= 0) synth_set(id, m.cc[c]);
        }
    if (m.program >= 0 && !editing) choose_voice(m.program);   /* a program change: that voice (not while editing) */
    if (!editing) {                        /* the main encoder: voices, and a press for the next bank */
        if (m.enc) encoder_voice(m.enc);
        if (m.enc_press) encoder_bank();
        if (m.part_next % SYNTH_PARTS && !s_browser) part_select((s_sel + (int)(m.part_next % SYNTH_PARTS)) % SYNTH_PARTS);
    }
    editor_tick();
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

/* The keyboard panel's second line, for a few seconds after a controller, a program change or a SysEx
 * arrives (on any port): what it was, so a knob or button can be identified. False: nothing lately. */
#define READOUT_MS 5000
static bool midi_readout(const usb_midi_status_t *st, char *b, size_t cap)
{
    static unsigned seen_n;
    static unsigned long seen_sx[4];
    static uint32_t at;
    static bool showing;
    static char text[64];
    LOCK();
    const midi_msg_t last = s_m.last;
    const unsigned n = s_m.last_n;
    UNLOCK();
    if (n != seen_n) {
        seen_n = n;
        if (MIDI_TYPE(&last) == MIDI_CC)
            snprintf(text, sizeof(text), "CC %u = %u   ch %u   port %u", last.d1, last.d2, MIDI_CHAN(&last) + 1, last.cable + 1);
        else if (MIDI_TYPE(&last) == MIDI_PROGRAM)
            snprintf(text, sizeof(text), "Program %u   ch %u   port %u", last.d1, MIDI_CHAN(&last) + 1, last.cable + 1);
        else snprintf(text, sizeof(text), "Note %u %s   ch %u   port %u", last.d1,
                      MIDI_TYPE(&last) == MIDI_NOTE_ON && last.d2 ? "on" : "off", MIDI_CHAN(&last) + 1, last.cable + 1);
        at = lv_tick_get();
        showing = true;
    }
    for (int c = 0; c < 4; c++)
        if (st->sysex[c] != seen_sx[c]) {
            seen_sx[c] = st->sysex[c];
            snprintf(text, sizeof(text), "SysEx   port %d", c + 1);
            at = lv_tick_get();
            showing = true;
        }
    if (showing && lv_tick_elaps(at) > READOUT_MS) showing = false;
    if (showing) snprintf(b, cap, "%s", text);
    return showing;
}

static void refresh_slow(lv_timer_t *t)
{
    (void)t;
    char buf[160];
    usb_midi_status_t st;
    usb_midi_status(&st);
    float lim = synth_limiting();               /* how far the limiter turned the sound down */
    if (lim < 0.98f) snprintf(buf, sizeof(buf), "Limiting %.0f dB", 20.0 * log10(lim));
    else buf[0] = 0;
    if (strcmp(lv_label_get_text(s_lim), buf)) lv_label_set_text(s_lim, buf);

    /* the bottom line: the keyboard and the card, in a few words; a problem in sienna */
    const bool trouble = !st.connected || !s_card_found;
    if (!st.connected) snprintf(buf, sizeof(buf), "Plug in the keyboard");
    else snprintf(buf, sizeof(buf), "%s", st.name);
    if (!s_card_found) strcat(buf, "   |   no card");
    if (strcmp(lv_label_get_text(s_bottom), buf)) {
        lv_label_set_text(s_bottom, buf);
        lv_obj_set_style_text_color(s_bottom, lv_color_hex(trouble ? C_ACCENT : C_DIM), 0);
    }
    if (!s_sys) { char d[8]; midi_readout(&st, d, sizeof(d)); return; }   /* (the readout keeps up) */

    if (st.connected) {
        lv_label_set_text(s_kb1, st.name);
        lv_obj_set_style_text_color(s_kb1, lv_color_hex(C_OK), 0);
        if (!midi_readout(&st, buf, sizeof(buf)))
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
    snprintf(buf, sizeof(buf), "%d kHz, %d-sample blocks", 48, AUDIO_BLOCK);
    lv_label_set_text(s_dac2, buf);
#ifdef ESP_PLATFORM
    snprintf(buf, sizeof(buf), "Internal %u KB free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    lv_label_set_text(s_mem1, buf);
    snprintf(buf, sizeof(buf), "Largest DMA block %u KB   |   PSRAM %u KB free",
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    lv_label_set_text(s_mem2, buf);
#else
    lv_label_set_text(s_mem1, "Internal - KB free");
    lv_label_set_text(s_mem2, "(on the board)");
#endif
    char sb[ST_N][40];
    snprintf(sb[ST_VOICES], sizeof sb[0], "Voices %d/%d", synth_active_voices(), SYNTH_VOICES);
    snprintf(sb[ST_QUEUE], sizeof sb[0], "Queue %.1f ms", (double)a.latency_ms);
    snprintf(sb[ST_AUDIO], sizeof sb[0], "Audio %d %% (%d)", (int)(a.load * 100 + 0.5f), (int)(a.load_peak * 100 + 0.5f));
    float c0, c0_peak;                              /* the voices' helper on the other core */
    synth_core0_load(&c0, &c0_peak);
    snprintf(sb[ST_CORE0], sizeof sb[0], "Core 0: %d %% (%d)", (int)(c0 * 100 + 0.5f), (int)(c0_peak * 100 + 0.5f));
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
    loop_ui_load();                                 /* and the loop's settings */
    steps_ui_load();                                /* and the step patterns */
    filter_ui_load();                               /* and the parts' filters */
    s_fx_seen = s_fx_saved = synth_settings_changed();
    sfx_load();                                     /* the effects kept with sounds */
    ui_lock(-1);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* top: the name, and what this build is */
    lv_obj_t *n = kit_text(scr, 16, 14, &lv_font_montserrat_28, C_ACCENT, "SIENNA 16");
    lv_obj_set_style_text_letter_space(n, 3, 0);
    char b[64];
    /* the top bar: Filter, Arp, Steps, Loop, Edit, Effects, Chord (the version: at the bottom) */
    filter_ui_button(scr, 204, 10, 104, 44);
    arp_ui_button(scr, 204 + 112, 10, 104, 44);
    steps_ui_button(scr, 204 + 2 * 112, 10, 104, 44);
    loop_ui_button(scr, 204 + 3 * 112, 10, 104, 44);
    kit_button(scr, 204 + 4 * 112, 10, 104, 44, "Edit", edit_open, NULL);
    kit_button(scr, 204 + 5 * 112, 10, 124, 44, "Effects", fx_open, NULL);
    s_chord_btn = kit_button(scr, 896, 10, 116, 44, "Chord", chord_cb, NULL);
    s_chord_lbl = lv_obj_get_child(s_chord_btn, 0);
    chord_load();
    chord_show();

    /* the parts and the performance; under them, the sound: the bank and voice chosen last time, if
     * they're still there (what's connected: the System page, from the bottom line) */
    build_parts_row(scr, 64, 58);
    build_patch_panel(scr, 12, 130, 1000, 148);
    for (int p = 0; p < SYNTH_PARTS; p++) { s_up[p].cur = ps_alloc(sizeof(bank_t)); s_up[p].bank = -1; }
    s_viewed = ps_alloc(sizeof(bank_t));
    char msg[64], path[200];
    int saved_voice;
    bool found = bank_scan(msg, sizeof(msg)) > 0 || strcmp(msg, "0 banks") == 0;
    show_card(found, msg);
    for (int p = 0; p < SYNTH_PARTS; p++) {        /* each part's sound, as it was left */
        s_sel = p;
        int fallback = 0;
        if (!load_choice(p, path, sizeof(path), &saved_voice)) {
            if (p == SYNTH_LOOP) {                  /* never chosen: the loop as the keys ... */
                snprintf(path, sizeof(path), "%s", bank_path(s_up[SYNTH_KEYS].bank));
                saved_voice = s_up[SYNTH_KEYS].patch;
            } else if (p == SYNTH_STEPS) {          /* ... and the steps a bass */
                bank_load(0, s_cur);
                for (int k = 0; k < s_cur->voices; k++) {
                    char nm[AN_NAME_LEN + 4];
                    fm_patch_name(s_cur->voice[k], nm, sizeof(nm));
                    if (strstr(nm, "BASS")) { fallback = k; break; }
                }
                snprintf(path, sizeof(path), "%s", bank_path(0));
                saved_voice = fallback;
            }
        }
        int i = bank_find(path);
        s_bank = -1;                                /* nothing yet: set_bank mustn't fall back to it */
        if (i < 0 || !set_bank(i, saved_voice)) { bank_load(0, s_cur); s_bank = 0; choose_voice(fallback); }
    }
    s_sel = SYNTH_KEYS;
    synth_select_part(s_sel);
    show_patch();

    /* the keys as they're played */
    build_keyboard(scr, 12, 292, 1000, 104);

    /* the wheels and pedal */
    int yb = 414;
    kit_text(scr, 16, yb, &lv_font_montserrat_12, C_DIM, "PITCH BEND");
    s_bend = kit_bar(scr, 16, yb + 20, 200, 14, -8192, 8191, C_BLUE);
    lv_bar_set_mode(s_bend, LV_BAR_MODE_SYMMETRICAL);
    s_bend_v = kit_text(scr, 16, yb, &lv_font_montserrat_12, C_TEXT, "+0.00");
    lv_obj_set_width(s_bend_v, 200);
    lv_obj_set_style_text_align(s_bend_v, LV_TEXT_ALIGN_RIGHT, 0);
    kit_text(scr, 240, yb, &lv_font_montserrat_12, C_DIM, "MOD WHEEL");
    s_mod = kit_bar(scr, 240, yb + 20, 200, 14, 0, 127, C_BLUE);
    s_mod_v = kit_text(scr, 240, yb, &lv_font_montserrat_12, C_TEXT, "0 %");
    lv_obj_set_width(s_mod_v, 200);
    lv_obj_set_style_text_align(s_mod_v, LV_TEXT_ALIGN_RIGHT, 0);
    kit_text(scr, 464, yb, &lv_font_montserrat_12, C_DIM, "SUSTAIN");
    s_pedal = kit_box(scr, 464, yb + 20, 64, 14, C_LINE);
    lv_obj_set_style_radius(s_pedal, 7, 0);

    /* the volume (fader 9 or CC 7 move it too), and the limiter's figure when it's working */
    kit_text(scr, 600, yb, &lv_font_montserrat_12, C_DIM, "VOLUME  (fader 9)");
    s_vol = kit_slider(scr, 600, yb + 20, 240, 0, 127, synth_master(), volume_cb);
    s_vol_v = kit_text(scr, 600, yb, &lv_font_montserrat_12, C_TEXT, "");
    lv_obj_set_width(s_vol_v, 240);
    lv_obj_set_style_text_align(s_vol_v, LV_TEXT_ALIGN_RIGHT, 0);
    show_volume(synth_master());
    s_lim = kit_text(scr, 864, yb + 18, &lv_font_montserrat_16, C_ACCENT, "");

    /* the parts' levels, each in its part's colour */
    for (int k = 0; k < LEVELS; k++) {
        const int gx = 16 + k * 250, y = 478;           /* the name, its level under it, then the slider */
        static const char *const nm[LEVELS] = { "KEYS", "LOOP", "STEPS", "DRUMS" };
        const uint32_t col = k < SYNTH_PARTS ? PART_COLOUR[k] : C_OK;
        kit_text(scr, gx, y, &lv_font_montserrat_12, col, nm[k]);
        s_lvl_sl[k] = kit_slider(scr, gx + 72, y + 16, 156, 0, 127, synth_get(level_id(k)), level_cb);
        lv_obj_set_height(s_lvl_sl[k], 5);
        lv_obj_set_style_pad_all(s_lvl_sl[k], 4, LV_PART_KNOB);
        lv_obj_set_style_bg_color(s_lvl_sl[k], lv_color_hex(col), LV_PART_INDICATOR);
        lv_obj_set_ext_click_area(s_lvl_sl[k], 14);
        lv_obj_remove_event_cb(s_lvl_sl[k], level_cb);
        lv_obj_add_event_cb(s_lvl_sl[k], level_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        s_lvl_v[k] = kit_text(scr, gx, y + 17, &lv_font_montserrat_16, C_TEXT, "");
        lv_obj_set_width(s_lvl_v[k], 66);
        level_show(k);
    }

    /* bottom: the name and version, the keyboard and the card in a few words, and the System page */
    kit_box(scr, 12, 532, 1000, 1, C_LINE);
    snprintf(b, sizeof(b), "Sienna 16   |   version %s", APP_VERSION());
    kit_text(scr, 16, 554, &lv_font_montserrat_16, C_DIM, b);
    s_bottom = kit_text(scr, 300, 554, &lv_font_montserrat_16, C_DIM, "");
    lv_obj_set_width(s_bottom, 560);
    lv_label_set_long_mode(s_bottom, LV_LABEL_LONG_DOT);
    kit_button(scr, 1012 - 120, 542, 120, 48, "System", sys_open, NULL);

    s_recall_fx = true;                                 /* from now on, choosing a sound brings back its effects */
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
