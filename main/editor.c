/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The patch editor: see editor.h. Everything here runs on the screen's (LVGL's) task. */
#include "editor.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include "lvgl.h"
#include "ui_kit.h"
#include "fm.h"
#include "syx.h"
#include "bank.h"
#include "synth.h"

/* ------------------------------------------------------------ state */
static lv_obj_t *s_page;                        /* the whole editor, on the top layer */
static uint8_t *s_v;                            /* the voice being edited (the caller's) */
static uint8_t s_orig[FM_VOICE_SIZE];           /* as it was: for Compare and Revert */
static editor_hooks_t s_hooks;
static int s_op = 1;                            /* the operator shown, 1..6 */
static int s_tab;                               /* 0 Operator, 1 Pitch EG, 2 LFO, 3 Voice */
static bool s_comparing;
static const uint8_t *s_pending;                /* a whole voice still to hand the synth */

static lv_obj_t *s_name, *s_cmp_btn, *s_alg_lbl, *s_fb_lbl, *s_diagram, *s_tabs[4], *s_content, *s_op_head;
static lv_obj_t *s_overlay;                     /* the rename or save dialog, over the editor */

enum { T_OPERATOR, T_PITCH, T_LFO, T_VOICE };

/* ------------------------------------------------------------ values */
enum { K_NUM, K_MODE, K_COARSE, K_FINE, K_DETUNE, K_CURVE, K_BP, K_TRNSP, K_TOGGLE, K_WAVE, K_LFOSPEED, K_OPWAVE };

typedef struct {
    const char *label;
    int16_t off;                                /* FM_OP_* for an operator's (op set), else the voice's */
    bool op;
    uint8_t max;
    uint8_t kind;
} prm_t;

#define TILES_MAX 16
static struct { const prm_t *p; lv_obj_t *ctl, *val; } s_tile[TILES_MAX];
static int s_ntiles;

static int prm_off(const prm_t *p)
{
    if (p->kind == K_OPWAVE) return fm_op_wave(s_op);  /* (after the DX7's bytes, not among the operator's) */
    return p->op ? fm_op_offset(s_op, p->off) : p->off;
}

static void note_name(int n, char *b, size_t cap)
{
    static const char *names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    snprintf(b, cap, "%s%d", names[((n % 12) + 12) % 12], n / 12 - 1);     /* MIDI 60 = C4, as the keyboard picture */
}

static void op_freq(const uint8_t *v, int op, char *b, size_t cap)
{
    const uint8_t *o = v + fm_op_offset(op, 0);
    if (o[FM_OP_MODE]) {
        double hz = pow(10.0, (o[FM_OP_FC] & 3) + o[FM_OP_FF] * 0.01);
        if (hz >= 1000) snprintf(b, cap, "%.3g kHz", hz / 1000);
        else snprintf(b, cap, "%.3g Hz", hz);
    } else snprintf(b, cap, "x %.2f", (o[FM_OP_FC] ? o[FM_OP_FC] : 0.5) * (1 + o[FM_OP_FF] * 0.01));
    int d = o[FM_OP_DET] - 7;
    if (d) snprintf(b + strlen(b), cap - strlen(b), "  %+d", d);
}

static void val_text(const prm_t *p, int v, char *b, size_t cap)
{
    static const char *curves[4] = { "-LIN", "-EXP", "+EXP", "+LIN" };
    static const char *waves[6] = { "Triangle", "Saw down", "Saw up", "Square", "Sine", "S & H" };
    const uint8_t *o = s_v + fm_op_offset(s_op, 0);
    switch (p->kind) {
    case K_MODE: snprintf(b, cap, "%s", v ? "Fixed" : "Ratio"); break;
    case K_COARSE:
        if (o[FM_OP_MODE]) snprintf(b, cap, "%d Hz", (int)pow(10, v & 3));
        else if (v) snprintf(b, cap, "%d", v);
        else snprintf(b, cap, "0.50");
        break;
    case K_FINE:
        if (o[FM_OP_MODE]) snprintf(b, cap, "x %.3f", pow(10.0, v * 0.01));
        else snprintf(b, cap, "+%d %%", v);
        break;
    case K_DETUNE: snprintf(b, cap, "%+d", v - 7); break;
    case K_CURVE: snprintf(b, cap, "%s", curves[v & 3]); break;
    case K_BP: note_name(v + 21, b, cap); break;
    case K_TRNSP: snprintf(b, cap, "%+d", v - 24); break;
    case K_TOGGLE: snprintf(b, cap, "%s", v ? "On" : "Off"); break;
    case K_WAVE: snprintf(b, cap, "%s", waves[v > 5 ? 0 : v]); break;
    case K_LFOSPEED: snprintf(b, cap, "%.2f Hz", (double)fm_lfo_hz(v)); break;
    case K_OPWAVE: {
        static const char *const ow[FM_WAVE_TYPES] = { "1 Sine", "2 Peaked", "3 Half", "4 Half peaked",
                                                       "5 Double", "6 Dbl peaked", "7 Dbl half", "8 Dbl half pk" };
        snprintf(b, cap, "%s", ow[v & 7]);
        break;
    }
    default: snprintf(b, cap, "%d", v); break;
    }
}

/* ------------------------------------------------------------ changing a value */
static void show_head(void);
static void draw_diagram(void);
static void eg_redraw(void);

static void send_whole(const uint8_t *v) { s_pending = v; editor_tick(); }

void editor_tick(void)
{
    if (s_pending && synth_set_patch(s_pending)) s_pending = NULL;
}

