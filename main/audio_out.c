/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* The sound output: see audio_out.h.
 *
 * The I2S channel is our own (small DMA queue); the ES8311 is driven through esp_codec_dev,
 * exactly as Waveshare's BSP does it (same pins, I2C address and amplifier pin), and set to the
 * same format. Samples are written to I2S directly. */
#include "audio_out.h"
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "synth.h"

static const char *TAG = "audio";

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_dac;                         /* the PCM5102A on the header */
static esp_codec_dev_handle_t s_codec;
static volatile bool s_running;
static volatile unsigned long s_late, s_blocks;
static volatile float s_load, s_peak;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static bool IRAM_ATTR on_late(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    (void)h; (void)ev; (void)ctx;
    if (s_running) s_late++;
    return false;
}

static int s_overloaded;                     /* blocks in a row that took (almost) their whole period */
static volatile unsigned s_yields;           /* times it had to let go */

static void audio_task(void *arg)
{
    (void)arg;
    static float l[AUDIO_BLOCK], r[AUDIO_BLOCK];
    static int16_t out[AUDIO_BLOCK * 2];
    static int32_t dac[AUDIO_BLOCK * 2];
    const float period_us = 1e6f * AUDIO_BLOCK / AUDIO_RATE;
    float avg = 0;
    for (;;) {
        int64_t t0 = esp_timer_get_time();
        synth_render(l, r, AUDIO_BLOCK);
        for (int i = 0; i < AUDIO_BLOCK; i++) {                /* belt and braces: ±1.0 at most */
            l[i] = l[i] > 1.0f ? 1.0f : l[i] < -1.0f ? -1.0f : l[i];
            r[i] = r[i] > 1.0f ? 1.0f : r[i] < -1.0f ? -1.0f : r[i];
            float hl = l[i], hr = r[i];
            int16_t m = (int16_t)((hl + hr) * 16383.5f);      /* the ES8311 is mono: both sides, mixed */
            out[2 * i] = m;
            out[2 * i + 1] = m;
            dac[2 * i] = (int32_t)(hl * 2147483520.0f);        /* just under 2^31: ±1.0 can't wrap */
            dac[2 * i + 1] = (int32_t)(hr * 2147483520.0f);
        }
        float load = (float)(esp_timer_get_time() - t0) / period_us;
        avg += (load - avg) * 0.01f;
        taskENTER_CRITICAL(&s_mux);
        s_load = avg;
        if (load > s_peak) s_peak = load;
        taskEXIT_CRITICAL(&s_mux);
        size_t done = 0;
        i2s_channel_write(s_tx, out, sizeof(out), &done, portMAX_DELAY);   /* waits for room: the pace */
        if (s_dac) i2s_channel_write(s_dac, dac, sizeof(dac), &done, portMAX_DELAY);
        s_blocks++;
        s_running = true;
        /* Overloaded (a block taking its whole period, so the writes above never wait), this
         * task would never pause, and at its priority nothing else on this core could run: the
         * screen's second drawing thread among them, so the screen froze while the sound went on.
         * Now, after 16 such blocks in a row (~21 ms), it lets go for a tick. The sound breaks up
         * either way when it's overloaded; the screen no longer does. */
        if (load > 0.97f) {
            if (++s_overloaded >= 16) { s_overloaded = 0; s_yields++; vTaskDelay(1); }
        } else s_overloaded = 0;
    }
}

/* Step 36: a PCM5122 (the IQaudio / Raspberry Pi DAC+) wired where the PCM5102A goes, plus SDA and SCL
 * on the board's I2C header. If one answers at 0x4C or 0x4D, set it up as
 * a clock slave from BCK, I2S with 32-bit words, at 0 dB (the synth's volume is its own, digital). */
static const char *s_dac_name = "PCM5102A";
const char *audio_out_dac_name(void) { return s_dac_name; }
static void pcm5122_setup(void)
{
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (!bus) return;
    uint16_t addr = 0;
    for (uint16_t a = 0x4C; a <= 0x4D && !addr; a++) if (i2c_master_probe(bus, a, 50) == ESP_OK) addr = a;
    if (!addr) return;                                  /* none: a PCM5102A, which needs nothing */
    i2c_master_dev_handle_t dev;
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 100000 };
    if (i2c_master_bus_add_device(bus, &dc, &dev) != ESP_OK) return;
    static const uint8_t setup[][2] = {
        { 0x00, 0x00 },                                 /* page 0 */
        { 0x02, 0x10 },                                 /* standby while it's set up */
        { 0x01, 0x11 },                                 /* registers and modules to their defaults */
        { 0x0D, 0x10 },                                 /* the PLL from BCK (there's no master clock) */
        { 0x25, 0x08 },                                 /* ignore clock halts */
        { 0x28, 0x03 },                                 /* I2S, 32-bit words: all of our slots */
        { 0x3D, 48 }, { 0x3E, 48 },                     /* 0 dB */
        { 0x03, 0x00 },                                 /* not muted */
        { 0x02, 0x00 },                                 /* run */
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof(setup) / sizeof(setup[0]) && ok; i++)
        ok = i2c_master_transmit(dev, setup[i], 2, 50) == ESP_OK;
    i2c_master_bus_rm_device(dev);
    if (ok) {
        s_dac_name = "IQaudio DAC+ (PCM5122)";
        ESP_LOGI(TAG, "PCM5122 (IQaudio DAC+) at I2C 0x%02X: set up as a clock slave from BCK, 32-bit, 0 dB", addr);
    } else ESP_LOGW(TAG, "a PCM5122 at 0x%02X didn't take its settings", addr);
}

