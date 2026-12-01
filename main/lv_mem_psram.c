/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * LVGL's memory in PSRAM.
 *
 * Every LVGL object (each row in the file list is four of them) is a small
 * allocation. With the default settings those land in internal RAM, which the
 * Wi-Fi and USB drivers need for DMA - running it dry crashes the Wi-Fi driver.
 * This puts all of LVGL's own allocations in the 32 MB PSRAM instead.
 *
 * Active only when menuconfig has:
 *   LVGL configuration -> Memory settings -> Default malloc implementation
 *     = "Implement the functions externally"  (LV_STDLIB_CUSTOM)
 * With any other choice this file compiles to nothing.
 */
#include "lvgl.h"

#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM
#include <string.h>
#include "esp_heap_caps.h"

#define LV_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    (void)mem; (void)bytes;
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, LV_CAPS);
    return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);      /* PSRAM full: anywhere */
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *q = heap_caps_realloc(p, new_size, LV_CAPS);
    return q ? q : heap_caps_realloc(p, new_size, MALLOC_CAP_8BIT);
}

void lv_free_core(void *p)
{
    heap_caps_free(p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon)
{
    multi_heap_info_t i;
    heap_caps_get_info(&i, LV_CAPS);
    memset(mon, 0, sizeof(*mon));
    mon->total_size = i.total_free_bytes + i.total_allocated_bytes;
    mon->free_size = i.total_free_bytes;
    mon->free_biggest_size = i.largest_free_block;
    mon->free_cnt = i.free_blocks;
    mon->used_cnt = i.allocated_blocks;
    mon->max_used = mon->total_size - i.minimum_free_bytes;
    mon->used_pct = mon->total_size ? (uint8_t)(100 - (100ull * i.total_free_bytes) / mon->total_size) : 0;
    mon->frag_pct = i.total_free_bytes ? (uint8_t)(100 - (100ull * i.largest_free_block) / i.total_free_bytes) : 0;
}

lv_result_t lv_mem_test_core(void)
{
    return heap_caps_check_integrity(LV_CAPS, true) ? LV_RESULT_OK : LV_RESULT_INVALID;
}
#endif
