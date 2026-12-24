#include <stdint.h>
#include "symphony.h"

/* ASCII8 screen: 96 x 40. Uses only shifts/masks for display so broken div/mul
 * cannot hide behind broken decimal printing. */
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

/* Volatile wrappers prevent compile-time constant folding. */
static volatile uint32_t va, vb;

static uint32_t hw_mul(uint32_t a, uint32_t b) { va = a; vb = b; return va * vb; }
static uint32_t hw_div(uint32_t a, uint32_t b) { va = a; vb = b; return va / vb; }
static uint32_t hw_mod(uint32_t a, uint32_t b) { va = a; vb = b; return va % vb; }

static unsigned row_idx = 3;
static uint32_t pass_cnt = 0;
static uint32_t fail_cnt = 0;

static void check(const char *label, uint32_t got, uint32_t expect) {
    unsigned r = row_idx++;
    put_str(r, 2, label);
    put_str(r, 24, "GOT=");
    put_hex32(r, 28, got);
    put_str(r, 40, "EXP=");
    put_hex32(r, 44, expect);
    if (got == expect) {
        put_str(r, 56, "[PASS]");
        pass_cnt++;
    } else {
        put_str(r, 56, "[FAIL]");
        fail_cnt++;
    }
}

int main(void) {
    symphony_screen(0, SYMPHONY_ASCII8);
    symphony_screen(1, (uintptr_t)fb);
    symphony_screen(2, 0x00ffffffu);
    symphony_screen(3, 0x00000000u);

    put_str(1, 2, "=== SYMPHONY MUL / DIV / MOD HARDWARE TEST ===");

    /* MUL tests */
    check("MUL 6 * 7",          hw_mul(6u, 7u),               42u);
    check("MUL 400 * 1000000",  hw_mul(400u, 1000000u),       400000000u);
    check("MUL 0x10001 * 0x10", hw_mul(0x10001u, 0x10u),      0x100010u);
    check("MUL 0xFFFF * 0xFFFF",hw_mul(0xFFFFu, 0xFFFFu),     0xFFFE0001u);

    /* DIV tests (unsigned) */
    check("DIV 42 / 7",         hw_div(42u, 7u),              6u);
    check("DIV 123456 / 10",    hw_div(123456u, 10u),         12345u);
    check("DIV 86400 / 3600",   hw_div(86400u, 3600u),        24u);
    check("DIV 1797701638 / 10",hw_div(1797701638u, 10u),     179770163u);
    check("DIV 0xFFFFFFFF / 10",hw_div(0xFFFFFFFFu, 10u),     429496729u);
    check("DIV 7 / 10",         hw_div(7u, 10u),              0u);

    /* MOD tests (unsigned) */
    check("MOD 42 % 7",         hw_mod(42u, 7u),              0u);
    check("MOD 123456 % 10",    hw_mod(123456u, 10u),         6u);
    check("MOD 1797701638 % 10",hw_mod(1797701638u, 10u),     8u);
    check("MOD 3661 % 60",      hw_mod(3661u, 60u),           1u);
    check("MOD 0xFFFFFFFF % 10",hw_mod(0xFFFFFFFFu, 10u),     5u);
    check("MOD 7 % 10",         hw_mod(7u, 10u),              7u);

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
