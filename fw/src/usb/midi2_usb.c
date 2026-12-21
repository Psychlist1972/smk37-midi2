// SPDX-License-Identifier: MIT AND Apache-2.0
// USB MIDI 2.0 device class for the AC79 USB stack. Modeled on the SDK's cdc.c and hid.c class drivers.
// Parts adapted from JieLi's AC79 AIoT SDK, Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd., under the
// Apache License 2.0, and changed for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
//
// The interface descriptors, the Group Terminal Block descriptors, the UMP Stream responder and the queues are the
// portable code in src/core. This file only connects them to the SDK's USB driver and tasks.
#include "app_config.h"

#include "system/includes.h"
#include "os/os_api.h"
#include "usb/device/usb_stack.h"
#include "usb_config.h"

#include "midi2_usb.h"
#include "usb_core.h"
#include "midi2_identity.h"
#include "diag.h"
#include "core/diag_report.h"
#include "core/ump_endpoint.h"
#include "core/ump_message.h"
#include "core/ump_queue.h"
#include "core/usb_midi1_events.h"
#include "core/usb_midi2_descriptors.h"

#define MIDI2_MPS               64
// A MIDI Capability Inquiry reply chunk of 512 bytes is 85 SysEx7 packets, which a host may send in as many short USB
// packets. The ring holds most of one, so the task has time to catch up before a packet is lost.
#define MIDI2_RX_SLOTS          64
#define MIDI2_TX_WORDS          256
// Messages from the host for the application: room for several MIDI Capability Inquiry replies of 512 bytes.
#define MIDI2_HOST_WORDS        2048
// 15 words is 60 bytes: a packet that is never full, so a host always sees it end the transfer.
#define MIDI2_TX_PACKET_WORDS   15
#define MIDI2_RX_PACKET_WORDS   (MIDI2_MPS / 4)
#define MIDI2_TX_PACKETS_PER_WAKE 8

#define MIDI2_GTB_CLASS_REQUEST 0x26

struct midi2_usb {
    u8 started;
    u8 itf_ac;
    u8 itf_ms;
    volatile u8 alt;
    volatile u32 alt_count;
    volatile u32 reset_count;
    u8 *in_buf;
    u8 *out_buf;
    OS_SEM wake;
    OS_MUTEX ep_lock;   // Held while writing to the endpoint, and while the class starts or stops. Taken before tx_lock.
    OS_MUTEX tx_lock;
    mu_ump_queue tx_queue;
    u32 tx_store[MIDI2_TX_WORDS];
    OS_MUTEX host_lock;
    mu_ump_queue host_queue;
    u32 host_store[MIDI2_HOST_WORDS];
    void (*host_notify)(void);
    mu_endpoint ump_endpoint;
    u8 tx_pending[MIDI2_MPS];
    u32 tx_pending_len;
    u8 rx_packet[MIDI2_RX_SLOTS][MIDI2_MPS];
    u8 rx_length[MIDI2_RX_SLOTS];
    volatile u8 rx_write;
    volatile u8 rx_read;
    volatile u32 rx_overruns;
};

static struct midi2_usb g;

static void fill_params(mu_usb_midi2_params *p, u32 audio_control_interface)
{
    memset(p, 0, sizeof(*p));
    p->audio_control_interface = (u8)audio_control_interface;
    p->midi_streaming_interface = (u8)(audio_control_interface + 1);
    p->interface_string = MIDI2_STR_INTERFACE;
    p->out_endpoint = MIDI2_EP;
    p->in_endpoint = (u8)(USB_DIR_IN | MIDI2_EP);
    p->max_packet_size = MIDI2_MPS;
    // One block per part of the panel, on its own group. The keyboard's block is bidirectional, as that is where
    // MIDI Capability Inquiry replies arrive. The others only send, so they're output-only and use only the IN
    // endpoint.
    p->block_count = MIDI2_BLOCK_COUNT;
    for (u32 i = 0; i < MIDI2_BLOCK_COUNT; i++) {
        p->blocks[i].id = (u8)(i + 1);
        p->blocks[i].type = i == 0 ? MU_GTB_BIDIRECTIONAL : MU_GTB_OUTPUT_ONLY;
        p->blocks[i].first_group = (u8)i;
        p->blocks[i].group_count = 1;
        p->blocks[i].name_string = (u8)(MIDI2_STR_FIRST_BLOCK + i);
        p->blocks[i].protocol = MU_GTB_PROTOCOL_MIDI2;
    }
}

