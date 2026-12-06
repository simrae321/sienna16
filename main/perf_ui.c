/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The Performances page: see perf_ui.h. */
#include "perf_ui.h"
#include "ui_kit.h"
#include <stdio.h>
#include <string.h>

static lv_obj_t *s_page, *s_slot_btn[PERF_SLOTS], *s_msg, *s_recall, *s_save, *s_rename, *s_clear, *s_overlay, *s_ta;
static int s_slot = -1;
static uint32_t s_armed_at;                     /* Save over / Clear: tapped once, waiting for a second */
static int s_armed;                             /* 1 save, 2 clear */
static char s_current[PERF_NAME_LEN + 1];

bool perf_ui_is_open(void) { return s_page != NULL; }
const char *perf_ui_current(void) { return s_current; }

static void say(const char *t, bool warn)
{
    lv_label_set_text(s_msg, t);
    lv_obj_set_style_text_color(s_msg, lv_color_hex(warn ? C_ACCENT : C_TEXT), 0);
}

static void disarm(void)
{
    s_armed = 0;
    if (s_save) lv_label_set_text(lv_obj_get_child(s_save, 0), "Save here");
    if (s_clear) lv_label_set_text(lv_obj_get_child(s_clear, 0), "Clear");
}

static void describe(int slot)
{
    const perf_t *p = perf_get(slot);
    char b[200];
    if (!p->used) { snprintf(b, sizeof(b), "Slot %d is empty: Save here keeps the set-up as it is now.", slot + 1); say(b, false); return; }
    static const char *const part[SYNTH_PARTS] = { "Keys", "Loop", "Steps" };
    int n = snprintf(b, sizeof(b), "%s:", p->name);
    for (int q = 0; q < SYNTH_PARTS && n < (int)sizeof(b); q++)
        if (p->has_part[q]) n += snprintf(b + n, sizeof(b) - (size_t)n, "  %s %s", part[q], p->part[q].name);
    if (p->tempo >= 40.0f && n < (int)sizeof(b)) snprintf(b + n, sizeof(b) - (size_t)n, "  %d BPM", (int)(p->tempo + 0.5f));
    say(b, false);
}

static void show(void)
{
    char b[48];
    for (int k = 0; k < PERF_SLOTS; k++) {
        const perf_t *p = perf_get(k);
        snprintf(b, sizeof(b), "%2d  %s", k + 1, p->used ? p->name : "(empty)");
        lv_label_set_text(lv_obj_get_child(s_slot_btn[k], 0), b);
        lv_obj_set_style_bg_color(s_slot_btn[k], lv_color_hex(k == s_slot ? C_ACCENT : C_KEY), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_slot_btn[k], 0), lv_color_hex(k == s_slot ? C_BG : p->used ? C_TEXT : C_DIM), 0);
    }
    const bool used = s_slot >= 0 && perf_get(s_slot)->used;
    lv_obj_t *const need_used[3] = { s_recall, s_rename, s_clear };
    for (int i = 0; i < 3; i++) { if (used) lv_obj_remove_state(need_used[i], LV_STATE_DISABLED); else lv_obj_add_state(need_used[i], LV_STATE_DISABLED); }
    if (s_slot >= 0) lv_obj_remove_state(s_save, LV_STATE_DISABLED); else lv_obj_add_state(s_save, LV_STATE_DISABLED);
}

static void slot_cb(lv_event_t *e)
{
    s_slot = (int)(intptr_t)lv_event_get_user_data(e);
    disarm();
    describe(s_slot);
    show();
}

static void close_page(void)
{
    if (!s_page) return;
    lv_obj_delete(s_page);
    s_page = s_msg = s_recall = s_save = s_rename = s_clear = s_overlay = s_ta = NULL;
    memset(s_slot_btn, 0, sizeof(s_slot_btn));
}
static void done_cb(lv_event_t *e) { (void)e; close_page(); }

static void recall_cb(lv_event_t *e)
{
    (void)e;
    if (s_slot < 0 || !perf_get(s_slot)->used) return;
    const perf_t *p = perf_get(s_slot);
    char missing[64] = "";
    static const char *const part[SYNTH_PARTS] = { "Keys", "Loop", "Steps" };
    for (int q = 0; q < SYNTH_PARTS; q++)
        if (p->has_part[q] && !ui_part_recall(q, &p->part[q])) {
            const size_t l = strlen(missing);
            snprintf(missing + l, sizeof(missing) - l, "%s%s", l ? ", " : "", part[q]);
        }
    perf_apply(p);
    snprintf(s_current, sizeof(s_current), "%s", p->name);
    ui_recalled();
    if (missing[0]) {                            /* stay, and say what couldn't be found */
        char b[160];
        snprintf(b, sizeof(b), "%s is back, but the %s sound wasn't found (its bank isn't on the card?)", p->name, missing);
        say(b, true);
        return;
    }
    close_page();
}

