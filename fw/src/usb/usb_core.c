// SPDX-License-Identifier: MIT AND Apache-2.0
// The parts of the AC79 SDK's USB device support (usb_device.c, descriptor.c, user_setup.c and task_pc.c) that the
// MIDI class needs, reduced to this one class and to the full-speed controller USB0.
// Adapted from JieLi's AC79 AIoT SDK, Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd., under the Apache
// License 2.0, and changed for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
#include "app_config.h"

#include "system/includes.h"
#include "event/event.h"
#include "event/device_event.h"
#include "irq.h"
#include "init.h"
#include "gpio.h"
#include "usb/device/usb_stack.h"
#include "usb_config.h"
#include "usb/device/descriptor.h"

#include "usb_core.h"
#include "midi2_usb.h"
#include "midi2_identity.h"

static u8 *ep0_dma_buffer[USB_MAX_HW_NUM];

// ---- Descriptors -------------------------------------------------------------------------------------------------

static const u8 device_descriptor[] = {
    USB_DT_DEVICE_SIZE,
    USB_DT_DEVICE,
    0x00, 0x02,                         // bcdUSB 2.00, as every SDK demo reports on this controller
    0x00,                               // class, subclass, protocol: defined by the interfaces
    0x00,
    0x00,
    EP0_SETUP_LEN,
    LOBYTE(MIDI2_USB_VID), HIBYTE(MIDI2_USB_VID),
    LOBYTE(MIDI2_USB_PID), HIBYTE(MIDI2_USB_PID),
    0x00, 0x01,                         // bcdDevice 1.00
    MIDI2_STR_MANUFACTURER,
    MIDI2_STR_PRODUCT,
    MIDI2_STR_SERIAL,
    0x01,                               // one configuration
};

static const u8 language_string[] = {
    0x04, 0x03, 0x09, 0x04
};

static const u8 serial_string_default[] = {
    0x22, 0x03, 0x30, 0x00, 0x30, 0x00, 0x30, 0x00, 0x30, 0x00, 0x36, 0x00, 0x46, 0x00, 0x36, 0x00,
    0x34, 0x00, 0x30, 0x00, 0x39, 0x00, 0x36, 0x00, 0x42, 0x00, 0x32, 0x00, 0x32, 0x00, 0x45, 0x00,
    0x37, 0x00
};

// The configuration descriptor's 9-byte header. The stack fills in the total length and the interface count.
static const u8 config_descriptor[] = {
    USB_DT_CONFIG_SIZE,
    USB_DT_CONFIG,
    0, 0,
    0,
    0x01,
    0x00,
    0x80,                               // bus powered
    50,                                 // 100 mA
};

// The longest string sent, in characters. "SMK-37 Elite MIDI 2.0" is 21. The SDK library hands these functions its
// 768-byte setup buffer (USB_SETUP_SIZE), the one it builds the whole configuration descriptor in, so there's room.
#define STRING_CHARS_MAX 32

// ASCII to a UTF-16 string descriptor of up to STRING_CHARS_MAX characters. Returns the descriptor length.
static u32 ascii_string_descriptor(u8 *out, const char *text)
{
    u32 count = 0;
    while (text[count] && count < STRING_CHARS_MAX) {
        out[2 + count * 2] = (u8)text[count];
        out[3 + count * 2] = 0;
        count++;
    }
    out[0] = (u8)(2 + count * 2);
    out[1] = USB_DT_STRING;
    return out[0];
}

void get_device_descriptor(u8 *ptr, const usb_dev usb_id)
{
    memcpy(ptr, device_descriptor, USB_DT_DEVICE_SIZE);
}

void get_language_str(u8 *ptr)
{
    memcpy(ptr, language_string, language_string[0]);
}

void get_manufacture_str(u8 *ptr)
{
    ascii_string_descriptor(ptr, midi2_manufacturer_name);
}

void get_product_str(u8 *ptr)
{
    ascii_string_descriptor(ptr, midi2_product_name);
}

// The serial number is the unit ID (see midi2_identity.h), so that two units are told apart. Windows builds the
// device's instance ID from it, which is why the keyboard keeps its endpoint ID on any USB port.
void get_iserialnumber_str(u8 *ptr)
{
    char id[MIDI2_UNIT_ID_CHARS + 1];

    if (midi2_unit_id(id)) {
        ascii_string_descriptor(ptr, id);
    } else {
        memcpy(ptr, serial_string_default, serial_string_default[0]);
    }
}

const u8 *usb_get_config_desc()
{
    return config_descriptor;
}

// The SDK library answers string requests 0 to 3 and 0xEE itself and nothing else, so the class strings are served
// from setup_filter below.
static const u8 *class_string_descriptor(u32 id)
{
    static u8 text[2 + STRING_CHARS_MAX * 2];

    switch (id) {
    case MIDI2_STR_INTERFACE:
        ascii_string_descriptor(text, midi2_interface_name);
        return text;
    default:
        if (id >= MIDI2_STR_FIRST_BLOCK && id < MIDI2_STR_FIRST_BLOCK + MIDI2_BLOCK_COUNT) {
            ascii_string_descriptor(text, midi2_block_names[id - MIDI2_STR_FIRST_BLOCK]);
            return text;
        }
        return NULL;
    }
}

// ---- Controller --------------------------------------------------------------------------------------------------

