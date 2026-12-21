// SPDX-License-Identifier: MIT
#include "smk37_map.h"

#include <string.h>

#include "keyboard_map.h"
#include "ump_endpoint.h"

// Wheel readings are in 1/WHEEL_SCALE ADC counts (see smk37_scan.h). Distances below are in readings unless they say
// counts.
#define WHEEL_SCALE           ((unsigned)SMK37_WHEEL_SCALE)
#define WHEEL_DEFAULT_REACH   (200u * WHEEL_SCALE) // either side of rest, until the wheel has been seen at its stops
#define WHEEL_DEAD_ZONE       (11u * WHEEL_SCALE)  // around rest that reads as exactly centered
#define MOD_DIRECTION_COUNTS  (24u * WHEEL_SCALE)  // movement that decides which way is up on the modulation wheel
#define RELEASE_VELOCITY      512u   // 10-bit mid-scale: this keyboard does not measure release velocity
#define PEDAL_FLOOR           128u   // 10-bit: an empty pedal jack reads up to about 70 as other inputs move
#define PITCH_MIDI1_SHIFT     18u    // 32-bit pitch bend to the 14 bits a MIDI 1.0 host gets
#define MOD_BITS              16u    // the modulation wheel's value width, already finer than the wheel can resolve
#define MOD_MIDI1_SHIFT       9u     // 16 bits to the 7 a MIDI 1.0 host gets

// The stock settings record starts with a 16-bit tag. Its wheel fields, as byte offsets from the start of the record:
// 94 is set while a calibration is under way, 95 is 1 when the harness swaps the wheels, 96 and 98 are the pitch and
// modulation spans, 128 and 130 the wheels' centers (pitch first unless swapped), and 132 and 133 say whether each
// wheel's counts fall as it goes up. 16-bit fields are little-endian. Readings are in the stock firmware's units,
// 10-bit ADC counts times 5/8, so 0 to 639.
#define STOCK_TAG             0x3AA3u
#define STOCK_UNITS_MAX       639u
#define STOCK_SPAN_MIN        64u
// Counts short of either stop that already send full bend. A light push to the stop on the Pro on hand fell 2 to 3
// counts short of a 10-count margin, and the scan holds back 2.5 counts of any move.
#define PITCH_REACH_MARGIN    15u
#define PITCH_HELD            (24u * WHEEL_SCALE) // a first pitch reading this far from the calibrated center: held
// At each end of the modulation wheel, read as the stop itself. The Pro on hand stops about 6 counts short of its
// calibrated top, and settles 4 or 5 counts above its calibrated bottom after it is let go.
#define MOD_STOP_MARGIN       (10u * WHEEL_SCALE)

void smk37_map_init(smk37_map *m, uint8_t protocol)
{
    memset(m, 0, sizeof *m);
    m->protocol = protocol;
    m->key_group = 0;
    m->pad_group = 1;
    m->control_group = 2;
    m->pad_channel = 9;
    m->key_base_note = 48;
    m->pad_base_note = 36;
    m->octave_down_button = SMK37_BUTTON_OCTAVE_DOWN;
    m->octave_up_button = SMK37_BUTTON_OCTAVE_UP;
    m->browse_back_button = SMK37_BUTTON_BROWSE_BACK;
    m->browse_forward_button = SMK37_BUTTON_BROWSE_FORWARD;
    for (unsigned i = 0; i < SMK37_FADER_COUNT; ++i) m->fader_cc[i] = (uint8_t)(20 + i);
    for (unsigned i = 0; i < SMK37_ENCODER_COUNT; ++i)
    {
        m->encoder_cc[i] = (uint8_t)(24 + i);
        m->encoder_value[i] = 0x80000000u;
    }
    for (unsigned i = 0; i < SMK37_BUTTON_COUNT; ++i) m->button_cc[i] = (uint8_t)(102 + i);
    m->pedal_cc = 64;
    m->modulation_cc = 1;
    m->encoder_step = 0x02000000u; // 128 steps from one end to the other, so a MIDI 1.0 host sees steps of 1
}

