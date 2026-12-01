/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The microSD card: see sd.h. The same set-up as Waveshare's BSP (slot 0, 4-bit, the on-chip LDO
 * channel 4 for the card's power), but with formatting switched off here, whatever the BSP's
 * settings say, and the power driver released again on unmounting. */
#include "sd.h"
#include <stdio.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"

static const char *TAG = "sd";
static sdmmc_card_t *s_card;
static sd_pwr_ctrl_handle_t s_pwr;
static int s_users;                                 /* a recording keeps it while a backup comes and goes */

bool sd_mount(char *msg, int cap)
{
    if (s_card) { s_users++; return true; }
    const esp_vfs_fat_sdmmc_mount_config_t mc = {
        .format_if_mount_failed = false,            /* never: it may hold someone's music */
        .max_files = 3,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sd_pwr_ctrl_ldo_config_t ldo = { .ldo_chan_id = 4 };
    if (sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_pwr) != ESP_OK) {
        snprintf(msg, (size_t)cap, "The card slot didn't start");
        s_pwr = NULL;
        return false;
    }
    host.pwr_ctrl_handle = s_pwr;
    const sdmmc_slot_config_t slot = {             /* slot 0 uses the IO MUX pins: none given here */
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 4,
        .flags = 0,
    };
    esp_err_t e = esp_vfs_fat_sdmmc_mount(SD_ROOT, &host, &slot, &mc, &s_card);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "no card mounted (%s)", esp_err_to_name(e));
        snprintf(msg, (size_t)cap, e == ESP_FAIL ? "The card isn't readable (not FAT?)" : "No card in the slot");
        s_card = NULL;
        sd_pwr_ctrl_del_on_chip_ldo(s_pwr);
        s_pwr = NULL;
        return false;
    }
    mkdir(SD_DIR, 0777);                             /* fine if it's there already */
    s_users = 1;
    return true;
}

void sd_unmount(void)
{
    if (!s_card) return;
    if (--s_users > 0) return;                       /* someone else still using it */
    s_users = 0;
    esp_vfs_fat_sdcard_unmount(SD_ROOT, s_card);
    s_card = NULL;
    if (s_pwr) { sd_pwr_ctrl_del_on_chip_ldo(s_pwr); s_pwr = NULL; }
}
