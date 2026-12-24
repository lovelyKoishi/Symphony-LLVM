#include <stdint.h>
#include "symphony.h"

/* ============================================================================
 * Symphony Full-Color ANSI Terminal Client (SYMPHONY_ASCII32, 96x40 RGB332)
 * Connects to Linux /bin/bash over MMIO TCP (127.0.0.1:2324).
 *
 * Supports:
 *   - 16 ANSI foreground colors (30..37, 90..97) & 16 background colors (40..47, 100..107)
 *   - SGR reset (0), bold/bright (1), reverse (7), default fg (39) / bg (49)
 *   - CSI screen clear (2J), line clear (K), cursor positioning (H / f)
 *   - Inverted block cursor
 * ============================================================================ */

#define SEMI_MAGIC  (*(volatile uint32_t *)0xFFFF0000u)
#define SEMI_RESULT (*(volatile uint32_t *)0xFFFF0004u)
#define SEMI_CMD    (*(volatile uint32_t *)0xFFFF0008u)
#define SEMI_ARG0   (*(volatile uint32_t *)0xFFFF000Cu)
#define SEMI_ARG1   (*(volatile uint32_t *)0xFFFF0010u)
#define SEMI_ARG2   (*(volatile uint32_t *)0xFFFF0014u)

#define MAGIC_MODS  0x4D4F4453u
#define HOST_IP     0x7F000001u /* 127.0.0.1 */
#define HOST_PORT   2324u

enum { WIDTH = 96, HEIGHT = 40, CELLS = WIDTH * HEIGHT };
static volatile uint32_t fb[CELLS];

/* ASCII32 word: (ch << 24) | (fg_rgb332 << 16) | (bg_rgb332 << 8) */
static inline uint32_t make_cell(unsigned char ch, uint8_t fg, uint8_t bg) {
    return ((uint32_t)ch << 24) | ((uint32_t)fg << 16) | ((uint32_t)bg << 8);
}

/* Standard 16 ANSI colors mapped to RGB332 (RRRGGGBB) */
static const uint8_t ANSI_RGB332[16] = {
    /* 0..7 normal: black, red, green, yellow, blue, magenta, cyan, white */
    0x00u, 0xA0u, 0x14u, 0xB4u, 0x02u, 0xA2u, 0x16u, 0xB6u,
    /* 8..15 bright: gray, b-red, b-green, b-yellow, b-blue, b-magenta, b-cyan, b-white */
    0x49u, 0xE0u, 0x1Cu, 0xFCu, 0x2Fu, 0xE3u, 0x1Fu, 0xFFu,
};

static unsigned cur_r = 0, cur_c = 0;
static uint8_t cur_fg = 0xFFu; /* default bright white */
static uint8_t cur_bg = 0x00u; /* default black */
static uint8_t cur_bold = 0;
static uint8_t cur_rev = 0;

static unsigned cursor_drawn = 0, cursor_pos = 0;
static uint32_t cursor_saved = 0;

/* ANSI CSI parser state */
static unsigned esc_state = 0; /* 0=normal, 1=ESC, 2=CSI '[', 3=OSC ']' */
static uint32_t csi_params[16];
static unsigned csi_count = 0;
static uint32_t csi_cur = 0;
static unsigned csi_has_digit = 0;

static void cursor_hide(void) {
    if (cursor_drawn) {
        fb[cursor_pos] = cursor_saved;
        cursor_drawn = 0;
    }
}

static void cursor_show(void) {
    cursor_hide();
    unsigned pos = cur_r * WIDTH + cur_c;
    if (pos >= CELLS) pos = CELLS - 1;
    cursor_pos = pos;
    cursor_saved = fb[pos];
    uint32_t fg = (cursor_saved >> 16) & 0xFFu;
    uint32_t bg = (cursor_saved >> 8) & 0xFFu;
    if (fg == bg) fg = 0xFFu;
    fb[pos] = (cursor_saved & 0xFF0000FFu) | (bg << 16) | (fg << 8);
    cursor_drawn = 1;
}

static void term_clear(void) {
    cursor_hide();
    uint32_t blank = make_cell(' ', cur_fg, cur_bg);
    for (unsigned i = 0; i < CELLS; ++i) fb[i] = blank;
    cur_r = 0;
    cur_c = 0;
    cursor_show();
}

