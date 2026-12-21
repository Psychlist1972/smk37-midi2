// SPDX-License-Identifier: MIT
#include "app_config.h"

#include "system/app_core.h"
#include "system/includes.h"
#include "system/timer.h"
#include "os/os_api.h"
#include "btcontroller_config.h"
#include "btstack/btstack_task.h"
#include "btstack/bluetooth.h"
#include "btstack/le/att.h"
#include "btstack/le/le_user.h"
#include "btstack/avctp_user.h"
#include "btcontroller_modules.h"
#include "bt_common.h"
#include "le_common.h"
#include "event/bt_event.h"
#include "third_party/common/ble_user.h"
#include "syscfg_id.h"

#include "ble/ble_midi_server.h"
#include "midi2_identity.h"
#include "perf.h"
#include "core/ble_gatt.h"
#include "core/ble_jr.h"
#include "core/ble_midi.h"
#include "core/ble_peripheral.h"
#include "core/ump_queue.h"

// *INDENT-OFF*

// The largest ATT payload we take or send, and the buffer the stack queues outgoing notifications in.
#define ATT_LOCAL_MTU_SIZE    200
#define ATT_SEND_CBUF_SIZE    512
#define ATT_RAM_BUFSIZE       (ATT_CTRL_BLOCK_SIZE + ATT_LOCAL_MTU_SIZE + ATT_SEND_CBUF_SIZE)

// Advertising interval in 0.625 ms units: 100 ms, so a central finds the keyboard quickly.
#define ADV_INTERVAL          160

// With JR Timestamps every message takes one word more, so these hold as many messages with them as they did without.
#define EVENT_QUEUE_WORDS     384
#define REPLY_QUEUE_WORDS     160
#define REPLY_RECEIVE_WORDS   128

// Bigger numbers run first. Above the control task (20) so a queued event goes out at once, below the USB task (22).
#define SENDER_PRIORITY       21
#define SENDER_STACK          500  // In 4-byte units.

// How often the sender looks at the stack's buffer while it holds messages back: about 1 ms (31 JR ticks of 32 us).
#define HOLD_POLL_JR_TICKS    31

static u8 g_att_ram[ATT_RAM_BUFSIZE] __attribute__((aligned(4)));

// The state below is shared by the stack's task (connection events and ATT callbacks), the control task (events to
// send, protocol) and the sender task. g_lock guards all of it except g_con_handle, which is a single aligned word.
static OS_MUTEX g_lock;
static OS_SEM g_wake;
static volatile u16 g_con_handle;
static mu_ble_peripheral g_peripheral;
static mu_ump_queue g_events;     // channel messages from the keyboard
static mu_ump_queue g_replies;    // answers to the central's UMP Stream messages, sent first
static u32 g_event_store[EVENT_QUEUE_WORDS];
static u32 g_reply_store[REPLY_QUEUE_WORDS];

static u8 g_adv_data[ADV_RSP_PACKET_MAX];
static u8 g_rsp_data[ADV_RSP_PACKET_MAX];

// Connection parameters to propose, best first, in 1.25 ms units for the interval and 10 ms for the timeout. The first
// asks for 7.5 ms (6 units), the shortest Bluetooth LE allows, then up to 15 ms (12 units). Offered 7.5 to 15 ms,
// Windows accepted and stayed at 15 ms. The stack wants these to stay in memory.
static const struct conn_update_param_t g_conn_params[] = {
    {6, 6, 0, 200},
    {6, 12, 0, 200},
    {12, 12, 0, 300},
};
#define CONN_PARAM_COUNT   (sizeof(g_conn_params) / sizeof(g_conn_params[0]))
static u8 g_conn_param_next;

// Bumped whenever what was queued stops being valid (new connection, new subscription, protocol change). The sender
// drops a notification it had built but not yet sent when it sees the number change.
static u32 g_epoch;

