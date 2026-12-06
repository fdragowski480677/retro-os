/* pokeypoly.h - POKEY's 9/17-bit polynomial counter: RANDOM, and noise.
 *
 * A 17-bit shift register moves right by one bit every cycle; what comes in
 * on the left is the XOR of two of its bits, bit 0 and 5. The 9-bit
 * counter is the upper half: bits 8 and 13 are used instead. RANDOM shows
 * bits 8-15. In the initialization mode ones are shifted in.
 *
 * Nobody looks at most of the states, so poly_run() makes up for the
 * cycles since the last look, 12 (4) at a time: that many new bits depend
 * only on bits which are in the register already. */
#ifndef POKEYPOLY_H
#define POKEYPOLY_H
#include <stdint.h>

struct poly {
    uint32_t v;             /* the register ... */
    uint32_t t;             /* ... in this cycle */
};

#define POLY_INIT 0x1FFFFu

static inline void poly_run(struct poly *p, uint32_t now, int init, int nine)
{
    uint32_t n = now - p->t, v = p->v;
    p->t = now;
    if (init) {
        v = n < 17 ? v >> n | (POLY_INIT & ~(POLY_INIT >> n)) : POLY_INIT;
    } else if (nine) {
        if (n >= 1022)
            n = 511 + n % 511;          /* long enough to refill the lower half */
        for (; n >= 4; n -= 4)
            v = v >> 4 | ((v >> 8 ^ v >> 13) & 15) << 13;
        v = v >> n | ((v >> 8 ^ v >> 13) & ((1u << n) - 1)) << (17 - n);
    } else {
        if (n >= 131071)
            n %= 131071;
        for (; n >= 12; n -= 12)
            v = v >> 12 | ((v ^ v >> 5) & 0xFFF) << 5;
        v = v >> n | ((v ^ v >> 5) & ((1u << n) - 1)) << (17 - n);
    }
    p->v = v;
}

#endif
