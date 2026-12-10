/* bmem.c - Atari BASIC's memory: tables that grow and shrink in place.
 *
 * Everything sits in the Atari memory between LOMEM and BMEMTOP, in this
 * order: token buffer, variable names, variable values, program lines,
 * strings/arrays, runtime stack. Making room in one table moves all the
 * tables above it, and their zero-page pointers, up - just like Atari
 * BASIC's "expand" routine.
 */
#include "basic.h"
#include "atari.h"
#include "lib.h"

/* The pointers in memory order. */
static const uint8_t ptrs[] = { VNTP, VNTD, VVTP, STMTAB, STMCUR, STARP, RUNSTK, BMEMTOP };
#define NPTRS (int)sizeof ptrs

uint16_t bptr(int zp)            { return peekw((uint16_t)zp); }
void set_bptr(int zp, uint16_t v) { pokew_raw((uint16_t)zp, v); }

static int ptr_index(int zp)
{
    for (int i = 0; i < NPTRS; i++)
        if (ptrs[i] == zp)
            return i;
    return NPTRS;
}

/* Screen memory must stay above BASIC: the OS checks APPMHI. */
static void update_appmhi(void)
{
    pokew_raw(APPMHI, bptr(BMEMTOP));
}

/* Insert n bytes at `at`. Pointers from first_zp on move up; STMCUR
 * moves too if it is at or above `at`. */
void bmem_expand(uint16_t at, unsigned n, int first_zp)
{
    uint16_t top = bptr(BMEMTOP);
    if ((uint32_t)top + n > peekw(MEMTOP))
        basic_throw(E_MEMORY);
    memmove(vmem + at + n, vmem + at, (size_t)(top - at));
    int first = ptr_index(first_zp);
    for (int i = 0; i < NPTRS; i++) {
        uint16_t v = bptr(ptrs[i]);
        if (i >= first || (ptrs[i] == STMCUR && v >= at))
            set_bptr(ptrs[i], (uint16_t)(v + n));
    }
    update_appmhi();
}

void bmem_contract(uint16_t at, unsigned n, int first_zp)
{
    uint16_t top = bptr(BMEMTOP);
    memmove(vmem + at, vmem + at + n, (size_t)(top - at - n));
    int first = ptr_index(first_zp);
    for (int i = 0; i < NPTRS; i++) {
        uint16_t v = bptr(ptrs[i]);
        if (i >= first || (ptrs[i] == STMCUR && v > at))
            set_bptr(ptrs[i], (uint16_t)(v - n));
    }
    update_appmhi();
}

/* NEW: no variables, no program - only an empty direct-mode line. */
void bmem_new(void)
{
    uint16_t lomem = peekw(MEMLO);
    uint16_t vnt = (uint16_t)(lomem + 256);     /* after the token buffer */
    set_bptr(LOMEM, lomem);
    set_bptr(VNTP, vnt);
    vmem[vnt] = 0;                              /* end of the name table */
    set_bptr(VNTD, vnt);
    set_bptr(VVTP, (uint16_t)(vnt + 1));
    uint16_t st = (uint16_t)(vnt + 1);
    set_bptr(STMTAB, st);
    set_bptr(STMCUR, st);
    vmem[st] = DIRECT_LINE & 0xFF;              /* line 32768, 3 bytes long */
    vmem[st + 1] = DIRECT_LINE >> 8;
    vmem[st + 2] = 3;
    set_bptr(STARP, (uint16_t)(st + 3));
    set_bptr(RUNSTK, (uint16_t)(st + 3));
    set_bptr(BMEMTOP, (uint16_t)(st + 3));
    update_appmhi();
}

/* CLR: numbers become 0, strings and arrays are un-DIMensioned, and the
 * string/array area and the runtime stack are freed. Names are kept. */
void bmem_clr(void)
{
    int n = var_count();
    for (int i = 0; i < n; i++) {
        uint16_t e = var_entry(i);
        vmem[e] &= 0xFE;
        memset(vmem + e + 2, 0, 6);
    }
    uint16_t starp = bptr(STARP);
    set_bptr(RUNSTK, starp);
    set_bptr(BMEMTOP, starp);
    update_appmhi();
}