// JR (Jitter Reduction) time, counted from the load meter's timer, and the connection interval in microseconds (0 until
// known). g_clock_generation is bumped whenever the JR Clocks have to start over with a new burst: a new connection or
// stream, JR switched on or off, or a new interval.
static mu_jr_time g_jr_time;
static u32 g_interval_us;
static u32 g_clock_generation;

// What the sender did since the last load report (core/load_report.h). The sender task counts, under g_lock.
static struct {
    u32 notifications;
    u32 clocks;
    u32 stamped;
    u32 wait_us;
    u32 wait_peak_us;
    u32 blocked;
    u32 backlog_peak;
    u32 held;
} g_stats;

// The LE transmit power level in use (set_transmit_power), and the level the keyboard's configuration gives, or all
// ones when it gives none. Set once at start-up.
static u8 g_ble_tx_level;
static u32 g_ble_tx_configured = 0xFFFFFFFFu;

static void clear_queues(void)
{
    g_epoch++;
    g_clock_generation++;
    mu_ump_queue_clear(&g_events);
    mu_ump_queue_clear(&g_replies);
}

// What a central sees. It says it can send JR Timestamps only when the load meter's timer runs, to make them from.
static const mu_endpoint_config *endpoint_config(void)
{
    return midi2_ble_endpoint_config(perf_hz() != 0);
}

// JR time now. The caller holds g_lock. It starts at 0 with each connection, and has to be read at least once per wrap
// of the load meter's timer (three minutes), which the sender does every time it wakes.
static u32 jr_now(void)
{
    return mu_jr_time_now(&g_jr_time, perf_now());
}

static void request_connection_parameters(void)
{
    if (g_con_handle && g_conn_param_next < CONN_PARAM_COUNT) {
        ble_op_conn_param_request(g_con_handle, &g_conn_params[g_conn_param_next]);
    }
}

static void reverse16(u8 *out, const u8 *in)
{
    for (int i = 0; i < 16; i++) {
        out[i] = in[15 - i];
    }
}

// ---- Advertising -------------------------------------------------------------------------------------------------

static void advertising_start(void)
{
    u8 service_uuid[16];
    reverse16(service_uuid, mu_ble_midi_service_uuid);

    // The MIDI Service UUID and the flags go in the advertisement, where centrals look for MIDI devices. The name goes
    // in the scan response, where there is room for it.
    // Flags 0x06: LE General Discoverable Mode, and BR/EDR not supported.
    u8 offset = 0;
    offset += make_eir_packet_val(&g_adv_data[offset], offset, HCI_EIR_DATATYPE_FLAGS, 0x06, 1);
    offset += make_eir_packet_data(&g_adv_data[offset], offset, HCI_EIR_DATATYPE_COMPLETE_128BIT_SERVICE_UUIDS,
                                   service_uuid, sizeof(service_uuid));

    u8 name_length = (u8)strlen(midi2_product_name);
    if (name_length > ADV_RSP_PACKET_MAX - 2) {
        name_length = ADV_RSP_PACKET_MAX - 2;
    }
    const u8 rsp_length = make_eir_packet_data(g_rsp_data, 0, HCI_EIR_DATATYPE_COMPLETE_LOCAL_NAME,
                                               (u8 *)midi2_product_name, name_length);

    ble_op_set_adv_param(ADV_INTERVAL, ADV_IND, ADV_CHANNEL_ALL);
    ble_op_set_adv_data(offset, g_adv_data);
    ble_op_set_rsp_data(rsp_length, g_rsp_data);
    ble_op_adv_enable(1);
}

// ---- ATT -----------------------------------------------------------------------------------------------------------

