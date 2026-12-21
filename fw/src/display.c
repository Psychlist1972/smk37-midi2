/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
 *
 * Derived from app/board/lcd.inc, app/board/fm1_lcd_hw.h, app/board/panel.c and app/screen.c in M-VAVE's SMK-37 Open
 * (GPL-3.0-only with the GPL-3.0 linking exception). The pins, the SPI1 driving, the ST7789 set-up sequence, the
 * 5 x 7 font, and the way the pads' lights share SPI1 with the panel are theirs, ported to JieLi's AC79 SDK. Here the
 * text is drawn one character at a time, and the lights' SPI clock is measured.
 *
 * The panel is a 240 x 240 ST7789 on SPI1, with a data/command pin. Pixels are RGB565, high byte first. Nothing here
 * controls the backlight: M-VAVE's board code has no backlight pin, so it is taken to be always on.
 *
 * The pads' RGB LEDs (core/pad_lights.h) are a chain on one data pin, PC10. SPI1 drives it on its second pin route,
 * one byte for each of the chain's bits, by DMA, so a frame costs the processor only the time to fill the buffer.
 *
 * Only the display task draws, and only it sends the lights' frames. It runs under every other task but idle, so
 * neither ever holds up a MIDI message.
 */
#include "app_config.h"
#include "system/includes.h"
#include "os/os_api.h"
#include "asm/includes.h"
#include "gpio.h"

#include "display.h"
#include "perf.h"
#include "core/pad_lights.h"
#include "core/smk37_scan.h"

#define DISPLAY_PRIORITY  3     // Under everything but idle, including sys_timer (9) and the control task (20).
#define DISPLAY_STACK     384   // In 4-byte units.

#define LCD_SIZE          240u
#define LCD_ENABLE        BIT(0)
#define LCD_MASTER        BIT(5)
#define LCD_ACK           BIT(14)   // write 1 to clear LCD_DONE
#define LCD_DONE          BIT(15)
#define LCD_SELECT        BIT(8)    // PC8: low while the panel is addressed
#define LCD_DATA          BIT(5)    // PB5: low for a command byte, high for its data
#define LCD_WAIT_LIMIT    4000000u
#define LCD_BAUD          4u

#define LIGHT_ROUTE       BIT(4)    // JL_IOMAP->CON1: SPI1 on the lights' pin rather than the panel's
#define LIGHT_PROBE_BAUD  8u        // M-VAVE's divider for the lights. The port's clock is measured at it.
#define LIGHT_PROBE_RUNS  4u
#define LIGHT_BIT_NS      175u      // the SPI bit the frame's bytes are made for (core/pad_lights.h)
// The bits that still make pulses every WS2812-style part reads: a 0 high for 300 to 380 ns, a 1 for 600 to 760 ns.
#define LIGHT_BIT_MIN_NS  150u
#define LIGHT_BIT_MAX_NS  190u
#define LIGHT_MAX_DIVIDER 256u

#define MAX_SCALE         4u
#define CELL_W(scale)     (6u * (scale))   // 5 columns and a blank one
#define CELL_H(scale)     (7u * (scale))

#define COLOR_BACK        0x0000u
#define COLOR_TEXT        0xFFFFu
#define COLOR_ACCENT      0x07FFu

#define TITLE_TEXT        "MIDI 2.0"
#define TITLE_SCALE       4u
#define TITLE_Y           92u
#define OCTAVE_SCALE      2u
#define OCTAVE_Y          156u

// How the keyboard is connected, above the title. The font has capitals only.
#define LINK_SCALE        3u
#define LINK_Y            60u
#define LINK_USB_TEXT     "USB"
#define LINK_BLE_TEXT     "BLUETOOTH"
#define COLOR_USB         0xAB1Fu   // purple, #B060FF
#define COLOR_BLUETOOTH   0x659Fu   // light blue, #64B4FF

// The program browser's lines: a status line, then a title over two lines.
#define PROGRAM_LINES     3u
#define PROGRAM_SCALE     2u
#define COLOR_STATUS      0xAD55u   // light gray
static const u16 k_program_y[PROGRAM_LINES] = {182u, 200u, 218u};

