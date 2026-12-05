// #include "math.h"
#include "types.h"
void udivmod(uint32_t n, uint32_t d,
             uint32_t *quot, uint32_t *rem)
{
    // copied from UCSB CS16 w/ Kevin Burk
    uint32_t q = 0;
    uint32_t r = 0;

    for (int i = 31; i >= 0; i--)
    {
        r <<= 1;
        r |= (n >> i) & 1;

        if (r >= d)
        {
            r -= d;
            q |= (1u << i);
        }
    }

    if (quot)
        *quot = q;
    if (rem)
        *rem = r;
}

uint32_t math_div(uint32_t num, uint32_t den)
{
    uint32_t quot, rem;
    udivmod(num, den, &quot, &rem);
    return quot;
}
uint32_t math_mod(uint32_t num, uint32_t den)
{
    uint32_t quot, rem;
    udivmod(num, den, &quot, &rem);
    return rem;
}

/*
 * The compiler's division helpers (__aeabi_uidiv, __aeabi_idiv, __divsi3,
 * 64-bit division, soft-float doubles, ...) come from libgcc, linked into
 * every Pi binary (scripts/Makefile.ld). They used to be defined here, but
 * these versions treated signed operands as unsigned (-7 / 2 was wrong) and
 * clashed with libgcc once Lua needed the rest of it.
 */
