// SPDX-License-Identifier: MIT
#include "ci_browser.h"

#include <string.h>

#include "ump_endpoint.h"
#include "ump_message.h"

// MIDI-CI framing (M2-101-UM 1.2, 3.1): 7E, device ID, 0D, sub-ID 2, message version, source MUID, destination MUID.
#define CI_UNIVERSAL         0x7Eu
#define CI_SUB_ID_1          0x0Du
#define CI_TO_BLOCK          0x7Fu      // device ID for the whole function block
#define CI_VERSION           0x02u      // MIDI-CI 1.2
#define CI_VERSION_1_1       0x01u
#define CI_HEADER_BYTES      13u
#define CI_BROADCAST         0x0FFFFFFFu
#define CI_RESERVED_MUIDS    0x0FFFFF00u // this and up are reserved or broadcast

#define CI_PROTOCOL_INQUIRY  0x10u
#define CI_PROFILE_INQUIRY   0x20u
#define CI_SET_PROFILE_ON    0x22u
#define CI_SET_PROFILE_OFF   0x23u
#define CI_PROFILE_DETAILS   0x28u
#define CI_PE_CAPABILITIES   0x30u
#define CI_PE_GET            0x34u
#define CI_PE_GET_REPLY      0x35u
#define CI_PE_SET            0x36u
#define CI_PE_SUBSCRIPTION   0x38u
#define CI_PI_CAPABILITIES   0x40u
#define CI_PI_REPORT         0x42u
#define CI_DISCOVERY         0x70u
#define CI_DISCOVERY_REPLY   0x71u
#define CI_ENDPOINT_INQUIRY  0x72u
#define CI_INVALIDATE_MUID   0x7Eu
#define CI_NAK               0x7Fu

#define CI_CATEGORY_PE       0x08u
#define CI_NAK_NOT_SUPPORTED 0x01u

// Byte offsets in a Discovery Reply.
#define CI_REPLY_CATEGORIES  24u
#define CI_REPLY_MIN_BYTES   29u    // a MIDI-CI 1.1 reply, which stops after the maximum SysEx size

// Once a reply is damaged, the rest of it is let go by; the page is asked for again after this much quiet.
#define CI_QUIET_MS          200u
// A device that ignores offset and keeps sending its first page can't make this loop forever.
#define CI_MAX_PAGES         64u

// ---- bytes --------------------------------------------------------------------------------------------------------

static uint32_t read28(const uint8_t *p)
{
    return (uint32_t)(p[0] & 0x7Fu) | ((uint32_t)(p[1] & 0x7Fu) << 7) | ((uint32_t)(p[2] & 0x7Fu) << 14) |
           ((uint32_t)(p[3] & 0x7Fu) << 21);
}

static void write28(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value & 0x7Fu);
    p[1] = (uint8_t)((value >> 7) & 0x7Fu);
    p[2] = (uint8_t)((value >> 14) & 0x7Fu);
    p[3] = (uint8_t)((value >> 21) & 0x7Fu);
}

static uint16_t read14(const uint8_t *p)
{
    return (uint16_t)((p[0] & 0x7Fu) | ((unsigned)(p[1] & 0x7Fu) << 7));
}

static void write14(uint8_t *p, unsigned value)
{
    p[0] = (uint8_t)(value & 0x7Fu);
    p[1] = (uint8_t)((value >> 7) & 0x7Fu);
}

static size_t put_text(char *out, size_t capacity, size_t n, const char *text)
{
    while (*text && n + 1 < capacity)
    {
        out[n++] = *text++;
    }
    out[n] = 0;
    return n;
}

static size_t put_number(char *out, size_t capacity, size_t n, unsigned value)
{
    char digits[10];
    size_t count = 0;
    do
    {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && count < sizeof digits);
    while (count && n + 1 < capacity)
    {
        out[n++] = digits[--count];
    }
    out[n] = 0;
    return n;
}

static int due(uint32_t now_ms, uint32_t when_ms)
{
    return (int32_t)(now_ms - when_ms) >= 0;
}

// xorshift32. Good enough to keep two keyboards from drawing the same MUID.
static uint32_t next_random(smk37_ci_browser *b)
{
    uint32_t x = b->random ? b->random : 0x2545F491u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    b->random = x;
    return x;
}

static uint32_t new_muid(smk37_ci_browser *b)
{
    for (;;)
    {
        const uint32_t muid = next_random(b) & 0x0FFFFFFFu;
        if (muid != 0 && muid < CI_RESERVED_MUIDS)
        {
            return muid;
        }
    }
}