static uint16_t att_read_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t offset,
                                  uint8_t *buffer, uint16_t buffer_size)
{
    switch (att_handle) {
    // The stack first asks for the length (no buffer), then for the bytes.
    case MU_BLE_GATT_DEVICE_NAME_VALUE: {
        const u16 length = (u16)strlen(midi2_product_name);
        if (!buffer) {
            return length;
        }
        if (offset >= length) {
            return 0;
        }
        u16 count = length - offset;
        if (count > buffer_size) {
            count = buffer_size;
        }
        memcpy(buffer, midi2_product_name + offset, count);
        return count;
    }

    case MU_BLE_GATT_UMP_CCC:
    case MU_BLE_GATT_MIDI1_CCC: {
        const mu_ble_characteristic which = att_handle == MU_BLE_GATT_UMP_CCC ? MU_BLE_CHARACTERISTIC_UMP
                                                                              : MU_BLE_CHARACTERISTIC_MIDI1;
        os_mutex_pend(&g_lock, 0);
        const u16 value = mu_blep_read_ccc(&g_peripheral, which);
        os_mutex_post(&g_lock);
        if (buffer) {
            buffer[0] = (u8)value;
            buffer[1] = 0;
        }
        return 2;
    }

    // Reading either MIDI characteristic returns no payload.
    case MU_BLE_GATT_UMP_VALUE:
    case MU_BLE_GATT_MIDI1_VALUE:
    default:
        return 0;
    }
}

static int write_ccc(mu_ble_characteristic which, uint16_t att_handle, const uint8_t *buffer, uint16_t buffer_size)
{
    if (buffer_size < 1) {
        return 0x0D;   // Invalid Attribute Value Length
    }
    const u16 value = buffer_size >= 2 ? (u16)(buffer[0] | (buffer[1] << 8)) : buffer[0];

    os_mutex_pend(&g_lock, 0);
    const u8 before = g_peripheral.subscribed;
    const int error = mu_blep_write_ccc(&g_peripheral, which, value);
    if (!error && g_peripheral.subscribed != before) {
        clear_queues();   // a new stream: nothing queued for the old one is valid
    }
    os_mutex_post(&g_lock);

    if (error) {
        return error;   // ATT error 0x80: the other characteristic is already in use
    }
    att_set_ccc_config(att_handle, value & 1);
    if (value & 1) {
        request_connection_parameters();
    }
    os_sem_post(&g_wake);
    return 0;
}

static void write_ump(const uint8_t *buffer, uint16_t buffer_size)
{
    u32 replies[REPLY_RECEIVE_WORDS];

    os_mutex_pend(&g_lock, 0);
    const u8 protocol_before = mu_blep_protocol(&g_peripheral);
    const int jr_before = mu_blep_sends_jr(&g_peripheral);
    const u32 count = (u32)mu_blep_receive_ump(&g_peripheral, buffer, buffer_size, replies, REPLY_RECEIVE_WORDS);
    if (mu_blep_protocol(&g_peripheral) != protocol_before) {
        g_epoch++;
        mu_ump_queue_clear(&g_events);   // made for the old protocol
    }
    if (mu_blep_sends_jr(&g_peripheral) != jr_before) {
        // JR Clocks start, with a burst, or stop. What's queued can stay: messages queued without a JR Timestamp go
        // without one, and ones queued with one lose it once JR is off.
        g_clock_generation++;
    }
    if (count) {
        mu_blep_queue(&g_peripheral, &g_replies, (u16)jr_now(), replies, count);
    }
    os_mutex_post(&g_lock);

    if (count) {
        os_sem_post(&g_wake);
    }
}

static int att_write_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t transaction_mode,
                              uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    switch (att_handle) {
    case MU_BLE_GATT_UMP_CCC:
        return write_ccc(MU_BLE_CHARACTERISTIC_UMP, att_handle, buffer, buffer_size);
    case MU_BLE_GATT_MIDI1_CCC:
        return write_ccc(MU_BLE_CHARACTERISTIC_MIDI1, att_handle, buffer, buffer_size);
    case MU_BLE_GATT_UMP_VALUE:
        write_ump(buffer, buffer_size);
        return 0;
    default:
        // The keyboard has no use for MIDI in on the MIDI 1.0 characteristic, so those writes are accepted and dropped.
        return 0;
    }
}

