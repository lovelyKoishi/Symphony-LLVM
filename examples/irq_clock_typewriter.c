#include "symphony.h"

/* Symphony IRQ Demo:
 *   Row 0: Live wall-clock timer (driven by CAUSE=1 timer IRQ) + IRQ counters
 *   Row 1: Separator line
 *   Rows 2..39: Interactive typewriter (driven by CAUSE=2 keyboard/event IRQ)
 */

void symphony_write_status(uint32_t value);

enum {
    WIDTH = 96,
    HEIGHT = 40,
    CELLS = WIDTH * HEIGHT,
    BODY_TOP = 2,
    BODY_BOTTOM = HEIGHT - 1,
    TIMER_TENTH_TICKS = 95, /* 95 * (2^20 ns) ~= 99.6 ms ~= 0.1 s */
};

static volatile unsigned char fb[CELLS];

static volatile unsigned tenths = 0;
static volatile unsigned seconds = 0;
static volatile unsigned minutes = 0;
static volatile unsigned hours = 0;
static volatile unsigned timer_irqs = 0;
static volatile unsigned kbd_irqs = 0;

static unsigned cur_row = BODY_TOP;
static unsigned cur_col = 0;
static unsigned shift_down = 0;

static void put_str(unsigned row, unsigned col, const char *s) {
    unsigned pos = row * WIDTH + col;
    while (*s && col < WIDTH) {
        fb[pos++] = (unsigned char)*s++;
        col++;
    }
}

static void put_2d(unsigned row, unsigned col, unsigned v) {
    unsigned pos = row * WIDTH + col;
    fb[pos + 0] = (unsigned char)('0' + (v / 10) % 10);
    fb[pos + 1] = (unsigned char)('0' + v % 10);
}

static void put_5d(unsigned row, unsigned col, unsigned v) {
    unsigned pos = row * WIDTH + col;
    fb[pos + 0] = (unsigned char)('0' + (v / 10000) % 10);
    fb[pos + 1] = (unsigned char)('0' + (v / 1000) % 10);
    fb[pos + 2] = (unsigned char)('0' + (v / 100) % 10);
    fb[pos + 3] = (unsigned char)('0' + (v / 10) % 10);
    fb[pos + 4] = (unsigned char)('0' + v % 10);
}

static void draw_clock(void) {
    put_2d(0, 46, hours);
    fb[48] = ':';
    put_2d(0, 49, minutes);
    fb[51] = ':';
    put_2d(0, 52, seconds);
    fb[54] = '.';
    fb[55] = (unsigned char)('0' + tenths);
    put_5d(0, 64, timer_irqs);
    put_5d(0, 77, kbd_irqs);
}

static void clear_cursor(void) {
    fb[cur_row * WIDTH + cur_col] = ' ';
}

static void draw_cursor(void) {
    fb[cur_row * WIDTH + cur_col] = '_';
}

static void scroll_body_up(void) {
    for (unsigned r = BODY_TOP; r < BODY_BOTTOM; r++) {
        unsigned dst = r * WIDTH;
        unsigned src = (r + 1) * WIDTH;
        for (unsigned c = 0; c < WIDTH; c++)
            fb[dst + c] = fb[src + c];
    }
    unsigned last = BODY_BOTTOM * WIDTH;
    for (unsigned c = 0; c < WIDTH; c++)
        fb[last + c] = ' ';
}

static void newline(void) {
    cur_col = 0;
    if (cur_row < BODY_BOTTOM)
        cur_row++;
    else
        scroll_body_up();
}

static void put_char(unsigned char ch) {
    clear_cursor();
    if (ch == '\n') {
        newline();
    } else if (ch == '\t') {
        for (unsigned i = 0; i < 4; i++) {
            fb[cur_row * WIDTH + cur_col] = ' ';
            if (++cur_col >= WIDTH)
                newline();
        }
    } else if (ch == 127) {
        if (cur_col > 0) {
            cur_col--;
        } else if (cur_row > BODY_TOP) {
            cur_row--;
            cur_col = WIDTH - 1;
        }
        fb[cur_row * WIDTH + cur_col] = ' ';
    } else {
        fb[cur_row * WIDTH + cur_col] = ch;
        if (++cur_col >= WIDTH)
            newline();
    }
    draw_cursor();
}

static unsigned char translate_key(unsigned key) {
    static const char plain[] = "`1234567890-=[]\\;',./";
    static const char upper[] = "~!@#$%^&*()_+{}|:\"<>?";

    if (key == SYMPHONY_KEY_ENTER)
        return '\n';
    if (key == SYMPHONY_KEY_BACKSPACE || key == 8)
        return 127;
    if (key == '\t')
        return '\t';
    if (key < 32 || key > 126)
        return 0;
    if (!shift_down)
        return (unsigned char)key;
    if (key >= 'a' && key <= 'z')
        return (unsigned char)(key - 'a' + 'A');
    for (unsigned i = 0; plain[i]; i++) {
        if (key == (unsigned char)plain[i])
            return (unsigned char)upper[i];
    }
    return (unsigned char)key;
}

static void drain_keyboard(void) {
    for (;;) {
        uint32_t ev = symphony_read_event();
        unsigned type = SYMPHONY_EVENT_TYPE(ev);
        if (type == SYMPHONY_EVENT_NONE)
            break;
        unsigned key = ev & SYMPHONY_KEY_MASK;
        if (key == 16) {
            shift_down = (type == SYMPHONY_EVENT_KEY_DOWN) ? 1u : 0u;
            continue;
        }
        if (type != SYMPHONY_EVENT_KEY_DOWN)
            continue;
        unsigned char ch = translate_key(key);
        if (ch)
            put_char(ch);
    }
}

void irq_handler(void *frame, uint32_t cause) {
    (void)frame;
    if (cause == 1) {
        timer_irqs++;
        if (++tenths >= 10) {
            tenths = 0;
            if (++seconds >= 60) {
                seconds = 0;
                if (++minutes >= 60) {
                    minutes = 0;
                    if (++hours >= 24)
                        hours = 0;
                }
            }
        }
        drain_keyboard();
        draw_clock();
        symphony_out(TIMER_TENTH_TICKS);
    } else if (cause == 2) {
        kbd_irqs++;
        drain_keyboard();
        draw_clock();
    }
}

int main(void) {
    for (unsigned i = 0; i < CELLS; i++)
        fb[i] = ' ';

    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x0033ff66); /* crisp phosphor green */
    symphony_screen(3, 0x00000000);

    /* Listen to key_down (bit 0) and key_up (bit 1) for Shift tracking. */
    symphony_set_events(SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_KEY_DOWN) |
                        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_KEY_UP));

    put_str(0, 0, "SYMPHONY IRQ CLOCK & TYPEWRITER         TIME: 00:00:00.0  TIRQ: 00000  KIRQ: 00000");
    for (unsigned c = 0; c < WIDTH; c++)
        fb[WIDTH + c] = '-';

    draw_cursor();
    draw_clock();

    /* Arm 0.1s timer and enable IE (bit 0) | KSTACK (bit 1) = 3. */
    symphony_out(TIMER_TENTH_TICKS);
    symphony_write_status(3);

    /* Everything runs from interrupts! */
    for (;;) {
    }
}
