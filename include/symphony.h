#ifndef SYMPHONY_H
#define SYMPHONY_H
#include <stdint.h>
/* Reserved device functions: lowered directly by llvm2symphony. */
uint32_t symphony_in(void);
void symphony_out(uint32_t value);
void symphony_screen(uint32_t setting, uint32_t value);
uint32_t symphony_read_event(void);
void symphony_set_events(uint32_t mask);
uint32_t symphony_time_low(void); /* refresh snapshot, return low half */
uint32_t symphony_time_high_cached(void); /* cached high half, no refresh */
uint32_t symphony_counter(void);
uint32_t symphony_pload(uint32_t address);
void symphony_pstore(uint32_t address, uint32_t value);

enum { SYMPHONY_EVENT_KEY_DOWN = 0, SYMPHONY_EVENT_KEY_UP = 1,
       SYMPHONY_EVENT_KEY_DOWN_PHYSICAL = 2, SYMPHONY_EVENT_KEY_UP_PHYSICAL = 3,
       SYMPHONY_EVENT_MOUSE_LEFT_DOWN = 4, SYMPHONY_EVENT_MOUSE_LEFT_UP = 5,
       SYMPHONY_EVENT_MOUSE_RIGHT_DOWN = 6, SYMPHONY_EVENT_MOUSE_RIGHT_UP = 7,
       SYMPHONY_EVENT_MOUSE_MIDDLE_DOWN = 8, SYMPHONY_EVENT_MOUSE_MIDDLE_UP = 9,
       SYMPHONY_EVENT_MOUSE_SCROLL_DOWN = 10, SYMPHONY_EVENT_MOUSE_SCROLL_UP = 11,
       SYMPHONY_EVENT_MOUSE_MOVE = 12, SYMPHONY_EVENT_NONE = 255,
       SYMPHONY_EVENT_HIDE_CURSOR = 1u << 13 };

#define SYMPHONY_EVENT_MASK(type) (1u << (type))
#define SYMPHONY_EVENT_TYPE(ev) (((uint32_t)(ev)) >> 24)
#define SYMPHONY_EVENT_VALUE(ev) (((uint32_t)(ev)) & 0x00ffffffu)
#define SYMPHONY_EVENT_MOUSE_X(ev) (((uint32_t)(ev)) & 0x3ffu)
#define SYMPHONY_EVENT_MOUSE_Y(ev) ((((uint32_t)(ev)) >> 10) & 0x3ffu)

enum { SYMPHONY_KEY_UP = 1, SYMPHONY_KEY_RIGHT = 2,
       SYMPHONY_KEY_DOWN_ARROW = 3, SYMPHONY_KEY_LEFT = 4,
       SYMPHONY_KEY_ENTER = 10, SYMPHONY_KEY_BACKSPACE = 13,
       SYMPHONY_KEY_DOWN = 0x100, SYMPHONY_KEY_MASK = 0xff };
enum { SYMPHONY_ASCII8 = 0, SYMPHONY_ASCII32 = 1,
       SYMPHONY_PIXEL8 = 2, SYMPHONY_PIXEL32 = 3 };

#ifdef SYMPHONY_LEGACY_KEYBOARD
uint32_t symphony_keyboard(void);
#else
static inline uint32_t symphony_keyboard(void) {
    uint32_t ev = symphony_read_event();
    uint32_t type = SYMPHONY_EVENT_TYPE(ev);
    if (type == SYMPHONY_EVENT_KEY_DOWN)
        return SYMPHONY_KEY_DOWN | (ev & SYMPHONY_KEY_MASK);
    if (type == SYMPHONY_EVENT_KEY_UP)
        return ev & SYMPHONY_KEY_MASK;
    return 0;
}
#endif
#endif