// ---- Connection events -------------------------------------------------------------------------------------------

// JieLi's controller registers its two link-layer interrupts at priority 2 on core 0 (le_hw_init, in btctrler.a). The
// key scan's interrupts run on the same core at 4 and 5 (scan_hw.c) and take about a third of it, so the radio's
// waited behind them. Above the scan, they never wait for it. The scan paces itself from its own interrupt, so a
// radio interrupt ahead of it only stretches one scan step by that long.
// request_irq with no handler sets only the priority (and the enable bit, which the controller never clears), as its
// disassembly shows. Call it only once the controller is running, so the handlers are in place.
#define RADIO_IRQ_PRIORITY    6

static void raise_radio_interrupts(void)
{
    request_irq(IRQ_BLE_EVENT_IDX, RADIO_IRQ_PRIORITY, NULL, 0);
    request_irq(IRQ_BLE_RX_IDX, RADIO_IRQ_PRIORITY, NULL, 0);
}

static void connection_started(u16 handle, u16 interval)
{
    raise_radio_interrupts();
    ble_op_att_send_init(handle, g_att_ram, ATT_RAM_BUFSIZE, ATT_LOCAL_MTU_SIZE);

    os_mutex_pend(&g_lock, 0);
    g_con_handle = handle;
    mu_blep_connected(&g_peripheral, endpoint_config());
    clear_queues();
    mu_jr_time_start(&g_jr_time, perf_hz(), perf_now());
    g_interval_us = (u32)interval * 1250u;
    os_mutex_post(&g_lock);
    g_conn_param_next = 0;
}

// The central changed the connection interval (1.25 ms units). JR Clocks start over with a burst spread across the new
// one, as the receiver expects.
static void connection_interval_changed(u16 interval)
{
    os_mutex_pend(&g_lock, 0);
    const u32 interval_us = (u32)interval * 1250u;
    const int changed = g_con_handle && interval_us != g_interval_us;
    if (changed) {
        g_interval_us = interval_us;
        g_clock_generation++;
    }
    os_mutex_post(&g_lock);
    if (changed) {
        os_sem_post(&g_wake);
    }
}

static void connection_ended(void)
{
    os_mutex_pend(&g_lock, 0);
    g_con_handle = 0;
    mu_blep_connected(&g_peripheral, endpoint_config());
    clear_queues();
    g_interval_us = 0;
    os_mutex_post(&g_lock);

    ble_op_att_send_init(0, 0, 0, 0);
    advertising_start();
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    if (packet_type != HCI_EVENT_PACKET) {
        return;
    }

    switch (hci_event_packet_get_type(packet)) {
    case ATT_EVENT_HANDLE_VALUE_INDICATION_COMPLETE:
    case ATT_EVENT_CAN_SEND_NOW:
        os_sem_post(&g_wake);
        break;

    case HCI_EVENT_LE_META:
        switch (hci_event_le_meta_get_subevent_code(packet)) {
        case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE:
            if (!hci_subevent_le_enhanced_connection_complete_get_status(packet)) {
                connection_started(hci_subevent_le_enhanced_connection_complete_get_connection_handle(packet),
                                   hci_subevent_le_enhanced_connection_complete_get_conn_interval(packet));
            }
            break;
        case HCI_SUBEVENT_LE_CONNECTION_COMPLETE:
            connection_started(hci_subevent_le_connection_complete_get_connection_handle(packet),
                               hci_subevent_le_connection_complete_get_conn_interval(packet));
            break;
        case HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE:
            if (!hci_subevent_le_connection_update_complete_get_status(packet)) {
                connection_interval_changed(hci_subevent_le_connection_update_complete_get_conn_interval(packet));
            }
            break;
        }
        break;

    case HCI_EVENT_DISCONNECTION_COMPLETE:
        connection_ended();
        break;

    case ATT_EVENT_MTU_EXCHANGE_COMPLETE: {
        u16 payload = (u16)(att_event_mtu_exchange_complete_get_MTU(packet) - 3);
        if (payload > ATT_LOCAL_MTU_SIZE) {
            payload = ATT_LOCAL_MTU_SIZE;
        }
        ble_op_att_set_send_mtu(payload);
        os_mutex_pend(&g_lock, 0);
        mu_blep_set_payload(&g_peripheral, payload);
        os_mutex_post(&g_lock);
        break;
    }

    case L2CAP_EVENT_CONNECTION_PARAMETER_UPDATE_RESPONSE:
        // A non-zero result means the central refused: try the next proposal.
        if (little_endian_read_16(packet, 4)) {
            g_conn_param_next++;
            request_connection_parameters();
        } else {
            g_conn_param_next = CONN_PARAM_COUNT;
        }
        break;
    }
}

