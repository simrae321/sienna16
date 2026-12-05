/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The loop recorder and metronome (see looper.h). Everything here but the commands, the settings
 * and the two read-outs runs in the audio task. */
#include "looper.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------ the recording */
static loop_event_t s_ev[LOOP_EVENTS];          /* in time order (offs before ons at the same tick) */
static bool s_fresh[LOOP_EVENTS];               /* recorded this time round: not played back until the next */
static int s_nev;
static int s_pi;                                /* the next event to play */
static uint8_t s_pass, s_passes;                /* the recording now (0: none), and how many there are */
static volatile unsigned s_version;             /* odd while the audio task is changing s_ev */

/* ------------------------------------------------------------ the commands and settings (any task) */
enum { CMD_RECORD = 1, CMD_PLAY_STOP = 2, CMD_UNDO = 4, CMD_CLEAR = 8, CMD_LOAD = 16 };
static volatile unsigned s_cmd;
static volatile float s_bpm = 100.0f;
static volatile int s_bars = 2, s_beats = 4, s_quant, s_click_level = 80;
static volatile bool s_metro = true;

static void command(unsigned c) { __atomic_fetch_or(&s_cmd, c, __ATOMIC_RELEASE); }
void looper_record(void) { command(CMD_RECORD); }
void looper_play_stop(void) { command(CMD_PLAY_STOP); }
void looper_undo(void) { command(CMD_UNDO); }
void looper_clear(void) { command(CMD_CLEAR); }
static const loop_event_t *s_load_ev;           /* a recording to take in (looper_load) */
static int s_load_n;
static volatile bool s_load_pending;
void looper_load(const loop_event_t *ev, int n)
{
    s_load_ev = ev;
    s_load_n = n < 0 ? 0 : n > LOOP_EVENTS ? LOOP_EVENTS : n;
    s_load_pending = true;
    command(CMD_LOAD);
}
bool looper_loading(void) { return s_load_pending; }

void looper_set_tempo(float bpm) { s_bpm = bpm < 40.0f ? 40.0f : bpm > 240.0f ? 240.0f : bpm; }
float looper_tempo(void) { return s_bpm; }
void looper_set_bars(int b) { s_bars = b <= 1 ? 1 : b <= 2 ? 2 : b <= 4 ? 4 : 8; }
int looper_bars(void) { return s_bars; }
void looper_set_beats(int b) { s_beats = b < 2 ? 2 : b > 7 ? 7 : b; }
int looper_beats(void) { return s_beats; }
void looper_set_quantise(int q) { s_quant = q < 0 ? 0 : q > 2 ? 2 : q; }
int looper_quantise(void) { return s_quant; }
void looper_set_metronome(bool on) { s_metro = on; }
bool looper_metronome(void) { return s_metro; }
void looper_set_click_level(int v) { s_click_level = v < 0 ? 0 : v > 127 ? 127 : v; }
int looper_click_level(void) { return s_click_level; }

/* ------------------------------------------------------------ the transport (the audio task) */
static float s_fs = 48000.0f;
static volatile loop_state_t s_state;
static double s_pos;                            /* ticks from the start of the loop (or of the count-in) */
static volatile uint32_t s_pos_shown, s_len_shown;
static double s_abs, s_tr_from, s_tr_to;        /* the transport since it started (for the sequencer) */
static bool s_tr_run;
static bool s_played_on[128];                   /* notes the loop has started and not stopped */
static bool s_rec_on[128];                      /* notes recorded on (this pass) and not yet off */
static int32_t s_rec_shift[128];                /* how far quantising moved each one's start */
static bool s_rec_pedal;
static uint32_t s_last_bend_at, s_last_wheel_at;    /* when a bend or wheel move was last recorded */
static uint32_t s_blocks;

/* the click */
static int s_click_left;                        /* samples still to sound */
static float s_click_ph, s_click_inc, s_click_amp, s_click_decay;
static int s_click_at = -1;                     /* where in this block the next click starts */
static bool s_click_accent;