// M-VAVE's ST7789 set-up: command, byte count, bytes. SETUP_DELAY in the command place is a pause, in milliseconds.
#define SETUP_DELAY       0x45
static const u8 k_setup[] = {
    0x11, 0, SETUP_DELAY, 120, 0x36, 1, 0, 0x3a, 1, 0x05,
    0xb2, 5, 0x0c, 0x0c, 0, 0x33, 0x33, 0xb7, 1, 0x35, 0xbb, 1, 0x32,
    0xc2, 1, 1, 0xc3, 1, 0x15, 0xc4, 1, 0x20, 0xc6, 1, 0x0f, 0xd0, 2, 0xa4, 0xa1,
    0xe0, 14, 0xd0, 8, 0x0e, 9, 9, 5, 0x31, 0x33, 0x48, 0x17, 0x14, 0x15, 0x31, 0x34,
    0xe1, 14, 0xd0, 8, 0x0e, 9, 9, 5, 0x31, 0x33, 0x48, 0x17, 0x14, 0x15, 0x31, 0x34,
    0x21, 0, 0x28, 0, SETUP_DELAY, 50
};

// Five columns per glyph, bit 0 at the top. Digits, then A to Z.
static const u8 k_font[36][5] = {
    {0x3e, 0x51, 0x49, 0x45, 0x3e}, {0, 0x42, 0x7f, 0x40, 0},       {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4b, 0x31}, {0x18, 0x14, 0x12, 0x7f, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3c, 0x4a, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1e}, {0x7e, 0x11, 0x11, 0x11, 0x7e}, {0x7f, 0x49, 0x49, 0x49, 0x36},
    {0x3e, 0x41, 0x41, 0x41, 0x22}, {0x7f, 0x41, 0x41, 0x22, 0x1c}, {0x7f, 0x49, 0x49, 0x49, 0x41},
    {0x7f, 0x09, 0x09, 0x09, 0x01}, {0x3e, 0x41, 0x49, 0x49, 0x7a}, {0x7f, 0x08, 0x08, 0x08, 0x7f},
    {0, 0x41, 0x7f, 0x41, 0},       {0x20, 0x40, 0x41, 0x3f, 0x01}, {0x7f, 0x08, 0x14, 0x22, 0x41},
    {0x7f, 0x40, 0x40, 0x40, 0x40}, {0x7f, 0x02, 0x0c, 0x02, 0x7f}, {0x7f, 0x04, 0x08, 0x10, 0x7f},
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, {0x7f, 0x09, 0x09, 0x09, 0x06}, {0x3e, 0x41, 0x51, 0x21, 0x5e},
    {0x7f, 0x09, 0x19, 0x29, 0x46}, {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7f, 0x01, 0x01},
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, {0x1f, 0x20, 0x40, 0x20, 0x1f}, {0x3f, 0x40, 0x38, 0x40, 0x3f},
    {0x63, 0x14, 0x08, 0x14, 0x63}, {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}};

// ASCII punctuation, '!' to '~' less the digits and letters, in its four runs.
static const u8 k_punctuation[32][5] = {
    {0, 0, 0x5f, 0, 0}, {0, 7, 0, 7, 0}, {0x14, 0x7f, 0x14, 0x7f, 0x14},
    {0x24, 0x2a, 0x7f, 0x2a, 0x12}, {0x63, 0x13, 8, 0x64, 0x63},
    {0x36, 0x49, 0x55, 0x22, 0x50}, {0, 5, 3, 0, 0}, {0, 0x1c, 0x22, 0x41, 0},
    {0, 0x41, 0x22, 0x1c, 0}, {0x14, 8, 0x3e, 8, 0x14}, {8, 8, 0x3e, 8, 8},
    {0, 0x50, 0x30, 0, 0}, {8, 8, 8, 8, 8}, {0, 0x60, 0x60, 0, 0}, {0x60, 0x18, 6, 1, 0},
    {0, 0x36, 0x36, 0, 0}, {0, 0x56, 0x36, 0, 0}, {8, 0x14, 0x22, 0x41, 0},
    {0x14, 0x14, 0x14, 0x14, 0x14}, {0x41, 0x22, 0x14, 8, 0}, {2, 1, 0x51, 9, 6},
    {0x32, 0x49, 0x79, 0x41, 0x3e}, {0, 0x7f, 0x41, 0x41, 0},
    {1, 6, 0x18, 0x60, 0}, {0, 0x41, 0x41, 0x7f, 0}, {4, 2, 1, 2, 4},
    {0x40, 0x40, 0x40, 0x40, 0x40}, {0, 1, 2, 4, 0}, {0, 8, 0x36, 0x41, 0},
    {0, 0, 0x7f, 0, 0}, {0, 0x41, 0x36, 8, 0}, {8, 4, 8, 0x10, 8}
};