static void security_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    if (packet_type == HCI_EVENT_PACKET && hci_event_packet_get_type(packet) == SM_EVENT_JUST_WORKS_REQUEST) {
        sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
    }
}

// The stack calls this once while it starts up.
void ble_profile_init(void)
{
    le_device_db_init();

    // The firmware has no way to show or enter a pairing code, so pairing can only be Just Works. Bonding lets a
    // central remember the keyboard.
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
    sm_set_encryption_key_size_range(7, 16);
    sm_set_request_security(TCFG_BLE_SECURITY_EN);
    sm_event_callback_set(&security_handler);

    att_server_init(mu_ble_gatt_profile, att_read_callback, att_write_callback);
    att_server_register_packet_handler(packet_handler);
    hci_event_callback_set(&packet_handler);
    le_l2cap_register_packet_handler(&packet_handler);

    ble_vendor_set_default_att_mtu(ATT_LOCAL_MTU_SIZE);
}

// ---- Sending -----------------------------------------------------------------------------------------------------

// The JR Clock timer: the SDK's microsecond timer (system/timer.h) as a one-shot that wakes the sender when a clock is
// due. Clocks then go at the times the schedule picks (core/ble_jr.h), rather than on the 10 ms system tick, which
// would put them at the same few points in every connection interval. The SDK has one such timer. If something else
// has it, clocks go on the tick. Sender task only.
static int g_clock_timer;           // 0 until first used
static u8 g_clock_timer_refused;

// Runs in the timer's interrupt, after the SDK has stopped the timer.
static void clock_timer_fired(void *priv)
{
    os_sem_post(&g_wake);
}

// Wakes the sender after jr_ticks of JR time. A wake that's no longer needed does no harm, so there's no stop.
static void clock_timer_start(u32 jr_ticks)
{
    const u32 usec = (jr_ticks ? jr_ticks : 1) * MU_JR_MICROSECONDS_PER_TICK;
    if (g_clock_timer) {
        sys_usec_timer_set(g_clock_timer, usec);
    } else if (!g_clock_timer_refused) {
        g_clock_timer = sys_usec_timer_add(NULL, clock_timer_fired, usec, 1, 1);
        g_clock_timer_refused = !g_clock_timer;
    }
}

// Counts a notification the stack took. backlog is what its buffer held just before.
static void count_sent(const u8 *payload, u32 length, u16 value_handle, u8 with_clock, u8 was_held, u32 backlog)
{
    os_mutex_pend(&g_lock, 0);
    g_stats.notifications++;
    g_stats.clocks += with_clock;
    g_stats.held += was_held;
    if (backlog > g_stats.backlog_peak) {
        g_stats.backlog_peak = backlog;
    }
    u16 stamp;
    if (value_handle == MU_BLE_GATT_UMP_VALUE && mu_jr_first_timestamp(payload, length, &stamp)) {
        // JR time wraps every 2.1 s. A message can't wait that long in queues this short.
        const u32 wait_us = (u32)(u16)((u16)jr_now() - stamp) * MU_JR_MICROSECONDS_PER_TICK;
        g_stats.stamped++;
        g_stats.wait_us += wait_us;
        if (wait_us > g_stats.wait_peak_us) {
            g_stats.wait_peak_us = wait_us;
        }
    }
    os_mutex_post(&g_lock);
}