void looper_init(float sample_rate)
{
    s_fs = sample_rate;
    s_nev = s_pi = 0;
    s_pass = s_passes = 0;
    s_state = LOOP_STOPPED;
    s_pos = 0;
    memset(s_played_on, 0, sizeof(s_played_on));
    memset(s_rec_on, 0, sizeof(s_rec_on));
    s_rec_pedal = false;
    s_click_left = 0;
    s_cmd = 0;
}

static uint32_t loop_len(void) { return (uint32_t)(s_bars * s_beats * LOOP_PPQ); }
static uint32_t bar_len(void) { return (uint32_t)(s_beats * LOOP_PPQ); }
static double ticks_per_sample(void) { return (double)s_bpm * LOOP_PPQ / (60.0 * (double)s_fs); }

static void changing(void) { __atomic_add_fetch(&s_version, 1, __ATOMIC_RELEASE); }   /* odd: changing */
static void changed(void) { __atomic_add_fetch(&s_version, 1, __ATOMIC_RELEASE); }    /* even: done */

/* an event into its place in time; false if the recording is full */
static bool insert(uint32_t tick, uint8_t st, uint8_t d1, uint8_t d2)
{
    if (s_nev >= LOOP_EVENTS) return false;
    const bool on = (st & 0xF0) == MIDI_NOTE_ON && d2;
    int i = s_nev;
    while (i > 0) {                             /* after everything earlier; at the same tick, offs first */
        const loop_event_t *e = &s_ev[i - 1];
        const bool e_on = (e->status & 0xF0) == MIDI_NOTE_ON && e->d2;
        if (e->tick < tick || (e->tick == tick && (on || !e_on))) break;
        i--;
    }
    changing();
    memmove(&s_ev[i + 1], &s_ev[i], (size_t)(s_nev - i) * sizeof(s_ev[0]));
    memmove(&s_fresh[i + 1], &s_fresh[i], (size_t)(s_nev - i) * sizeof(s_fresh[0]));
    s_ev[i] = (loop_event_t){ tick, s_pass, st, d1, d2 };
    s_fresh[i] = true;
    s_nev++;
    if (i < s_pi) s_pi++;
    changed();
    return true;
}

static void remove_pass(uint8_t pass)
{
    changing();
    int j = 0;
    for (int i = 0; i < s_nev; i++)
        if (s_ev[i].pass != pass) { s_ev[j] = s_ev[i]; s_fresh[j] = s_fresh[i]; j++; }
    s_nev = j;
    s_pi = 0;
    changed();
}

/* the loop's notes off, and the pedal up if the loop put it down */
static void silence(looper_emit_t emit)
{
    for (int n = 0; n < 128; n++)
        if (s_played_on[n]) {
            s_played_on[n] = false;
            if (emit) emit(&(midi_msg_t){ 0, MIDI_NOTE_OFF, (uint8_t)n, 0 });
        }
}

/* recording stops at tick t: notes still held end there, the pedal comes up */
static void close_pass(uint32_t t)
{
    for (int n = 0; n < 128; n++)
        if (s_rec_on[n]) {
            s_rec_on[n] = false;
            insert(t, MIDI_NOTE_OFF, (uint8_t)n, 0);
        }
    if (s_rec_pedal) { s_rec_pedal = false; insert(t, MIDI_CC, 64, 0); }
    s_pass = 0;
}

static bool recording(void) { return s_state == LOOP_RECORDING || s_state == LOOP_OVERDUB; }
bool looper_capturing(void) { return recording() || s_state == LOOP_COUNT_IN; }

static void start_pass(void)
{
    if (s_passes < 255) s_passes++;
    s_pass = s_passes;
}