static void flush_queues(u32 drop_received)
{
    os_mutex_pend(&g.tx_lock, 0);
    mu_ump_queue_clear(&g.tx_queue);
    g.tx_pending_len = 0;
    os_mutex_post(&g.tx_lock);
    os_mutex_pend(&g.host_lock, 0);
    mu_ump_queue_clear(&g.host_queue);
    os_mutex_post(&g.host_lock);
    if (drop_received) {
        g.rx_read = g.rx_write;
    }
}

// The USB setup and reset handlers run in the USB interrupt, where a mutex cannot be taken. They count the event
// and wake the task, which clears the transmit queue and starts the UMP Endpoint over. Only the interrupt writes
// these counters, so no update can be lost.
static void request_restart(u32 bus_reset)
{
    if (bus_reset) {
        g.reset_count++;
    } else {
        g.alt_count++;
    }
    os_sem_post(&g.wake);
}

static void midi2_rx_isr(struct usb_device_t *usb_device, u32 ep)
{
    const usb_dev usb_id = usb_device2id(usb_device);
    u8 slot = g.rx_write;
    u8 next = (u8)((slot + 1) % MIDI2_RX_SLOTS);

    // Always read the packet so the endpoint can take the next one. The free slot is overwritten when the ring is
    // full, and the packet is lost.
    u32 length = usb_g_bulk_read(usb_id, MIDI2_EP, g.rx_packet[slot], MIDI2_MPS, 0);

    if (next == g.rx_read) {
        g.rx_overruns++;
        return;
    }
    if (length == 0) {
        return;
    }
    g.rx_length[slot] = (u8)length;
    g.rx_write = next;
    os_sem_post(&g.wake);
}

// The host took the last IN packet, so the next one can go now rather than on the next tick.
static void midi2_tx_isr(struct usb_device_t *usb_device, u32 ep)
{
    os_sem_post(&g.wake);
}

static void endpoints_init(struct usb_device_t *usb_device)
{
    const usb_dev usb_id = usb_device2id(usb_device);

    usb_g_ep_config(usb_id, MIDI2_EP | USB_DIR_IN, USB_ENDPOINT_XFER_BULK, 1, g.in_buf, MIDI2_MPS);
    usb_g_set_intr_hander(usb_id, MIDI2_EP | USB_DIR_IN, midi2_tx_isr);
    usb_g_ep_config(usb_id, MIDI2_EP | USB_DIR_OUT, USB_ENDPOINT_XFER_BULK, 1, g.out_buf, MIDI2_MPS);
    usb_g_set_intr_hander(usb_id, MIDI2_EP | USB_DIR_OUT, midi2_rx_isr);
    usb_enable_ep(usb_id, MIDI2_EP);
}

static void select_alternate(struct usb_device_t *usb_device, u32 alt, u32 bus_reset)
{
    g.alt = (u8)alt;
    endpoints_init(usb_device);
    request_restart(bus_reset);
}