static void term_scroll(void) {
    for (unsigned i = 0; i < (HEIGHT - 1) * WIDTH; ++i) {
        fb[i] = fb[i + WIDTH];
    }
    uint32_t blank = make_cell(' ', cur_fg, cur_bg);
    for (unsigned i = (HEIGHT - 1) * WIDTH; i < CELLS; ++i) {
        fb[i] = blank;
    }
    cur_r = HEIGHT - 1;
}

static void term_newline(void) {
    cur_c = 0;
    if (++cur_r >= HEIGHT) term_scroll();
}

static inline uint8_t rgb_to_rgb332(uint32_t r, uint32_t g, uint32_t b) {
    return (uint8_t)((r & 0xE0u) | ((g & 0xE0u) >> 3) | ((b & 0xC0u) >> 6));
}

static uint8_t ansi256_to_rgb332(uint32_t idx) {
    if (idx < 16u) return ANSI_RGB332[idx];
    if (idx < 232u) {
        uint32_t c = idx - 16u;
        uint32_t r = (c / 36u) * 51u;
        uint32_t g = ((c / 6u) % 6u) * 51u;
        uint32_t b = (c % 6u) * 51u;
        return rgb_to_rgb332(r, g, b);
    }
    uint32_t gray = (idx - 232u) * 10u + 8u;
    return rgb_to_rgb332(gray, gray, gray);
}

static void apply_sgr(void) {
    if (csi_count == 0) {
        cur_fg = 0xFFu; cur_bg = 0x00u; cur_bold = 0; cur_rev = 0;
        return;
    }
    for (unsigned i = 0; i < csi_count; ++i) {
        uint32_t p = csi_params[i];
        if (p == 0u) {
            cur_fg = 0xFFu; cur_bg = 0x00u; cur_bold = 0; cur_rev = 0;
        } else if (p == 1u) {
            cur_bold = 1;
        } else if (p == 22u) {
            cur_bold = 0;
        } else if (p == 7u) {
            cur_rev = 1;
        } else if (p == 27u) {
            cur_rev = 0;
        } else if (p >= 30u && p <= 37u) {
            cur_fg = ANSI_RGB332[(p - 30u) + (cur_bold ? 8u : 0u)];
        } else if (p == 38u) {
            /* 38;5;n (256-color) or 38;2;r;g;b (24-bit RGB) */
            if (i + 2 < csi_count && csi_params[i + 1] == 5u) {
                cur_fg = ansi256_to_rgb332(csi_params[i + 2]);
                i += 2;
            } else if (i + 4 < csi_count && csi_params[i + 1] == 2u) {
                cur_fg = rgb_to_rgb332(csi_params[i + 2], csi_params[i + 3], csi_params[i + 4]);
                i += 4;
            }
        } else if (p == 39u) {
            cur_fg = 0xFFu;
        } else if (p >= 40u && p <= 47u) {
            cur_bg = ANSI_RGB332[p - 40u];
        } else if (p == 48u) {
            /* 48;5;n (256-color) or 48;2;r;g;b (24-bit RGB) */
            if (i + 2 < csi_count && csi_params[i + 1] == 5u) {
                cur_bg = ansi256_to_rgb332(csi_params[i + 2]);
                i += 2;
            } else if (i + 4 < csi_count && csi_params[i + 1] == 2u) {
                cur_bg = rgb_to_rgb332(csi_params[i + 2], csi_params[i + 3], csi_params[i + 4]);
                i += 4;
            }
        } else if (p == 49u) {
            cur_bg = 0x00u;
        } else if (p >= 90u && p <= 97u) {
            cur_fg = ANSI_RGB332[(p - 90u) + 8u];
        } else if (p >= 100u && p <= 107u) {
            cur_bg = ANSI_RGB332[(p - 100u) + 8u];
        }
    }
}