static void set_value(int off, int v)
{
    if (off < 0 || off >= FM_VOICE_SIZE || s_v[off] == v) return;
    if (s_comparing) {                          /* an edit ends the comparison: back to the edited voice */
        s_comparing = false;
        lv_obj_remove_state(s_cmp_btn, LV_STATE_CHECKED);
        send_whole(s_v);
    }
    s_v[off] = (uint8_t)v;
    if (!synth_edit(off, v)) send_whole(s_v);   /* (a full queue: the whole voice instead) */
}

static void tile_show(int i)
{
    char b[32];
    int v = s_v[prm_off(s_tile[i].p)];
    val_text(s_tile[i].p, v, b, sizeof(b));
    lv_label_set_text(s_tile[i].val, b);
    if (lv_obj_check_type(s_tile[i].ctl, &lv_slider_class) && !lv_obj_has_state(s_tile[i].ctl, LV_STATE_PRESSED)
        && lv_slider_get_value(s_tile[i].ctl) != v)
        lv_slider_set_value(s_tile[i].ctl, v, LV_ANIM_OFF);
}

static void tiles_show(void) { for (int i = 0; i < s_ntiles; i++) tile_show(i); }

static void after_change(const prm_t *p)
{
    if (p->op || p->off == FM_TRNSP) show_head();
    if (p->kind == K_MODE) tiles_show();        /* coarse and fine read differently */
    else for (int i = 0; i < s_ntiles; i++) if (s_tile[i].p == p) tile_show(i);
}

static void slider_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    const prm_t *p = s_tile[i].p;
    set_value(prm_off(p), lv_slider_get_value(lv_event_get_target_obj(e)));
    after_change(p);
}

static void cycle_cb(lv_event_t *e)                 /* a button that steps round a few choices */
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    const prm_t *p = s_tile[i].p;
    int off = prm_off(p);
    set_value(off, (s_v[off] + 1) % (p->max + 1));
    after_change(p);
}

static int knob_of(const prm_t *p);

/* a tile: label, value, and a slider (or, for a few choices, a button that steps through them).
 * A tall tile (the rows of five) has its value on a line of its own under the label, so long
 * values ("4 Half peaked") don't run into the label. */