static u32 midi2_setup(struct usb_device_t *usb_device, struct usb_ctrlrequest *req)
{
    u8 *buf = usb_get_setup_buffer(usb_device);
    const u32 itf = LOBYTE(req->wIndex);
    const u32 type = req->bRequestType & USB_TYPE_MASK;
    const u32 configured = usb_device->bDeviceStates == USB_CONFIGURED;

    if (type != USB_TYPE_STANDARD) {
        usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        return 0;
    }

    switch (req->bRequest) {
    case USB_REQ_GET_DESCRIPTOR:
        if (itf == g.itf_ms && HIBYTE(req->wValue) == MIDI2_GTB_CLASS_REQUEST) {
            mu_usb_midi2_params params;
            fill_params(&params, g.itf_ac);
            u32 length = (u32)mu_usb_build_group_terminal_blocks(&params, LOBYTE(req->wValue), req->wLength, buf, USB_SETUP_SIZE);
            if (length) {
                usb_set_data_payload(usb_device, req, buf, length);
                break;
            }
        }
        usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        break;

    case USB_REQ_SET_INTERFACE:
        if (!configured) {
            usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        } else if (itf == g.itf_ms && req->wValue <= 1) {
            select_alternate(usb_device, req->wValue, 0);
            usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
        } else if (itf == g.itf_ac && req->wValue == 0) {
            usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
        } else {
            usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        }
        break;

    case USB_REQ_GET_INTERFACE:
        if (!configured || req->wValue || req->wLength != 1) {
            usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        } else {
            buf[0] = itf == g.itf_ms ? g.alt : 0;
            usb_set_data_payload(usb_device, req, buf, 1);
        }
        break;

    case USB_REQ_GET_STATUS:
        if (!configured) {
            usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        } else {
            buf[0] = 0;
            buf[1] = 0;
            usb_set_data_payload(usb_device, req, buf, 2);
        }
        break;

    case USB_REQ_CLEAR_FEATURE:
    case USB_REQ_SET_FEATURE:
        usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
        break;

    default:
        usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        break;
    }
    return 0;
}

static void midi2_reset(struct usb_device_t *usb_device, u32 itf)
{
    // Called once per interface. Both share the state, so only the MIDIStreaming one acts.
    if (itf != g.itf_ms) {
        return;
    }
    select_alternate(usb_device, 0, 1);
}

static u32 midi2_desc_config(const usb_dev usb_id, u8 *ptr, u32 *itf)
{
    mu_usb_midi2_params params;

    g.itf_ac = (u8)*itf;
    g.itf_ms = (u8)(*itf + 1);
    fill_params(&params, *itf);
    u32 length = (u32)mu_usb_build_interfaces(&params, ptr, 256);
    ASSERT(length, "midi2 descriptors");

    if (usb_set_interface_hander(usb_id, g.itf_ac, midi2_setup) != g.itf_ac) {
        ASSERT(0, "midi2 set interface_hander fail");
    }
    if (usb_set_interface_hander(usb_id, g.itf_ms, midi2_setup) != g.itf_ms) {
        ASSERT(0, "midi2 set interface_hander fail");
    }
    usb_set_reset_hander(usb_id, g.itf_ac, midi2_reset);
    usb_set_reset_hander(usb_id, g.itf_ms, midi2_reset);

    *itf += 2;
    return length;
}

static void midi2_register(const usb_dev usb_id)
{
    g.in_buf = usb_alloc_ep_dmabuffer(usb_id, MIDI2_EP | USB_DIR_IN, MIDI2_MPS);
    g.out_buf = usb_alloc_ep_dmabuffer(usb_id, MIDI2_EP | USB_DIR_OUT, MIDI2_MPS);
    g.alt = 0;
    g.rx_write = 0;
    g.rx_read = 0;
    mu_ump_queue_init(&g.tx_queue, g.tx_store, MIDI2_TX_WORDS);
    g.tx_pending_len = 0;
    mu_endpoint_init(&g.ump_endpoint, midi2_endpoint_config());
}

static void midi2_release(const usb_dev usb_id)
{
    if (g.in_buf) {
        usb_free_ep_dmabuffer(usb_id, g.in_buf);
        g.in_buf = NULL;
    }
    if (g.out_buf) {
        usb_free_ep_dmabuffer(usb_id, g.out_buf);
        g.out_buf = NULL;
    }
    g.alt = 0;
}

static u32 usable(void)
{
    struct usb_device_t *usb_device = usb_id2device(0);
    return g.started && usb_device && usb_device->bDeviceStates == USB_CONFIGURED && g.in_buf;
}