static void save_cb(lv_event_t *e)
{
    (void)e;
    if (s_slot < 0) return;
    const perf_t *old = perf_get(s_slot);
    const uint32_t now = lv_tick_get();
    if (old->used && (s_armed != 1 || now - s_armed_at > 3000)) {   /* over one: tap again to be sure */
        disarm();
        s_armed = 1;
        s_armed_at = now;
        lv_label_set_text(lv_obj_get_child(s_save, 0), "Sure?");
        char b[96];
        snprintf(b, sizeof(b), "Tap Sure? to save over %s", old->name);
        say(b, true);
        return;
    }
    disarm();
    static perf_t p;                            /* (static: not on the screen task's stack) */
    memset(&p, 0, sizeof(p));
    snprintf(p.name, sizeof(p.name), "%s", old->used ? old->name : "");
    for (int q = 0; q < SYNTH_PARTS; q++) { ui_part_now(q, &p.part[q]); p.has_part[q] = p.part[q].name[0] != 0; }
    perf_capture(&p);
    char msg[96];
    const bool ok = perf_store(s_slot, &p, msg, sizeof(msg));
    if (ok) snprintf(s_current, sizeof(s_current), "%s", perf_get(s_slot)->name);
    say(msg, !ok);
    show();
    if (ok) ui_recalled();
}

static void clear_cb(lv_event_t *e)
{
    (void)e;
    if (s_slot < 0 || !perf_get(s_slot)->used) return;
    const uint32_t now = lv_tick_get();
    if (s_armed != 2 || now - s_armed_at > 3000) {
        disarm();
        s_armed = 2;
        s_armed_at = now;
        lv_label_set_text(lv_obj_get_child(s_clear, 0), "Sure?");
        return;
    }
    disarm();
    char msg[96];
    say(msg, !perf_clear(s_slot, msg, sizeof(msg)));
    show();
}

/* rename: up to 16 characters */
static void rename_done(lv_event_t *e)
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY && s_slot >= 0) {
        char msg[96];
        const bool ok = perf_rename(s_slot, lv_textarea_get_text(s_ta), msg, sizeof(msg));
        if (ok && s_current[0]) snprintf(s_current, sizeof(s_current), "%s", perf_get(s_slot)->name);
        lv_obj_delete(s_overlay);
        s_overlay = s_ta = NULL;
        say(msg, !ok);
        show();
        if (ok) ui_recalled();
        return;
    }
    if (c == LV_EVENT_CANCEL) { lv_obj_delete(s_overlay); s_overlay = s_ta = NULL; }
}
static void rename_cb(lv_event_t *e)
{
    (void)e;
    if (s_slot < 0 || !perf_get(s_slot)->used || s_overlay) return;
    disarm();
    s_overlay = kit_box(s_page, 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    kit_text(s_overlay, 16, 16, &lv_font_montserrat_28, C_ACCENT, "RENAME");
    kit_text(s_overlay, 180, 24, &lv_font_montserrat_16, C_DIM, "Up to 16 characters. The tick keeps it; the cross leaves it as it was.");
    s_ta = lv_textarea_create(s_overlay);
    lv_obj_set_pos(s_ta, 212, 70);
    lv_obj_set_size(s_ta, 600, 56);
    lv_textarea_set_one_line(s_ta, true);
    lv_textarea_set_max_length(s_ta, PERF_NAME_LEN);
    lv_obj_set_style_text_font(s_ta, &lv_font_montserrat_28, 0);
    lv_textarea_set_text(s_ta, perf_get(s_slot)->name);
    lv_obj_t *kb = lv_keyboard_create(s_overlay);
    lv_obj_set_size(kb, 1024, 440);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, s_ta);
    lv_obj_add_event_cb(kb, rename_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, rename_done, LV_EVENT_CANCEL, NULL);
}

void perf_ui_open(lv_event_t *e)
{
    (void)e;
    if (s_page) return;
    perf_load();                                /* (the card may have changed) */
    s_slot = -1;
    s_armed = 0;
    s_page = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = kit_text(s_page, 16, 16, &lv_font_montserrat_28, C_ACCENT, "PERFORMANCES");
    lv_obj_set_style_text_letter_space(t, 2, 0);
    kit_text(s_page, 300, 24, &lv_font_montserrat_16, C_DIM, "The whole set-up, kept in sienna/Performances.txt");
    kit_button(s_page, 1024 - 12 - 120, 10, 120, 44, "Done", done_cb, NULL);
    const int gx = 12, gy = 66, gw = 1000, cw = (gw - 3 * 8) / 4, ch = 50;
    for (int k = 0; k < PERF_SLOTS; k++) {
        const int c = k / 8, r = k % 8;
        lv_obj_t *bt = kit_button(s_page, gx + c * (cw + 8), gy + r * (ch + 5), cw, ch, "", slot_cb, (void *)(intptr_t)k);
        lv_obj_t *l = lv_obj_get_child(bt, 0);
        lv_obj_set_width(l, cw - 16);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        s_slot_btn[k] = bt;
    }
    const int y = 524;
    s_msg = kit_text(s_page, 16, y + 4, &lv_font_montserrat_16, C_TEXT, "Tap a slot. Recall brings it back: the three parts' sounds, the effects, levels, filters, arpeggiator, chord and tempo.");
    lv_obj_set_width(s_msg, 470);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    s_recall = kit_button(s_page, 498, y, 140, 56, "Recall", recall_cb, NULL);
    lv_obj_set_style_bg_color(s_recall, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_bg_color(s_recall, lv_color_hex(C_LINE), LV_STATE_DISABLED);
    s_save = kit_button(s_page, 646, y, 140, 56, "Save here", save_cb, NULL);
    s_rename = kit_button(s_page, 794, y, 110, 56, "Rename", rename_cb, NULL);
    s_clear = kit_button(s_page, 912, y, 100, 56, "Clear", clear_cb, NULL);
    show();
}
