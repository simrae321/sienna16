/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The screen's building blocks and colours, shared by the main page (ui.c) and the editor (editor.c). */
#pragma once
#include "lvgl.h"

#define C_BG      0x101418
#define C_PANEL   0x1A2026
#define C_LINE    0x2C343C
#define C_KEY     0x262D34
#define C_TEXT    0xE6EAEE
#define C_DIM     0x8A949E
#define C_ACCENT  0xE8794A                     /* sienna */
#define C_OK      0x4CD08A
#define C_BLUE    0x6AB7FF

lv_obj_t *kit_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg);
lv_obj_t *kit_text(lv_obj_t *parent, int x, int y, const lv_font_t *f, uint32_t col, const char *s);
lv_obj_t *kit_centred(lv_obj_t *parent, int y, int w, const lv_font_t *f, uint32_t col, const char *s);
lv_obj_t *kit_bar(lv_obj_t *parent, int x, int y, int w, int h, int lo, int hi, uint32_t col);
lv_obj_t *kit_button(lv_obj_t *parent, int x, int y, int w, int h, const char *label, lv_event_cb_t cb, void *arg);
lv_obj_t *kit_slider(lv_obj_t *parent, int x, int y, int w, int lo, int hi, int v, lv_event_cb_t cb);