static OS_SEM g_wake;
static volatile int g_octave;
static volatile int g_link;   // DISPLAY_LINK_*
static u32 g_timeouts;   // SPI transfers that never finished. Kept for a debugger.

// The browser's text, from display_set_program. Guarded by g_program_lock.
static OS_MUTEX g_program_lock;
static char g_program[PROGRAM_LINES][DISPLAY_LINE_CHARS + 1];
static u32 g_program_revision;

// The SPI port reads what it sends by DMA, so everything it sends is in these, never on a task stack or in flash.
// g_pixels holds one character cell at the largest scale, or one screen row.
static u8 g_bytes[16] __attribute__((aligned(4)));
static u16 g_pixels[CELL_W(MAX_SCALE) * CELL_H(MAX_SCALE)] __attribute__((aligned(4)));
static u8 g_light_frame[SMK37_LIGHT_FRAME_BYTES] __attribute__((aligned(4)));

// The pads' lights. The control task writes each pad's input word (core/pad_lights.h), and the display task reads
// them. g_lights_on is set once, before either task starts.
static volatile u32 g_light_input[SMK37_LIGHT_PADS];
static u8 g_lights_on;
static u32 g_light_baud;
static u8 g_light_sending;   // display task: a frame is going out, so the port is on the lights' pin
static smk37_lights g_lights;   // display task

static u16 swap_bytes(u16 color)
{
    return (u16)((color >> 8) | (color << 8));
}

// ---- SPI1 ---------------------------------------------------------------------------------------------------------

static void lcd_deselect(void)
{
    JL_PORTC->OUT |= LCD_SELECT;
}

// A transfer that never finished: stop the port, release the panel, and start the port again.
static void lcd_recover(void)
{
    JL_SPI1->CON = 0;
    __asm__ volatile("csync" ::: "memory");
    JL_SPI1->CNT = 0;
    lcd_deselect();
    JL_SPI1->CON = LCD_ENABLE | LCD_MASTER | LCD_ACK;
    g_timeouts++;
}

static void lcd_wait(void)
{
    for (u32 limit = LCD_WAIT_LIMIT; limit; --limit) {
        if (JL_SPI1->CON & LCD_DONE) {
            JL_SPI1->CON |= LCD_ACK;
            return;
        }
    }
    lcd_recover();
}

static void lcd_command(u8 command)
{
    JL_PORTB->OUT &= ~LCD_DATA;
    JL_PORTC->OUT &= ~LCD_SELECT;
    JL_SPI1->CON |= LCD_ACK;
    JL_SPI1->BUF = command;
    lcd_wait();
    lcd_deselect();
}

static void lcd_data(const void *bytes, u32 length)
{
    if (!length) {
        return;
    }
    JL_PORTB->OUT |= LCD_DATA;
    JL_PORTC->OUT &= ~LCD_SELECT;
    JL_SPI1->CON |= LCD_ACK;
    __asm__ volatile("csync" ::: "memory");
    JL_SPI1->ADR = (u32)bytes;
    JL_SPI1->CNT = length;
    lcd_wait();
    lcd_deselect();
}

// Pins and port, as M-VAVE's board code sets them up.
static void lcd_hw_init(void)
{
    gpio_direction_output(IO_PORTC_08, 1);   // chip select, idle high
    gpio_set_direction(IO_PORTB_05, 0);      // data/command
    gpio_set_direction(IO_PORTB_06, 0);      // SPI clock
    gpio_set_direction(IO_PORTB_07, 1);      // M-VAVE: "shared SPI data route"
    gpio_direction_output(IO_PORTC_10, 0);   // the lights' data, held low between frames
    JL_IOMAP->CON1 &= ~LIGHT_ROUTE;          // the panel's route for SPI1
    JL_SPI1->BAUD = LCD_BAUD;
    JL_SPI1->CON = LCD_ENABLE | LCD_MASTER | LCD_ACK;
}

