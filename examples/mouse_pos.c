#include "symphony.h"

/* ASCII8: 96 columns x 40 rows.
 * Displays live mouse X/Y coordinates, last mouse event, and button states.
 */
enum { WIDTH = 96, HEIGHT = 40, CELLS = WIDTH * HEIGHT };
static volatile unsigned char framebuffer[CELLS];

static void put_str(unsigned row, unsigned col, const char *s) {
    unsigned pos = row * WIDTH + col;
    while (*s)
        framebuffer[pos++] = (unsigned char)*s++;
}

static void put_u4(unsigned row, unsigned col, unsigned v) {
    unsigned pos = row * WIDTH + col;
    framebuffer[pos + 0] = (unsigned char)('0' + (v / 1000) % 10);
    framebuffer[pos + 1] = (unsigned char)('0' + (v / 100) % 10);
    framebuffer[pos + 2] = (unsigned char)('0' + (v / 10) % 10);
    framebuffer[pos + 3] = (unsigned char)('0' + v % 10);
}

static const char *event_name(unsigned type) {
    switch (type) {
    case SYMPHONY_EVENT_MOUSE_LEFT_DOWN:   return "LEFT_DOWN  ";
    case SYMPHONY_EVENT_MOUSE_LEFT_UP:     return "LEFT_UP    ";
    case SYMPHONY_EVENT_MOUSE_RIGHT_DOWN:  return "RIGHT_DOWN ";
    case SYMPHONY_EVENT_MOUSE_RIGHT_UP:    return "RIGHT_UP   ";
    case SYMPHONY_EVENT_MOUSE_MIDDLE_DOWN: return "MID_DOWN   ";
    case SYMPHONY_EVENT_MOUSE_MIDDLE_UP:   return "MID_UP     ";
    case SYMPHONY_EVENT_MOUSE_SCROLL_DOWN: return "SCROLL_DOWN";
    case SYMPHONY_EVENT_MOUSE_SCROLL_UP:   return "SCROLL_UP  ";
    case SYMPHONY_EVENT_MOUSE_MOVE:        return "MOVE       ";
    default:                               return "NONE       ";
    }
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)framebuffer);
    symphony_screen(2, 0x00ffffff);
    symphony_screen(3, 0);

    /* Enable all mouse events (bits 4..12): buttons, scroll, and move. */
    symphony_set_events(
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_RIGHT_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MIDDLE_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MIDDLE_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_SCROLL_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_SCROLL_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MOVE));

    put_str(0, 0, "Mouse Tracker (move or click on screen)");
    put_str(2, 0, "X: 0000  Y: 0000  EVENT: NONE       ");
    put_str(3, 0, "L:0  R:0  M:0");

    unsigned left = 0, right = 0, mid = 0;

    for (;;) {
        uint32_t ev = symphony_read_event();
        unsigned type = SYMPHONY_EVENT_TYPE(ev);
        if (type == SYMPHONY_EVENT_NONE)
            continue;
        if (type < SYMPHONY_EVENT_MOUSE_LEFT_DOWN || type > SYMPHONY_EVENT_MOUSE_MOVE)
            continue;

        unsigned x = SYMPHONY_EVENT_MOUSE_X(ev);
        unsigned y = SYMPHONY_EVENT_MOUSE_Y(ev);

        if (type == SYMPHONY_EVENT_MOUSE_LEFT_DOWN) left = 1;
        else if (type == SYMPHONY_EVENT_MOUSE_LEFT_UP) left = 0;
        else if (type == SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) right = 1;
        else if (type == SYMPHONY_EVENT_MOUSE_RIGHT_UP) right = 0;
        else if (type == SYMPHONY_EVENT_MOUSE_MIDDLE_DOWN) mid = 1;
        else if (type == SYMPHONY_EVENT_MOUSE_MIDDLE_UP) mid = 0;

        put_u4(2, 3, x);
        put_u4(2, 12, y);
        put_str(2, 25, event_name(type));
        framebuffer[3 * WIDTH + 2] = (unsigned char)('0' + left);
        framebuffer[3 * WIDTH + 7] = (unsigned char)('0' + right);
        framebuffer[3 * WIDTH + 12] = (unsigned char)('0' + mid);
    }
}