#define TILE_H 62
#define TILE_H_TALL 80
static void tile_ex(lv_obj_t *parent, const prm_t *p, int x, int y, int w, bool tall)
{
    if (s_ntiles >= TILES_MAX) return;
    int i = s_ntiles++;
    s_tile[i].p = p;
    lv_obj_t *t = kit_box(parent, x, y, w, tall ? TILE_H_TALL : TILE_H, C_PANEL);
    lv_obj_set_style_radius(t, 8, 0);
    char lb[40];
    int kn = knob_of(p);
    if (kn) snprintf(lb, sizeof(lb), "%s  K%d", p->label, kn);   /* the KeyLab knob that moves it */
    else snprintf(lb, sizeof(lb), "%s", p->label);
    kit_text(t, 10, 6, &lv_font_montserrat_12, C_DIM, lb);
    if (tall) {
        s_tile[i].val = kit_text(t, 10, 24, &lv_font_montserrat_16, C_ACCENT, "");
        lv_obj_set_width(s_tile[i].val, w - 16);
        lv_label_set_long_mode(s_tile[i].val, LV_LABEL_LONG_MODE_CLIP);
    } else {
        s_tile[i].val = kit_text(t, 0, 4, &lv_font_montserrat_16, C_ACCENT, "");
        lv_obj_set_width(s_tile[i].val, w - 10);
        lv_obj_set_style_text_align(s_tile[i].val, LV_TEXT_ALIGN_RIGHT, 0);
    }
    const int dy = tall ? TILE_H_TALL - TILE_H : 0;
    if (p->max <= 5 && p->kind != K_NUM) {
        s_tile[i].ctl = kit_button(t, 10, 28 + dy, w - 20, 28, "Change", cycle_cb, (void *)(intptr_t)i);
    } else {
        s_tile[i].ctl = kit_slider(t, 14, 38 + dy, w - 28, 0, p->max, s_v[prm_off(p)], slider_cb);
        lv_obj_remove_event_cb(s_tile[i].ctl, slider_cb);  /* (added without the tile's number) */
        lv_obj_add_event_cb(s_tile[i].ctl, slider_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
    }
    tile_show(i);
}
static void tile(lv_obj_t *parent, const prm_t *p, int x, int y, int w) { tile_ex(parent, p, x, y, w, false); }

/* ------------------------------------------------------------ the envelope, to drag
 * Four points: each one's height is its level, and its distance from the one before is its rate
 * (further: slower). For an operator, a flat stretch shows the sustain at level 3; for the pitch
 * envelope, the middle line is level 50, no change. */
static struct {
    lv_obj_t *area, *line, *mid, *hdl[4], *lbl;
    lv_point_precise_t pts[6], midpts[2];
    bool pitch;
    int w, h;
} s_eg;

#define EG_PAD 14
#define EG_HOLD 56
/* a segment's width: never so short that the handles overlap */
#define SEG_MIN 30.0f
#define SEG_PX 1.15f
static float seg_w(int r) { return SEG_MIN + (99 - r) * SEG_PX; }
static int eg_r(int k) { return s_eg.pitch ? FM_PR1 + k : fm_op_offset(s_op, FM_OP_R1 + k); }
static int eg_l(int k) { return s_eg.pitch ? FM_PL1 + k : fm_op_offset(s_op, FM_OP_L1 + k); }
static float eg_y(int l) { return EG_PAD + (99 - l) * (float)(s_eg.h - 2 * EG_PAD) / 99.0f; }

static void eg_redraw(void)
{
    if (!s_eg.area) return;
    float x = EG_PAD;
    s_eg.pts[0] = (lv_point_precise_t){ x, eg_y(s_v[eg_l(3)]) };     /* from level 4 (where it rests) */
    for (int k = 0; k < 3; k++) {
        x += seg_w(s_v[eg_r(k)]);
        s_eg.pts[k + 1] = (lv_point_precise_t){ x, eg_y(s_v[eg_l(k)]) };
    }
    x += EG_HOLD;                                                    /* held */
    s_eg.pts[4] = (lv_point_precise_t){ x, eg_y(s_v[eg_l(2)]) };
    x += seg_w(s_v[eg_r(3)]);
    s_eg.pts[5] = (lv_point_precise_t){ x, eg_y(s_v[eg_l(3)]) };
    lv_line_set_points(s_eg.line, s_eg.pts, 6);
    static const int at[4] = { 1, 2, 3, 5 };                         /* the handles: levels 1-3, and 4 at the end */
    for (int k = 0; k < 4; k++)
        lv_obj_set_pos(s_eg.hdl[k], (int)s_eg.pts[at[k]].x - 14, (int)s_eg.pts[at[k]].y - 14);
    char b[96];
    snprintf(b, sizeof(b), "Rates  %d  %d  %d  %d   (faders 1-4)        Levels  %d  %d  %d  %d   (faders 5-8)",
             s_v[eg_r(0)], s_v[eg_r(1)], s_v[eg_r(2)], s_v[eg_r(3)], s_v[eg_l(0)], s_v[eg_l(1)], s_v[eg_l(2)], s_v[eg_l(3)]);
    lv_label_set_text(s_eg.lbl, b);
}

static void eg_drag(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(s_eg.area, &a);
    float x = (float)(p.x - a.x1), y = (float)(p.y - a.y1);
    int l = (int)lroundf(99.0f - (y - EG_PAD) * 99.0f / (float)(s_eg.h - 2 * EG_PAD));
    l = l < 0 ? 0 : l > 99 ? 99 : l;
    /* where this point's segment starts: the point before (for level 4, the end of the hold) */
    float x0 = k == 0 ? s_eg.pts[0].x : k == 3 ? s_eg.pts[4].x : s_eg.pts[k].x;
    int r = (int)lroundf(99.0f - (x - x0 - SEG_MIN) / SEG_PX);
    r = r < 0 ? 0 : r > 99 ? 99 : r;
    set_value(eg_l(k), l);
    set_value(eg_r(k), r);
    eg_redraw();
}

static void eg_build(lv_obj_t *parent, int x, int y, int w, int h, bool pitch)
{
    memset(&s_eg, 0, sizeof(s_eg));
    s_eg.pitch = pitch;
    s_eg.w = w;
    s_eg.h = h;
    s_eg.area = kit_box(parent, x, y, w, h, C_BG);
    lv_obj_set_style_radius(s_eg.area, 8, 0);
    lv_obj_set_style_border_width(s_eg.area, 1, 0);
    lv_obj_set_style_border_color(s_eg.area, lv_color_hex(C_LINE), 0);
    if (pitch) {                                                     /* level 50: no change */
        s_eg.midpts[0] = (lv_point_precise_t){ EG_PAD, eg_y(50) };
        s_eg.midpts[1] = (lv_point_precise_t){ w - EG_PAD, eg_y(50) };
        s_eg.mid = lv_line_create(s_eg.area);
        lv_line_set_points(s_eg.mid, s_eg.midpts, 2);
        lv_obj_set_style_line_color(s_eg.mid, lv_color_hex(C_LINE), 0);
        lv_obj_set_style_line_width(s_eg.mid, 2, 0);
        lv_obj_set_style_line_dash_width(s_eg.mid, 6, 0);
        lv_obj_set_style_line_dash_gap(s_eg.mid, 6, 0);
    }
    s_eg.line = lv_line_create(s_eg.area);
    lv_obj_set_style_line_color(s_eg.line, lv_color_hex(pitch ? C_BLUE : C_ACCENT), 0);
    lv_obj_set_style_line_width(s_eg.line, 3, 0);
    lv_obj_set_style_line_rounded(s_eg.line, true, 0);
    for (int k = 0; k < 4; k++) {
        lv_obj_t *hd = kit_box(s_eg.area, 0, 0, 28, 28, C_TEXT);
        lv_obj_set_style_radius(hd, 14, 0);
        lv_obj_add_flag(hd, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(hd, 12);
        lv_obj_add_event_cb(hd, eg_drag, LV_EVENT_PRESSING, (void *)(intptr_t)k);
        char n[4];
        snprintf(n, sizeof(n), "%d", k + 1);
        lv_obj_t *t = kit_centred(hd, 5, 28, &lv_font_montserrat_12, C_BG, n);
        (void)t;
        s_eg.hdl[k] = hd;
    }
    s_eg.lbl = kit_text(parent, x + 4, y + h + 6, &lv_font_montserrat_12, C_DIM, "");
    eg_redraw();
}

/* ------------------------------------------------------------ the algorithm, drawn
 * Carriers along the bottom, each modulator above what it modulates; a modulator feeding several
 * sits above the middle of them. Tap an operator to edit it. */
#define DG_W 330
#define DG_H 300
#define DG_BOX 40
#define DG_LINES 24
static lv_point_precise_t s_lp[DG_LINES][4];
static int s_nl;

static lv_obj_t *dg_line(lv_obj_t *parent, int n, uint32_t col)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_line_set_points(l, s_lp[s_nl], (uint32_t)n);
    lv_obj_set_style_line_color(l, lv_color_hex(col), 0);
    lv_obj_set_style_line_width(l, 2, 0);
    s_nl++;
    return l;
}

static void op_tap(lv_event_t *e);

static void draw_diagram(void)
{
    if (!s_diagram) return;
    lv_obj_clean(s_diagram);
    s_nl = 0;
    const int alg = s_v[FM_ALG] & 31;
    int level[7] = { 0 }, maxlv = 0;
    float xs[7] = { 0 };
    int primary[7] = { 0 };                     /* the lowest-numbered operator each one modulates */
    for (int op = 1; op <= 6; op++) {
        if (fm_alg_carrier(alg, op)) continue;
        for (int t = 1; t < op; t++)
            if (fm_alg_mods(alg, t) & (1u << (op - 1))) {
                if (!primary[op]) primary[op] = t;
                if (level[t] + 1 > level[op]) level[op] = level[t] + 1;
            }
        if (level[op] > maxlv) maxlv = level[op];
    }
    /* columns: each carrier's tree in turn, leaves taking the next column, parents over their middle */
    float col = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0) {
            /* a post-order walk from each carrier through the "primary" tree */
            int stack[16], sp = 0;
            bool done[7] = { false };
            for (int c = 1; c <= 6; c++) {
                if (!fm_alg_carrier(alg, c)) continue;
                stack[sp++] = c;
                while (sp) {
                    int op = stack[sp - 1];
                    int next = 0;
                    for (int m = 6; m > op; m--) if (primary[m] == op && !done[m]) { next = m; break; }
                    if (next) { stack[sp++] = next; continue; }
                    sp--;
                    float sum = 0;
                    int n = 0;
                    for (int m = op + 1; m <= 6; m++) if (primary[m] == op) { sum += xs[m]; n++; }
                    xs[op] = n ? sum / (float)n : col++;
                    done[op] = true;
                }
            }
        } else {
            for (int op = 6; op >= 1; op--) {   /* one feeding several: over their middle */
                float sum = 0;
                int n = 0;
                for (int t = 1; t < op; t++) if (fm_alg_mods(alg, t) & (1u << (op - 1))) { sum += xs[t]; n++; }
                if (n > 1) xs[op] = sum / (float)n;
            }
        }
    }
    const float cols = col < 1 ? 1 : col;
    const float dx = (float)(DG_W - 40) / cols, dy = maxlv ? (float)(DG_H - 100) / (float)(maxlv > 3 ? maxlv : 3) : 0;
    int px[7], py[7];
    for (int op = 1; op <= 6; op++) {
        px[op] = (int)(20 + dx * (xs[op] + 0.5f)) - DG_BOX / 2;
        py[op] = (int)(DG_H - 70 - dy * (float)level[op]) - DG_BOX / 2;
    }
    /* the connections, then the output, then the boxes over them */
    for (int t = 1; t <= 6; t++)
        for (int m = t + 1; m <= 6; m++)
            if (fm_alg_mods(alg, t) & (1u << (m - 1)) && s_nl < DG_LINES) {
                s_lp[s_nl][0] = (lv_point_precise_t){ px[m] + DG_BOX / 2, py[m] + DG_BOX };
                s_lp[s_nl][1] = (lv_point_precise_t){ px[t] + DG_BOX / 2, py[t] };
                dg_line(s_diagram, 2, C_DIM);
            }
    int lo = DG_W, hi = 0;
    for (int c = 1; c <= 6; c++)
        if (fm_alg_carrier(alg, c) && s_nl < DG_LINES) {
            int cx = px[c] + DG_BOX / 2;
            if (cx < lo) lo = cx;
            if (cx > hi) hi = cx;
            s_lp[s_nl][0] = (lv_point_precise_t){ cx, py[c] + DG_BOX };
            s_lp[s_nl][1] = (lv_point_precise_t){ cx, DG_H - 22 };
            dg_line(s_diagram, 2, C_ACCENT);
        }
    if (s_nl < DG_LINES) {
        s_lp[s_nl][0] = (lv_point_precise_t){ lo, DG_H - 22 };
        s_lp[s_nl][1] = (lv_point_precise_t){ hi, DG_H - 22 };
        dg_line(s_diagram, 2, C_ACCENT);
    }
    kit_text(s_diagram, hi + 8, DG_H - 30, &lv_font_montserrat_12, C_ACCENT, "out");
    /* feedback: a loop on the right of the operator, or from the loop's last operator back up */
    if (s_v[FM_FB] & 7 && s_nl < DG_LINES) {
        int f = fm_alg_fb_op(alg), src = fm_alg_fb_src(alg);
        int rx = px[f] + DG_BOX + 10;
        if (px[src] + DG_BOX + 10 > rx) rx = px[src] + DG_BOX + 10;
        s_lp[s_nl][0] = (lv_point_precise_t){ px[src] + DG_BOX, py[src] + DG_BOX / 2 + (src == f ? 8 : 0) };
        s_lp[s_nl][1] = (lv_point_precise_t){ rx, py[src] + DG_BOX / 2 + (src == f ? 8 : 0) };
        s_lp[s_nl][2] = (lv_point_precise_t){ rx, py[f] - 8 };
        s_lp[s_nl][3] = (lv_point_precise_t){ px[f] + DG_BOX / 2, py[f] - 8 };
        dg_line(s_diagram, 4, C_BLUE);
        if (s_nl < DG_LINES) {
            s_lp[s_nl][0] = (lv_point_precise_t){ px[f] + DG_BOX / 2, py[f] - 8 };
            s_lp[s_nl][1] = (lv_point_precise_t){ px[f] + DG_BOX / 2, py[f] };
            dg_line(s_diagram, 2, C_BLUE);
        }
    }
    for (int op = 1; op <= 6; op++) {
        const bool car = fm_alg_carrier(alg, op), sel = op == s_op;
        lv_obj_t *b = kit_box(s_diagram, px[op], py[op], DG_BOX, DG_BOX, sel ? C_ACCENT : car ? 0x3A2A22 : C_KEY);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(car ? C_ACCENT : C_LINE), 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(b, 8);
        lv_obj_add_event_cb(b, op_tap, LV_EVENT_CLICKED, (void *)(intptr_t)op);
        char n[4];
        snprintf(n, sizeof(n), "%d", op);
        kit_centred(b, 9, DG_BOX - 4, &lv_font_montserrat_16, sel ? C_BG : C_TEXT, n);
        if (s_v[fm_op_offset(op, FM_OP_OL)] == 0) lv_obj_set_style_opa(b, LV_OPA_50, 0);   /* silent */
    }
}