static void sender_task(void *p)
{
    static u8 payload[ATT_LOCAL_MTU_SIZE];
    u32 length = 0;          // bytes of a notification built but not yet handed to the stack
    u16 value_handle = 0;
    u32 epoch = 0;
    u8 with_clock = 0;       // the notification starts with a JR Clock, stamped just before it goes
    u32 generation = 0;
    u8 holding = 0;          // something is waiting for the stack's buffer to drain (core/ble_midi.h, mu_ble_hold)
    u32 hold_since = 0;      // JR time the wait started
    u8 was_held = 0;         // the notification being built was held back first
    // The room the stack's buffer has when it's empty: the most it has ever had. It's a little under
    // ATT_SEND_CBUF_SIZE (about 18 bytes, by the load reports), so counting from that always sees a backlog. Until the
    // buffer has been seen empty, this is low, which only means holding less.
    u32 room_empty = 0;
    mu_jr_schedule schedule;
    mu_jr_schedule_stop(&schedule);

    for (;;) {
        // Wakes when something is queued, the stack has room again or a JR Clock is due, and at least once per tick.
        os_sem_pend(&g_wake, 1);

        int jr = 0;
        int blocked = 0;
        int held = 0;
        u32 now = 0;
        while (g_con_handle) {
            // What's still in the stack's buffer. Only this task adds to it, so it can only have shrunk by the time
            // anything is handed over.
            u32 room_before = 0;
            ble_op_att_get_remain(&room_before);
            if (room_before > room_empty) {
                room_empty = room_before;
            }
            const u32 backlog = room_empty - room_before;

            os_mutex_pend(&g_lock, 0);
            if (epoch != g_epoch) {
                epoch = g_epoch;
                length = 0;
                holding = 0;
                was_held = 0;
            }
            now = jr_now();
            jr = mu_blep_sends_jr(&g_peripheral);
            if (!jr) {
                mu_jr_schedule_stop(&schedule);
            } else if (!schedule.running || generation != g_clock_generation) {
                generation = g_clock_generation;
                mu_jr_schedule_start(&schedule, now, g_interval_us);
            }
            if (!length) {
                const u16 timestamp = (u16)(jiffies_msec() & 0x1FFF);
                const u32 limit = g_peripheral.payload < sizeof(payload) ? g_peripheral.payload : sizeof(payload);
                // A clock takes the first word. A message that doesn't fit after it waits for the next notification.
                with_clock = (u8)mu_jr_schedule_is_due(&schedule, now);

                // While the stack still holds an earlier notification, let messages gather so they go out together.
                // Timing it needs the load meter's timer; without it, nothing is held.
                const u32 pending = (u32)(mu_ump_queue_size(&g_replies) + mu_ump_queue_size(&g_events)) * 4u +
                                    (with_clock ? 4u : 0u);
                if (!pending) {
                    holding = 0;
                } else if (!holding) {
                    holding = 1;
                    hold_since = now;
                }
                const u32 hold_limit_us = g_interval_us ? g_interval_us : 15000u;
                if (pending && perf_hz() &&
                    mu_ble_hold(backlog, pending, limit, (now - hold_since) * MU_JR_MICROSECONDS_PER_TICK,
                                hold_limit_us)) {
                    os_mutex_post(&g_lock);
                    held = 1;
                    was_held = 1;
                    break;
                }

                const u32 start = with_clock ? 4 : 0;
                length = (u32)mu_blep_next_notification(&g_peripheral, &g_replies, timestamp, payload + start,
                                                        limit - start);
                if (!length) {
                    length = (u32)mu_blep_next_notification(&g_peripheral, &g_events, timestamp, payload + start,
                                                            limit - start);
                }
                if (length || with_clock) {
                    length += start;
                }
                value_handle = g_peripheral.subscribed == MU_BLE_CHARACTERISTIC_UMP ? MU_BLE_GATT_UMP_VALUE
                                                                                    : MU_BLE_GATT_MIDI1_VALUE;
            }
            if (length && with_clock) {
                // The clock says when it goes, so it is stamped last, after every timestamp the notification carries.
                now = jr_now();
                const u32 clock = mu_jr_clock((u16)now);
                mu_ble_ump_pack(&clock, 1, payload);
            }
            os_mutex_post(&g_lock);

            if (!length) {
                break;
            }

            // Keep the notification until the stack has room for all of it. Whatever the central does not take in
            // time backs up in our queues, which drop whole messages when full.
            u32 room = 0;
            ble_op_att_get_remain(&room);
            const int result = room < length ? BLE_BUFFER_FULL
                                             : ble_op_att_send_data(value_handle, payload, length, ATT_OP_NOTIFY);
            if (result == BLE_CMD_RET_BUSY || result == BLE_BUFFER_FULL) {
                os_mutex_pend(&g_lock, 0);
                g_stats.blocked++;
                os_mutex_post(&g_lock);
                blocked = 1;
                break;
            }
            // Sent, or refused for a reason that waiting won't fix, such as the central turning notifications off.
            // Either way it's done. A clock counts as sent only when it was.
            const int sent = result == BLE_CMD_RET_SUCESS;
            if (sent) {
                const u32 backlog_at_send = room < room_empty ? room_empty - room : 0;
                count_sent(payload, length, value_handle, with_clock, was_held, backlog_at_send);
            }
            if (sent && with_clock) {
                mu_jr_schedule_advance(&schedule, now);
            }
            with_clock = 0;
            length = 0;
            holding = 0;
            was_held = 0;
            if (!sent) {
                break;   // Try again on the next wake, not straight away.
            }
        }

        if (held) {
            // The stack takes from its buffer at connection events, and says nothing when it does, so look again
            // soon. A clock due meanwhile goes out then.
            clock_timer_start(HOLD_POLL_JR_TICKS);
        } else if (jr && !blocked && schedule.running) {
            // Wake for the next clock. Not while the stack is full: it says when it has room, and a clock can't go
            // before.
            const u32 due = mu_jr_schedule_due(&schedule);
            clock_timer_start((s32)(due - now) > 0 ? due - now : 1);
        }
    }
}