// Everything but UMP Stream messages, which the responder above answers, and Utility messages, which carry nothing
// the application uses, goes to the application's queue.
static void pass_to_application(const u32 *words, u32 count)
{
    u32 queued = 0;
    os_mutex_pend(&g.host_lock, 0);
    for (u32 i = 0; i < count;) {
        const u8 mt = mu_ump_mt(words[i]);
        const u32 size = mu_ump_words_for_mt(mt);
        if (!size || i + size > count) {
            break;
        }
        if (mt != MU_MT_STREAM && mt != MU_MT_UTILITY) {
            queued += (u32)mu_ump_queue_push(&g.host_queue, &words[i], size);
        }
        i += size;
    }
    os_mutex_post(&g.host_lock);
    if (queued && g.host_notify) {
        g.host_notify();
    }
}

static void rx_process(void)
{
    u32 words[MIDI2_RX_PACKET_WORDS];
    u32 replies[MIDI2_RX_PACKET_WORDS * 4];

    while (g.rx_read != g.rx_write) {
        u8 slot = g.rx_read;
        u32 length = g.rx_length[slot];

        if (g.alt == 1 && length >= 4) {
            u32 count = (u32)mu_usb_unpack_ump(g.rx_packet[slot], length & ~3u, words);
            u32 reply_count = (u32)mu_endpoint_process(&g.ump_endpoint, words, count, replies, sizeof(replies) / sizeof(replies[0]));
            if (reply_count) {
                // The reset report follows every Endpoint Info Notification (diag.h).
                u32 report[SMK37_DIAG_REPORT_WORDS];
                u32 report_count = smk37_diag_has_endpoint_info((const uint32_t *)replies, reply_count) ?
                                   diag_report(report, SMK37_DIAG_REPORT_WORDS) : 0;
                os_mutex_pend(&g.tx_lock, 0);
                mu_ump_queue_push(&g.tx_queue, replies, reply_count);
                if (report_count) {
                    mu_ump_queue_push(&g.tx_queue, report, report_count);
                }
                os_mutex_post(&g.tx_lock);
            }
            pass_to_application(words, count);
        }
        g.rx_read = (u8)((slot + 1) % MIDI2_RX_SLOTS);
    }
}

// Writes the packet held in tx_pending. Returns 1 when the endpoint took it.
static u32 write_pending(void)
{
    if (!g.tx_pending_len) {
        return 1;
    }
    // The SDK's bulk write spins until the host has taken the previous packet, for up to 200 jiffies. That can hold
    // every lower-priority task off the CPU, including the one that checks the USB lines, and a burst of late checks
    // is the likely cause of the keyboard dropping off the bus (board.c). So only write when the endpoint is free.
    // midi2_tx_isr wakes the task when it frees up.
    if (usb_read_txcsr(0, MIDI2_EP) & TXCSRP_TxPktRdy) {
        return 0;
    }
    u32 written = usb_g_bulk_write(0, MIDI2_EP, g.tx_pending, g.tx_pending_len);
    if (written == 0) {
        return 0;
    }
    g.tx_pending_len = 0;
    return 1;
}

static void tx_flush(void)
{
    u32 words[MIDI2_TX_PACKET_WORDS];

    // Unplugging stops the class from another task, which frees the endpoint's buffers. The lock keeps that from
    // happening between the check that the endpoint is usable and the write.
    os_mutex_pend(&g.ep_lock, 0);
    if (!usable()) {
        os_mutex_pend(&g.tx_lock, 0);
        mu_ump_queue_clear(&g.tx_queue);
        g.tx_pending_len = 0;
        os_mutex_post(&g.tx_lock);
        os_mutex_post(&g.ep_lock);
        return;
    }

    u32 more = 0;
    if (write_pending()) {
        for (u32 packets = 0; packets < MIDI2_TX_PACKETS_PER_WAKE; packets++) {
            os_mutex_pend(&g.tx_lock, 0);
            u32 count = (u32)mu_ump_queue_pop(&g.tx_queue, words, MIDI2_TX_PACKET_WORDS);
            os_mutex_post(&g.tx_lock);
            if (!count) {
                break;
            }

            if (g.alt == 1) {
                g.tx_pending_len = (u32)mu_usb_pack_ump(words, count, g.tx_pending);
            } else {
                // USB MIDI 1.0 has a single cable here, and the cable number comes from the group, so every group
                // is sent on cable 0. Nothing collides: the pads are on their own channel, and the controls' CC
                // numbers are not ones the keyboard sends.
                u32 length = 0;
                for (u32 i = 0; i < count; i++) {
                    if (mu_usb_midi1_event_from_ump(words[i] & ~0x0F000000u, &g.tx_pending[length])) {
                        length += 4;
                    }
                }
                g.tx_pending_len = length;
            }
            if (!write_pending()) {
                break;
            }
            more = packets + 1 == MIDI2_TX_PACKETS_PER_WAKE;
        }
    }
    os_mutex_post(&g.ep_lock);

    if (more) {
        // More may be waiting: run again without waiting for a tick.
        os_sem_post(&g.wake);
    }
}