bool audio_out_start(void)
{

    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    cc.dma_desc_num = AUDIO_BLOCKS;
    cc.dma_frame_num = AUDIO_BLOCK;
    cc.auto_clear = true;                               /* silence, not a buzz, if we're ever late */
    if (i2s_new_channel(&cc, &s_tx, NULL) != ESP_OK) { ESP_LOGE(TAG, "no I2S channel"); return false; }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = BSP_I2S_MCLK, .bclk = BSP_I2S_SCLK, .ws = BSP_I2S_LCLK,
            .dout = BSP_I2S_DOUT, .din = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    if (i2s_channel_init_std_mode(s_tx, &sc) != ESP_OK) { ESP_LOGE(TAG, "I2S set-up failed"); return false; }
    i2s_event_callbacks_t cbs = { .on_send_q_ovf = on_late };
    i2s_channel_register_event_callback(s_tx, &cbs, NULL);   /* before enabling, as the driver requires */
    i2s_channel_enable(s_tx);                           /* running before the codec opens, as in the BSP */

    /* the ES8311 on the board's I2C bus, as the BSP sets it up */
    if (bsp_i2c_init() != ESP_OK) { ESP_LOGE(TAG, "no I2C bus"); return false; }
    audio_codec_i2s_cfg_t ic = { .port = I2S_NUM_1, .rx_handle = NULL, .tx_handle = s_tx };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&ic);
    audio_codec_i2c_cfg_t i2c = { .port = BSP_I2C_NUM, .addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = bsp_i2c_get_handle() };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&i2c);
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    if (!data_if || !ctrl || !gpio) { ESP_LOGE(TAG, "codec interfaces failed"); return false; }
    es8311_codec_cfg_t ec = {
        .ctrl_if = ctrl,
        .gpio_if = gpio,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = BSP_POWER_AMP_IO,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .hw_gain = { .pa_voltage = 5.0, .codec_dac_voltage = 3.3 },
    };
    const audio_codec_if_t *es = es8311_codec_new(&ec);
    if (!es) { ESP_LOGE(TAG, "ES8311 not found"); return false; }
    esp_codec_dev_cfg_t dc = { .dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = es, .data_if = data_if };
    s_codec = esp_codec_dev_new(&dc);
    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 2, .channel_mask = 0, .sample_rate = AUDIO_RATE };
    if (!s_codec || esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) { ESP_LOGE(TAG, "codec didn't open"); return false; }
    esp_codec_dev_set_out_vol(s_codec, 60);

    /* the PCM5102A on the header: the same rate and queue, 32-bit slots, no master clock */
    i2s_chan_config_t dcc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    dcc.dma_desc_num = AUDIO_BLOCKS;
    dcc.dma_frame_num = AUDIO_BLOCK;
    dcc.auto_clear = true;
    i2s_std_config_t dsc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED, .bclk = DAC_PIN_BCK, .ws = DAC_PIN_LCK,
            .dout = DAC_PIN_DIN, .din = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    if (i2s_new_channel(&dcc, &s_dac, NULL) == ESP_OK && i2s_channel_init_std_mode(s_dac, &dsc) == ESP_OK &&
        i2s_channel_register_event_callback(s_dac, &cbs, NULL) == ESP_OK && i2s_channel_enable(s_dac) == ESP_OK) {
        ESP_LOGI(TAG, "I2S DAC output on GPIO%d (BCK), %d (LCK), %d (DIN): 32-bit I2S", DAC_PIN_BCK, DAC_PIN_LCK, DAC_PIN_DIN);
        pcm5122_setup();                                /* an IQaudio DAC+ there instead? */
    } else {
        ESP_LOGE(TAG, "the PCM5102A's I2S output couldn't start: speaker only");
        if (s_dac) { i2s_del_channel(s_dac); s_dac = NULL; }
    }

    /* the second core, above everything but the system's own tasks */
    if (xTaskCreatePinnedToCore(audio_task, "audio", 4096, NULL, 20, NULL, 1) != pdPASS) return false;
    ESP_LOGI(TAG, "on-board codec: %d Hz, %d-frame blocks, %d queued (%.1f ms)", AUDIO_RATE, AUDIO_BLOCK,
             AUDIO_BLOCKS, 1000.0f * AUDIO_BLOCK * AUDIO_BLOCKS / AUDIO_RATE);
    return true;
}

void audio_out_volume(int percent)
{
    if (s_codec) esp_codec_dev_set_out_vol(s_codec, percent);
}

void audio_out_stats(audio_stats_t *o)
{
    taskENTER_CRITICAL(&s_mux);
    o->load = s_load;
    o->load_peak = s_peak;
    s_peak = 0;
    taskEXIT_CRITICAL(&s_mux);
    o->blocks = s_blocks;
    o->late = s_late;
    o->latency_ms = 1000.0f * AUDIO_BLOCK * AUDIO_BLOCKS / AUDIO_RATE;
}
