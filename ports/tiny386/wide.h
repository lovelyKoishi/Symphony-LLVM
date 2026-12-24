#ifndef TINY386_WIDE_H
#define TINY386_WIDE_H

/* x86 dword multiply writes a pair of 32-bit registers. */
static u32 multiply_high(u32 a, u32 b)
{
    u32 low = (a & 0xffff) * (b & 0xffff);
    u32 middle = (a >> 16) * (b & 0xffff) + (low >> 16);
    u32 carry = (a & 0xffff) * (b >> 16) + (middle & 0xffff);
    return (a >> 16) * (b >> 16) + (middle >> 16) + (carry >> 16);
}

static u32 signed_multiply_high(u32 a, u32 b)
{
    u32 high = multiply_high(a, b);
    if (a >> 31)
        high -= b;
    if (b >> 31)
        high -= a;
    return high;
}

/* The quotient fits one word exactly when the high word is below divisor. */
static bool divide_words(u32 high, u32 low, u32 divisor, u32 *quotient, u32 *remainder)
{
    if (high >= divisor)
        return false;

    for (unsigned bit = 0; bit < 32; ++bit) {
        bool carry = high >> 31;
        high = (high << 1) | (low >> 31);
        low <<= 1;
        if (carry || high >= divisor) {
            high -= divisor;
            low |= 1;
        }
    }
    *quotient = low;
    *remainder = high;
    return true;
}

static bool signed_divide_words(u32 high, u32 low, u32 divisor, u32 *quotient, u32 *remainder)
{
    bool negative_dividend = high >> 31;
    bool negative_divisor = divisor >> 31;
    if (negative_dividend) {
        high = ~high + (low == 0);
        low = 0u - low;
    }
    if (negative_divisor)
        divisor = 0u - divisor;

    u32 q, r;
    if (!divide_words(high, low, divisor, &q, &r))
        return false;
    bool negative_quotient = negative_dividend != negative_divisor;
    if (q > (negative_quotient ? 0x80000000u : 0x7fffffffu))
        return false;
    *quotient = negative_quotient ? 0u - q : q;
    *remainder = negative_dividend ? 0u - r : r;
    return true;
}

#endif
