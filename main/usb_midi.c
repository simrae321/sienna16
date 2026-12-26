/*
 * SPDX-FileCopyrightText: 2026 S. Rae
 * SPDX-License-Identifier: Apache-2.0
 */
/* A USB MIDI keyboard: see usb_midi.h.
 *
 * USB MIDI 1.0 in brief: the keyboard has an Audio-class interface of subclass 3 (MIDI Streaming)
 * with a bulk IN endpoint. Each 4 bytes it sends are one event packet: the virtual port ("cable")
 * and a code in the first byte, then the MIDI message itself. We keep one IN transfer waiting
 * at all times, so a key reaches us within a USB frame (1 ms at full speed). */
#include "usb_midi.h"
#include "kbmap.h"
#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

static const char *TAG = "usb_midi";

static usb_midi_cb_t s_cb;
static void *s_cb_arg;
static usb_host_client_handle_t s_client;

static usb_device_handle_t s_dev;               /* the keyboard, NULL if none */
static usb_transfer_t *s_xfer;
static int s_intf = -1;
static uint8_t s_ep;
static volatile bool s_in_flight, s_closing;
static volatile int s_new_addr;                 /* a device to look at, 0 if none */
static volatile bool s_gone;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static usb_midi_status_t s_st;

static void set_problem(const char *fmt, const char *arg)
{
    taskENTER_CRITICAL(&s_mux);
    snprintf(s_st.problem, sizeof(s_st.problem), fmt, arg ? arg : "");
    taskEXIT_CRITICAL(&s_mux);
}

void usb_midi_status(usb_midi_status_t *out)
{
    taskENTER_CRITICAL(&s_mux);
    *out = s_st;
    taskEXIT_CRITICAL(&s_mux);
}

/* ------------------------------------------------------------ descriptors */
static void str_ascii(const usb_str_desc_t *d, char *out, size_t cap)
{
    size_t o = 0;
    if (d) {
        int n = (d->bLength - 2) / 2;
        for (int i = 0; i < n && o + 1 < cap; i++) {
            uint16_t c = d->wData[i];
            out[o++] = (c >= 32 && c < 127) ? (char)c : '?';
        }
    }
    out[o] = 0;
}

/* The first MIDI Streaming interface with an IN endpoint: its number, the endpoint, its packet
 * size, and how many virtual ports ("embedded jacks") that endpoint carries. */
static bool find_midi(const usb_config_desc_t *cfg, int *intf, uint8_t *ep, uint16_t *mps, unsigned *cables)
{
    const uint8_t *p = (const uint8_t *)cfg;
    int total = cfg->wTotalLength, cur_if = -1;
    bool ms = false, after_in = false;
    *intf = -1;
    *cables = 0;
    for (int o = 0; o + 2 <= total;) {
        int len = p[o], type = p[o + 1];
        if (len < 2 || o + len > total) break;
        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE && len >= 9) {
            cur_if = p[o + 2];
            ms = p[o + 3] == 0 && p[o + 5] == 1 && p[o + 6] == 3;  /* alt 0, Audio class, MIDI Streaming */
            after_in = false;
        } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && len >= 7) {
            after_in = false;
            int kind = p[o + 3] & 3;                                /* 2 bulk, 3 interrupt */
            if (ms && *intf < 0 && (p[o + 2] & 0x80) && (kind == 2 || kind == 3)) {
                *intf = cur_if;
                *ep = p[o + 2];
                *mps = (uint16_t)((p[o + 4] | (p[o + 5] << 8)) & 0x7FF);
                after_in = true;
            }
        } else if (type == 0x25 && after_in && len >= 4 && p[o + 2] == 0x01) {   /* CS_ENDPOINT, MS_GENERAL */
            *cables = p[o + 3];
            after_in = false;
        }
        o += len;
    }
    return *intf >= 0 && *mps >= 4;
}

/* ------------------------------------------------------------ receiving */
static void in_done(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        int n = t->actual_num_bytes & ~3;
        unsigned sx[4] = { 0, 0, 0, 0 };
        for (int i = 0; i < n; i += 4) {
            midi_msg_t m;
            const uint8_t *p = &t->data_buffer[i];
            if (midi_from_usb(p, &m)) { kbmap_msg(&m); if (s_cb) s_cb(&m, s_cb_arg); }
            else if ((p[0] & 0x0F) >= 0x5 && (p[0] & 0x0F) <= 0x7 && (p[0] >> 4) < 4) sx[p[0] >> 4]++;   /* a SysEx ends */
        }
        taskENTER_CRITICAL(&s_mux);
        for (int c = 0; c < 4; c++) s_st.sysex[c] += sx[c];
        s_st.packets += n / 4;
        taskEXIT_CRITICAL(&s_mux);
    }
    bool again = !s_closing && (t->status == USB_TRANSFER_STATUS_COMPLETED ||
                                t->status == USB_TRANSFER_STATUS_TIMED_OUT);
    if (again && usb_host_transfer_submit(t) == ESP_OK) return;
    if (!s_closing && t->status != USB_TRANSFER_STATUS_NO_DEVICE) {
        ESP_LOGW(TAG, "the keyboard's endpoint stopped (status %d)", (int)t->status);
        set_problem("The keyboard stopped sending: unplug it and plug it in again%s", "");
    }
    s_in_flight = false;
}