// ---- the pads' lights --------------------------------------------------------------------------------------------

// The routing register also holds other pins' routes, so it's changed with interrupts off.
static void route_lights(void)
{
    unsigned flags;
    local_irq_save(flags);
    JL_IOMAP->CON1 |= LIGHT_ROUTE;
    local_irq_restore(flags);
    JL_SPI1->BAUD = g_light_baud;
}

static void route_panel(void)
{
    unsigned flags;
    local_irq_save(flags);
    JL_IOMAP->CON1 &= ~LIGHT_ROUTE;
    local_irq_restore(flags);
    JL_SPI1->BAUD = LCD_BAUD;
}

// Starts g_light_frame going out. The port is the lights' until light_finish.
static void light_start(void)
{
    lcd_deselect();
    route_lights();
    JL_SPI1->CON |= LCD_ACK;
    __asm__ volatile("csync" ::: "memory");
    JL_SPI1->ADR = (u32)g_light_frame;
    JL_SPI1->CNT = SMK37_LIGHT_FRAME_BYTES;
    g_light_sending = 1;
}

// Waits for the frame going out, if there is one, and gives the port back to the panel. Call before drawing, and
// before writing g_light_frame, which the port reads as it sends. A frame takes under a millisecond, and the next
// look is usually a tick later, so this rarely waits.
static void light_finish(void)
{
    if (g_light_sending) {
        lcd_wait();
        route_panel();
        g_light_sending = 0;
    }
}

// Sends g_light_frame, all zero bytes, which keep the lights' line low, and returns how long it took in timer ticks,
// or 0 if it didn't finish.
static u32 light_probe(void)
{
    JL_SPI1->CON |= LCD_ACK;
    __asm__ volatile("csync" ::: "memory");
    const u32 start = perf_now();
    JL_SPI1->ADR = (u32)g_light_frame;
    JL_SPI1->CNT = SMK37_LIGHT_FRAME_BYTES;
    for (u32 limit = LCD_WAIT_LIMIT; limit; --limit) {
        if (JL_SPI1->CON & LCD_DONE) {
            const u32 ticks = perf_now() - start;
            JL_SPI1->CON |= LCD_ACK;
            return ticks;
        }
    }
    lcd_recover();
    return 0;
}

// The SDK clock the measured one is, if it's close. Gaps between bytes can only make the port look slower than its
// clock, so the measurement may be up to 15% slow (a gap of one bit in every byte is 11%), but not more than 2% fast.
static u32 light_snap(u32 measured_hz)
{
    static const char *const k_clocks[] = {"lsb", "hsb", "sys"};

    for (u32 i = 0; i < sizeof k_clocks / sizeof k_clocks[0]; i++) {
        const int hz = clk_get(k_clocks[i]);
        if (hz > 0 && (u64)measured_hz * 100u >= (u64)hz * 85u && (u64)measured_hz * 100u <= (u64)hz * 102u) {
            return (u32)hz;
        }
    }
    return measured_hz;
}

// Our clocks may not be M-VAVE's, so their divider for the lights can't be trusted. This times a frame at their
// divider against the crystal, works out the port's clock, and picks the divider that comes closest to the bit the
// frame is made for. The lights stay off when no divider is close enough. Then every light is turned off, as they
// may still be lit from before a reset.
static void lights_setup(void)
{
    const u32 timer_hz = perf_hz();
    u32 best = 0;

    if (timer_hz) {
        g_light_baud = LIGHT_PROBE_BAUD;
        route_lights();
        for (u32 run = 0; run < LIGHT_PROBE_RUNS; run++) {
            const u32 ticks = light_probe();
            if (ticks && (!best || ticks < best)) {
                best = ticks;
            }
        }
        route_panel();
    }
    if (!best) {
        perf_set_light_clock(0, 0, 0, 0);
        return;
    }

    const u32 measured_hz = (u32)((u64)SMK37_LIGHT_FRAME_BYTES * 8u * (LIGHT_PROBE_BAUD + 1u) * timer_hz / best);
    const u32 spi_hz = light_snap(measured_hz);
    u32 divider = (u32)(((u64)spi_hz * LIGHT_BIT_NS + 500000000u) / 1000000000u);
    if (divider < 1) {
        divider = 1;
    } else if (divider > LIGHT_MAX_DIVIDER) {
        divider = LIGHT_MAX_DIVIDER;
    }
    const u32 bit_ns = (u32)((u64)divider * 1000000000u / spi_hz);
    g_light_baud = divider - 1;
    g_lights_on = bit_ns >= LIGHT_BIT_MIN_NS && bit_ns <= LIGHT_BIT_MAX_NS;
    perf_set_light_clock(measured_hz, spi_hz, g_light_baud, g_lights_on ? bit_ns : 0);
    if (g_lights_on) {
        smk37_lights_init(&g_lights);
        smk37_lights_frame(g_lights.rgb, g_light_frame);
        light_start();
        light_finish();
    }
}