static void handle_csi(unsigned char cmd) {
    if (csi_has_digit || csi_count > 0) {
        if (csi_count < 16u) csi_params[csi_count++] = csi_cur;
    }
    cursor_hide();
    if (cmd == 'm') {
        apply_sgr();
    } else if (cmd == 'H' || cmd == 'f') {
        uint32_t r = (csi_count >= 1 && csi_params[0] > 0) ? (csi_params[0] - 1u) : 0u;
        uint32_t c = (csi_count >= 2 && csi_params[1] > 0) ? (csi_params[1] - 1u) : 0u;
        if (r >= HEIGHT) r = HEIGHT - 1;
        if (c >= WIDTH)  c = WIDTH - 1;
        cur_r = r;
        cur_c = c;
    } else if (cmd == 'J') {
        uint32_t mode = (csi_count >= 1) ? csi_params[0] : 0u;
        uint32_t blank = make_cell(' ', cur_fg, cur_bg);
        if (mode == 2u || mode == 3u) {
            for (unsigned i = 0; i < CELLS; ++i) fb[i] = blank;
        } else if (mode == 0u) {
            for (unsigned i = cur_r * WIDTH + cur_c; i < CELLS; ++i) fb[i] = blank;
        }
    } else if (cmd == 'K') {
        uint32_t mode = (csi_count >= 1) ? csi_params[0] : 0u;
        uint32_t blank = make_cell(' ', cur_fg, cur_bg);
        unsigned row_start = cur_r * WIDTH;
        if (mode == 0u) {
            for (unsigned c = cur_c; c < WIDTH; ++c) fb[row_start + c] = blank;
        } else if (mode == 2u) {
            for (unsigned c = 0; c < WIDTH; ++c) fb[row_start + c] = blank;
        }
    } else if (cmd == 'A') {
        uint32_t n = (csi_count >= 1 && csi_params[0] > 0) ? csi_params[0] : 1u;
        cur_r = (cur_r > n) ? (cur_r - n) : 0u;
    } else if (cmd == 'B') {
        uint32_t n = (csi_count >= 1 && csi_params[0] > 0) ? csi_params[0] : 1u;
        cur_r += n; if (cur_r >= HEIGHT) cur_r = HEIGHT - 1;
    } else if (cmd == 'C') {
        uint32_t n = (csi_count >= 1 && csi_params[0] > 0) ? csi_params[0] : 1u;
        cur_c += n; if (cur_c >= WIDTH) cur_c = WIDTH - 1;
    } else if (cmd == 'D') {
        uint32_t n = (csi_count >= 1 && csi_params[0] > 0) ? csi_params[0] : 1u;
        cur_c = (cur_c > n) ? (cur_c - n) : 0u;
    }
    cursor_show();
}

static void term_putc(unsigned char ch) {
    if (esc_state == 1) {
        if (ch == '[') {
            esc_state = 2;
            csi_count = 0; csi_cur = 0; csi_has_digit = 0;
            return;
        }
        if (ch == ']') { esc_state = 3; return; } /* OSC title sequence */
        esc_state = 0;
        return;
    }
    if (esc_state == 3) {
        if (ch == 0x07u || ch == 0x1Bu) esc_state = 0;
        return;
    }
    if (esc_state == 2) {
        if (ch >= '0' && ch <= '9') {
            csi_cur = csi_cur * 10u + (uint32_t)(ch - '0');
            csi_has_digit = 1;
            return;
        }
        if (ch == ';') {
            if (csi_count < 16u) csi_params[csi_count++] = csi_cur;
            csi_cur = 0; csi_has_digit = 0;
            return;
        }
        if (ch == '?' || ch == '>') return; /* ignore private mode prefix */
        if (ch >= 0x40u && ch <= 0x7Eu) {
            esc_state = 0;
            handle_csi(ch);
            return;
        }
        return;
    }
    if (ch == 0x1Bu) { esc_state = 1; return; }

    cursor_hide();

    uint8_t fg = cur_rev ? cur_bg : cur_fg;
    uint8_t bg = cur_rev ? cur_fg : cur_bg;

    if (ch == '\r') {
        cur_c = 0;
    } else if (ch == '\n') {
        term_newline();
    } else if (ch == '\b' || ch == 0x7Fu) {
        if (cur_c > 0) {
            cur_c--;
            fb[cur_r * WIDTH + cur_c] = make_cell(' ', cur_fg, cur_bg);
        }
    } else if (ch == '\t') {
        unsigned spaces = 8u - (cur_c & 7u);
        while (spaces--) {
            fb[cur_r * WIDTH + cur_c] = make_cell(' ', fg, bg);
            if (++cur_c >= WIDTH) term_newline();
        }
    } else if (ch >= 32u && ch < 127u) {
        fb[cur_r * WIDTH + cur_c] = make_cell(ch, fg, bg);
        if (++cur_c >= WIDTH) term_newline();
    }

    cursor_show();
}