static void usb_device_init(const usb_dev usb_id)
{
    usb_config(usb_id);
    usb_g_sie_init(usb_id);

#if defined(FUSB_MODE) && FUSB_MODE
    usb_write_power(usb_id, 0x40);
#elif defined(FUSB_MODE) && (FUSB_MODE==0)
    usb_write_power(usb_id, 0x60);
#else
#error "USB_SPEED_MODE not defined"
#endif

    usb_slave_init(usb_id);
    if (!ep0_dma_buffer[usb_id]) {
        ep0_dma_buffer[usb_id] = usb_alloc_ep_dmabuffer(usb_id, 0, 64);
    }

    usb_set_dma_raddr(usb_id, 0, ep0_dma_buffer[usb_id]);
    usb_set_dma_raddr(usb_id, 1, ep0_dma_buffer[usb_id]);
    usb_set_dma_raddr(usb_id, 2, ep0_dma_buffer[usb_id]);
    usb_set_dma_raddr(usb_id, 3, ep0_dma_buffer[usb_id]);
    usb_set_dma_raddr(usb_id, 4, ep0_dma_buffer[usb_id]);

    usb_write_intr_usbe(usb_id, INTRUSB_RESET_BABBLE | INTRUSB_SUSPEND);
    usb_clr_intr_txe(usb_id, -1);
    usb_clr_intr_rxe(usb_id, -1);
    usb_set_intr_txe(usb_id, 0);
    usb_set_intr_rxe(usb_id, 0);
    usb_g_isr_reg(usb_id, 3, 0);
}

// Serves the interface and Group Terminal Block name strings, which the library doesn't know. Only endpoint 0 and
// the MIDI endpoint exist: a request about any other endpoint is refused.
static u32 setup_filter(struct usb_device_t *usb_device, struct usb_ctrlrequest *request)
{
    if (request->bRequestType == (USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE) &&
        request->bRequest == USB_REQ_GET_DESCRIPTOR && HIBYTE(request->wValue) == USB_DT_STRING &&
        usb_device->bDeviceStates != USB_DEFAULT) {
        const u8 *text = class_string_descriptor(LOBYTE(request->wValue));
        if (text) {
            u32 length = text[0] < request->wLength ? text[0] : request->wLength;
            usb_set_data_payload(usb_device, request, text, length);
            return 1;
        }
    }

    if ((request->bRequestType & USB_RECIP_MASK) == USB_RECIP_ENDPOINT) {
        u32 ep = LOBYTE(request->wIndex) & 0x0f;
        if (ep != 0 && ep != MIDI2_EP) {
            usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
            return 1;
        }
    }
    return 0;
}

void midi2_usb_core_init(u8 usb_id)
{
    usb_device_init(usb_id);
    usb_set_setup_hook(usb_id2device(usb_id), setup_filter);
}

void midi2_usb_core_hold(u8 usb_id)
{
    usb_g_hold(usb_id);
    usb_release(usb_id);
    os_time_dly(15);
}

// Needed by the SDK library's OTG detection, which the SDK keeps outside its slave-only code.
u32 usb_otg_sof_check_init(const usb_dev id)
{
    if (!ep0_dma_buffer[id]) {
        ep0_dma_buffer[id] = usb_alloc_ep_dmabuffer(id, 0, 64);
    }

    usb_g_sie_init(id);

    // After usb_g_sie_init() or a reset, the interrupt enables return to their defaults. Clear them, or a reset
    // interrupt arrives before any handler exists.
    usb_write_intr_usbe(id, 0);
    usb_clr_intr_txe(id, -1);
    usb_clr_intr_rxe(id, -1);
    if (id == 0) {
        unrequest_irq(IRQ_USB_CTRL_IDX, 0);
    } else {
        unrequest_irq(IRQ_USB1_CTRL_IDX, 0);
    }

    if (id == 1) {
#if defined(FUSB_MODE) && FUSB_MODE
        usb_write_power(id, 0x40);
#elif defined(FUSB_MODE) && (FUSB_MODE==0)
        usb_write_power(id, 0x60);
#else
#error "USB_SPEED_MODE not defined"
#endif
    }

    usb_set_dma_raddr(id, 0, ep0_dma_buffer[id]);

    for (int ep = 1; ep < USB_MAX_HW_EPNUM; ep++) {
        usb_disable_ep(id, ep);
    }
    usb_sof_clr_pnd(id);
    return 1;
}

// ---- Connect and disconnect --------------------------------------------------------------------------------------

// The OTG detection reports a host on the cable ("s0" for slave on USB0) and its removal.
static int otg_event_handler(struct sys_event *e)
{
    if (e->from != DEVICE_EVENT_FROM_OTG) {
        return 0;
    }

    struct device_event *event = (struct device_event *)e->payload;
    const char *usb_msg = (const char *)event->value;

    if (usb_msg[0] != 's') {
        return 0;
    }

    const u8 usb_id = (u8)(usb_msg[2] - '0');
    if (event->event == DEVICE_EVENT_IN) {
        midi2_usb_start(usb_id);
        return 1;
    }
    if (event->event == DEVICE_EVENT_OUT) {
        midi2_usb_stop(usb_id);
        return 1;
    }
    return 0;
}

SYS_EVENT_STATIC_HANDLER_REGISTER(midi2_otg_event) = {
    .event_type = SYS_DEVICE_EVENT,
    .prob_handler = otg_event_handler,
    .post_handler = NULL,
};