void looper_input(const midi_msg_t *m)
{
    if (!recording() || !s_pass) return;
    const uint32_t len = loop_len();
    uint32_t t = (uint32_t)s_pos % len;
    const int type = MIDI_TYPE(m);
    if (MIDI_CHAN(m) == LOOP_DRUM_CHANNEL) {            /* a drum (the pads): its hit, on channel 10; it has no end */
        if (type != MIDI_NOTE_ON || !m->d2) return;
        uint32_t at = t;
        if (s_quant) {
            const uint32_t grid = LOOP_PPQ / (s_quant == 1 ? 2 : 4);
            at = ((t + grid / 2) / grid) * grid % len;
        }
        insert(at, m->status, m->d1, m->d2);
        return;
    }
    if (type == MIDI_NOTE_ON && m->d2) {
        int32_t shift = 0;
        if (s_quant) {
            const uint32_t grid = LOOP_PPQ / (s_quant == 1 ? 2 : 4);
            shift = (int32_t)(((t + grid / 2) / grid) * grid) - (int32_t)t;
        }
        if (s_rec_on[m->d1]) insert(t, MIDI_NOTE_OFF, m->d1, 0);    /* (played again while held) */
        s_rec_shift[m->d1] = shift;
        s_rec_on[m->d1] = insert((uint32_t)((int32_t)t + shift) % len, MIDI_NOTE_ON, m->d1, m->d2);
    } else if (type == MIDI_NOTE_OFF || type == MIDI_NOTE_ON) {
        if (!s_rec_on[m->d1]) return;           /* not started in this recording */
        s_rec_on[m->d1] = false;
        insert((uint32_t)((int32_t)t + s_rec_shift[m->d1] + (int32_t)len) % len, MIDI_NOTE_OFF, m->d1, 0);
    } else if (type == MIDI_CC && m->d1 == 64) {
        const bool down = m->d2 >= 64;
        if (down == s_rec_pedal) return;
        s_rec_pedal = down;
        insert(t, MIDI_CC, 64, m->d2);
    } else if (type == MIDI_CC && m->d1 == 1) {         /* the wheel and the bend: at most every 8 ms */
        if (s_blocks - s_last_wheel_at < 6 && m->d2 != 0) return;
        s_last_wheel_at = s_blocks;
        insert(t, MIDI_CC, 1, m->d2);
    } else if (type == MIDI_BEND) {
        if (s_blocks - s_last_bend_at < 6 && !(m->d1 == 0 && m->d2 == 64)) return;
        s_last_bend_at = s_blocks;
        insert(t, MIDI_BEND, m->d1, m->d2);
    }
}

static void play_event(int i, looper_emit_t emit)
{
    const loop_event_t *e = &s_ev[i];
    if (s_fresh[i]) return;                     /* just recorded: it was heard as it was played */
    const midi_msg_t m = { 0, e->status, e->d1, e->d2 };
    if ((e->status & 0x0F) == LOOP_DRUM_CHANNEL) { emit(&m); return; }   /* a drum hit: nothing to end */
    if ((e->status & 0xF0) == MIDI_NOTE_ON && e->d2) s_played_on[e->d1] = true;
    else if ((e->status & 0xF0) == MIDI_NOTE_OFF || (e->status & 0xF0) == MIDI_NOTE_ON) {
        if (!s_played_on[e->d1]) return;
        s_played_on[e->d1] = false;
    }
    emit(&m);
}

/* the click due in this block, if a beat falls in it */
static void schedule_click(double from, double to, double tps, uint32_t bar, bool always)
{
    s_click_at = -1;
    if (!(always || s_metro) || s_click_level == 0) return;
    const double beat = ceil(from / LOOP_PPQ) * LOOP_PPQ;
    if (beat >= to) return;
    s_click_at = (int)((beat - from) / tps);
    s_click_accent = ((uint32_t)beat % bar) == 0;
}

