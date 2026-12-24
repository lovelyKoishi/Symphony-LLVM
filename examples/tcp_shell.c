#include <stdint.h>
#include "symphony.h"

/* ============================================================================
 * Symphony Local TCP Interactive Shell (listens on 127.0.0.1:2323)
 * Connect from Linux terminal:  nc 127.0.0.1 2323
 *
 * Commands:
 *   help                 - show commands
 *   info                 - show CPU & MMIO status
 *   time                 - show UTC+8 time from hardware time_0/time_1
 *   beep [note]          - play note 0..111 via semihost OP=5 (default 60)
 *   sqrt <int>           - compute sqrt(n) via mmiort hardware FPU
 *   peek <hex>           - read 32-bit word from Main Memory
 *   poke <hex> <hex>     - write 32-bit word to Main Memory
 *   say <text>           - print text onto Symphony's in-game screen
 *   clear                - clear Symphony's in-game screen
 *   quit                 - disconnect client (server keeps listening)
 * ============================================================================ */

#define SEMI_MAGIC  (*(volatile uint32_t *)0xFFFF0000u)
#define SEMI_RESULT (*(volatile uint32_t *)0xFFFF0004u)
#define SEMI_CMD    (*(volatile uint32_t *)0xFFFF0008u)
#define SEMI_ARG0   (*(volatile uint32_t *)0xFFFF000Cu)
#define SEMI_ARG1   (*(volatile uint32_t *)0xFFFF0010u)
#define SEMI_ARG2   (*(volatile uint32_t *)0xFFFF0014u)
#define SEMI_ARG3   (*(volatile uint32_t *)0xFFFF0018u)

#define RT_MAGIC    (*(volatile uint32_t *)0xFFFF0020u)
#define RT_CMD      (*(volatile uint32_t *)0xFFFF0024u)
#define RT_ARG0     (*(volatile uint32_t *)0xFFFF0030u)
#define RT_ARG1     (*(volatile uint32_t *)0xFFFF0034u)
#define RT_RES0     (*(volatile uint32_t *)0xFFFF0050u)

#define MAGIC_MODS  0x4D4F4453u
#define MAGIC_TCRT  0x54524354u
#define PORT        2323u

enum { WIDTH = 96, HEIGHT = 40, CELLS = WIDTH * HEIGHT };
static volatile unsigned char fb[CELLS];
static unsigned scr_row = 4;

static void scr_clear_all(void) {
    for (unsigned i = 0; i < CELLS; ++i) fb[i] = ' ';
}

static void scr_put(unsigned row, unsigned col, const char *s) {
    unsigned pos = row * WIDTH + col;
    while (*s && pos < CELLS) fb[pos++] = (unsigned char)*s++;
}

static void scr_log(const char *s) {
    if (scr_row >= HEIGHT - 1) {
        /* Clear log area rows 4..39 */
        for (unsigned i = 4 * WIDTH; i < CELLS; ++i) fb[i] = ' ';
        scr_row = 4;
    }
    scr_put(scr_row++, 2, s);
}

/* ---- semihost TCP helpers ---- */
static uint32_t net_call(uint32_t sub, uint32_t a1, uint32_t a2) {
    SEMI_ARG0 = sub;
    SEMI_ARG1 = a1;
    SEMI_ARG2 = a2;
    SEMI_CMD  = 6u;
    return SEMI_RESULT;
}

static void tcp_putc(uint32_t h, char c) {
    while (net_call(4u, h, (uint32_t)(uint8_t)c) == 0u) {
    }
}

static void tcp_puts(uint32_t h, const char *s) {
    while (*s) tcp_putc(h, *s++);
}

static void tcp_put_hex32(uint32_t h, uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    tcp_puts(h, "0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        tcp_putc(h, hex[(v >> shift) & 0xFu]);
    }
}