void ble_midi_server_report(u32 values[SMK37_LOAD_FIELDS])
{
    os_mutex_pend(&g_lock, 0);
    values[SMK37_LOAD_BLE_NOTIFICATIONS] = g_stats.notifications;
    values[SMK37_LOAD_BLE_CLOCKS] = g_stats.clocks;
    values[SMK37_LOAD_BLE_STAMPED] = g_stats.stamped;
    values[SMK37_LOAD_BLE_WAIT_US] = g_stats.wait_us;
    values[SMK37_LOAD_BLE_WAIT_PEAK_US] = g_stats.wait_peak_us;
    values[SMK37_LOAD_BLE_BLOCKED] = g_stats.blocked;
    values[SMK37_LOAD_BLE_BACKLOG_PEAK] = g_stats.backlog_peak;
    values[SMK37_LOAD_BLE_INTERVAL_US] = g_con_handle ? g_interval_us : 0;
    values[SMK37_LOAD_BLE_HELD] = g_stats.held;
    values[SMK37_LOAD_BLE_PAYLOAD] = g_con_handle ? g_peripheral.payload : 0;
    values[SMK37_LOAD_BLE_TX_LEVEL] = g_ble_tx_level;
    values[SMK37_LOAD_BLE_TX_CONFIGURED] = g_ble_tx_configured;
    memset(&g_stats, 0, sizeof g_stats);
    os_mutex_post(&g_lock);
}