/* ------------------------------------------------------------ plugging in and out */
static void open_dev(int addr)
{
    usb_device_handle_t dev;
    if (usb_host_device_open(s_client, (uint8_t)addr, &dev) != ESP_OK) return;
    usb_device_info_t info;
    const usb_device_desc_t *dd;
    const usb_config_desc_t *cfg;
    char name[48];
    if (usb_host_device_info(dev, &info) != ESP_OK || usb_host_get_device_descriptor(dev, &dd) != ESP_OK ||
        usb_host_get_active_config_descriptor(dev, &cfg) != ESP_OK) {
        usb_host_device_close(s_client, dev);
        return;
    }
    str_ascii(info.str_desc_product, name, sizeof(name));
    if (!name[0]) snprintf(name, sizeof(name), "USB device %04x:%04x", dd->idVendor, dd->idProduct);

    int intf;
    uint8_t ep = 0;
    uint16_t mps = 0;
    unsigned cables;
    if (!find_midi(cfg, &intf, &ep, &mps, &cables)) {
        ESP_LOGW(TAG, "%s (%04x:%04x) isn't a MIDI device", name, dd->idVendor, dd->idProduct);
        set_problem("%s isn't a MIDI device", name);
        usb_host_device_close(s_client, dev);
        return;
    }
    if (usb_host_interface_claim(s_client, dev, (uint8_t)intf, 0) != ESP_OK) {
        set_problem("Couldn't use %s's MIDI interface", name);
        usb_host_device_close(s_client, dev);
        return;
    }
    usb_transfer_t *t;
    if (usb_host_transfer_alloc(mps, 0, &t) != ESP_OK) {
        usb_host_interface_release(s_client, dev, (uint8_t)intf);
        usb_host_device_close(s_client, dev);
        return;
    }
    t->device_handle = dev;
    t->bEndpointAddress = ep;
    t->callback = in_done;
    t->context = NULL;
    t->num_bytes = mps;
    t->timeout_ms = 0;

    s_dev = dev;
    s_xfer = t;
    s_intf = intf;
    s_ep = ep;
    s_closing = false;
    s_in_flight = usb_host_transfer_submit(t) == ESP_OK;

    taskENTER_CRITICAL(&s_mux);
    memset(&s_st, 0, sizeof(s_st));
    s_st.connected = true;
    s_st.high_speed = info.speed == USB_SPEED_HIGH;
    memcpy(s_st.name, name, sizeof(s_st.name));     /* same size, terminated */
    s_st.vid = dd->idVendor;
    s_st.pid = dd->idProduct;
    s_st.cables = cables;
    taskEXIT_CRITICAL(&s_mux);
    if (kbmap_select(name)) ESP_LOGI(TAG, "%s: its knobs mapped (kbmap.h)", name);
    ESP_LOGI(TAG, "%s (%04x:%04x, %s speed): MIDI interface %d, endpoint 0x%02x, %u-byte packets, %u port(s)",
             name, dd->idVendor, dd->idProduct, s_st.high_speed ? "high" : "full", intf, ep, mps, cables);
}

static void close_dev(void)
{
    if (!s_dev) return;
    s_closing = true;
    if (s_in_flight) {
        usb_host_endpoint_halt(s_dev, s_ep);
        usb_host_endpoint_flush(s_dev, s_ep);
        for (int i = 0; i < 50 && s_in_flight; i++) usb_host_client_handle_events(s_client, pdMS_TO_TICKS(10));
    }
    usb_host_endpoint_clear(s_dev, s_ep);
    usb_host_interface_release(s_client, s_dev, (uint8_t)s_intf);
    if (!s_in_flight) usb_host_transfer_free(s_xfer);       /* else leak it rather than free it in use */
    usb_host_device_close(s_client, s_dev);
    s_dev = NULL;
    s_xfer = NULL;
    s_intf = -1;
    taskENTER_CRITICAL(&s_mux);
    s_st.connected = false;
    taskEXIT_CRITICAL(&s_mux);
    kbmap_select("");
    ESP_LOGI(TAG, "keyboard unplugged");
    if (s_cb) {                                             /* nothing left sounding */
        midi_msg_t off = { .cable = 0, .status = MIDI_CC, .d1 = 123, .d2 = 0 };
        s_cb(&off, s_cb_arg);
    }
}

static void client_event(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (!s_dev) s_new_addr = msg->new_dev.address;
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        if (msg->dev_gone.dev_hdl == s_dev) s_gone = true;
    }
}

static void client_task(void *arg)
{
    (void)arg;
    usb_host_client_config_t cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 8,
        .async = { .client_event_callback = client_event, .callback_arg = NULL },
    };
    if (usb_host_client_register(&cfg, &s_client) != ESP_OK) {
        ESP_LOGE(TAG, "couldn't register with the USB host");
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "waiting for a MIDI keyboard on the USB-A port");
    {   /* one already there: the host starts before this client, so it won't be announced */
        uint8_t addr[8];
        int n = 0;
        if (usb_host_device_addr_list_fill(sizeof(addr), addr, &n) == ESP_OK)
            for (int i = 0; i < n && !s_dev; i++) open_dev(addr[i]);
    }
    for (;;) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(50));
        if (s_gone) {
            s_gone = false;
            close_dev();
        }
        if (s_new_addr && !s_dev) {
            int a = s_new_addr;
            s_new_addr = 0;
            open_dev(a);
        }
    }
}

void usb_midi_start(usb_midi_cb_t cb, void *arg)
{
    s_cb = cb;
    s_cb_arg = arg;
    /* high priority: the notes go straight from here to the synth */
    xTaskCreate(client_task, "usb_midi", 4096, NULL, 15, NULL);
}