static mu_keyboard_output output_for(const smk37_map *m, uint8_t group, uint8_t channel)
{
    mu_keyboard_output o;
    o.group = group;
    o.channel = channel;
    o.protocol = m->protocol;
    return o;
}

static mu_keyboard_output key_output(const smk37_map *m)
{
    return output_for(m, m->key_group, m->key_channel);
}

static mu_keyboard_output pad_output(const smk37_map *m)
{
    return output_for(m, m->pad_group, m->pad_channel);
}

static mu_keyboard_output control_output(const smk37_map *m)
{
    return output_for(m, m->control_group, m->control_channel);
}

static int note_for_key(const smk37_map *m, unsigned id)
{
    return (int)m->key_base_note + 12 * m->octave + (int)id;
}

// The octave buttons. Returns 1 when id is one of them, which then sends nothing.
static int octave_button(smk37_map *m, unsigned id, unsigned down)
{
    unsigned bit;
    if (id == m->octave_down_button) bit = 1u;
    else if (id == m->octave_up_button) bit = 2u;
    else return 0;

    if (!down)
    {
        m->octave_buttons_down = (uint8_t)(m->octave_buttons_down & ~bit);
        return 1;
    }
    m->octave_buttons_down = (uint8_t)(m->octave_buttons_down | bit);
    if (m->octave_buttons_down == 3u) m->octave = 0;
    else if (bit == 1u && m->octave > SMK37_OCTAVE_MIN) --m->octave;
    else if (bit == 2u && m->octave < SMK37_OCTAVE_MAX) ++m->octave;
    return 1;
}

// Records a wheel's new value, and says whether the host would see a change. A MIDI 1.0 host gets fewer bits, so a
// change below what it can see sends nothing.
static int wheel_changed(const smk37_map *m, smk37_wheel_map *w, uint32_t value, unsigned midi1_shift)
{
    const uint32_t seen = m->protocol == MU_PROTOCOL_MIDI2 ? value : value >> midi1_shift;
    if (w->have_sent && w->sent == seen) return 0;
    w->have_sent = 1;
    w->sent = seen;
    return 1;
}

// Pitch bend: the reading moves the 32-bit value up or down from the center, with a small dead zone at rest.
static size_t wheel_pitch(smk37_map *m, unsigned raw, uint32_t out[2])
{
    smk37_wheel_map *w = &m->pitch;
    if (!w->have_rest)
    {
        // The wheel springs back to rest, so its first reading is the rest point. With a calibration, a first reading
        // far from the calibrated center means the wheel was held at power-on.
        unsigned rest = raw;
        unsigned reach = WHEEL_DEFAULT_REACH;
        if (m->have_wheel_cal)
        {
            const smk37_wheel_calibration *c = &m->wheel_cal;
            const unsigned center = c->pitch_center * WHEEL_SCALE;
            const unsigned off = raw > center ? raw - center : center - raw;
            if (off > PITCH_HELD) rest = center;
            reach = c->pitch_reach * WHEEL_SCALE;
        }
        w->have_rest = 1;
        w->rest = (uint16_t)rest;
        w->low = (uint16_t)(rest > reach ? rest - reach : 0);
        w->high = (uint16_t)(rest + reach);
    }
    if (raw < w->low) w->low = (uint16_t)raw;
    if (raw > w->high) w->high = (uint16_t)raw;

    const unsigned up_span = (unsigned)(w->high - w->rest);
    const unsigned down_span = (unsigned)(w->rest - w->low);
    uint32_t value = 0x80000000u;
    if (raw > w->rest + WHEEL_DEAD_ZONE)
    {
        // Up from center: 15 bits of travel, with the low bits filled so the very top reaches 0xFFFFFFFF.
        const uint32_t span = up_span - WHEEL_DEAD_ZONE;
        const uint32_t distance = raw - w->rest - WHEEL_DEAD_ZONE;
        const uint32_t travel = distance * 32767u / span;
        value += (travel << 16) | 0xFFFFu;
    }
    else if (down_span > WHEEL_DEAD_ZONE && raw + WHEEL_DEAD_ZONE < w->rest)
    {
        const uint32_t span = down_span - WHEEL_DEAD_ZONE;
        const uint32_t distance = w->rest - raw - WHEEL_DEAD_ZONE;
        value -= (distance * 32768u / span) << 16;
    }
    if (!wheel_changed(m, w, value, PITCH_MIDI1_SHIFT)) return 0;
    const mu_keyboard_output o = key_output(m);
    return mu_kbd_pitch_bend(&o, value, 32, out);
}