u32 ble_midi_server_protocol(void)
{
    os_mutex_pend(&g_lock, 0);
    const u32 protocol = g_con_handle ? mu_blep_protocol(&g_peripheral) : 0;
    os_mutex_post(&g_lock);
    return protocol;
}

u32 ble_midi_server_send(const u32 *words, u32 count)
{
    os_mutex_pend(&g_lock, 0);
    // With JR on, each message gets the time it was made, which the central uses to undo the wait for the connection.
    const u16 jr_time = mu_blep_sends_jr(&g_peripheral) ? (u16)jr_now() : 0;
    const u32 accepted = (u32)mu_blep_queue(&g_peripheral, &g_events, jr_time, words, count);
    os_mutex_post(&g_lock);
    if (accepted) {
        os_sem_post(&g_wake);
    }
    return accepted;
}

// ---- Start-up ----------------------------------------------------------------------------------------------------

// Transmit power, in the controller's levels 0 to 11. JieLi's controller never sends LE packets stronger than a cap
// that only bt_max_pwr_set changes, and the cap starts at 0, the weakest. The SDK sets it from the product's
// configuration in apps/common/config/user_cfg.c, which this firmware doesn't run, so it has to be set here, before
// the stack starts. The keyboard's own configured level is used when there is one: it's what the product shipped
// with. Otherwise the SDK's default.
#define TX_LEVEL_MAX            11
#define BLE_TX_LEVEL_DEFAULT    6
#define EDR_TX_LEVEL_DEFAULT    8    // classic Bluetooth, which this firmware doesn't use; the SDK's default
#define EDR_PG_IQ_LEVEL_DEFAULT 6

static void set_transmit_power(void)
{
    u8 configured = 0;
    if (syscfg_read(CFG_BLE_RF_POWER_ID, &configured, 1) > 0) {
        g_ble_tx_configured = configured;
    }
    g_ble_tx_level = configured >= 1 && configured <= TX_LEVEL_MAX ? configured : BLE_TX_LEVEL_DEFAULT;
    bt_max_pwr_set(EDR_TX_LEVEL_DEFAULT, EDR_PG_IQ_LEVEL_DEFAULT, EDR_PG_IQ_LEVEL_DEFAULT, g_ble_tx_level);
}

void ble_midi_server_init(void)
{
    set_transmit_power();
    os_mutex_create(&g_lock);
    os_sem_create(&g_wake, 0);
    mu_ump_queue_init(&g_events, g_event_store, EVENT_QUEUE_WORDS);
    mu_ump_queue_init(&g_replies, g_reply_store, REPLY_QUEUE_WORDS);
    mu_blep_connected(&g_peripheral, endpoint_config());
    os_task_create(sender_task, NULL, SENDER_PRIORITY, SENDER_STACK, 0, "ble_midi_tx");

    // As in the SDK's demo: no sniff mode, and a BLE address made from the controller's own address.
    void lmp_set_sniff_disable(void);
    lmp_set_sniff_disable();

    u8 ble_address[6];
    extern const u8 *bt_get_mac_addr(void);
    extern void lib_make_ble_address(u8 *ble_address, u8 *edr_address);
    extern int le_controller_set_mac(void *addr);
    lib_make_ble_address(ble_address, (u8 *)bt_get_mac_addr());
    le_controller_set_mac(ble_address);

    btstack_init();
}

int ble_midi_server_event(struct sys_event *event)
{
    if (event->from == BT_EVENT_FROM_CON) {
        const struct bt_event *bt = (const struct bt_event *)event->payload;
        if (bt->event == BT_STATUS_INIT_OK) {
            advertising_start();
        }
    }
    return 0;
}