static void midi2_usb_task(void *p)
{
    u32 seen_alt = 0;
    u32 seen_reset = 0;

    for (;;) {
        // The timeout, one tick, retries an endpoint that was busy.
        os_sem_pend(&g.wake, 1);
        u32 alt_count = g.alt_count;
        u32 reset_count = g.reset_count;
        if (alt_count != seen_alt || reset_count != seen_reset) {
            // Packets that arrived before a bus reset are stale. Ones that arrive after the host picks an alternate
            // setting are the host's first messages, so those stay.
            flush_queues(reset_count != seen_reset);
            mu_endpoint_init(&g.ump_endpoint, midi2_endpoint_config());
            seen_alt = alt_count;
            seen_reset = reset_count;
        }
        rx_process();
        tx_flush();
    }
}

void midi2_usb_init(void)
{
    os_sem_create(&g.wake, 0);
    os_mutex_create(&g.ep_lock);
    os_mutex_create(&g.tx_lock);
    os_mutex_create(&g.host_lock);
    mu_ump_queue_init(&g.tx_queue, g.tx_store, MIDI2_TX_WORDS);
    mu_ump_queue_init(&g.host_queue, g.host_store, MIDI2_HOST_WORDS);
    os_task_create(midi2_usb_task, NULL, 22, 1000, 0, "midi2_usb");
}

void midi2_usb_set_host_notify(void (*notify)(void))
{
    g.host_notify = notify;
}

u32 midi2_usb_receive(u32 out[4])
{
    os_mutex_pend(&g.host_lock, 0);
    const u32 count = (u32)mu_ump_queue_pop_one(&g.host_queue, out);
    os_mutex_post(&g.host_lock);
    return count;
}

u32 midi2_usb_mode(void)
{
    if (!usable()) {
        return 0;
    }
    return g.alt == 1 ? 2 : 1;
}

u32 midi2_usb_protocol(void)
{
    if (midi2_usb_mode() != 2) {
        return MU_PROTOCOL_MIDI1;
    }
    return g.ump_endpoint.protocol;
}

u32 midi2_usb_send(const u32 *words, u32 count)
{
    if (!usable()) {
        return 0;
    }
    os_mutex_pend(&g.tx_lock, 0);
    u32 accepted = (u32)mu_ump_queue_push(&g.tx_queue, words, count);
    os_mutex_post(&g.tx_lock);
    if (accepted) {
        os_sem_post(&g.wake);
    }
    return accepted;
}

void midi2_usb_start(u8 usb_id)
{
    os_mutex_pend(&g.ep_lock, 0);
    if (!g.started) {
        // Same order as the SDK's usb_device_mode(): add the class, register it, then start the controller.
        usb_add_desc_config(usb_id, MAX_INTERFACE_NUM, NULL);
        usb_add_desc_config(usb_id, 0, midi2_desc_config);
        midi2_register(usb_id);
        midi2_usb_core_init(usb_id);
        g.started = 1;
        diag_note_usb_start();
    }
    os_mutex_post(&g.ep_lock);
}

void midi2_usb_stop(u8 usb_id)
{
    os_mutex_pend(&g.ep_lock, 0);
    if (g.started) {
        g.started = 0;
        diag_note_usb_stop();
        usb_sie_disable(usb_id);
        midi2_release(usb_id);
        midi2_usb_core_hold(usb_id);
        usb_sie_close(usb_id);
    }
    os_mutex_post(&g.ep_lock);
}
