/*
 * The printer's IPP-over-USB channels. Each one is a USB interface with one
 * endpoint per direction, and carries one HTTP exchange at a time.
 *
 * Two groups of functions, for two kinds of task:
 * - the USB client task attaches and detaches the printer. It must never wait
 *   for a transfer, because it is the task that finishes them;
 * - the print server's tasks claim a channel and move data over it.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "http_relay.h"
#include "usb/usb_host.h"
#include "usb_desc.h"

/* Call once, before anything else here. */
void usb_channels_init(void);

/* ---- For the USB client task ---- */

/* Returns how many channels the printer offers. */
int usb_channels_attach(usb_host_client_handle_t client, usb_device_handle_t device,
                        const usb_desc_config_t *config);

/* The printer was unplugged: nobody can claim a channel any more, and all waits end. */
void usb_channels_detach(void);

/* True once every channel is given back, so the device may be closed. Call it until it is. */
bool usb_channels_detached(void);

/* ---- For the print server's tasks ---- */

typedef struct usb_channel usb_channel_t;

/* RELAY_IO_TIMEOUT: all channels are busy. RELAY_IO_GONE: there is no usable printer. */
relay_io_result_t usb_channel_claim(usb_channel_t **out, uint32_t timeout_ms);

/* `clean` false resets the channel. That drops leftover bytes, but the DCP-T220 does not forget a half-received request. */
void usb_channel_release(usb_channel_t *ch, bool clean);

/*
 * Keeps every channel from being claimed, for a restart that must not cut off a
 * job. False: a request is under way, and nothing changed. While held, claims
 * wait as if the printer were busy.
 */
bool usb_channels_hold(void);
void usb_channels_resume(void);

/* These four follow the printer_* functions of relay_io_t. */
relay_io_result_t usb_channel_send(usb_channel_t *ch, const uint8_t *data, size_t len);
relay_io_result_t usb_channel_sent(usb_channel_t *ch, uint32_t timeout_ms);
int usb_channel_read(usb_channel_t *ch, uint8_t *buf, size_t size, uint32_t timeout_ms);
bool usb_channel_has_data(usb_channel_t *ch);
