/* bcost.c - how long Atari BASIC takes on a real 65XE.
 *
 * BASIC here is C code in a trap, so it would finish in no time. Instead,
 * everything it does adds its real cost, in machine cycles, to a pending
 * total, and the run loop lets that many cycles pass after each statement
 * (see execute() in bexec.c). The picture, the interrupts and the sound
 * go on meanwhile, so a loop that takes two seconds really takes two.
 *
 * This table is the only place with numbers. The costs are what the
 * original interpreter and its math pack spend, found by counting the
 * work in their routines (a floating point add shifts and adds ten BCD
 * digits, a multiply does that ten times over, SIN, LOG and EXP are
 * polynomials). They are CPU cycles: the machine adds the cycles ANTIC
 * steals, about half as many again in GRAPHICS 0. Calibration point:
 * FOR I=1 TO 1000:NEXT I takes about 2.2 s, 110 frames (host/test.sh
 * checks it).
 */
#include "basic.h"

static const uint16_t cost[C_COUNT] = {
    [C_STMT]    = 220,      /* fetch the token, find its routine, check BREAK */
    [C_CONST]   = 80,      /* a number in the program, onto the argument stack */
    [C_VAR]     = 130,      /* find a variable's value, onto the argument stack */
    [C_STORE]   = 110,      /* FST0R into a variable */
    [C_INDEX]   = 440,      /* an array subscript: FPI, range check, address */
    [C_FPI]     = 210,      /* floating point to integer */
    [C_IFP]     = 190,      /* integer to floating point */
    [C_ADD]     = 980,     /* FADD, FSUB */
    [C_MUL]     = 2200,
    [C_DIV]     = 3150,
    [C_POW]     = 27500,    /* LOG and EXP10 and a multiply */
    [C_CMP]     = 1000,     /* subtract, then look at the sign */
    [C_LOGIC]   = 170,
    [C_NEG]     = 90,
    [C_SIN]     = 20000,
    [C_ATN]     = 21500,
    [C_EXP]     = 17500,
    [C_LOG]     = 16000,
    [C_SQR]     = 28000,    /* the original takes X^0.5 */
    [C_INT]     = 470,
    [C_RND]     = 1750,
    [C_FUNC]    = 300,      /* ABS, SGN, PEEK, LEN, ASC, FRE ... */
    [C_FASC]    = 2550,     /* number to text */
    [C_AFP]     = 2800,     /* text to number */
    [C_LINE]    = 26,       /* each line passed while searching for a line number */
    [C_SEARCH]  = 220,      /* starting such a search */
    [C_STRBYTE] = 11,       /* moving or comparing one character of a string */
    [C_STRING]  = 470,      /* a string operation: set up, check lengths */
    [C_PUTCHAR] = 1000,     /* one character through CIO to the screen */
    [C_IOPUT]   = 470,      /* ... to any other device */
    [C_POKE]    = 280,
    [C_PIXEL]   = 600,      /* PLOT; DRAWTO per pixel */
    [C_FILL]    = 1000,     /* fill, per pixel */
    [C_GRAPHICS] = 16000,   /* open a mode and clear the screen */
    [C_CIO]     = 740,     /* OPEN, CLOSE, GET, PUT ... the call itself */
    [C_FRAME]   = 300,      /* FOR: build the run stack entry */
};

static uint32_t pending;

void basic_cost(int what, unsigned n)
{
    pending += (uint32_t)cost[what] * n;
}

void basic_cost_char(int iocb)
{
    pending += cost[iocb == 0 ? C_PUTCHAR : C_IOPUT];
}

uint32_t basic_cost_take(void)
{
    uint32_t c = pending;
    pending = 0;
    return c;
}