/* ------------------------------------------------------------ the tabs */
static const prm_t P_WAVE = { "Wave", 0, true, FM_WAVE_TYPES - 1, K_OPWAVE };
static const prm_t P_MODE = { "Freq", FM_OP_MODE, true, 1, K_MODE };
static const prm_t P_COARSE = { "Coarse", FM_OP_FC, true, 31, K_COARSE };
static const prm_t P_FINE = { "Fine", FM_OP_FF, true, 99, K_FINE };
static const prm_t P_DET = { "Detune", FM_OP_DET, true, 14, K_DETUNE };
static const prm_t P_OL = { "Output level", FM_OP_OL, true, 99, K_NUM };
static const prm_t P_KVS = { "Velocity", FM_OP_KVS, true, 7, K_NUM };
static const prm_t P_AMS = { "Tremolo (AMS)", FM_OP_AMS, true, 3, K_NUM };
static const prm_t P_RS = { "Rate scaling", FM_OP_RS, true, 7, K_NUM };
static const prm_t P_BP = { "Break pt", FM_OP_BP, true, 99, K_BP };
static const prm_t P_LD = { "L depth", FM_OP_LD, true, 99, K_NUM };
static const prm_t P_LC = { "L curve", FM_OP_LC, true, 3, K_CURVE };
static const prm_t P_RD = { "R depth", FM_OP_RD, true, 99, K_NUM };
static const prm_t P_RC = { "R curve", FM_OP_RC, true, 3, K_CURVE };
static const prm_t P_LFW = { "Wave", FM_LFW, false, 5, K_WAVE };
static const prm_t P_LFS = { "Speed", FM_LFS, false, 99, K_LFOSPEED };
static const prm_t P_LFD = { "Delay", FM_LFD, false, 99, K_NUM };
static const prm_t P_LFKS = { "Key sync", FM_LFKS, false, 1, K_TOGGLE };
static const prm_t P_LPMD = { "Pitch depth", FM_LPMD, false, 99, K_NUM };
static const prm_t P_LAMD = { "Amp depth", FM_LAMD, false, 99, K_NUM };
static const prm_t P_LPMS = { "Pitch sensitivity", FM_LPMS, false, 7, K_NUM };
static const prm_t P_TRNSP = { "Transpose", FM_TRNSP, false, 48, K_TRNSP };
static const prm_t P_OKS = { "Oscillator key sync", FM_OKS, false, 1, K_TOGGLE };

