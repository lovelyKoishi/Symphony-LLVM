#include <stdint.h>
#include "symphony.h"

/* Symphony ASCII8 screen: 96 x 40
 * Deterministic 3-part CPU benchmark (wall-clock ms via hardware time_0/time_1).
 * Lower ms = faster circuit! */
enum { WIDTH = 96, HEIGHT = 40, CELLS = WIDTH * HEIGHT };
static volatile unsigned char fb[CELLS];

static void put_str(unsigned row, unsigned col, const char *s) {
    unsigned pos = row * WIDTH + col;
    while (*s)
        fb[pos++] = (unsigned char)*s++;
}

static void put_u6(unsigned row, unsigned col, uint32_t v) {
    unsigned pos = row * WIDTH + col;
    char buf[6];
    for (int i = 5; i >= 0; --i) {
        buf[i] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (int i = 0; i < 6; ++i) {
        fb[pos + (unsigned)i] = (unsigned char)buf[i];
    }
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

/* Measure elapsed ms using 32-bit time_0 wrap-safe delta (valid up to ~4.29s per test) */
static uint32_t elapsed_ms(uint32_t start_ns, uint32_t end_ns) {
    uint32_t diff_ns = end_ns - start_ns;
    return diff_ns / 1000000u;
}

static volatile uint32_t ram_buf[256];
static volatile uint32_t sink;

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x0000ff88u);
    symphony_screen(3, 0x00000000u);

    put_str(1, 2, "=== SYMPHONY SPEED BENCHMARK (LOWER ms = FASTER) ===");
    put_str(3, 2, "RUNNING...");

    /* Warmup */
    for (uint32_t i = 0; i < 256u; ++i) ram_buf[i] = i * 2654435761u;

    /* Bench 1: Pure ALU + branch loop (5,000,000 iters) */
    uint32_t t0 = symphony_time_low();
    uint32_t acc = 0x12345678u;
    for (uint32_t i = 0; i < 5000000u; ++i) {
        acc ^= acc << 13;
        acc ^= acc >> 17;
        acc ^= acc << 5;
        acc += i;
    }
    uint32_t t1 = symphony_time_low();
    sink = acc;
    uint32_t ms_alu = elapsed_ms(t0, t1);

    /* Bench 2: Main Memory load_32 + store_32 + ALU (2,000,000 iters) */
    t0 = symphony_time_low();
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 2000000u; ++i) {
        uint32_t idx = i & 255u;
        uint32_t v = ram_buf[idx];
        v = (v ^ i) + 7u;
        ram_buf[idx] = v;
        sum += v;
    }
    t1 = symphony_time_low();
    sink = sum;
    uint32_t ms_mem = elapsed_ms(t0, t1);

    /* Bench 3: Mixed MUL / DIV / MOD (500,000 iters) */
    t0 = symphony_time_low();
    uint32_t macc = 123456789u;
    for (uint32_t i = 1u; i <= 500000u; ++i) {
        uint32_t d = (i & 127u) + 3u;
        macc = (macc * 1664525u + 1013904223u);
        macc ^= (macc / d) + (macc % d);
    }
    t1 = symphony_time_low();
    sink = macc;
    uint32_t ms_div = elapsed_ms(t0, t1);

    uint32_t ms_total = ms_alu + ms_mem + ms_div;

    put_str(3, 2, "DONE!     ");
    put_str(5, 2, "1. ALU + BRANCH (5M) : "); put_u6(5, 25, ms_alu); put_str(5, 32, "ms");
    put_str(7, 2, "2. RAM R/W      (2M) : "); put_u6(7, 25, ms_mem); put_str(7, 32, "ms");
    put_str(9, 2, "3. MUL/DIV/MOD (500K): "); put_u6(9, 25, ms_div); put_str(9, 32, "ms");
    put_str(11, 2, "TOTAL TIME           : "); put_u6(11, 25, ms_total); put_str(11, 32, "ms");
    put_str(13, 2, "CHECKSUM             : "); put_hex32(13, 25, acc ^ sum ^ macc);

    return 0;
}