// Modulation: rest is the bottom. Without a calibration, the first reading is taken as the bottom, the first real
// movement says which way the counts go, and the furthest reading seen sets the top.
static size_t wheel_modulation(smk37_map *m, unsigned raw, uint32_t out[2])
{
    smk37_wheel_map *w = &m->modulation;
    if (!w->have_rest)
    {
        w->have_rest = 1;
        w->rest = (uint16_t)raw;
        w->reach = WHEEL_DEFAULT_REACH;
    }
    if (!w->direction)
    {
        if (raw >= w->rest + MOD_DIRECTION_COUNTS) w->direction = 1;
        else if (raw + MOD_DIRECTION_COUNTS <= w->rest) w->direction = -1;
    }
    uint32_t distance = 0;
    if (w->direction > 0 && raw > w->rest) distance = raw - w->rest;
    else if (w->direction < 0 && raw < w->rest) distance = w->rest - raw;
    if (distance > w->reach) w->reach = (uint16_t)distance;

    // Readings reach at most SMK37_WHEEL_MAX, so the product stays inside 32 bits.
    const uint32_t full = (1u << MOD_BITS) - 1u;
    uint32_t value;
    if (distance <= w->margin) value = 0;
    else if (distance + w->margin >= w->reach) value = full;
    else value = (distance - w->margin) * full / (uint32_t)(w->reach - 2u * w->margin);
    if (!wheel_changed(m, w, value, MOD_MIDI1_SHIFT)) return 0;
    const mu_keyboard_output o = key_output(m);
    return mu_kbd_control_change(&o, m->modulation_cc, value, MOD_BITS, out);
}

int smk37_wheel_calibration_from_stock(const uint8_t *record, size_t length, smk37_wheel_calibration *cal)
{
    if (!record || !cal || length < SMK37_STOCK_SETTINGS_BYTES) return 0;
#define STOCK_U16(offset) ((unsigned)record[offset] | (unsigned)record[(offset) + 1] << 8)
    const unsigned swapped = record[95];
    if (STOCK_U16(0) != STOCK_TAG || record[94] != 0 || swapped > 1 || record[132] > 1 || record[133] > 1) return 0;

    const unsigned pitch_span = STOCK_U16(96);
    const unsigned mod_span = STOCK_U16(98);
    if (pitch_span < STOCK_SPAN_MIN || pitch_span > STOCK_UNITS_MAX) return 0;
    if (mod_span < STOCK_SPAN_MIN || mod_span > STOCK_UNITS_MAX) return 0;

    const unsigned pitch_center = STOCK_U16(swapped ? 130 : 128);
    const unsigned mod_center = STOCK_U16(swapped ? 128 : 130);
    if (pitch_center < 48 || pitch_center > STOCK_UNITS_MAX - 48) return 0;
    if (mod_center < mod_span / 2 || mod_center - mod_span / 2 + mod_span > STOCK_UNITS_MAX) return 0;
    const unsigned mod_low = mod_center - mod_span / 2;
    const unsigned mod_high = mod_low + mod_span;
    const int mod_falls = record[swapped ? 132 : 133];
    const int pitch_falls = record[swapped ? 133 : 132];
#undef STOCK_U16

    // To 10-bit ADC counts, rounded.
#define TO_COUNTS(units) ((uint16_t)(((units) * 8u + 2u) / 5u))
    cal->pitch_center = TO_COUNTS(pitch_center);
    cal->pitch_reach = (uint16_t)(TO_COUNTS(pitch_span) / 2u - PITCH_REACH_MARGIN);
    cal->mod_bottom = TO_COUNTS(mod_falls ? mod_high : mod_low);
    cal->mod_top = TO_COUNTS(mod_falls ? mod_low : mod_high);
    cal->swapped = (uint8_t)swapped;
#undef TO_COUNTS
    // The pitch wheel's direction is not kept: a wheel whose counts fall as it goes up is not supported.
    return pitch_falls ? 0 : 1;
}