static void build_tab(void);

/* ------------------------------------------------------------ the KeyLab's controls on each page */
static const uint8_t KNOB_CC[9] = { 74, 71, 76, 77, 93, 18, 19, 16, 17 };
static const uint8_t FADER_CC[8] = { 73, 75, 79, 72, 80, 81, 82, 83 };
static const prm_t *const KNOBS_OP[9] = { &P_COARSE, &P_FINE, &P_DET, &P_OL, &P_KVS, &P_RS, &P_BP, &P_LD, &P_RD };
static const prm_t *const KNOBS_LFO[9] = { &P_LFW, &P_LFS, &P_LFD, &P_LPMD, &P_LAMD, &P_LPMS, &P_LFKS, NULL, NULL };
static const prm_t *const KNOBS_VOICE[9] = { &P_TRNSP, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };

static const prm_t *const *page_knobs(void)
{
    return s_tab == T_OPERATOR ? KNOBS_OP : s_tab == T_LFO ? KNOBS_LFO : s_tab == T_VOICE ? KNOBS_VOICE : NULL;
}

static int knob_of(const prm_t *p)               /* 1..9, or 0 */
{
    const prm_t *const *k = page_knobs();
    for (int i = 0; k && i < 9; i++) if (k[i] == p) return i + 1;
    return 0;
}

bool editor_control(int cc, int v)
{
    if (!s_page || s_overlay) return false;
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    for (int f = 0; f < 8; f++) {               /* faders: the envelope on show, rates then levels */
        if (FADER_CC[f] != cc) continue;
        if (!s_eg.area) return false;
        const int k = f & 3, off = f < 4 ? eg_r(k) : eg_l(k);
        set_value(off, (v * 99 + 63) / 127);
        eg_redraw();
        return true;
    }
    const prm_t *const *kn = page_knobs();
    for (int i = 0; kn && i < 9; i++) {
        if (KNOB_CC[i] != cc || !kn[i]) continue;
        const prm_t *p = kn[i];
        set_value(prm_off(p), (v * p->max + 63) / 127);
        after_change(p);
        return true;
    }
    return false;
}