static void tcp_put_u32(uint32_t h, uint32_t v) {
    char buf[12];
    int n = 0;
    if (v == 0) { tcp_putc(h, '0'); return; }
    while (v > 0) { buf[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0) tcp_putc(h, buf[--n]);
}

static void tcp_put_u2(uint32_t h, uint32_t v) {
    tcp_putc(h, (char)('0' + (v / 10u) % 10u));
    tcp_putc(h, (char)('0' + v % 10u));
}

/* ---- mmiort f32 helpers ---- */
static uint32_t u32_to_f32(uint32_t u) {
    if (u == 0) return 0u;
    int32_t exp = 127 + 23;
    while (u >= (1u << 24)) { u >>= 1; exp++; }
    while (u <  (1u << 23)) { u <<= 1; exp--; }
    return ((uint32_t)exp << 23) | (u & 0x7FFFFFu);
}

static uint32_t f32_to_u32(uint32_t bits) {
    if (bits & 0x80000000u) return 0u;
    int32_t exp = (int32_t)((bits >> 23) & 0xFFu) - 127;
    if (exp < 0) return 0u;
    uint32_t mant = (bits & 0x7FFFFFu) | (1u << 23);
    return (exp >= 23) ? (mant << (uint32_t)(exp - 23))
                       : (mant >> (uint32_t)(23 - exp));
}

static uint32_t div64_by_32(uint32_t hi, uint32_t lo, uint32_t d, uint32_t *rem_out) {
    uint32_t rem = hi % d;
    uint32_t q = 0;
    for (int i = 31; i >= 0; --i) {
        uint32_t bit = (lo >> (unsigned)i) & 1u;
        uint32_t carry = rem >> 31;
        rem = (rem << 1) | bit;
        q <<= 1;
        if (carry || rem >= d) { rem -= d; q |= 1u; }
    }
    if (rem_out) *rem_out = rem;
    return q;
}

/* ---- string parsing helpers ---- */
static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}

static int str_prefix(const char *s, const char *pre) {
    while (*pre) { if (*s != *pre) return 0; s++; pre++; }
    return 1;
}

static const char *skip_ws(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static uint32_t parse_u32(const char *s, const char **end_out) {
    s = skip_ws(s);
    uint32_t base = 10u;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16u; s += 2; }
    uint32_t v = 0;
    for (;;) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (base == 16u && *s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (base == 16u && *s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else break;
        v = v * base + d;
        s++;
    }
    if (end_out) *end_out = s;
    return v;
}

static uint32_t parse_hex(const char *s, const char **end_out) {
    s = skip_ws(s);
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint32_t v = 0;
    for (;;) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else break;
        v = (v << 4) | d;
        s++;
    }
    if (end_out) *end_out = s;
    return v;
}

