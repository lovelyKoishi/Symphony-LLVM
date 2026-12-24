#include <stdint.h>
#include "symphony.h"

/* ============================================================================
 * Symphony Live Window / Video Viewer + Mouse/Keyboard Remote Control
 *   - Video DMA:   vcap.so     [0xFFFF00A0..0xFFFF00C0) (up to 1024x768 Pixel32)
 *   - Input relay: semihost.so [0xFFFF0000..0xFFFF0020) TCP 127.0.0.1:2325
 *
 * Host modes:
 *   python3 tools/tc_vcap_feed.py remote [--size 800x600]   # KDE window + input
 *   python3 tools/tc_vcap_feed.py virtual firefox           # Isolated virtual screen
 *   python3 tools/tc_vcap_feed.py window [--size 800x600]   # View-only window
 *   python3 tools/tc_vcap_feed.py video demo.mp4            # Stream video
 *   python3 tools/tc_vcap_feed.py test                      # Rainbow test
 * ============================================================================ */

#define SEMI_MAGIC  (*(volatile uint32_t *)0xFFFF0000u)
#define SEMI_RESULT (*(volatile uint32_t *)0xFFFF0004u)
#define SEMI_CMD    (*(volatile uint32_t *)0xFFFF0008u)
#define SEMI_ARG0   (*(volatile uint32_t *)0xFFFF000Cu)
#define SEMI_ARG1   (*(volatile uint32_t *)0xFFFF0010u)
#define SEMI_ARG2   (*(volatile uint32_t *)0xFFFF0014u)

#define VCAP_MAGIC  (*(volatile uint32_t *)0xFFFF00A0u)
#define VCAP_CMD    (*(volatile uint32_t *)0xFFFF00A4u)
#define VCAP_STATUS (*(volatile uint32_t *)0xFFFF00A8u)
#define VCAP_DST    (*(volatile uint32_t *)0xFFFF00ACu)
#define VCAP_WIDTH  (*(volatile uint32_t *)0xFFFF00B0u)
#define VCAP_HEIGHT (*(volatile uint32_t *)0xFFFF00B4u)
#define VCAP_SEQ    (*(volatile uint32_t *)0xFFFF00B8u)

#define MAGIC_MODS  0x4D4F4453u
#define MAGIC_VCAP  0x56434150u /* "VCAP" */
#define HOST_IP     0x7F000001u /* 127.0.0.1 */
#define INPUT_PORT  2325u

/* Support up to full 1024x768 double-buffered Pixel32 (3 MB x 2 = 6 MB in 16 MB RAM)
 * Place framebuffers at fixed RAM addresses (1 MB & 4 MB) so program image stays tiny. */
enum {
    MAX_PIXELS = 1024u * 768u,
    FB0_ADDR   = 0x00100000u, /* 1 MiB .. 4 MiB (3 MiB) */
    FB1_ADDR   = 0x00400000u, /* 4 MiB .. 7 MiB (3 MiB) */
    INVALID_H  = 0xFFFFFFFFu,
};

static uint32_t net_call(uint32_t sub, uint32_t a1, uint32_t a2) {
    SEMI_ARG0 = sub;
    SEMI_ARG1 = a1;
    SEMI_ARG2 = a2;
    SEMI_CMD  = 6u;
    return SEMI_RESULT;
}

static int tcp_send_u32(uint32_t h, uint32_t v) {
    for (unsigned shift = 0; shift < 32u; shift += 8u) {
        uint32_t b = (v >> shift) & 0xFFu;
        for (unsigned tries = 0; tries < 256u; ++tries) {
            uint32_t r = net_call(4u, h, b);
            if (r == 1u) break;
            if (r >= 0xFFFF0000u) return -1;
        }
    }
    return 0;
}

int main(void) {
    if (VCAP_MAGIC != MAGIC_VCAP) {
        return 1;
    }

    /* Listen to keyboard (0,1) + mouse buttons/scroll/move (4..12) */
    symphony_set_events(
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_KEY_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_KEY_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_RIGHT_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MIDDLE_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MIDDLE_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_SCROLL_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_SCROLL_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MOVE));

    uint32_t has_net = (SEMI_MAGIC == MAGIC_MODS && net_call(0u, 0u, 0u) != 0u) ? 1u : 0u;
    uint32_t sock = INVALID_H;
    uint32_t last_conn_t = 0u;

    uint32_t cur_w = 0;
    uint32_t cur_h = 0;
    uint32_t cur_buf = 0;

    for (;;) {
        /* 1. Video DMA */
        uint32_t w = VCAP_WIDTH;
        uint32_t h = VCAP_HEIGHT;
        if (w > 0u && h > 0u && w * h <= MAX_PIXELS) {
            if (w != cur_w || h != cur_h) {
                cur_w = w;
                cur_h = h;
                uint32_t res_param = (w / 4u) - 1u;
                symphony_screen(0, SYMPHONY_PIXEL32);
                symphony_screen(2, res_param);
                symphony_screen(1, FB0_ADDR);
                cur_buf = 0;
            }

            uint32_t back_addr = cur_buf ? FB0_ADDR : FB1_ADDR;
            VCAP_DST = back_addr;
            VCAP_CMD = 1u; /* DMA copy if new frame arrived */

            if (VCAP_STATUS == 1u) {
                symphony_screen(1, back_addr);
                cur_buf ^= 1u;
            }
        }

        /* 2. Maintain non-blocking TCP connection to host input server */
        if (has_net && sock == INVALID_H) {
            uint32_t now = symphony_time_low();
            if ((uint32_t)(now - last_conn_t) >= 500000000u) { /* retry every 0.5s */
                last_conn_t = now;
                uint32_t nh = net_call(1u, HOST_IP, INPUT_PORT);
                if (nh < 0xFFFF0000u) {
                    sock = nh;
                }
            }
        }

        /* 3. Drain Symphony input events and forward over TCP if connected */
        for (unsigned n = 0; n < 32u; ++n) {
            uint32_t ev = symphony_read_event();
            if (SYMPHONY_EVENT_TYPE(ev) == SYMPHONY_EVENT_NONE) break;
            if (sock != INVALID_H) {
                if (tcp_send_u32(sock, ev) != 0) {
                    net_call(6u, sock, 0u);
                    sock = INVALID_H;
                }
            }
        }
    }
    return 0;
}