static void show_head(void)
{
    if (!s_op_head || s_tab != T_OPERATOR) return;
    char b[96], f[32];
    const int alg = s_v[FM_ALG] & 31;
    op_freq(s_v, s_op, f, sizeof(f));
    if (fm_alg_carrier(alg, s_op)) snprintf(b, sizeof(b), "OPERATOR %d   carrier   %s", s_op, f);
    else {
        int n = snprintf(b, sizeof(b), "OPERATOR %d   modulates", s_op);
        for (int t = 1; t < s_op; t++) if (fm_alg_mods(alg, t) & (1u << (s_op - 1))) n += snprintf(b + n, sizeof(b) - n, " %d", t);
        snprintf(b + n, sizeof(b) - n, "   %s", f);
    }
    lv_label_set_text(s_op_head, b);
}

static void op_pick(int op)
{
    s_op = op;
    s_tab = T_OPERATOR;
    build_tab();
    draw_diagram();
}
static void op_tap(lv_event_t *e) { op_pick((int)(intptr_t)lv_event_get_user_data(e)); }
static void op_chip(lv_event_t *e) { op_pick((int)(intptr_t)lv_event_get_user_data(e)); }

static void rename_open(lv_event_t *e);
static void init_voice(lv_event_t *e);

static void build_tab(void)
{
    lv_obj_clean(s_content);
    s_ntiles = 0;
    s_op_head = NULL;
    s_eg.area = NULL;
    for (int i = 0; i < 4; i++) {
        lv_obj_set_style_bg_color(s_tabs[i], lv_color_hex(i == s_tab ? C_ACCENT : C_KEY), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_tabs[i], 0), lv_color_hex(i == s_tab ? C_BG : C_TEXT), 0);
    }
    const int W = 658, tw4 = (W - 3 * 8) / 4, tw5 = (W - 4 * 8) / 5;
    switch (s_tab) {
    case T_OPERATOR: {
        s_op_head = kit_text(s_content, 0, 8, &lv_font_montserrat_16, C_TEXT, "");
        for (int op = 1; op <= 6; op++) {       /* quick choice of operator */
            char n[4];
            snprintf(n, sizeof(n), "%d", op);
            lv_obj_t *b = kit_button(s_content, W - (7 - op) * 44, 0, 38, 36, n, op_chip, (void *)(intptr_t)op);
            if (op == s_op) lv_obj_set_style_bg_color(b, lv_color_hex(C_ACCENT), 0);
        }
        show_head();
        const int ww = 170, tn = (W - ww - 4 * 8) / 4;  /* the wave's names are long: its tile is wider */
        tile_ex(s_content, &P_WAVE, 0, 44, ww, true);
        tile_ex(s_content, &P_MODE, ww + 8, 44, tn, true);
        tile_ex(s_content, &P_COARSE, ww + 8 + (tn + 8), 44, tn, true);
        tile_ex(s_content, &P_FINE, ww + 8 + 2 * (tn + 8), 44, tn, true);
        tile_ex(s_content, &P_DET, W - tn, 44, tn, true);
        /* (rows: the narrow tiles are taller; the envelope gives up the height) */
        const int r2 = 44 + TILE_H_TALL + 8, eg = r2 + TILE_H + 8, r4 = 446 - TILE_H_TALL;
        tile(s_content, &P_OL, 0, r2, tw4);
        tile(s_content, &P_KVS, tw4 + 8, r2, tw4);
        tile(s_content, &P_AMS, 2 * (tw4 + 8), r2, tw4);
        tile(s_content, &P_RS, 3 * (tw4 + 8), r2, tw4);
        eg_build(s_content, 0, eg, W, r4 - eg - 26, false);
        tile_ex(s_content, &P_BP, 0, r4, tw5, true);
        tile_ex(s_content, &P_LD, tw5 + 8, r4, tw5, true);
        tile_ex(s_content, &P_LC, 2 * (tw5 + 8), r4, tw5, true);
        tile_ex(s_content, &P_RD, 3 * (tw5 + 8), r4, tw5, true);
        tile_ex(s_content, &P_RC, 4 * (tw5 + 8), r4, tw5, true);
        break;
    }
    case T_PITCH:
        kit_text(s_content, 0, 8, &lv_font_montserrat_16, C_TEXT, "PITCH ENVELOPE");
        kit_text(s_content, 180, 10, &lv_font_montserrat_12, C_DIM, "The dashed line is level 50: no change. Every operator in ratio mode follows it.");
        eg_build(s_content, 0, 44, W, 300, true);
        break;
    case T_LFO:
        kit_text(s_content, 0, 8, &lv_font_montserrat_16, C_TEXT, "LFO");
        kit_text(s_content, 60, 10, &lv_font_montserrat_12, C_DIM, "Vibrato and tremolo; the mod wheel adds vibrato. Each operator's tremolo is on its own page.");
        tile(s_content, &P_LFW, 0, 44, tw4);
        tile(s_content, &P_LFS, tw4 + 8, 44, tw4);
        tile(s_content, &P_LFD, 2 * (tw4 + 8), 44, tw4);
        tile(s_content, &P_LFKS, 3 * (tw4 + 8), 44, tw4);
        tile(s_content, &P_LPMD, 0, 114, tw4);
        tile(s_content, &P_LPMS, tw4 + 8, 114, tw4);
        tile(s_content, &P_LAMD, 2 * (tw4 + 8), 114, tw4);
        break;
    case T_VOICE:
        kit_text(s_content, 0, 8, &lv_font_montserrat_16, C_TEXT, "VOICE");
        tile(s_content, &P_TRNSP, 0, 44, tw4);
        tile(s_content, &P_OKS, tw4 + 8, 44, tw4);
        kit_button(s_content, 2 * (tw4 + 8), 44, tw4, 62, "Rename", rename_open, NULL);
        kit_button(s_content, 3 * (tw4 + 8), 44, tw4, 62, "Start afresh", init_voice, NULL);
        kit_text(s_content, 0, 130, &lv_font_montserrat_12, C_DIM,
                 "Start afresh makes this voice INIT VOICE: one sine wave, to build a sound from nothing.\n"
                 "Revert (at the top) brings back the voice as it was when the editor opened.");
        break;
    }
}