// ---- JSON ---------------------------------------------------------------------------------------------------------
// Just enough to read a Property Exchange reply header and a ProgramList: objects, arrays, strings, numbers and the
// literals. Anything it doesn't need is stepped over. Nothing recurses, so a hostile reply can't use up the stack.

typedef struct
{
    const char *p;
    const char *end;
} json_cursor;

static void skip_space(json_cursor *c)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n'))
    {
        c->p++;
    }
}

static int take(json_cursor *c, char ch)
{
    skip_space(c);
    if (c->p < c->end && *c->p == ch)
    {
        c->p++;
        return 1;
    }
    return 0;
}

static int next_is(json_cursor *c, char ch)
{
    skip_space(c);
    return c->p < c->end && *c->p == ch;
}

static int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

// Reads a string into out, which has room for capacity bytes with the closing zero. out may be NULL to step over it.
// What doesn't fit is dropped, and anything but printable ASCII becomes '?', as the display has nothing else.
static int read_string(json_cursor *c, char *out, size_t capacity)
{
    size_t n = 0;
    if (out && capacity)
    {
        out[0] = 0;
    }
    if (!take(c, '"'))
    {
        return 0;
    }
    while (c->p < c->end)
    {
        char ch = *c->p++;
        unsigned code;
        if (ch == '"')
        {
            if (out && capacity)
            {
                out[n] = 0;
            }
            return 1;
        }
        if (ch == '\\')
        {
            if (c->p >= c->end)
            {
                return 0;
            }
            ch = *c->p++;
            switch (ch)
            {
            case '"':
            case '\\':
            case '/':
                code = (unsigned char)ch;
                break;
            case 'b':
            case 'f':
            case 'n':
            case 'r':
            case 't':
                code = ' ';
                break;
            case 'u':
                if (c->end - c->p < 4)
                {
                    return 0;
                }
                code = 0;
                for (int i = 0; i < 4; i++)
                {
                    const int digit = hex_value(c->p[i]);
                    if (digit < 0)
                    {
                        return 0;
                    }
                    code = (code << 4) | (unsigned)digit;
                }
                c->p += 4;
                // One character outside the Basic Multilingual Plane is two escapes; it is still one '?'.
                if (code >= 0xD800u && code < 0xDC00u && c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u')
                {
                    c->p += 6;
                }
                break;
            default:
                return 0;
            }
        }
        else
        {
            code = (unsigned char)ch;
            if (code < 0x20u)
            {
                return 0;
            }
        }
        if (out && n + 1 < capacity)
        {
            out[n++] = (code >= 0x20u && code < 0x7Fu) ? (char)code : '?';
        }
    }
    return 0;
}

// Reads a number. value is the number when it's whole, not negative and under a billion. Anything else is -1, which
// callers treat as unusable rather than misread a program number: a minus sign, a fraction other than zeros, or an
// exponent other than zero, none of which a program list uses for these values.
static int read_number(json_cursor *c, long *value)
{
    long whole = 0;
    int usable = 1;
    int digits = 0;

    skip_space(c);
    if (c->p < c->end && *c->p == '-')
    {
        usable = 0;
        c->p++;
    }
    while (c->p < c->end && *c->p >= '0' && *c->p <= '9')
    {
        if (whole < 100000000L)
        {
            whole = whole * 10 + (*c->p - '0');
        }
        else
        {
            usable = 0;
        }
        c->p++;
        digits++;
    }
    if (!digits)
    {
        return 0;
    }
    if (c->p < c->end && *c->p == '.')
    {
        c->p++;
        while (c->p < c->end && *c->p >= '0' && *c->p <= '9')
        {
            usable = usable && *c->p == '0';
            c->p++;
        }
    }
    if (c->p < c->end && (*c->p == 'e' || *c->p == 'E'))
    {
        c->p++;
        if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
        while (c->p < c->end && *c->p >= '0' && *c->p <= '9')
        {
            usable = usable && *c->p == '0';
            c->p++;
        }
    }
    *value = usable ? whole : -1;
    return 1;
}

static int skip_value(json_cursor *c)
{
    int depth = 0;

    skip_space(c);
    if (c->p >= c->end)
    {
        return 0;
    }
    do
    {
        if (c->p >= c->end)
        {
            return 0;
        }
        const char ch = *c->p;
        if (ch == '"')
        {
            if (!read_string(c, NULL, 0))
            {
                return 0;
            }
        }
        else if (ch == '{' || ch == '[')
        {
            if (++depth > 32)
            {
                return 0;
            }
            c->p++;
        }
        else if (ch == '}' || ch == ']')
        {
            if (!depth)
            {
                return 0;
            }
            depth--;
            c->p++;
        }
        else if (depth)
        {
            c->p++;
        }
        else
        {
            // A number or a literal on its own.
            const char *start = c->p;
            while (c->p < c->end && *c->p != ',' && *c->p != '}' && *c->p != ']' && *c->p != ' ' &&
                   *c->p != '\t' && *c->p != '\r' && *c->p != '\n')
            {
                c->p++;
            }
            return c->p > start;
        }
    } while (depth);
    return 1;
}

// A reply header: {"status":200,"totalCount":226,...}. status is required.
static int read_reply_header(const char *text, size_t length, long *status, long *total)
{
    json_cursor c = {text, text + length};
    char key[16];

    *status = -1;
    *total = -1;
    if (!take(&c, '{'))
    {
        return 0;
    }
    if (!take(&c, '}'))
    {
        for (;;)
        {
            if (!read_string(&c, key, sizeof key) || !take(&c, ':'))
            {
                return 0;
            }
            if (!strcmp(key, "status"))
            {
                if (!read_number(&c, status)) return 0;
            }
            else if (!strcmp(key, "totalCount"))
            {
                if (!read_number(&c, total)) return 0;
            }
            else if (!skip_value(&c))
            {
                return 0;
            }
            if (take(&c, '}'))
            {
                break;
            }
            if (!take(&c, ','))
            {
                return 0;
            }
        }
    }
    return *status >= 0;
}

// One ProgramList entry (M2-107-UM): {"title":"Piano 1","bankPC":[0,0,0],...}. has_bank is 1 when bankPC was three
// numbers from 0 to 127, the only entries that can be chosen.
static int read_entry(json_cursor *c, smk37_ci_program *entry, int *has_bank)
{
    char key[16];

    memset(entry, 0, sizeof *entry);
    *has_bank = 0;
    if (!take(c, '{'))
    {
        return 0;
    }
    if (take(c, '}'))
    {
        return 1;
    }
    for (;;)
    {
        if (!read_string(c, key, sizeof key) || !take(c, ':'))
        {
            return 0;
        }
        if (!strcmp(key, "title") && next_is(c, '"'))
        {
            if (!read_string(c, entry->title, sizeof entry->title)) return 0;
        }
        else if (!strcmp(key, "bankPC") && next_is(c, '['))
        {
            long value[3] = {-1, -1, -1};
            unsigned count = 0;
            take(c, '[');
            if (!take(c, ']'))
            {
                for (;;)
                {
                    long number;
                    if (!read_number(c, &number)) return 0;
                    if (count < 3) value[count] = number;
                    count++;
                    if (take(c, ']')) break;
                    if (!take(c, ',')) return 0;
                }
            }
            if (count == 3 && value[0] >= 0 && value[0] <= 127 && value[1] >= 0 && value[1] <= 127 &&
                value[2] >= 0 && value[2] <= 127)
            {
                entry->bank_msb = (uint8_t)value[0];
                entry->bank_lsb = (uint8_t)value[1];
                entry->program = (uint8_t)value[2];
                *has_bank = 1;
            }
        }
        else if (!skip_value(c))
        {
            return 0;
        }
        if (take(c, '}'))
        {
            return 1;
        }
        if (!take(c, ','))
        {
            return 0;
        }
    }
}

// The page in b->body. Entries go after the list, but count only grows once the whole page has been read, so a page
// that turns out to be broken adds nothing. objects is every entry in the page, added only those that can be chosen.
static int read_page(smk37_ci_browser *b, unsigned *objects, unsigned *added)
{
    json_cursor c = {b->body, b->body + b->body_length};
    unsigned seen = 0, kept = 0;

    if (!take(&c, '['))
    {
        return 0;
    }
    if (!take(&c, ']'))
    {
        for (;;)
        {
            smk37_ci_program entry;
            int has_bank;
            if (!read_entry(&c, &entry, &has_bank))
            {
                return 0;
            }
            seen++;
            if (has_bank && b->count + kept < SMK37_CI_MAX_PROGRAMS)
            {
                b->programs[b->count + kept++] = entry;
            }
            if (take(&c, ']'))
            {
                break;
            }
            if (!take(&c, ','))
            {
                return 0;
            }
        }
    }
    *objects = seen;
    *added = kept;
    return 1;
}

// ---- messages out -------------------------------------------------------------------------------------------------

static size_t write_header(uint8_t *m, uint8_t device_id, uint8_t sub_id, uint8_t version, uint32_t source,
                           uint32_t destination)
{
    m[0] = CI_UNIVERSAL;
    m[1] = (uint8_t)(device_id & 0x7Fu);
    m[2] = CI_SUB_ID_1;
    m[3] = sub_id;
    m[4] = version;
    write28(m + 5, source);
    write28(m + 9, destination);
    return CI_HEADER_BYTES;
}

// Manufacturer, family, model and software version: the same in Discovery and its reply.
static size_t write_identity(const smk37_ci_identity *id, uint8_t *m)
{
    m[0] = (uint8_t)(id->manufacturer[0] & 0x7Fu);
    m[1] = (uint8_t)(id->manufacturer[1] & 0x7Fu);
    m[2] = (uint8_t)(id->manufacturer[2] & 0x7Fu);
    write14(m + 3, id->family);
    write14(m + 5, id->model);
    for (unsigned i = 0; i < 4; i++)
    {
        m[7 + i] = (uint8_t)(id->version[i] & 0x7Fu);
    }
    return 11;
}

static size_t write_discovery(smk37_ci_browser *b, uint32_t *out, size_t capacity)
{
    uint8_t m[32];
    size_t n = write_header(m, CI_TO_BLOCK, CI_DISCOVERY, CI_VERSION, b->muid, CI_BROADCAST);
    n += write_identity(&b->identity, m + n);
    m[n++] = CI_CATEGORY_PE;   // as an Initiator, it asks for Property Exchange
    write28(m + n, SMK37_CI_SYSEX_BYTES);
    n += 4;
    m[n++] = 0;                // output path
    return mu_sysex7_packets(b->group, m, n, out, capacity);
}

// As a Responder it offers no category: it only asks. A MIDI-CI 1.1 Initiator gets the shorter 1.1 reply.
static size_t write_discovery_reply(smk37_ci_browser *b, const uint8_t *in, size_t length, uint32_t *out,
                                    size_t capacity)
{
    const uint8_t version = (uint8_t)((in[4] & 0x7Fu) >= CI_VERSION ? CI_VERSION : CI_VERSION_1_1);
    uint8_t m[32];
    size_t n = write_header(m, CI_TO_BLOCK, CI_DISCOVERY_REPLY, version, b->muid, read28(in + 5));
    n += write_identity(&b->identity, m + n);
    m[n++] = 0;
    write28(m + n, SMK37_CI_SYSEX_BYTES);
    n += 4;
    if (version >= CI_VERSION)
    {
        m[n++] = (uint8_t)(length >= 30 ? in[29] & 0x7Fu : 0u);   // the output path it asked on
        m[n++] = (uint8_t)(b->identity.function_block & 0x7Fu);
    }
    return mu_sysex7_packets(b->group, m, n, out, capacity);
}

static int is_inquiry(unsigned sub_id)
{
    switch (sub_id)
    {
    case CI_PROTOCOL_INQUIRY:
    case CI_PROFILE_INQUIRY:
    case CI_SET_PROFILE_ON:
    case CI_SET_PROFILE_OFF:
    case CI_PROFILE_DETAILS:
    case CI_PE_CAPABILITIES:
    case CI_PE_GET:
    case CI_PE_SET:
    case CI_PE_SUBSCRIPTION:
    case CI_PI_CAPABILITIES:
    case CI_PI_REPORT:
    case CI_ENDPOINT_INQUIRY:
        return 1;
    default:
        return 0;
    }
}

// "MIDI-CI message not supported", so the Initiator doesn't wait out its timeout. A 1.1 NAK is just the header.
static size_t write_nak(smk37_ci_browser *b, const uint8_t *in, uint32_t *out, size_t capacity)
{
    uint8_t m[CI_HEADER_BYTES + 10];
    const int version_1_1 = (in[4] & 0x7Fu) < CI_VERSION;
    size_t n = write_header(m, in[1], CI_NAK, (uint8_t)(version_1_1 ? CI_VERSION_1_1 : CI_VERSION), b->muid,
                            read28(in + 5));
    if (!version_1_1)
    {
        m[n++] = (uint8_t)(in[3] & 0x7Fu);   // what it's a NAK of
        m[n++] = CI_NAK_NOT_SUPPORTED;
        m[n++] = 0;                         // status data
        for (unsigned i = 0; i < 5; i++)
        {
            m[n++] = 0;                     // details
        }
        write14(m + n, 0);                  // no message text
        n += 2;
    }
    return mu_sysex7_packets(b->group, m, n, out, capacity);
}

static size_t write_page_request(smk37_ci_browser *b, uint32_t now_ms, uint32_t *out, size_t capacity)
{
    char json[96];
    size_t length = put_text(json, sizeof json, 0, "{\"resource\":\"ProgramList\",\"resId\":\"melodic\",\"offset\":");
    length = put_number(json, sizeof json, length, b->offset);
    length = put_text(json, sizeof json, length, ",\"limit\":");
    length = put_number(json, sizeof json, length, SMK37_CI_PAGE_ENTRIES);
    length = put_text(json, sizeof json, length, "}");

    b->request_id = (uint8_t)((b->request_id + 1u) & 0x7Fu);
    b->next_chunk = 1;
    b->body_length = 0;
    b->discarding = 0;
    b->deadline_ms = now_ms + SMK37_CI_REPLY_MS;

    uint8_t m[CI_HEADER_BYTES + 3 + sizeof json + 6];
    size_t n = write_header(m, CI_TO_BLOCK, CI_PE_GET, CI_VERSION, b->muid, b->device_muid);
    m[n++] = b->request_id;
    write14(m + n, (unsigned)length);
    n += 2;
    memcpy(m + n, json, length);
    n += length;
    write14(m + n, 1);   // one chunk
    write14(m + n + 2, 1);   // and this is it
    write14(m + n + 4, 0);   // no body
    n += 6;
    return mu_sysex7_packets(b->group, m, n, out, capacity);
}

static size_t write_program_change(const smk37_ci_browser *b, uint32_t *out, size_t capacity)
{
    const smk37_ci_program *p = &b->programs[b->position];
    if (b->protocol == MU_PROTOCOL_MIDI2)
    {
        if (capacity < 2) return 0;
        mu_m2_program_change(b->group, b->channel, p->program, 1, p->bank_msb, p->bank_lsb, out);
        return 2;
    }
    if (capacity < 3) return 0;
    out[0] = mu_m1_control_change(b->group, b->channel, 0, p->bank_msb);
    out[1] = mu_m1_control_change(b->group, b->channel, 32, p->bank_lsb);
    out[2] = mu_m1_program_change(b->group, b->channel, p->program);
    return 3;
}

// ---- the conversation ---------------------------------------------------------------------------------------------

static void forget_list(smk37_ci_browser *b)
{
    b->count = 0;
    b->position = 0;
    b->held = 0;
    b->change_due = 0;
}

static size_t start_discovery(smk37_ci_browser *b, uint32_t now_ms, uint32_t *out, size_t capacity)
{
    forget_list(b);
    b->state = SMK37_CI_DISCOVERING;
    b->device_muid = 0;
    b->reply_status = 0;
    b->deadline_ms = now_ms + SMK37_CI_DISCOVERY_MS;
    b->revision++;
    return write_discovery(b, out, capacity);
}

static void fail(smk37_ci_browser *b, unsigned status)
{
    forget_list(b);
    b->state = SMK37_CI_FAILED;
    b->reply_status = (uint16_t)status;
    b->revision++;
}

// Lets the rest of a damaged reply go by, then asks for the page again.
static size_t damaged(smk37_ci_browser *b, uint32_t now_ms)
{
    b->bad_replies++;
    b->discarding = 1;
    b->deadline_ms = now_ms + CI_QUIET_MS;
    return 0;
}

static size_t on_discovery_reply(smk37_ci_browser *b, const uint8_t *m, size_t length, uint32_t now_ms,
                                 uint32_t *out, size_t capacity)
{
    if (b->state != SMK37_CI_DISCOVERING || length < CI_REPLY_MIN_BYTES || !(m[CI_REPLY_CATEGORIES] & CI_CATEGORY_PE))
    {
        return 0;
    }
    b->device_muid = read28(m + 5);
    b->state = SMK37_CI_LOADING;
    b->offset = 0;
    b->pages = 0;
    b->total = 0;
    b->total_known = 0;
    b->attempts = 0;
    b->revision++;
    return write_page_request(b, now_ms, out, capacity);
}

static size_t page_done(smk37_ci_browser *b, uint32_t now_ms, uint32_t *out, size_t capacity)
{
    unsigned objects, added;
    if (!read_page(b, &objects, &added))
    {
        return damaged(b, now_ms);
    }
    b->count = (uint16_t)(b->count + added);
    b->offset = (uint16_t)(b->offset + objects);
    b->pages++;
    b->attempts = 0;
    b->revision++;

    const int finished = objects == 0 || objects > SMK37_CI_PAGE_ENTRIES || b->count >= SMK37_CI_MAX_PROGRAMS ||
                         b->pages >= CI_MAX_PAGES ||
                         (b->total_known ? b->offset >= b->total : objects < SMK37_CI_PAGE_ENTRIES);
    if (!finished)
    {
        return write_page_request(b, now_ms, out, capacity);
    }
    if (!b->count)
    {
        fail(b, 0);
        return 0;
    }
    // The first program is chosen at once, so what the display shows is what plays.
    b->state = SMK37_CI_READY;
    b->position = 0;
    b->change_due = 1;
    b->change_ms = now_ms;
    return 0;
}

static size_t on_get_reply(smk37_ci_browser *b, const uint8_t *m, size_t length, uint32_t now_ms, uint32_t *out,
                           size_t capacity)
{
    if (b->state != SMK37_CI_LOADING || read28(m + 5) != b->device_muid || length < 16 ||
        (m[13] & 0x7Fu) != b->request_id)
    {
        return 0;
    }
    if (b->discarding)
    {
        b->deadline_ms = now_ms + CI_QUIET_MS;
        return 0;
    }

    const size_t header_bytes = read14(m + 14);
    if (16 + header_bytes + 6 > length)
    {
        return damaged(b, now_ms);
    }
    const uint8_t *tail = m + 16 + header_bytes;
    const unsigned chunks = read14(tail);
    const unsigned chunk = read14(tail + 2);
    const size_t data_bytes = read14(tail + 4);
    // Every length has to add up exactly: a SysEx7 packet lost from the middle of a chunk shows up here.
    if (16 + header_bytes + 6 + data_bytes != length || chunk == 0 || chunk > chunks || chunk != b->next_chunk)
    {
        return damaged(b, now_ms);
    }
    if (chunk == 1)
    {
        long status, total;
        if (!read_reply_header((const char *)(m + 16), header_bytes, &status, &total))
        {
            return damaged(b, now_ms);
        }
        if (status != 200)
        {
            fail(b, status > 0 && status < 1000 ? (unsigned)status : 0u);
            return 0;
        }
        if (total >= 0)
        {
            b->total_known = 1;
            b->total = (uint16_t)(total > 0xFFFF ? 0xFFFF : total);
        }
    }
    if (b->body_length + data_bytes > SMK37_CI_PAGE_BYTES)
    {
        fail(b, 0);
        return 0;
    }
    memcpy(b->body + b->body_length, tail + 6, data_bytes);
    b->body_length += data_bytes;
    b->deadline_ms = now_ms + SMK37_CI_REPLY_MS;
    if (chunk < chunks)
    {
        b->next_chunk = (uint16_t)(chunk + 1);
        return 0;
    }
    return page_done(b, now_ms, out, capacity);
}

static size_t on_invalidate(smk37_ci_browser *b, uint32_t target, uint32_t now_ms, uint32_t *out, size_t capacity)
{
    const int busy = b->state == SMK37_CI_DISCOVERING || b->state == SMK37_CI_LOADING;
    if (target == b->muid)
    {
        // Another device has this MUID. Take a new one, and start over if a conversation was under way.
        b->muid = new_muid(b);
        return busy ? start_discovery(b, now_ms, out, capacity) : 0;
    }
    if (b->state == SMK37_CI_LOADING && target == b->device_muid)
    {
        return start_discovery(b, now_ms, out, capacity);   // the synth went away mid-list
    }
    return 0;
}

static size_t on_message(smk37_ci_browser *b, const uint8_t *m, size_t length, uint32_t now_ms, uint32_t *out,
                         size_t capacity)
{
    if (length < CI_HEADER_BYTES || m[0] != CI_UNIVERSAL || m[2] != CI_SUB_ID_1)
    {
        return 0;
    }
    const unsigned sub_id = m[3] & 0x7Fu;
    const uint32_t source = read28(m + 5);
    const uint32_t destination = read28(m + 9);
    const int to_us = destination == b->muid;

    if (!to_us && destination != CI_BROADCAST)
    {
        return 0;
    }
    switch (sub_id)
    {
    case CI_DISCOVERY:
        // A Discovery from this MUID is our own, back through a loop in the routing, far more often than it is
        // another device that drew the same number.
        return source == b->muid ? 0 : write_discovery_reply(b, m, length, out, capacity);
    case CI_DISCOVERY_REPLY:
        return to_us ? on_discovery_reply(b, m, length, now_ms, out, capacity) : 0;
    case CI_PE_GET_REPLY:
        return to_us ? on_get_reply(b, m, length, now_ms, out, capacity) : 0;
    case CI_INVALIDATE_MUID:
        return length >= CI_HEADER_BYTES + 4 ? on_invalidate(b, read28(m + CI_HEADER_BYTES), now_ms, out, capacity) : 0;
    case CI_NAK:
        // The synth refused the request.
        if (to_us && b->state == SMK37_CI_LOADING && source == b->device_muid &&
            (length <= CI_HEADER_BYTES || (m[CI_HEADER_BYTES] & 0x7Fu) == CI_PE_GET))
        {
            fail(b, 0);
        }
        return 0;
    default:
        return to_us && is_inquiry(sub_id) ? write_nak(b, m, out, capacity) : 0;
    }
}

static void step(smk37_ci_browser *b, int direction, uint32_t now_ms)
{
    if (!b->count)
    {
        return;
    }
    if (direction > 0)
    {
        b->position = (uint16_t)(b->position + 1u >= b->count ? 0u : b->position + 1u);
    }
    else
    {
        b->position = (uint16_t)(b->position == 0 ? b->count - 1u : b->position - 1u);
    }
    b->change_due = 1;
    b->change_ms = now_ms + SMK37_CI_CHANGE_MS;
    b->revision++;
}

// ---- the API ------------------------------------------------------------------------------------------------------

void smk37_ci_init(smk37_ci_browser *b, uint8_t group, uint8_t channel, uint8_t protocol,
                   const smk37_ci_identity *identity, uint32_t seed)
{
    memset(b, 0, sizeof *b);
    b->group = (uint8_t)(group & 0xFu);
    b->channel = (uint8_t)(channel & 0xFu);
    b->protocol = protocol;
    b->identity = *identity;
    b->random = seed ^ 0x9E3779B9u;
    b->muid = new_muid(b);
    mu_sysex7_reader_init(&b->reader, b->message, sizeof b->message);
}

void smk37_ci_reset(smk37_ci_browser *b, uint8_t protocol)
{
    forget_list(b);
    b->protocol = protocol;
    b->state = SMK37_CI_IDLE;
    b->device_muid = 0;
    b->discarding = 0;
    mu_sysex7_reader_init(&b->reader, b->message, sizeof b->message);
    b->revision++;
}

size_t smk37_ci_receive(smk37_ci_browser *b, uint32_t word0, uint32_t word1, uint32_t now_ms, uint32_t *out,
                        size_t capacity)
{
    if (mu_ump_mt(word0) != MU_MT_DATA64 || mu_ump_group(word0) != b->group)
    {
        return 0;
    }
    if (!mu_sysex7_reader_add(&b->reader, word0, word1))
    {
        return 0;
    }
    return on_message(b, b->message, b->reader.length, now_ms, out, capacity);
}

size_t smk37_ci_button(smk37_ci_browser *b, int direction, int down, uint32_t now_ms, uint32_t *out, size_t capacity)
{
    const int8_t d = (int8_t)(direction < 0 ? -1 : 1);
    if (!down)
    {
        if (b->held == d)
        {
            b->held = 0;
        }
        return 0;
    }
    switch (b->state)
    {
    case SMK37_CI_READY:
        step(b, d, now_ms);
        b->held = d;
        b->repeat_ms = now_ms + SMK37_CI_REPEAT_MS;
        return 0;
    case SMK37_CI_DISCOVERING:
    case SMK37_CI_LOADING:
        return 0;
    default:
        return start_discovery(b, now_ms, out, capacity);
    }
}

size_t smk37_ci_tick(smk37_ci_browser *b, uint32_t now_ms, uint32_t *out, size_t capacity)
{
    switch (b->state)
    {
    case SMK37_CI_DISCOVERING:
        if (due(now_ms, b->deadline_ms))
        {
            b->state = SMK37_CI_NO_DEVICE;
            b->revision++;
        }
        return 0;
    case SMK37_CI_LOADING:
        if (!due(now_ms, b->deadline_ms))
        {
            return 0;
        }
        if (++b->attempts >= SMK37_CI_ATTEMPTS)
        {
            fail(b, 0);
            return 0;
        }
        b->retries++;
        return write_page_request(b, now_ms, out, capacity);
    case SMK37_CI_READY:
        if (b->held && due(now_ms, b->repeat_ms))
        {
            step(b, b->held, now_ms);
            b->repeat_ms = now_ms + SMK37_CI_REPEAT_EVERY_MS;
        }
        if (b->change_due && due(now_ms, b->change_ms))
        {
            b->change_due = 0;
            return write_program_change(b, out, capacity);
        }
        return 0;
    default:
        return 0;
    }
}

void smk37_ci_describe(const smk37_ci_browser *b, char status[SMK37_CI_STATUS_BYTES], char title[SMK37_CI_TITLE_BYTES])
{
    size_t n = 0;
    status[0] = 0;
    title[0] = 0;
    switch (b->state)
    {
    case SMK37_CI_DISCOVERING:
        put_text(status, SMK37_CI_STATUS_BYTES, 0, "Finding a synth");
        break;
    case SMK37_CI_LOADING:
        n = put_text(status, SMK37_CI_STATUS_BYTES, 0, "Loading");
        if (b->count)
        {
            n = put_text(status, SMK37_CI_STATUS_BYTES, n, " ");
            n = put_number(status, SMK37_CI_STATUS_BYTES, n, b->count);
            if (b->total_known)
            {
                n = put_text(status, SMK37_CI_STATUS_BYTES, n, " of ");
                put_number(status, SMK37_CI_STATUS_BYTES, n, b->total);
            }
        }
        break;
    case SMK37_CI_READY:
        n = put_number(status, SMK37_CI_STATUS_BYTES, 0, b->position + 1u);
        n = put_text(status, SMK37_CI_STATUS_BYTES, n, " of ");
        put_number(status, SMK37_CI_STATUS_BYTES, n, b->count);
        if (b->programs[b->position].title[0])
        {
            put_text(title, SMK37_CI_TITLE_BYTES, 0, b->programs[b->position].title);
        }
        else
        {
            n = put_text(title, SMK37_CI_TITLE_BYTES, 0, "Program ");
            put_number(title, SMK37_CI_TITLE_BYTES, n, b->programs[b->position].program + 1u);
        }
        break;
    case SMK37_CI_NO_DEVICE:
        put_text(status, SMK37_CI_STATUS_BYTES, 0, "No synth answered");
        put_text(title, SMK37_CI_TITLE_BYTES, 0, "Press < or > to try again");
        break;
    case SMK37_CI_FAILED:
        if (b->reply_status == 404)
        {
            put_text(status, SMK37_CI_STATUS_BYTES, 0, "No program list");
        }
        else if (b->reply_status)
        {
            n = put_text(status, SMK37_CI_STATUS_BYTES, 0, "Synth said ");
            put_number(status, SMK37_CI_STATUS_BYTES, n, b->reply_status);
        }
        else
        {
            put_text(status, SMK37_CI_STATUS_BYTES, 0, "Program list failed");
        }
        put_text(title, SMK37_CI_TITLE_BYTES, 0, "Press < or > to try again");
        break;
    default:
        break;
    }
}

void smk37_ci_wrap(const char *text, size_t width, char *line1, char *line2)
{
    size_t length, cut, n;

    line1[0] = 0;
    line2[0] = 0;
    while (*text == ' ')
    {
        text++;
    }
    length = strlen(text);
    if (length <= width)
    {
        memcpy(line1, text, length + 1);
        return;
    }
    // The last space that leaves the first line no wider than width. text[width] exists, as the text is longer.
    cut = width;
    while (cut > 0 && text[cut] != ' ')
    {
        cut--;
    }
    if (cut == 0)
    {
        cut = width;
    }
    n = cut;
    while (n > 0 && text[n - 1] == ' ')
    {
        n--;
    }
    memcpy(line1, text, n);
    line1[n] = 0;
    text += cut;
    while (*text == ' ')
    {
        text++;
    }
    n = strlen(text);
    if (n > width)
    {
        n = width;
    }
    memcpy(line2, text, n);
    line2[n] = 0;
}