void looper_block(int frames, looper_emit_t emit)
{
    s_blocks++;
    const unsigned cmd = __atomic_exchange_n(&s_cmd, 0, __ATOMIC_ACQUIRE);
    const uint32_t len = loop_len();
    if (cmd & CMD_LOAD) {                       /* a recording from a file: in its place, stopped */
        silence(emit);
        s_state = LOOP_STOPPED;
        s_pos = 0;
        s_pass = 0;
        memset(s_rec_on, 0, sizeof(s_rec_on));
        s_rec_pedal = false;
        changing();
        memcpy(s_ev, s_load_ev, (size_t)s_load_n * sizeof(s_ev[0]));
        memset(s_fresh, 0, sizeof(s_fresh));
        for (int i = 0; i < s_load_n; i++) s_ev[i].pass = 1;
        s_nev = s_load_n;
        s_pi = 0;
        s_passes = s_load_n ? 1 : 0;
        changed();
        s_load_pending = false;
    }
    if (cmd & CMD_CLEAR) {
        silence(emit);
        s_pass = 0;
        memset(s_rec_on, 0, sizeof(s_rec_on));
        s_rec_pedal = false;
        changing();
        s_nev = s_pi = 0;
        s_passes = 0;
        changed();
        if (recording()) start_pass();          /* clearing while recording: recording goes on, afresh */
    }
    if (cmd & CMD_UNDO) {
        if (recording() && s_pass) {            /* undo while recording: that recording goes */
            uint8_t p = s_pass;
            memset(s_rec_on, 0, sizeof(s_rec_on));
            s_rec_pedal = false;
            remove_pass(p);
            silence(emit);
            if (s_passes) s_passes--;
            if (s_state == LOOP_RECORDING) s_state = LOOP_STOPPED;
            else s_state = LOOP_PLAYING;
            s_pass = 0;
        } else if (s_passes) {
            remove_pass(s_passes);
            silence(emit);
            s_passes--;
        }
    }
    if (cmd & CMD_PLAY_STOP) {
        if (s_state == LOOP_STOPPED) { s_state = LOOP_PLAYING; s_pos = 0; s_pi = 0; s_abs = 0; }
        else {
            if (recording()) close_pass((uint32_t)s_pos % len);
            silence(emit);
            s_state = LOOP_STOPPED;
            s_pos = 0;
        }
    }
    if (cmd & CMD_RECORD) {
        switch (s_state) {
        case LOOP_STOPPED: s_state = LOOP_COUNT_IN; s_pos = 0; break;
        case LOOP_COUNT_IN: s_state = LOOP_STOPPED; s_pos = 0; break;
        case LOOP_RECORDING: close_pass((uint32_t)s_pos % len); s_state = LOOP_PLAYING; break;
        case LOOP_PLAYING: s_state = LOOP_OVERDUB; start_pass(); break;
        case LOOP_OVERDUB: close_pass((uint32_t)s_pos % len); s_state = LOOP_PLAYING; break;
        }
    }

    const double tps = ticks_per_sample();
    const double from = s_pos, to = s_pos + tps * frames;
    s_tr_run = false;
    if (s_state == LOOP_STOPPED) { s_click_at = -1; s_pos_shown = 0; s_len_shown = len; return; }
    if (s_state == LOOP_COUNT_IN) {
        const uint32_t bar = bar_len();
        schedule_click(from, to, tps, bar, true);
        if (to >= bar) {                        /* the count-in is over: record from the top */
            s_pos = to - bar;
            s_abs = s_pos;                      /* the transport starts with the recording */
            s_tr_from = 0;
            s_tr_to = s_abs;
            s_tr_run = true;
            s_state = s_nev ? LOOP_OVERDUB : LOOP_RECORDING;
            s_pi = 0;
            while (s_pi < s_nev && s_ev[s_pi].tick < s_pos) play_event(s_pi++, emit);   /* (the block's last moment) */
            start_pass();
        } else s_pos = to;
        s_pos_shown = (uint32_t)s_pos;
        s_len_shown = len;
        return;
    }

    s_tr_from = s_abs;                          /* the transport moves on */
    s_abs += to - from;
    s_tr_to = s_abs;
    s_tr_run = true;
    /* playing (and recording): what's due between from and to, round the loop's end if need be */
    schedule_click(from, to, tps, bar_len(), false);
    double end = to;
    if (end >= len) end = len;
    while (s_pi < s_nev && s_ev[s_pi].tick < end) play_event(s_pi++, emit);
    if (to >= len) {                            /* round to the start */
        if (s_state == LOOP_RECORDING) {        /* the first time round is done: it plays */
            close_pass(len - 1);
            s_state = LOOP_PLAYING;
        } else if (s_state == LOOP_OVERDUB) {   /* held notes end at the loop's end, and go on recording */
            uint8_t p = s_pass;
            close_pass(len - 1);
            s_pass = p;
        }
        silence(emit);                          /* nothing hangs over the join */
        changing();
        memset(s_fresh, 0, sizeof(s_fresh));
        changed();
        s_pos = fmod(to - len, (double)len);
        s_pi = 0;
        while (s_pi < s_nev && s_ev[s_pi].tick < s_pos) play_event(s_pi++, emit);
    } else s_pos = to;
    s_pos_shown = (uint32_t)s_pos;
    s_len_shown = len;
}