// Brings the lights up to date, and sends a frame when a color changed. Returns 1 while they need another look
// within a tick: a light is fading, or a pad is held and its pressure may change.
static int lights_update(u32 *last)
{
    u32 input[SMK37_LIGHT_PADS];
    int busy = 0;

    for (u32 i = 0; i < SMK37_LIGHT_PADS; i++) {
        input[i] = g_light_input[i];
    }
    const u32 now = perf_now();
    const u32 elapsed_us = (u32)((u64)(u32)(now - *last) * 1000000u / perf_hz());
    *last = now;
    if (smk37_lights_step(&g_lights, input, elapsed_us, &busy)) {
        smk37_lights_frame(g_lights.rgb, g_light_frame);
        light_start();
        g_perf_light_frames++;
    }
    return busy;
}

// ---- drawing ------------------------------------------------------------------------------------------------------

// The pauses are long, and only need to be at least this long. A tick is 10 ms.
static void delay_ms(u32 ms)
{
    os_time_dly((int)((ms + 9) / 10 + 1));
}

// Pixels sent after this go into the rectangle, left to right, top to bottom.
static void lcd_window(u32 x, u32 y, u32 w, u32 h)
{
    const u32 right = x + w - 1, bottom = y + h - 1;
    g_bytes[0] = (u8)(x >> 8);
    g_bytes[1] = (u8)x;
    g_bytes[2] = (u8)(right >> 8);
    g_bytes[3] = (u8)right;
    g_bytes[4] = (u8)(y >> 8);
    g_bytes[5] = (u8)y;
    g_bytes[6] = (u8)(bottom >> 8);
    g_bytes[7] = (u8)bottom;
    lcd_command(0x2a);
    lcd_data(g_bytes, 4);
    lcd_command(0x2b);
    lcd_data(g_bytes + 4, 4);
    lcd_command(0x2c);
}

static void lcd_fill(u32 x, u32 y, u32 w, u32 h, u16 color)
{
    if (!w || !h || x >= LCD_SIZE || y >= LCD_SIZE || w > LCD_SIZE - x || h > LCD_SIZE - y) {
        return;
    }
    for (u32 i = 0; i < w; i++) {
        g_pixels[i] = swap_bytes(color);
    }
    lcd_window(x, y, w, h);
    for (u32 row = 0; row < h; row++) {
        lcd_data(g_pixels, 2 * w);
    }
}

static const u8 *glyph(char c)
{
    static const u8 blank[5] = {0};
    const unsigned code = (unsigned char)c;

    if (code >= '0' && code <= '9') {
        return k_font[code - '0'];
    }
    if (code >= 'A' && code <= 'Z') {
        return k_font[10 + code - 'A'];
    }
    if (code >= 'a' && code <= 'z') {
        return k_font[10 + code - 'a'];
    }
    if (code >= '!' && code <= '~') {
        return k_punctuation[code - (code < ':' ? 33u : code < '[' ? 43u : code < '{' ? 69u : 95u)];
    }
    return blank;
}

static void draw_char(u32 x, u32 y, char c, u32 scale, u16 color, u16 background)
{
    const u8 *shape = glyph(c);
    const u32 w = CELL_W(scale), h = CELL_H(scale);
    const u16 on = swap_bytes(color), off = swap_bytes(background);
    u16 *pixel = g_pixels;

    for (u32 row = 0; row < h; row++) {
        const u32 mask = 1u << (row / scale);
        for (u32 col = 0; col < w; col++) {
            const u32 column = col / scale;
            *pixel++ = column < 5 && (shape[column] & mask) ? on : off;
        }
    }
    lcd_window(x, y, w, h);
    lcd_data(g_pixels, 2 * w * h);
}

