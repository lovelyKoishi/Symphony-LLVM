#include <stdint.h>
#include "symphony.h"

/* Symphony ASCII8 screen: 96 columns x 40 rows */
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

static void put_u2(unsigned row, unsigned col, uint32_t v) {
    unsigned pos = row * WIDTH + col;
    fb[pos + 0] = (unsigned char)('0' + (v / 10u) % 10u);
    fb[pos + 1] = (unsigned char)('0' + v % 10u);
}

static void put_u3(unsigned row, unsigned col, uint32_t v) {
    unsigned pos = row * WIDTH + col;
    fb[pos + 0] = (unsigned char)('0' + (v / 100u) % 10u);
    fb[pos + 1] = (unsigned char)('0' + (v / 10u) % 10u);
    fb[pos + 2] = (unsigned char)('0' + v % 10u);
}

static void put_u10(unsigned row, unsigned col, uint32_t v) {
    unsigned pos = row * WIDTH + col;
    char buf[10];
    for (int i = 9; i >= 0; --i) {
        buf[i] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (int i = 0; i < 10; ++i) {
        fb[pos + (unsigned)i] = (unsigned char)buf[i];
    }
}

/* Divide 64-bit unsigned (hi:lo) by 32-bit divisor d using binary long division
 * (zero 64-bit runtime helper dependency). Returns quotient (low 32 bits) and *rem_out. */
static uint32_t div64_by_32(uint32_t hi, uint32_t lo, uint32_t d, uint32_t *rem_out) {
    uint32_t rem = hi % d;
    uint32_t q = 0;
    for (int i = 31; i >= 0; --i) {
        uint32_t bit = (lo >> (unsigned)i) & 1u;
        uint32_t carry = rem >> 31;
        rem = (rem << 1) | bit;
        q <<= 1;
        if (carry || rem >= d) {
            rem -= d;
            q |= 1u;
        }
    }
    if (rem_out) *rem_out = rem;
    return q;
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x0000ff88u); /* green text */
    symphony_screen(3, 0x00000000u); /* black bg */

    put_str(2, 4, "=== SYMPHONY UNIX CLOCK (UTC+8) ===");
    put_str(5, 4, "TIME (UTC+8): ");
    put_str(8, 4, "UNIX SECONDS: ");
    put_str(10, 4, "RAW TIME_1  : ");
    put_str(11, 4, "RAW TIME_0  : ");
    put_str(13, 4, "FRAME COUNT : ");

    uint32_t frame = 0;
    for (;;) {
        /* Always read time_0 first to latch the 64-bit snapshot, then time_1. */
        uint32_t lo = symphony_time_low();
        uint32_t hi = symphony_time_high_cached();

        uint32_t rem_ns = 0;
        uint32_t unix_sec = div64_by_32(hi, lo, 1000000000u, &rem_ns);
        uint32_t ms = rem_ns / 1000000u;

        /* Convert Unix seconds to UTC+8 HH:MM:SS */
        uint32_t local_sec = unix_sec + 8u * 3600u;
        uint32_t sec_of_day = local_sec % 86400u;
        uint32_t hh = sec_of_day / 3600u;
        uint32_t mm = (sec_of_day % 3600u) / 60u;
        uint32_t ss = sec_of_day % 60u;

        put_u2(5, 18, hh);
        put_str(5, 20, ":");
        put_u2(5, 21, mm);
        put_str(5, 23, ":");
        put_u2(5, 24, ss);
        put_str(5, 26, ".");
        put_u3(5, 27, ms);

        put_u10(8, 18, unix_sec);
        put_hex32(10, 18, hi);
        put_hex32(11, 18, lo);
        put_u10(13, 18, ++frame);
    }
    return 0;
}