bool looper_transport(double *from, double *to)
{
    *from = s_tr_from;
    *to = s_tr_to;
    return s_tr_run;
}

void looper_click(float *left, float *right, int frames)
{
    for (int i = 0; i < frames; i++) {
        if (i == s_click_at) {                  /* a beat: start a click (1.5 kHz on the bar, 1 kHz otherwise) */
            s_click_left = (int)(0.03f * s_fs);
            s_click_ph = 0;
            s_click_inc = 2.0f * (float)M_PI * (s_click_accent ? 1500.0f : 1000.0f) / s_fs;
            const float lv = (float)s_click_level / 127.0f;
            s_click_amp = 0.3f * lv * lv * (s_click_accent ? 1.0f : 0.7f);
            s_click_decay = expf(-1.0f / (0.006f * s_fs));
        }
        if (s_click_left <= 0) continue;
        const float x = s_click_amp * sinf(s_click_ph);
        s_click_ph += s_click_inc;
        s_click_amp *= s_click_decay;
        s_click_left--;
        float l = left[i] + x, r = right[i] + x;
        left[i] = l > 1.0f ? 1.0f : l < -1.0f ? -1.0f : l;
        right[i] = r > 1.0f ? 1.0f : r < -1.0f ? -1.0f : r;
    }
    s_click_at = -1;
}

/* ------------------------------------------------------------ for the screen */
void looper_status(loop_status_t *o)
{
    o->state = s_state;
    o->length = s_len_shown ? s_len_shown : loop_len();
    o->tick = s_pos_shown;
    const uint32_t bar = (uint32_t)(s_beats * LOOP_PPQ);
    if (o->state == LOOP_COUNT_IN) {
        o->bar = 0;
        o->beat = s_beats - (int)(o->tick / LOOP_PPQ);
    } else {
        o->bar = (int)(o->tick / bar) + 1;
        o->beat = (int)(o->tick % bar / LOOP_PPQ) + 1;
    }
    o->events = s_nev;
    o->passes = s_passes;
    o->version = s_version & ~1u;
}

int looper_copy(loop_event_t *out, int max)
{
    for (int tries = 0; tries < 20; tries++) {
        const unsigned v = __atomic_load_n(&s_version, __ATOMIC_ACQUIRE);
        if (v & 1) continue;                    /* the audio task is changing it: again */
        int n = s_nev < max ? s_nev : max;
        memcpy(out, s_ev, (size_t)n * sizeof(out[0]));
        if (__atomic_load_n(&s_version, __ATOMIC_ACQUIRE) == v) return n;
    }
    return 0;
}