void smk37_map_set_wheel_calibration(smk37_map *m, const smk37_wheel_calibration *cal)
{
    m->wheel_cal = *cal;
    m->have_wheel_cal = 1;
    m->wheels_swapped = cal->swapped;
    memset(&m->pitch, 0, sizeof m->pitch);
    memset(&m->modulation, 0, sizeof m->modulation);

    smk37_wheel_map *w = &m->modulation;
    const unsigned bottom = cal->mod_bottom * WHEEL_SCALE;
    const unsigned top = cal->mod_top * WHEEL_SCALE;
    w->have_rest = 1;
    w->rest = (uint16_t)bottom;
    w->direction = top > bottom ? 1 : -1;
    w->reach = (uint16_t)(top > bottom ? top - bottom : bottom - top);
    w->margin = MOD_STOP_MARGIN;
}

size_t smk37_map_event(smk37_map *m, uint32_t event, uint32_t out[2])
{
    const unsigned id = SMK37_EVENT_ID(event);
    const unsigned value = SMK37_EVENT_VALUE(event);

    switch (SMK37_EVENT_KIND(event))
    {
    case SMK37_EV_KEY:
    {
        if (id >= SMK37_KEY_COUNT) return 0;
        const mu_keyboard_output o = key_output(m);
        if (value)
        {
            const int note = note_for_key(m, id);
            if (note < 0 || note > 127 || m->key_down[id]) return 0;
            m->key_note[id] = (uint8_t)note;
            m->key_down[id] = 1;
            return mu_kbd_note_on(&o, (uint8_t)note, value, 10, out);
        }
        if (!m->key_down[id]) return 0;
        m->key_down[id] = 0;
        return mu_kbd_note_off(&o, m->key_note[id], RELEASE_VELOCITY, 10, out);
    }

    case SMK37_EV_PAD:
    {
        if (id >= SMK37_PAD_COUNT) return 0;
        const mu_keyboard_output o = pad_output(m);
        const uint8_t note = (uint8_t)(m->pad_base_note + id);
        if (value)
        {
            if (m->pad_down[id]) return 0;
            m->pad_down[id] = 1;
            return mu_kbd_note_on(&o, note, value, 10, out);
        }
        if (!m->pad_down[id]) return 0;
        m->pad_down[id] = 0;
        return mu_kbd_note_off(&o, note, RELEASE_VELOCITY, 10, out);
    }

    case SMK37_EV_PRESSURE:
    {
        // Pressure that arrives while no note is down belongs to a hit that was not sent.
        if (id >= SMK37_PAD_COUNT || !m->pad_down[id]) return 0;
        const mu_keyboard_output o = pad_output(m);
        return mu_kbd_poly_pressure(&o, (uint8_t)(m->pad_base_note + id), value, 10, out);
    }

    case SMK37_EV_FADER:
    {
        if (id < SMK37_FADER_COUNT)
        {
            const mu_keyboard_output o = control_output(m);
            return mu_kbd_control_change(&o, m->fader_cc[id], value, 10, out);
        }
        if (id < SMK37_FADER_COUNT + SMK37_WHEEL_COUNT)
        {
            const unsigned wheel = (id - SMK37_FADER_COUNT) ^ m->wheels_swapped;
            return wheel == 0 ? wheel_pitch(m, value, out) : wheel_modulation(m, value, out);
        }
        return 0;
    }

    case SMK37_EV_ENCODER:
    {
        if (id >= SMK37_ENCODER_COUNT) return 0;
        const int32_t steps = (int16_t)value;
        const uint32_t current = m->encoder_value[id];
        const uint32_t step = m->encoder_step ? m->encoder_step : 1u;
        uint32_t clamped = current;
        // Clamp at either end without wide arithmetic.
        if (steps > 0)
        {
            const uint32_t room = (0xFFFFFFFFu - current) / step;
            clamped = (uint32_t)steps > room ? 0xFFFFFFFFu : current + (uint32_t)steps * step;
        }
        else if (steps < 0)
        {
            const uint32_t room = current / step;
            const uint32_t back = (uint32_t)(-steps);
            clamped = back > room ? 0u : current - back * step;
        }
        if (clamped == current) return 0;
        m->encoder_value[id] = clamped;
        const mu_keyboard_output o = control_output(m);
        return mu_kbd_control_change(&o, m->encoder_cc[id], clamped, 32, out);
    }

    case SMK37_EV_BUTTON:
    {
        if (id >= SMK37_BUTTON_COUNT) return 0;
        if (octave_button(m, id, value != 0)) return 0;
        if (id == m->browse_back_button || id == m->browse_forward_button) return 0;
        const mu_keyboard_output o = control_output(m);
        // Two bits, 0 or 3, scale to the bottom and top of any width.
        return mu_kbd_control_change(&o, m->button_cc[id], value ? 3u : 0u, 2, out);
    }

    case SMK37_EV_PEDAL:
    {
        // With no pedal plugged in, the jack's reading moves with the other analog inputs. Readings under the floor
        // are no pedal, and a value is sent only when it changes.
        const uint16_t pedal = (uint16_t)(value < PEDAL_FLOOR ? 0u : value);
        if (m->pedal_have_sent && m->pedal_sent == pedal) return 0;
        m->pedal_have_sent = 1;
        m->pedal_sent = pedal;
        const mu_keyboard_output o = key_output(m);
        return mu_kbd_control_change(&o, m->pedal_cc, pedal, 10, out);
    }

    default:
        return 0;
    }
}

