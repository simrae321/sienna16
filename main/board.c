/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The 7" touchscreen, through its BSP. */
#include "board.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"

lv_display_t *board_display_start(void)
{
    bsp_display_cfg_t cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_180,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
        .touch_flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
    };
    /* the screen's task on core 0, away from the sound (core 1); it now does all the drawing
     * itself (no LVGL draw threads), so a little more stack than the adapter's 8 KB */
    cfg.lv_adapter_cfg.task_core_id = 0;
    cfg.lv_adapter_cfg.task_stack_size = 12 * 1024;
    return bsp_display_start_with_config(&cfg);
}

bool ui_lock(int timeout_ms) { return bsp_display_lock((uint32_t)timeout_ms); }
void ui_unlock(void) { bsp_display_unlock(); }
void board_brightness(int percent) { bsp_display_brightness_set(percent); }