static void tab_tap(lv_event_t *e)
{
    s_tab = (int)(intptr_t)lv_event_get_user_data(e);
    build_tab();
}

/* ------------------------------------------------------------ the algorithm and feedback */
static void show_alg(void)
{
    char b[32];
    snprintf(b, sizeof(b), "Algorithm %d", (s_v[FM_ALG] & 31) + 1);
    lv_label_set_text(s_alg_lbl, b);
    snprintf(b, sizeof(b), "Feedback %d", s_v[FM_FB] & 7);
    lv_label_set_text(s_fb_lbl, b);
    draw_diagram();
    show_head();
}

static void alg_step(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    set_value(FM_ALG, ((s_v[FM_ALG] & 31) + d + 32) % 32);
    show_alg();
}

static void fb_step(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    int f = (s_v[FM_FB] & 7) + d;
    set_value(FM_FB, f < 0 ? 0 : f > 7 ? 7 : f);
    show_alg();
}

/* ------------------------------------------------------------ the top */
static void show_name(void)
{
    char b[FM_NAME_LEN + 8];
    fm_patch_name(s_v, b, sizeof(b));
    if (memcmp(s_v, s_orig, FM_VOICE_SIZE)) strcat(b, " *");
    lv_label_set_text(s_name, b);
}

static void refresh_all(void)
{
    show_name();
    show_alg();
    build_tab();
}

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
    refresh_all();
}

static void init_voice(lv_event_t *e)
{
    (void)e;
    char name[FM_NAME_LEN];
    memcpy(name, s_v + FM_NAME, FM_NAME_LEN);
    fm_init_voice(s_v);
    memcpy(s_v + FM_NAME, name, FM_NAME_LEN);  /* keeping its name */
    s_comparing = false;
    lv_obj_remove_state(s_cmp_btn, LV_STATE_CHECKED);
    send_whole(s_v);
    s_op = 1;
    refresh_all();
}

static void close_overlay(void)
{
    if (s_overlay) { lv_obj_delete(s_overlay); s_overlay = NULL; }
}

static void done_cb(lv_event_t *e)
{
    (void)e;
    close_overlay();
    bool changed = memcmp(s_v, s_orig, FM_VOICE_SIZE) != 0;
    if (s_comparing) send_whole(s_v);           /* leave the edited voice playing */
    lv_obj_delete(s_page);
    s_page = NULL;
    s_diagram = NULL;
    synth_knobs_elsewhere(false);
    s_eg.area = NULL;
    if (s_hooks.closed) s_hooks.closed(changed);
}

/* ------------------------------------------------------------ rename */
static lv_obj_t *s_ta;

static void rename_done(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) {
        const char *t = lv_textarea_get_text(s_ta);
        for (int i = 0; i < FM_NAME_LEN; i++) {
            char ch = i < (int)strlen(t) ? t[i] : ' ';
            set_value(FM_NAME + i, (ch >= 32 && ch < 127) ? ch : ' ');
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
    kit_text(s_overlay, 180, 24, &lv_font_montserrat_16, C_DIM, "Up to 10 characters. The tick keeps it; the cross leaves it as it was.");
    s_ta = lv_textarea_create(s_overlay);
    lv_obj_set_pos(s_ta, 262, 70);
    lv_obj_set_size(s_ta, 500, 56);
    lv_textarea_set_one_line(s_ta, true);
    lv_textarea_set_max_length(s_ta, FM_NAME_LEN);
    lv_obj_set_style_text_font(s_ta, &lv_font_montserrat_28, 0);
    char b[FM_NAME_LEN + 1];
    fm_patch_name(s_v, b, sizeof(b));
    lv_textarea_set_text(s_ta, b);
    lv_obj_t *kb = lv_keyboard_create(s_overlay);
    lv_obj_set_size(kb, 1024, 440);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_UPPER);
    lv_keyboard_set_textarea(kb, s_ta);
    lv_obj_add_event_cb(kb, rename_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, rename_done, LV_EVENT_CANCEL, NULL);
}

/* ------------------------------------------------------------ save: a slot of the user bank */
static bank_t *s_user;                          /* the user bank as it is on the card */
static int s_slot = -1;
static lv_obj_t *s_slot_btn[SYX_BANK_VOICES], *s_save_msg, *s_save_go;

