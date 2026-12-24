#include <stdint.h>
#include "symphony.h"

#define SEMI_MAGIC  (*(volatile uint32_t *)0xFFFF0000u)
#define SEMI_RESULT (*(volatile uint32_t *)0xFFFF0004u)
#define SEMI_CMD    (*(volatile uint32_t *)0xFFFF0008u)
#define SEMI_ARG0   (*(volatile uint32_t *)0xFFFF000Cu)
#define SEMI_ARG1   (*(volatile uint32_t *)0xFFFF0010u)
#define SEMI_ARG2   (*(volatile uint32_t *)0xFFFF0014u)
#define SEMI_ARG3   (*(volatile uint32_t *)0xFFFF0018u)

#define MAGIC_MODS  0x4D4F4453u /* "MODS" */
#define OP_SOUND    5u

enum { WIDTH = 96, HEIGHT = 40, CELLS = WIDTH * HEIGHT };
static volatile unsigned char fb[CELLS];

static void put_str(unsigned row, unsigned col, const char *s) {
    unsigned pos = row * WIDTH + col;
    while (*s)
        fb[pos++] = (unsigned char)*s++;
}

static void put_hex32(unsigned row, unsigned col, uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    unsigned pos = row * WIDTH + col;
    fb[pos++] = '0';
    fb[pos++] = 'x';
    for (int shift = 28; shift >= 0; shift -= 4) {
        fb[pos++] = (unsigned char)hex[(v >> shift) & 0xFu];
    }
}

static void put_u3(unsigned row, unsigned col, uint32_t v) {
    unsigned pos = row * WIDTH + col;
    fb[pos + 0] = (unsigned char)('0' + (v / 100u) % 10u);
    fb[pos + 1] = (unsigned char)('0' + (v / 10u) % 10u);
    fb[pos + 2] = (unsigned char)('0' + v % 10u);
}

static void sleep_ms(uint32_t ms) {
    while (ms > 0) {
        uint32_t chunk = ms > 1000u ? 1000u : ms;
        uint32_t target = chunk * 1000000u;
        uint32_t start = symphony_time_low();
        while ((uint32_t)(symphony_time_low() - start) < target) {
        }
        ms -= chunk;
    }
}

static void play_note(uint32_t note_id, uint32_t vol, uint32_t pitch) {
    SEMI_ARG0 = 1u;       /* 1 = play, 2 = reset_and_play, 3 = stop */
    SEMI_ARG1 = note_id;  /* 0..111, 60 = C4 (Do) */
    SEMI_ARG2 = vol;      /* 0..255 */
    SEMI_ARG3 = pitch;    /* 256 = 1.0x */
    SEMI_CMD  = OP_SOUND; /* trigger OP=5 */
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x00ffffffu);
    symphony_screen(3, 0);

    put_str(1, 2, "MMIO SEMIHOST MUSIC TEST");
    uint32_t magic = SEMI_MAGIC;
    put_str(3, 2, "SEMI_MAGIC (0xFFFF0000): ");
    put_hex32(3, 27, magic);

    if (magic != MAGIC_MODS) {
        put_str(5, 2, "STATUS: NOT DETECTED (EXPECT 0x4D4F4453)");
        return 1;
    }

    put_str(5, 2, "STATUS: MODS OK! PLAYING TWINKLE STAR...");

    static const uint8_t notes[] = {
        60, 60, 67, 67, 69, 69, 67,
        65, 65, 64, 64, 62, 62, 60
    };
    static const uint8_t beats[] = {
        1, 1, 1, 1, 1, 1, 2,
        1, 1, 1, 1, 1, 1, 2
    };

    for (uint32_t i = 0; i < (uint32_t)sizeof(notes); ++i) {
        put_str(7, 2, "NOTE: ");
        put_u3(7, 8, notes[i]);
        play_note(notes[i], 200u, 256u);
        sleep_ms((uint32_t)beats[i] * 400u);
    }

    put_str(9, 2, "DONE!");
    return 0;
}