// Characters that would run off the right edge are not drawn.
static void draw_text(u32 x, u32 y, const char *text, u32 scale, u16 color, u16 background)
{
    if (!scale || scale > MAX_SCALE || y >= LCD_SIZE || CELL_H(scale) > LCD_SIZE - y) {
        return;
    }
    for (; *text && x < LCD_SIZE && CELL_W(scale) <= LCD_SIZE - x; text++, x += CELL_W(scale)) {
        draw_char(x, y, *text, scale, color, background);
    }
}

// Where text starts so that its ink is centered. The last cell's blank column is not part of the text.
static u32 centered_x(const char *text, u32 scale)
{
    const u32 width = (u32)strlen(text) * CELL_W(scale) - scale;
    return width < LCD_SIZE ? (LCD_SIZE - width) / 2 : 0;
}

static void draw_octave(int octave)
{
    char text[12] = "OCTAVE ";
    u32 n = 7;

    if (octave > 0) {
        text[n++] = '+';
    } else if (octave < 0) {
        text[n++] = '-';
        octave = -octave;
    }
    text[n++] = (char)('0' + (octave > 9 ? 9 : octave));
    text[n] = 0;
    lcd_fill(0, OCTAVE_Y, LCD_SIZE, CELL_H(OCTAVE_SCALE), COLOR_BACK);
    draw_text(centered_x(text, OCTAVE_SCALE), OCTAVE_Y, text, OCTAVE_SCALE, COLOR_ACCENT, COLOR_BACK);
}

static void draw_link(int link)
{
    lcd_fill(0, LINK_Y, LCD_SIZE, CELL_H(LINK_SCALE), COLOR_BACK);
    if (link == DISPLAY_LINK_USB) {
        draw_text(centered_x(LINK_USB_TEXT, LINK_SCALE), LINK_Y, LINK_USB_TEXT, LINK_SCALE, COLOR_USB, COLOR_BACK);
    } else if (link == DISPLAY_LINK_BLUETOOTH) {
        draw_text(centered_x(LINK_BLE_TEXT, LINK_SCALE), LINK_Y, LINK_BLE_TEXT, LINK_SCALE, COLOR_BLUETOOTH,
                  COLOR_BACK);
    }
}

// One of the browser's lines, centered. The space either side is cleared rather than the whole line first, so the
// text doesn't flicker as it changes.
static void draw_program_line(u32 line, const char *text)
{
    const u32 y = k_program_y[line];
    const u32 h = CELL_H(PROGRAM_SCALE);
    const u32 length = (u32)strlen(text);

    if (!length) {
        lcd_fill(0, y, LCD_SIZE, h, COLOR_BACK);
        return;
    }
    const u32 width = length * CELL_W(PROGRAM_SCALE);
    u32 x = centered_x(text, PROGRAM_SCALE);
    if (width <= LCD_SIZE && x > LCD_SIZE - width) {
        x = LCD_SIZE - width;   // A full line: the last cell's blank column would push it off the right edge.
    }
    const u32 end = x + width;
    lcd_fill(0, y, x, h, COLOR_BACK);
    draw_text(x, y, text, PROGRAM_SCALE, line ? COLOR_TEXT : COLOR_STATUS, COLOR_BACK);
    if (end < LCD_SIZE) {
        lcd_fill(end, y, LCD_SIZE - end, h, COLOR_BACK);
    }
}

static void panel_init(void)
{
    lcd_command(0x28);   // display off
    delay_ms(100);
    for (u32 i = 0; i + 1 < sizeof k_setup;) {
        const u8 command = k_setup[i++];
        const u8 length = k_setup[i++];
        if (command == SETUP_DELAY) {
            delay_ms(length);
            continue;
        }
        if (length > sizeof g_bytes || i + length > sizeof k_setup) {
            break;
        }
        memcpy(g_bytes, &k_setup[i], length);
        lcd_command(command);
        lcd_data(g_bytes, length);
        i += length;
    }
    lcd_fill(0, 0, LCD_SIZE, LCD_SIZE, COLOR_BACK);
    lcd_command(0x29);   // display on
}