static void save_show(void)
{
    char b[64], nm[FM_NAME_LEN + 1];
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        if (s_user && k < s_user->voices) fm_patch_name(s_user->voice[k], nm, sizeof(nm));
        else snprintf(nm, sizeof(nm), "(empty)");
        snprintf(b, sizeof(b), "%2d  %s", k + 1, nm);
        lv_label_set_text(lv_obj_get_child(s_slot_btn[k], 0), b);
        lv_obj_set_style_bg_color(s_slot_btn[k], lv_color_hex(k == s_slot ? C_ACCENT : C_KEY), 0);
        lv_obj_set_style_text_color(s_slot_btn[k], lv_color_hex(k == s_slot ? C_BG : C_TEXT), 0);
    }
    if (s_slot < 0) lv_label_set_text(s_save_msg, "Choose a slot");
    else {
        char me[FM_NAME_LEN + 1];
        fm_patch_name(s_v, me, sizeof(me));
        if (s_user && s_slot < s_user->voices) fm_patch_name(s_user->voice[s_slot], nm, sizeof(nm));
        else snprintf(nm, sizeof(nm), "nothing");
        snprintf(b, sizeof(b), "%s into slot %d, in place of %s", me, s_slot + 1, nm);
        lv_label_set_text(s_save_msg, b);
    }
    if (s_slot < 0) lv_obj_add_state(s_save_go, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_save_go, LV_STATE_DISABLED);
}

static void slot_tap(lv_event_t *e)
{
    s_slot = (int)(intptr_t)lv_event_get_user_data(e);
    save_show();
}

static void save_cancel(lv_event_t *e) { (void)e; close_overlay(); }

static void save_go(lv_event_t *e)
{
    (void)e;
    if (s_slot < 0) return;
    char msg[80];
    if (!bank_save_voice(BANK_USER_PATH, s_slot, s_v, msg, sizeof(msg))) {
        lv_label_set_text(s_save_msg, msg);
        lv_obj_set_style_text_color(s_save_msg, lv_color_hex(C_ACCENT), 0);
        return;
    }
    memcpy(s_orig, s_v, FM_VOICE_SIZE);         /* saved: this is the voice now */
    int slot = s_slot;
    close_overlay();
    show_name();
    if (s_hooks.saved) s_hooks.saved(BANK_USER_PATH, slot);
}

static void save_open(lv_event_t *e)
{
    (void)e;
    close_overlay();
    if (!s_user) s_user = lv_malloc(sizeof(bank_t));
    if (s_user && !bank_read_path(BANK_USER_PATH, s_user)) s_user->voices = 0;   /* not there yet: made on saving */
    s_overlay = kit_box(s_page, 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    kit_text(s_overlay, 16, 16, &lv_font_montserrat_28, C_ACCENT, "SAVE TO THE USER BANK");
    kit_text(s_overlay, 470, 24, &lv_font_montserrat_16, C_DIM, "sienna/User.syx on the card");
    kit_button(s_overlay, 1024 - 12 - 120, 10, 120, 44, "Cancel", save_cancel, NULL);
    const int gx = 12, gy = 70, gw = 1000, cw = (gw - 3 * 8) / 4, ch = 50;
    for (int k = 0; k < SYX_BANK_VOICES; k++) {
        int c = k / 8, r = k % 8;               /* down the columns, as the DX7 numbers them */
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

/* ------------------------------------------------------------ opening */
bool editor_is_open(void) { return s_page != NULL; }

void editor_open(uint8_t *voice, const editor_hooks_t *hooks)
{
    if (s_page) return;
    s_v = voice;
    memcpy(s_orig, voice, FM_VOICE_SIZE);
    s_hooks = *hooks;
    s_comparing = false;
    s_pending = NULL;
    s_op_head = NULL;                               /* (deleted with the last editor page; build_tab makes a new one) */
    s_slot = -1;
    if (s_op < 1 || s_op > 6) s_op = 1;
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);    /* nothing underneath is touched */
    synth_knobs_elsewhere(true);                    /* the knobs are the editor's now */

    lv_obj_t *t = kit_text(s_page, 16, 14, &lv_font_montserrat_28, C_ACCENT, "EDIT");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    s_name = kit_text(s_page, 110, 18, &lv_font_montserrat_22, C_TEXT, "");
    lv_obj_set_width(s_name, 300);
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

    /* left: the algorithm */
    lv_obj_t *left = kit_box(s_page, 12, 66, DG_W + 10, 522, C_PANEL);
    lv_obj_set_style_radius(left, 10, 0);
    kit_button(left, 10, 10, 48, 44, LV_SYMBOL_LEFT, alg_step, (void *)(intptr_t)-1);
    s_alg_lbl = kit_centred(left, 22, DG_W + 10, &lv_font_montserrat_22, C_TEXT, "");
    kit_button(left, DG_W + 10 - 58, 10, 48, 44, LV_SYMBOL_RIGHT, alg_step, (void *)(intptr_t)1);
    s_diagram = kit_box(left, 5, 66, DG_W, DG_H, C_PANEL);
    kit_text(left, 12, DG_H + 74, &lv_font_montserrat_12, C_DIM, "Tap an operator to edit it.");
    kit_button(left, 10, 522 - 64, 48, 44, LV_SYMBOL_MINUS, fb_step, (void *)(intptr_t)-1);
    s_fb_lbl = kit_centred(left, 522 - 52, DG_W + 10, &lv_font_montserrat_22, C_TEXT, "");
    kit_button(left, DG_W + 10 - 58, 522 - 64, 48, 44, LV_SYMBOL_PLUS, fb_step, (void *)(intptr_t)1);

    /* right: the tabs */
    static const char *names[4] = { "Operator", "Pitch EG", "LFO", "Voice" };
    for (int i = 0; i < 4; i++)
        s_tabs[i] = kit_button(s_page, 354 + i * 168, 66, 160, 44, names[i], tab_tap, (void *)(intptr_t)i);
    s_content = kit_box(s_page, 354, 120, 658, 468, C_BG);
    refresh_all();
}