static void term_puts(const char *s) {
    while (*s) term_putc((unsigned char)*s++);
}

static uint32_t net_call(uint32_t sub, uint32_t a1, uint32_t a2) {
    SEMI_ARG0 = sub;
    SEMI_ARG1 = a1;
    SEMI_ARG2 = a2;
    SEMI_CMD  = 6u;
    return SEMI_RESULT;
}

static void tcp_send_byte(uint32_t h, uint8_t b) {
    while (net_call(4u, h, (uint32_t)b) == 0u) {
    }
}

static void sleep_ms(uint32_t ms) {
    uint32_t target = ms * 1000000u;
    uint32_t t0 = symphony_time_low();
    while ((uint32_t)(symphony_time_low() - t0) < target) {
    }
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII32);
    symphony_screen(1, (uintptr_t)fb);
    symphony_set_events(SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_KEY_DOWN));

    term_clear();
    term_puts("\x1b[1;36mSymphony Color ANSI Terminal (ASCII32 RGB332)\x1b[0m\n");

    if (SEMI_MAGIC != MAGIC_MODS || net_call(0u, 0u, 0u) == 0u) {
        term_puts("\x1b[1;31mERROR: semihost TCP not available (check opt.ini)\x1b[0m\n");
        return 1;
    }

    for (;;) {
        term_puts("\x1b[33mConnecting to 127.0.0.1:2324 ...\x1b[0m\n");
        uint32_t h = 0xFFFFFFFFu;
        while (h >= 0xFFFF0000u) {
            h = net_call(1u, HOST_IP, HOST_PORT);
            if (h >= 0xFFFF0000u) sleep_ms(500u);
        }
        term_puts("\x1b[1;32mConnected!\x1b[0m Click screen to type bash commands.\n\n");

        for (;;) {
            uint32_t disconnected = 0;
            for (unsigned n = 0; n < 64u; ++n) {
                uint32_t b = net_call(5u, h, 0u);
                if (b == 0x100u) break;
                if (b >= 0xFFFF0000u) { disconnected = 1; break; }
                term_putc((unsigned char)(b & 0xFFu));
            }
            if (disconnected) break;

            for (;;) {
                uint32_t ev = symphony_read_event();
                if (SYMPHONY_EVENT_TYPE(ev) == SYMPHONY_EVENT_NONE) break;
                if (SYMPHONY_EVENT_TYPE(ev) != SYMPHONY_EVENT_KEY_DOWN) continue;

                uint32_t key = ev & 0xFFu;
                if (key == SYMPHONY_KEY_ENTER) {
                    tcp_send_byte(h, '\n');
                } else if (key == SYMPHONY_KEY_BACKSPACE) {
                    tcp_send_byte(h, 0x7Fu);
                } else if (key == SYMPHONY_KEY_UP) {
                    tcp_send_byte(h, 0x1Bu); tcp_send_byte(h, '['); tcp_send_byte(h, 'A');
                } else if (key == SYMPHONY_KEY_DOWN_ARROW) {
                    tcp_send_byte(h, 0x1Bu); tcp_send_byte(h, '['); tcp_send_byte(h, 'B');
                } else if (key == SYMPHONY_KEY_RIGHT) {
                    tcp_send_byte(h, 0x1Bu); tcp_send_byte(h, '['); tcp_send_byte(h, 'C');
                } else if (key == SYMPHONY_KEY_LEFT) {
                    tcp_send_byte(h, 0x1Bu); tcp_send_byte(h, '['); tcp_send_byte(h, 'D');
                } else if (key >= 1u && key < 127u) {
                    tcp_send_byte(h, (uint8_t)key);
                }
            }
        }

        net_call(6u, h, 0u);
        term_puts("\n\x1b[1;31m[Disconnected, retrying...]\x1b[0m\n");
        sleep_ms(500u);
    }
    return 0;
}