void smk37_map_set_protocol(smk37_map *m, uint8_t protocol)
{
    m->protocol = protocol;
    memset(m->key_down, 0, sizeof m->key_down);
    memset(m->pad_down, 0, sizeof m->pad_down);
    m->pitch.have_sent = 0;
    m->modulation.have_sent = 0;
    m->pedal_have_sent = 0;
}

int smk37_map_browse_button(const smk37_map *m, uint32_t event, int *down)
{
    if (SMK37_EVENT_KIND(event) != SMK37_EV_BUTTON) return 0;
    const unsigned id = SMK37_EVENT_ID(event);
    // The octave buttons come first, as smk37_map_event checks them first.
    if (id == m->octave_down_button || id == m->octave_up_button) return 0;
    *down = SMK37_EVENT_VALUE(event) != 0;
    if (id == m->browse_back_button) return -1;
    if (id == m->browse_forward_button) return 1;
    return 0;
}

size_t smk37_map_release_all(smk37_map *m, uint32_t *out, size_t max_words)
{
    size_t used = 0;
    // A lost release of an octave button would leave it held.
    m->octave_buttons_down = 0;
    for (unsigned i = 0; i < SMK37_KEY_COUNT + SMK37_PAD_COUNT; ++i)
    {
        const int is_key = i < SMK37_KEY_COUNT;
        const unsigned id = is_key ? i : i - SMK37_KEY_COUNT;
        if (is_key ? !m->key_down[id] : !m->pad_down[id]) continue;

        uint32_t words[2];
        const mu_keyboard_output o = is_key ? key_output(m) : pad_output(m);
        const uint8_t note = is_key ? m->key_note[id] : (uint8_t)(m->pad_base_note + id);
        const size_t count = mu_kbd_note_off(&o, note, RELEASE_VELOCITY, 10, words);
        if (used + count > max_words) break;
        memcpy(out + used, words, count * sizeof words[0]);
        used += count;
        if (is_key) m->key_down[id] = 0;
        else m->pad_down[id] = 0;
    }
    return used;
}
