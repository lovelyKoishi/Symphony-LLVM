#include "symphony.h"

/* Pixel8: 128 x 96 (resolution setting n = 31, width = 4*(n+1), height = 3*(n+1)).
 * Lights up the pixel at the current mouse position.
 * - Move mouse: lights up the current pixel in white and restores the previous one.
 * - Left button down/drag: leaves a lit cyan trail.
 * - Right button down: clears the screen.
 */
enum {
    RES_PARAM = 31,
    WIDTH = 128,
    HEIGHT = 96,
    PIXELS = WIDTH * HEIGHT,
    COLOR_BLACK = 0x00,
    COLOR_CYAN  = 0x1f,
    COLOR_WHITE = 0xff,
};

static volatile unsigned char framebuffer[PIXELS];
static unsigned char canvas[PIXELS];

static void clear_all(void) {
    volatile uint32_t *fb32 = (volatile uint32_t *)framebuffer;
    uint32_t *cv32 = (uint32_t *)canvas;
    for (unsigned i = 0; i < PIXELS / 4; ++i) {
        cv32[i] = 0;
        fb32[i] = 0;
    }
}

int main(void) {
    symphony_screen(0, SYMPHONY_PIXEL8);
    symphony_screen(2, RES_PARAM);
    symphony_screen(1, (uintptr_t)framebuffer);

    symphony_set_events(
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MOVE));

    unsigned has_prev = 0;
    unsigned prev_idx = 0;
    unsigned drawing = 0;

    for (;;) {
        uint32_t ev = symphony_read_event();
        unsigned type = SYMPHONY_EVENT_TYPE(ev);
        if (type == SYMPHONY_EVENT_NONE)
            continue;

        if (type == SYMPHONY_EVENT_MOUSE_LEFT_DOWN) {
            drawing = 1;
        } else if (type == SYMPHONY_EVENT_MOUSE_LEFT_UP) {
            drawing = 0;
        } else if (type == SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) {
            clear_all();
            has_prev = 0;
            continue;
        } else if (type != SYMPHONY_EVENT_MOUSE_MOVE) {
            continue;
        }

        unsigned x = SYMPHONY_EVENT_MOUSE_X(ev);
        unsigned y = SYMPHONY_EVENT_MOUSE_Y(ev);
        if (x >= WIDTH || y >= HEIGHT)
            continue;

        unsigned idx = y * WIDTH + x;
        if (has_prev)
            framebuffer[prev_idx] = canvas[prev_idx];

        if (drawing)
            canvas[idx] = COLOR_CYAN;

        framebuffer[idx] = COLOR_WHITE;
        prev_idx = idx;
        has_prev = 1;
    }
}