static void display_task(void *p)
{
    int shown = 0x7FFF;   // no octave: the first pass draws it
    int shown_link = DISPLAY_LINK_NONE;   // nothing, like the cleared panel
    static char shown_program[PROGRAM_LINES][DISPLAY_LINE_CHARS + 1];   // all empty, like the cleared panel
    char program[PROGRAM_LINES][DISPLAY_LINE_CHARS + 1];
    u32 program_revision = 0;
    u32 light_time = perf_now();
    int lights_busy = 0;

    panel_init();
    draw_text(centered_x(TITLE_TEXT, TITLE_SCALE), TITLE_Y, TITLE_TEXT, TITLE_SCALE, COLOR_TEXT, COLOR_BACK);
    for (;;) {
        const u32 woke = perf_now();
        light_finish();

        const int link = g_link;
        if (link != shown_link) {
            shown_link = link;
            draw_link(link);
        }

        const int octave = g_octave;
        if (octave != shown) {
            shown = octave;
            draw_octave(octave);
        }

        u32 changed = 0;
        os_mutex_pend(&g_program_lock, 0);
        if (g_program_revision != program_revision) {
            program_revision = g_program_revision;
            memcpy(program, g_program, sizeof program);
            changed = 1;
        }
        os_mutex_post(&g_program_lock);
        for (u32 line = 0; changed && line < PROGRAM_LINES; line++) {
            if (strcmp(program[line], shown_program[line])) {
                memcpy(shown_program[line], program[line], sizeof program[line]);
                draw_program_line(line, shown_program[line]);
            }
        }

        if (g_lights_on) {
            lights_busy = lights_update(&light_time);
        }
        perf_count(&g_perf_display, woke);
        os_sem_pend(&g_wake, lights_busy ? 1 : 0);
    }
}

void display_start(void)
{
    os_sem_create(&g_wake, 0);
    os_mutex_create(&g_program_lock);
    lcd_hw_init();
    lights_setup();
    os_task_create(display_task, NULL, DISPLAY_PRIORITY, DISPLAY_STACK, 0, "display");
}

void display_light_event(u32 event)
{
    const u32 kind = SMK37_EVENT_KIND(event);
    const u32 pad = SMK37_EVENT_ID(event);

    if (!g_lights_on || (kind != SMK37_EV_PAD && kind != SMK37_EV_PRESSURE) || pad >= SMK37_LIGHT_PADS) {
        return;
    }
    const u32 before = g_light_input[pad];
    const u32 after = smk37_light_input(before, event);
    if (after != before) {
        g_light_input[pad] = after;
        if (kind == SMK37_EV_PAD) {
            os_sem_post(&g_wake);   // Pressure needs no wake: the lights look every tick while a pad is held.
        }
    }
}

void display_lights_release_all(void)
{
    if (!g_lights_on) {
        return;
    }
    for (u32 pad = 0; pad < SMK37_LIGHT_PADS; pad++) {
        g_light_input[pad] = smk37_light_input_release(g_light_input[pad]);
    }
    os_sem_post(&g_wake);
}

void display_set_octave(int octave)
{
    if (octave != g_octave) {
        g_octave = octave;
        os_sem_post(&g_wake);
    }
}

void display_set_link(int link)
{
    if (link != g_link) {
        g_link = link;
        os_sem_post(&g_wake);
    }
}

// Copies text into line, cut to fit. Returns 1 if that changed it.
static u32 set_line(char *line, const char *text)
{
    char next[DISPLAY_LINE_CHARS + 1];
    u32 n = 0;

    while (text && n < DISPLAY_LINE_CHARS && text[n]) {
        next[n] = text[n];
        n++;
    }
    next[n] = 0;
    if (!strcmp(next, line)) {
        return 0;
    }
    memcpy(line, next, n + 1);
    return 1;
}

void display_set_program(const char *status, const char *line1, const char *line2)
{
    os_mutex_pend(&g_program_lock, 0);
    u32 changed = set_line(g_program[0], status);
    changed |= set_line(g_program[1], line1);
    changed |= set_line(g_program[2], line2);
    if (changed) {
        g_program_revision++;
    }
    os_mutex_post(&g_program_lock);
    if (changed) {
        os_sem_post(&g_wake);
    }
}