static int handle_cmd(uint32_t ch, const char *line) {
    line = skip_ws(line);
    if (*line == '\0') return 0;

    if (str_eq(line, "help")) {
        tcp_puts(ch,
            "Symphony TCP Shell commands:\n"
            "  help                 - this help\n"
            "  info                 - CPU & MMIO status\n"
            "  time                 - UTC+8 clock\n"
            "  beep [0..111]        - play note (default 60)\n"
            "  sqrt <n>             - hardware FPU sqrt(n)\n"
            "  peek <hex_addr>      - read u32 from RAM\n"
            "  poke <hex_addr> <v>  - write u32 to RAM\n"
            "  say <text>           - print to in-game screen\n"
            "  clear                - clear in-game screen\n"
            "  quit                 - disconnect\n");
    } else if (str_eq(line, "info")) {
        tcp_puts(ch, "CPU   : Symphony 32-bit Big-Endian\n");
        tcp_puts(ch, "MODS  : "); tcp_put_hex32(ch, SEMI_MAGIC); tcp_putc(ch, '\n');
        tcp_puts(ch, "MMIORT: "); tcp_put_hex32(ch, RT_MAGIC); tcp_putc(ch, '\n');
    } else if (str_eq(line, "time")) {
        uint32_t lo = symphony_time_low();
        uint32_t hi = symphony_time_high_cached();
        uint32_t rem_ns = 0;
        uint32_t sec = div64_by_32(hi, lo, 1000000000u, &rem_ns);
        uint32_t sod = (sec + 8u * 3600u) % 86400u;
        tcp_puts(ch, "UTC+8 ");
        tcp_put_u2(ch, sod / 3600u); tcp_putc(ch, ':');
        tcp_put_u2(ch, (sod % 3600u) / 60u); tcp_putc(ch, ':');
        tcp_put_u2(ch, sod % 60u);
        tcp_puts(ch, " (unix="); tcp_put_u32(ch, sec); tcp_puts(ch, ")\n");
    } else if (str_eq(line, "beep") || str_prefix(line, "beep ")) {
        uint32_t note = 60u;
        if (line[4] == ' ') note = parse_u32(line + 5, 0);
        SEMI_ARG0 = 1u;
        SEMI_ARG1 = note;
        SEMI_ARG2 = 200u;
        SEMI_ARG3 = 256u;
        SEMI_CMD  = 5u;
        tcp_puts(ch, "Played note "); tcp_put_u32(ch, note); tcp_putc(ch, '\n');
    } else if (str_prefix(line, "sqrt ")) {
        uint32_t n = parse_u32(line + 5, 0);
        RT_ARG0 = u32_to_f32(n);
        RT_CMD  = 0x80u; /* sqrtf */
        uint32_t r = RT_RES0;
        /* Multiply by 10000.0f (0x461C4000) to print 4 decimal places */
        RT_ARG0 = r;
        RT_ARG1 = 0x461C4000u;
        RT_CMD  = 0x03u; /* fmul */
        uint32_t scaled = f32_to_u32(RT_RES0);
        uint32_t whole = scaled / 10000u;
        uint32_t frac  = scaled % 10000u;
        tcp_puts(ch, "sqrt("); tcp_put_u32(ch, n); tcp_puts(ch, ") = ");
        tcp_put_u32(ch, whole); tcp_putc(ch, '.');
        tcp_putc(ch, (char)('0' + (frac / 1000u) % 10u));
        tcp_putc(ch, (char)('0' + (frac / 100u)  % 10u));
        tcp_putc(ch, (char)('0' + (frac / 10u)   % 10u));
        tcp_putc(ch, (char)('0' + frac % 10u));
        tcp_putc(ch, '\n');
    } else if (str_prefix(line, "peek ")) {
        uint32_t addr = parse_hex(line + 5, 0);
        uint32_t val = *(volatile uint32_t *)(uintptr_t)addr;
        tcp_put_hex32(ch, addr); tcp_puts(ch, " => "); tcp_put_hex32(ch, val); tcp_putc(ch, '\n');
    } else if (str_prefix(line, "poke ")) {
        const char *rest = 0;
        uint32_t addr = parse_hex(line + 5, &rest);
        uint32_t val  = parse_hex(rest, 0);
        *(volatile uint32_t *)(uintptr_t)addr = val;
        tcp_puts(ch, "Wrote "); tcp_put_hex32(ch, val); tcp_puts(ch, " -> "); tcp_put_hex32(ch, addr); tcp_putc(ch, '\n');
    } else if (str_prefix(line, "say ")) {
        scr_log(line + 4);
        tcp_puts(ch, "OK (printed on Symphony screen)\n");
    } else if (str_eq(line, "clear")) {
        for (unsigned i = 4 * WIDTH; i < CELLS; ++i) fb[i] = ' ';
        scr_row = 4;
        tcp_puts(ch, "Screen cleared\n");
    } else if (str_eq(line, "quit") || str_eq(line, "exit")) {
        tcp_puts(ch, "Bye!\n");
        return 1;
    } else {
        tcp_puts(ch, "Unknown command. Type 'help'.\n");
    }
    return 0;
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x0000ff88u);
    symphony_screen(3, 0x00000000u);
    scr_clear_all();

    scr_put(1, 2, "=== SYMPHONY TCP SHELL (127.0.0.1:2323) ===");

    if (SEMI_MAGIC != MAGIC_MODS || net_call(0u, 0u, 0u) == 0u) {
        scr_put(3, 2, "ERROR: semihost TCP not available (check opt.ini mods_network)");
        return 1;
    }

    uint32_t lh = net_call(2u, 0x7F000001u, PORT);
    if (lh >= 0xFFFF0000u) {
        scr_put(3, 2, "ERROR: listen(127.0.0.1:2323) failed");
        return 1;
    }
    scr_put(2, 2, "Connect via: nc 127.0.0.1 2323");
    scr_log("Listening...");

    static char cmdbuf[128];

    for (;;) {
        uint32_t ch = net_call(3u, lh, 0u);
        if (ch == 0u || ch >= 0xFFFF0000u) continue;

        scr_log("[Client connected]");
        tcp_puts(ch, "Welcome to Symphony 32-bit TCP Shell! Type 'help'.\n> ");

        uint32_t len = 0;
        for (;;) {
            uint32_t b = net_call(5u, ch, 0u);
            if (b == 0x100u) continue;        /* no data yet */
            if (b >= 0xFFFF0000u) break;      /* client disconnected */

            char c = (char)(b & 0xFFu);
            if (c == '\r') continue;
            if (c == '\n') {
                cmdbuf[len] = '\0';
                scr_log(cmdbuf);
                int quit = handle_cmd(ch, cmdbuf);
                len = 0;
                if (quit) break;
                tcp_puts(ch, "> ");
            } else if (len + 1u < sizeof(cmdbuf)) {
                cmdbuf[len++] = c;
            }
        }

        net_call(6u, ch, 0u);
        scr_log("[Client disconnected]");
    }
    return 0;
}