/* ---- variables ---------------------------------------------------------- */

int var_count(void)
{
    return (bptr(STMTAB) - bptr(VVTP)) / 8;
}

uint16_t var_entry(int index)
{
    return (uint16_t)(bptr(VVTP) + 8 * index);
}

uint16_t var_name(int index, int *len)
{
    uint16_t p = bptr(VNTP);
    for (int i = 0; i < index; i++)
        while (!(vmem[p++] & 0x80))
            ;
    uint16_t start = p;
    while (!(vmem[p++] & 0x80))
        ;
    *len = p - start;
    return start;
}

int var_find(const uint8_t *name, int len)
{
    uint16_t p = bptr(VNTP), end = bptr(VNTD);
    for (int index = 0; p < end; index++) {
        int i = 0, match = 1;
        for (;;) {
            uint8_t c = vmem[p++];
            if (i >= len || (c & 0x7F) != name[i])
                match = 0;
            i++;
            if (c & 0x80)
                break;
        }
        if (match && i == len)
            return index;
    }
    return -1;
}

int var_add(const uint8_t *name, int len)
{
    int index = var_count();
    if (index >= 128)
        basic_throw(E_VARS);
    uint16_t at = bptr(VNTD);
    bmem_expand(at, (unsigned)len, VNTD);
    for (int i = 0; i < len; i++)
        vmem[at + i] = name[i];
    vmem[at + len - 1] |= 0x80;

    uint16_t e = bptr(STMTAB);
    bmem_expand(e, 8, STMTAB);
    memset(vmem + e, 0, 8);
    uint8_t last = name[len - 1];
    vmem[e] = last == '$' ? 0x80 : last == '(' ? 0x40 : 0x00;
    vmem[e + 1] = (uint8_t)index;
    return index;
}

/* ---- program lines -------------------------------------------------------- */

uint16_t line_find(unsigned number, int *exact)
{
    uint16_t p = bptr(STMTAB);
    basic_cost(C_SEARCH, 1);
    for (;;) {
        unsigned n = peekw(p);
        if (n >= number) {
            *exact = n == number;
            return p;
        }
        basic_cost(C_LINE, 1);
        p = (uint16_t)(p + vmem[p + 2]);
    }
}

void line_store(const uint8_t *tokens, int len)
{
    unsigned number = (unsigned)(tokens[0] | tokens[1] << 8);
    int exact;
    uint16_t at = line_find(number, &exact);
    if (exact) {
        int old = vmem[at + 2];
        if (len > old)
            bmem_expand((uint16_t)(at + old), (unsigned)(len - old), STARP);
        else if (len < old)
            bmem_contract((uint16_t)(at + len), (unsigned)(old - len), STARP);
    } else {
        bmem_expand(at, (unsigned)len, STARP);
    }
    memmove(vmem + at, tokens, (size_t)len);
}

void line_delete(unsigned number)
{
    int exact;
    uint16_t at = line_find(number, &exact);
    if (exact)
        bmem_contract(at, vmem[at + 2], STARP);
}

/* ---- runtime stack: GOSUB (4 bytes) and FOR (16 bytes) entries ------------
 * The 4-byte header is on top: [0 = GOSUB | $80+variable = FOR]
 * [line number lo][hi][offset of the statement to continue with]. */

void rs_push(const uint8_t *data, int len)
{
    uint16_t at = bptr(BMEMTOP);
    bmem_expand(at, (unsigned)len, BMEMTOP);
    memcpy(vmem + at, data, (size_t)len);
}

int rs_top(uint8_t *hdr)
{
    uint16_t top = bptr(BMEMTOP);
    if (top <= bptr(RUNSTK))
        return 0;
    memcpy(hdr, vmem + top - 4, 4);
    return hdr[0] ? 16 : 4;
}

void rs_pop(int len)
{
    uint16_t top = bptr(BMEMTOP);
    bmem_contract((uint16_t)(top - len), (unsigned)len, BMEMTOP);
}
