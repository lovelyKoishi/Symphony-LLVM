#include <stdint.h>
#include "symphony.h"

/* Symphony ASCII8 screen: 96 x 40 */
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

/* Scratch buffer in Main Memory (aligned, volatile to prevent folding) */
static volatile uint32_t scratch[4];

static unsigned row_idx = 3;
static uint32_t pass_cnt = 0;
static uint32_t fail_cnt = 0;

static void check(const char *label, uint32_t got, uint32_t expect) {
    unsigned r = row_idx++;
    put_str(r, 2, label);
    put_str(r, 26, "GOT=");
    put_hex32(r, 30, got);
    put_str(r, 42, "EXP=");
    put_hex32(r, 46, expect);
    if (got == expect) {
        put_str(r, 58, "[PASS]");
        pass_cnt++;
    } else {
        put_str(r, 58, "[FAIL]");
        fail_cnt++;
    }
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x00ffffffu);
    symphony_screen(3, 0x00000000u);

    put_str(1, 2, "=== SYMPHONY LOAD_8 / LOAD_16 / LOAD_32 TEST ===");

    volatile uint8_t  *b8  = (volatile uint8_t  *)scratch;
    volatile uint16_t *b16 = (volatile uint16_t *)scratch;
    volatile uint32_t *b32 = scratch;

    /* 1. Big-endian word split checks */
    b32[0] = 0x12345678u;
    b32[1] = 0xAABBCCDDu;

    check("load_32 [0]",          b32[0], 0x12345678u);
    check("load_16 [0] (hi16)",   b16[0], 0x00001234u);
    check("load_16 [2] (lo16)",   b16[1], 0x00005678u);
    check("load_8  [0]",          b8[0],  0x00000012u);
    check("load_8  [1]",          b8[1],  0x00000034u);
    check("load_8  [2]",          b8[2],  0x00000056u);
    check("load_8  [3]",          b8[3],  0x00000078u);

    /* 2. High-bit zero-extension checks (bit 7 / bit 15 = 1) */
    check("load_32 [4] hi-bit",   b32[1], 0xAABBCCDDu);
    check("load_16 [4] zext",     b16[2], 0x0000AABBu);
    check("load_16 [6] zext",     b16[3], 0x0000CCDDu);
    check("load_8  [4] zext",     b8[4],  0x000000AAu);
    check("load_8  [7] zext",     b8[7],  0x000000DDu);

    /* 3. Unaligned 16-bit load & byte/half store round-trip */
    volatile uint16_t *unaligned16 = (volatile uint16_t *)(b8 + 1);
    check("load_16 [1] unalign",  *unaligned16, 0x00003456u);

    b8[8]  = 0xDEu;
    b8[9]  = 0xADu;
    b16[5] = 0xBEEFu;
    check("store_8/16 -> load_32", b32[2], 0xDEADBEEFu);

    /* 4. MMIO probe still works through merged 32-bit read port */
    uint32_t semi_magic = *(volatile uint32_t *)0xFFFF0000u;
    uint32_t rt_magic   = *(volatile uint32_t *)0xFFFF0020u;
    check("MMIO semihost MAGIC",  semi_magic, 0x4D4F4453u);
    check("MMIO mmiort MAGIC",    rt_magic,   0x54524354u);

    unsigned r = row_idx + 1;
    put_str(r, 2, "SUMMARY: PASS=");
    put_hex32(r, 16, pass_cnt);
    put_str(r, 28, "FAIL=");
    put_hex32(r, 33, fail_cnt);
    if (fail_cnt == 0) {
        put_str(r, 46, "ALL TESTS PASSED!");
    } else {
        put_str(r, 46, "SOME TESTS FAILED!");
    }

    return (int)fail_cnt;
}
