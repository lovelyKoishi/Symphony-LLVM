#include "symphony.h"

enum { SYS_WRITE = 1, SCREEN_WIDTH = 96, SCREEN_HEIGHT = 40 };

struct trap_frame {
    uint32_t usp, epc, flags;
    uint32_t r13_through_r5[9];
    uint32_t r4, r3, r2, r1;
};

_Static_assert(sizeof(struct trap_frame) == 64, "assembly trap frame size");

typedef int (*boot_call)(unsigned, unsigned, const char *, unsigned);
typedef int (*trap_dispatch)(const struct trap_frame *);

static volatile unsigned boot_cookie = 0x53590000;
static volatile unsigned char boot_bss[7];

static int dispatch(const struct trap_frame *frame) {
    if (frame->r1 != SYS_WRITE)
        return -38; /* ENOSYS */
    if (frame->r2 != 1)
        return -9; /* EBADF */
    unsigned count = frame->r4;
    if (count > SCREEN_WIDTH - 1)
        count = SCREEN_WIDTH - 1;
    const char *buffer = (const char *)frame->r3;
    volatile char *screen = (volatile char *)0x1000;
    for (unsigned i = 0; i < count; ++i)
        screen[i + 1] = buffer[i];
    return (int)count;
}

int main(void) {
    if (boot_cookie != 0x53590000)
        return 2;
    for (unsigned i = 0; i < sizeof(boot_bss); ++i)
        if (boot_bss[i])
            return 3;
    volatile uint32_t *screen_words = (volatile uint32_t *)0x1000;
    for (unsigned i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT / 4; ++i)
        screen_words[i] = 0;
    volatile char *screen = (volatile char *)0x1000;
    symphony_screen(0, 0);
    symphony_screen(1, 0x1000);
    symphony_screen(2, 0xffffff);
    symphony_screen(3, 0);
    symphony_screen(4, 0);
    screen[0] = 'C';
    screen[1] = '-';
    screen[2] = '-';
    screen[3] = 0;
    *(trap_dispatch volatile *)0x1F00 = dispatch;
    const char marker = 'K';
    const boot_call syscall = (boot_call)0x80;
    if (syscall(SYS_WRITE, 1, &marker, 1) != 1 ||
        syscall(SYS_WRITE, 2, &marker, 1) != -9 ||
        syscall(0, 1, &marker, 1) != -38) {
        screen[1] = 'E';
        return 1;
    }
    symphony_out(1);
    while (screen[2] == '-')
        ;
    return 0;
}
