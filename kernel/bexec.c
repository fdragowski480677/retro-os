/* bexec.c - running Atari BASIC: the READY loop and all statements.
 *
 * Messages are Atari BASIC's:   READY  (with an empty line before it)
 *   ERROR-   11 AT LINE 20      STOPPED AT LINE 30
 *   ERROR-   10 PRIMT "HI"      (syntax error, bad spot in inverse video)
 * After an error or STOP no READY is printed - just like the real thing.
 */
#include "basic.h"
#include "atari.h"
#include "arch.h"
#include "cio.h"
#include "cpu6502.h"
#include "editor.h"
#include "kjmp.h"
#include "machine.h"
#include "memmap.h"
#include "selftest.h"
#include "diskmenu.h"
#include "pack.h"
#include "sound.h"
#include "lib.h"

#define END_PROGRAM 0x100           /* END, or ran off the last line: READY */
#define STOP_QUIET  0x101           /* NEW, LOAD, ENTER...: READY */
#define NO_TRAP     0x8000u
#define RADFLG      0xFB

static kjmp_buf err_jmp;
static uint16_t line_addr;          /* line being executed */
static unsigned stmt_off, next_off; /* offsets of this and the next statement */
static int jumped;
static unsigned trap_line = NO_TRAP;
static unsigned data_line, data_off;/* READ: line number, offset into that line */
static uint8_t plot_color;
static unsigned print_col;
static uint8_t inbuf[128];

void basic_throw(int err)
{
    klongjmp(err_jmp, err);
}

/* ---- output ----------------------------------------------------------------- */

void bout(int iocb, uint8_t c)
{
    basic_cost_char(iocb);
    int e = cio_put(iocb, c);
    if (e)
        basic_throw(e);
    print_col++;
}

void bout_str(int iocb, const char *s)
{
    while (*s)
        bout(iocb, (uint8_t)*s++);
}

static void bout_num(int iocb, const fp_t *v)
{
    char buf[16];
    fp_format(v, buf);
    basic_cost(C_FASC, 1);
    bout_str(iocb, buf);
}

/* messages go to the screen and never throw */
static void msg(const char *s)
{
    while (*s) {
        basic_cost_char(0);
        cio_put(0, (uint8_t)*s++);
    }
}

static void msg_num(unsigned n)
{
    char buf[16];
    fp_t v;
    fp_from_uint(&v, n);
    fp_format(&v, buf);
    msg(buf);
}

static void msg_eol(void)   { cio_put(0, A_EOL); }

static void print_ready(void)
{
    msg_eol();
    msg("READY");
    msg_eol();
}

static void report(int code, unsigned line)
{
    msg_eol();
    if (code == E_BREAK) {
        msg("STOPPED");
    } else {
        msg("ERROR-   ");
        msg_num((unsigned)code);
    }
    if (line < DIRECT_LINE) {
        msg(" AT LINE ");
        msg_num(line);
    }
    msg_eol();
}

/* ---- helpers ------------------------------------------------------------------ */

static int at_end(void)    { return vmem[tp] == T_EOS || vmem[tp] == T_EOL; }

static unsigned current_line(void) { return peekw(line_addr); }

static uint16_t find_line(unsigned number, int err)
{
    int exact;
    uint16_t a = line_find(number, &exact);
    if (!exact)
        basic_throw(err);
    return a;
}

static void goto_line(unsigned number)
{
    if (number >= DIRECT_LINE)
        basic_throw(E_LINE32K);
    line_addr = find_line(number, E_NOLINE);
    stmt_off = 3;
    jumped = 1;
}

static int iocb_number(void)               /* after T_HASH */
{
    unsigned n = eval_int();
    if (n > 7)
        basic_throw(E_DEVNUM);
    return (int)n;
}

/* The IOCB of every statement except PRINT and INPUT: #0 belongs to the editor */
static int iocb_channel(void)
{
    int n = iocb_number();
    if (n == 0)
        basic_throw(E_DEVNUM);
    return n;
}

static void io(int err)
{
    if (err)
        basic_throw(err);
}

static void close_channels(void)
{
    for (int n = 1; n < 8; n++)
        cio_close(n);
}

static void comma(void)
{
    expect(T_COMMA);
}

/* Assign raw characters to a string variable (INPUT, READ). */
static void set_string(int var, const uint8_t *src, unsigned n)
{
    uint16_t e = var_entry(var);
    if (!(vmem[e] & 1))
        basic_throw(E_DIM);
    unsigned dim = peekw((uint16_t)(e + 6));
    if (n > dim)
        n = dim;
    basic_cost(C_STRING, 1);
    basic_cost(C_STRBYTE, n);
    memmove(vmem + bptr(STARP) + peekw((uint16_t)(e + 2)), src, n);
    pokew_raw((uint16_t)(e + 4), (uint16_t)n);
}

/* LET A$=..., A$(I)=..., A$(I,J)=... */
static void let_string(void)
{
    int var = vmem[tp] & 0x7F;
    tp++;
    uint16_t e = var_entry(var);
    if (!(vmem[e] & 1))
        basic_throw(E_DIM);
    unsigned dim = peekw((uint16_t)(e + 6)), cur = peekw((uint16_t)(e + 4));
    unsigned start = 1, end = dim;
    int form = 0;
    if (vmem[tp] == T_SLPAR) {
        tp++;
        start = eval_int();
        form = 1;
        if (vmem[tp] == T_ACOMMA) {
            tp++;
            end = eval_int();
            form = 2;
        }
        expect(T_RPAR);
    }
    if (start == 0 || start > dim || end > dim || start > end)
        basic_throw(E_STRLEN);
    expect(T_SASSIGN);
    bstr_t s = eval_str();
    unsigned room = end - start + 1, n = s.len < room ? s.len : room;
    uint16_t base = (uint16_t)(bptr(STARP) + peekw((uint16_t)(e + 2)));
    basic_cost(C_STRING, 1);
    basic_cost(C_STRBYTE, n);
    memmove(vmem + base + start - 1, vmem + s.addr, n);
    unsigned len = start - 1 + n;
    if (form == 2 && len < cur)
        len = cur;
    pokew_raw((uint16_t)(e + 4), (uint16_t)len);
}

static void let_number(void)
{
    uint16_t a = eval_numvar_addr(0);
    expect(T_ASSIGN);
    fp_t v = eval_num();
    basic_cost(C_STORE, 1);
    fp_store(a, &v);
}

static void store_uint(unsigned value)     /* into the numeric variable at tp */
{
    uint16_t a = eval_numvar_addr(0);
    fp_t v;
    fp_from_uint(&v, value);
    basic_cost(C_IFP, 1);
    basic_cost(C_STORE, 1);
    fp_store(a, &v);
}

/* ---- statements ------------------------------------------------------------- */

static void st_print(int iocb)
{
    if (vmem[tp] == T_HASH) {
        tp++;
        iocb = iocb_number();               /* a comma after it is a tab, as anywhere */
    }
    print_col = 0;
    int dangling = 0;
    while (!at_end()) {
        int t = vmem[tp];
        if (t == T_COMMA) {                 /* next 10-column stop, 2 spaces minimum */
            tp++;
            unsigned w = vmem[PTABW] ? vmem[PTABW] : 10;
            bout(iocb, ' ');
            do
                bout(iocb, ' ');
            while (print_col % w);
            dangling = 1;
            continue;
        }
        if (t == T_SEMI) {
            tp++;
            dangling = 1;
            continue;
        }
        dangling = 0;
        fp_t v;
        bstr_t s;
        if (eval_any(&v, &s)) {
            for (unsigned i = 0; i < s.len; i++)
                bout(iocb, vmem[s.addr + i]);
        } else {
            bout_num(iocb, &v);
        }
    }
    if (!dangling)
        bout(iocb, A_EOL);
}

static void st_input(void)
{
    int iocb = 0, len = 0, pos = 0, have = 0;
    if (vmem[tp] == T_HASH) {
        tp++;
        iocb = iocb_number();
        if (vmem[tp] == T_COMMA || vmem[tp] == T_SEMI)
            tp++;
    }
    while (!at_end()) {
        if (vmem[tp] == T_COMMA) {
            tp++;
            continue;
        }
        if (!have) {
            if (iocb == 0)
                io(cio_put(0, '?'));
            io(cio_get_record(iocb, inbuf, 120, &len));
            pos = 0;
            have = 1;
        }
        if (token_starts_string()) {        /* a string takes the whole line */
            int var = vmem[tp] & 0x7F;
            tp++;
            set_string(var, inbuf + pos, (unsigned)(len - pos));
            have = 0;
            continue;
        }
        uint16_t a = eval_numvar_addr(0);
        fp_t v;
        int p = pos;
        basic_cost(C_AFP, 1);
        if (fp_parse(inbuf, len, &p, &v, 1) != 0)
            basic_throw(E_INPUT);
        while (p < len && inbuf[p] == ' ')
            p++;
        if (p < len && inbuf[p] != ',')
            basic_throw(E_INPUT);
        fp_store(a, &v);
        if (p < len)
            pos = p + 1;
        else
            have = 0;
    }
}

/* Find the next DATA item: its line and the address where it starts. */
static int next_data(uint16_t *line_out, uint16_t *start)
{
    int exact;
    uint16_t line = line_find(data_line, &exact);
    unsigned off = exact ? data_off : 0;
    for (;;) {
        unsigned num = peekw(line), len = vmem[line + 2];
        if (num >= DIRECT_LINE)
            return 0;
        if (off) {
            *line_out = line;
            *start = (uint16_t)(line + off);
            return 1;
        }
        for (unsigned s = 3; s < len; s = vmem[line + s]) {
            if (vmem[line + s + 1] == S_DATA) {
                data_line = num;
                *line_out = line;
                *start = (uint16_t)(line + s + 2);
                return 1;
            }
        }
        line = (uint16_t)(line + len);
    }
}

static void st_read(void)
{
    while (!at_end()) {
        if (vmem[tp] == T_COMMA) {
            tp++;
            continue;
        }
        uint16_t line, p;
        if (!next_data(&line, &p))
            basic_throw(E_DATA);
        uint16_t q = p;
        while (vmem[q] != ',' && vmem[q] != 0x9B)
            q++;
        if (token_starts_string()) {
            int var = vmem[tp] & 0x7F;
            tp++;
            set_string(var, vmem + p, (unsigned)(q - p));
        } else {
            uint16_t a = eval_numvar_addr(0);
            fp_t v;
            int i = 0;
            basic_cost(C_AFP, 1);
            basic_cost(C_STORE, 1);
            if (fp_parse(vmem + p, q - p, &i, &v, 1) != 0)
                basic_throw(E_INPUT);
            fp_store(a, &v);
        }
        if (vmem[q] == ',') {
            data_line = peekw(line);
            data_off = (unsigned)(q + 1 - line);
        } else {
            data_line = peekw(line) + 1;
            data_off = 0;
        }
    }
}

static void st_if(void)
{
    fp_t c = eval_num();
    expect(T_THEN);
    if (fp_is_zero(&c)) {                   /* false: skip the rest of the LINE */
        stmt_off = vmem[line_addr + 2];
        jumped = 1;
        return;
    }
    if (vmem[tp] == T_NUM) {
        fp_t n = fp_load((uint16_t)(tp + 1));
        unsigned u;
        if (fp_fpi(&n, &u))
            basic_throw(E_VALUE);
        goto_line(u);
    }
}

static void st_for(void)
{
    int var = vmem[tp] & 0x7F;
    uint16_t a = eval_numvar_addr(0);
    expect(T_ASSIGN);
    fp_t start = eval_num(), limit, step;
    basic_cost(C_STORE, 1);
    basic_cost(C_FRAME, 1);
    fp_store(a, &start);
    expect(T_TO);
    limit = eval_num();
    fp_from_uint(&step, 1);
    if (vmem[tp] == T_STEP) {
        tp++;
        step = eval_num();
    }
    /* an older FOR for the same variable goes, with everything above it */
    uint16_t p = bptr(BMEMTOP), base = bptr(RUNSTK);
    while (p > base) {
        uint8_t h = vmem[p - 4];
        if (h == 0)
            break;
        if ((h & 0x7F) == var) {
            bmem_contract((uint16_t)(p - 16), (unsigned)(bptr(BMEMTOP) - (p - 16)), BMEMTOP);
            break;
        }
        p = (uint16_t)(p - 16);
    }
    uint8_t e[16];
    unsigned line = current_line();
    memcpy(e, limit.b, 6);
    memcpy(e + 6, step.b, 6);
    e[12] = (uint8_t)(0x80 | var);
    e[13] = (uint8_t)line;
    e[14] = (uint8_t)(line >> 8);
    e[15] = (uint8_t)next_off;
    rs_push(e, 16);
}

static void st_next(void)
{
    int var = vmem[tp] & 0x7F;
    tp++;
    uint8_t h[4];
    for (;;) {
        int n = rs_top(h);
        if (!n || h[0] == 0)
            basic_throw(E_NOFOR);
        if ((h[0] & 0x7F) == var)
            break;
        rs_pop(16);
    }
    uint16_t entry = (uint16_t)(bptr(BMEMTOP) - 16), a = (uint16_t)(var_entry(var) + 2);
    fp_t limit = fp_load(entry), step = fp_load((uint16_t)(entry + 6)), v = fp_load(a);
    basic_cost(C_VAR, 1);
    basic_cost(C_ADD, 1);
    basic_cost(C_STORE, 1);
    basic_cost(C_CMP, 1);
    if (fp_add(&v, &v, &step))
        basic_throw(E_FP);
    fp_store(a, &v);
    int done = fp_is_neg(&step) ? fp_cmp(&v, &limit) < 0 : fp_cmp(&v, &limit) > 0;
    if (done) {
        rs_pop(16);
        return;
    }
    line_addr = find_line((unsigned)(h[1] | h[2] << 8), E_GONE);
    stmt_off = h[3];
    jumped = 1;
}

static void gosub(unsigned target)
{
    if (target >= DIRECT_LINE)
        basic_throw(E_LINE32K);
    uint16_t dest = find_line(target, E_NOLINE);
    unsigned line = current_line();
    uint8_t e[4] = { 0, (uint8_t)line, (uint8_t)(line >> 8), (uint8_t)next_off };
    basic_cost(C_FRAME, 1);
    rs_push(e, 4);
    line_addr = dest;
    stmt_off = 3;
    jumped = 1;
}

static void st_return(void)
{
    uint8_t h[4];
    for (;;) {
        int n = rs_top(h);
        if (!n)
            basic_throw(E_RETURN);
        if (h[0] == 0)
            break;
        rs_pop(16);
    }
    rs_pop(4);
    line_addr = find_line((unsigned)(h[1] | h[2] << 8), E_GONE);
    stmt_off = h[3];
    jumped = 1;
}

static void st_on(void)
{
    fp_t v = eval_num();
    unsigned n;
    if (fp_fpi(&v, &n) || n > 255)
        basic_throw(E_VALUE);
    int kind = vmem[tp++];
    unsigned target = 0, i = 1;
    int found = 0;
    for (;;) {
        unsigned t = eval_int();
        if (i == n) {
            target = t;
            found = 1;
        }
        if (vmem[tp] != T_COMMA)
            break;
        tp++;
        i++;
    }
    if (!found)
        return;                             /* out of range: carry on */
    if (kind == T_GOSUB)
        gosub(target);
    else
        goto_line(target);
}

static void st_dim(void)
{
    while (!at_end()) {
        if (vmem[tp] == T_COMMA) {
            tp++;
            continue;
        }
        int var = vmem[tp++] & 0x7F;
        uint16_t e = var_entry(var);
        int is_string = vmem[tp] == T_DSLPAR;
        tp++;
        unsigned d1 = eval_int(), d2 = 0;
        if (!is_string && vmem[tp] == T_ACOMMA) {
            tp++;
            d2 = eval_int();
        }
        expect(T_RPAR);
        if (vmem[e] & 1)
            basic_throw(E_DIM);
        uint32_t size = is_string ? d1 : (uint32_t)(d1 + 1) * (d2 + 1) * 6;
        if (is_string && d1 == 0)
            basic_throw(E_DIM);
        if (size > 0xFFFF)
            basic_throw(E_MEMORY);
        uint16_t at = bptr(RUNSTK);
        bmem_expand(at, size, RUNSTK);
        basic_cost(C_STRBYTE, size);
        memset(vmem + at, 0, size);
        vmem[e] |= 1;
        pokew_raw((uint16_t)(e + 2), (uint16_t)(at - bptr(STARP)));
        if (is_string) {
            pokew_raw((uint16_t)(e + 4), 0);
            pokew_raw((uint16_t)(e + 6), (uint16_t)d1);
        } else {
            pokew_raw((uint16_t)(e + 4), (uint16_t)(d1 + 1));
            pokew_raw((uint16_t)(e + 6), (uint16_t)(d2 + 1));
        }
    }
}

static void spec_of(bstr_t *s)
{
    *s = eval_str();
}

static void open_7(const uint8_t *spec, int len, uint8_t aux1)
{
    cio_close(7);
    io(cio_open(7, aux1, 0, spec, len));
}

static void st_list(void)
{
    int iocb = 0;
    unsigned from = 0, to = DIRECT_LINE - 1;
    if (!at_end() && token_starts_string()) {
        bstr_t s;
        spec_of(&s);
        open_7(vmem + s.addr, s.len, 8);
        iocb = 7;
        if (vmem[tp] == T_COMMA)
            tp++;
    }
    if (!at_end()) {
        from = to = eval_int();
        if (from >= DIRECT_LINE)
            basic_throw(E_LINE32K);
        if (vmem[tp] == T_COMMA) {
            tp++;
            to = eval_int();
        }
    }
    int exact;
    uint16_t l = line_find(from, &exact);
    while (peekw(l) <= to && peekw(l) < DIRECT_LINE) {
        if (vmem[BRKKEY] == 0) {
            vmem[BRKKEY] = 0x80;
            basic_throw(E_BREAK);
        }
        io(list_line(iocb, l));
        l = (uint16_t)(l + vmem[l + 2]);
    }
    if (iocb)
        cio_close(7);
}

/* SAVE format, as Atari BASIC: 7 words (LOMEM-relative pointers, the first
 * 0), then the memory from VNTP up to STARP. */
static void save_program(const uint8_t *spec, int len)
{
    open_7(spec, len, 8);
    uint16_t lomem = bptr(LOMEM);
    const int zps[7] = { LOMEM, VNTP, VNTD, VVTP, STMTAB, STMCUR, STARP };
    for (int i = 0; i < 7; i++) {
        uint16_t v = (uint16_t)(bptr(zps[i]) - lomem);
        io(cio_put(7, (uint8_t)v));
        io(cio_put(7, (uint8_t)(v >> 8)));
    }
    for (uint16_t a = bptr(VNTP); a < bptr(STARP); a++)
        io(cio_put(7, vmem[a]));
    cio_close(7);
}

static void load_program(const uint8_t *spec, int len)
{
    open_7(spec, len, 4);
    uint16_t hdr[7], lomem = bptr(LOMEM);
    for (int i = 0; i < 7; i++) {
        uint8_t lo, hi;
        io(cio_get(7, &lo));
        io(cio_get(7, &hi));
        hdr[i] = (uint16_t)(lo | hi << 8);
    }
    if (hdr[0] != 0 || hdr[1] > hdr[6] || hdr[1] != 256)
        basic_throw(E_LOADFILE);
    if ((uint32_t)lomem + hdr[6] >= peekw(MEMTOP))
        basic_throw(E_LOADLONG);
    for (uint16_t a = (uint16_t)(lomem + hdr[1]); a < lomem + hdr[6]; a++) {
        int e = cio_get(7, &vmem[a]);
        if (e) {
            bmem_new();
            basic_throw(e == 136 ? E_LOADFILE : e);
        }
    }
    cio_close(7);
    const int zps[6] = { VNTP, VNTD, VVTP, STMTAB, STMCUR, STARP };
    for (int i = 0; i < 6; i++)
        set_bptr(zps[i], (uint16_t)(lomem + hdr[i + 1]));
    set_bptr(RUNSTK, bptr(STARP));
    set_bptr(BMEMTOP, bptr(STARP));
    bmem_clr();
    trap_line = NO_TRAP;
}

static void enter_file(const uint8_t *spec, int speclen)
{
    open_7(spec, speclen, 4);
    for (;;) {
        int len = 0, e = cio_get_record(7, inbuf, 120, &len);
        if (e == 136)
            break;
        io(e);
        if (!len)
            continue;
        unsigned num;
        int toklen;
        if (parse_line(inbuf, len, &num, &toklen) || num == DIRECT_LINE)
            continue;
        if (toklen == 3)
            line_delete(num);
        else
            line_store(vmem + bptr(LOMEM), toklen);
    }
    cio_close(7);
}

static void st_enter(void)
{
    bstr_t s;
    spec_of(&s);
    enter_file(vmem + s.addr, s.len);
    basic_throw(STOP_QUIET);
}

static void run_program(void)
{
    bmem_clr();
    trap_line = NO_TRAP;
    data_line = data_off = 0;
    close_channels();
    uint16_t first = bptr(STMTAB);
    if (peekw(first) >= DIRECT_LINE)
        basic_throw(END_PROGRAM);
    line_addr = first;
    stmt_off = 3;
    jumped = 1;
}

static void st_run(void)
{
    if (!at_end()) {
        bstr_t s;
        spec_of(&s);
        load_program(vmem + s.addr, s.len);
    }
    run_program();
}

/* DOS: the disk menu if the boot disk has files, else (no DOS booted)
 * the Self Test, like a 65XE without a disk drive. */
static void st_dos(void)
{
    if (vmem[BOOTQ] & 1)                    /* a DOS was booted: it takes over; */
        machine_rerun(peekw(DOSVEC));       /* its B command comes back to $A000 */
    if (!pack_count())
        selftest_run();
    char name[20];
    switch (disk_menu(name)) {
    case MENU_RUN_BAS:
        load_program((const uint8_t *)name, (int)strlen(name));
        run_program();
        return;
    case MENU_ENTER_LST:
        bmem_new();
        enter_file((const uint8_t *)name, (int)strlen(name));
        run_program();
        return;
    default:
        basic_throw(STOP_QUIET);
    }
}

static void position(void)
{
    unsigned x = eval_int();
    comma();
    unsigned y = eval_int();
    pokew_raw(COLCRS, (uint16_t)x);
    vmem[ROWCRS] = (uint8_t)y;
}

static void statement(uint8_t s)
{
    unsigned a, b, c, d;
    bstr_t spec;
    switch (s) {
    case S_REM:
    case S_DATA:
        break;
    case S_ERROR:
        basic_throw(E_GARBAGE);             /* a stored syntax-error line */
    case S_LET:
    case S_ILET:
        if (token_starts_string())
            let_string();
        else
            let_number();
        break;
    case S_PRINT:
    case S_QPRINT:
        st_print(0);
        break;
    case S_LPRINT:
        cio_close(7);
        io(cio_open(7, 8, 0, (const uint8_t *)"P:", 2));
        st_print(7);
        cio_close(7);
        break;
    case S_INPUT:    st_input(); break;
    case S_READ:     st_read(); break;
    case S_RESTORE:
        data_line = at_end() ? 0 : eval_int();
        if (data_line >= DIRECT_LINE)
            basic_throw(E_LINE32K);
        data_off = 0;
        break;
    case S_IF:       st_if(); break;
    case S_FOR:      st_for(); break;
    case S_NEXT:     st_next(); break;
    case S_GOTO:
    case S_GO_TO:    goto_line(eval_int()); break;
    case S_GOSUB:    gosub(eval_int()); break;
    case S_RETURN:   st_return(); break;
    case S_POP: {
        uint8_t h[4];
        int n = rs_top(h);
        if (n)
            rs_pop(n);
        break;
    }
    case S_ON:       st_on(); break;
    case S_TRAP:     trap_line = eval_int(); break;
    case S_END:
        close_channels();
        sound_reset();
        basic_throw(END_PROGRAM);
    case S_STOP:
        basic_throw(E_BREAK);
    case S_CONT: {
        unsigned stop = peekw(STOPLN);
        if (stop >= DIRECT_LINE)
            break;
        int exact;
        uint16_t l = line_find(stop + 1, &exact);
        if (peekw(l) >= DIRECT_LINE)
            break;
        line_addr = l;
        stmt_off = 3;
        jumped = 1;
        break;
    }
    case S_RUN:      st_run(); break;
    case S_NEW:
        bmem_new();
        trap_line = NO_TRAP;
        data_line = data_off = 0;
        basic_throw(STOP_QUIET);
    case S_CLR:      bmem_clr(); break;
    case S_DIM:
    case S_COM:      st_dim(); break;
    case S_LIST:     st_list(); break;
    case S_ENTER:    st_enter(); break;
    case S_SAVE:
        spec_of(&spec);
        save_program(vmem + spec.addr, spec.len);
        break;
    case S_LOAD:
        spec_of(&spec);
        load_program(vmem + spec.addr, spec.len);
        basic_throw(STOP_QUIET);
    case S_CSAVE:
        save_program((const uint8_t *)"C:", 2);
        break;
    case S_CLOAD:
        load_program((const uint8_t *)"C:", 2);
        basic_throw(STOP_QUIET);
    case S_POKE:
        a = eval_int();
        comma();
        b = eval_int();
        if (b > 255)
            basic_throw(E_VALUE);
        basic_cost(C_POKE, 1);
        bus_write((uint16_t)a, (uint8_t)b);
        break;
    case S_COLOR:
        a = eval_int();
        plot_color = (uint8_t)a;
        break;
    case S_GRAPHICS:
        a = eval_int();
        basic_cost(C_GRAPHICS, 1);
        cio_close(6);
        io(cio_open(6, (uint8_t)(((a & 0x30) ^ 0x10) | 12), (uint8_t)(a & 15),
                    (const uint8_t *)"S:", 2));
        break;
    case S_PLOT:
        position();
        basic_cost(C_PIXEL, 1);
        io(cio_put(6, plot_color));
        break;
    case S_POSITION:
        position();
        break;
    case S_DRAWTO: {
        int x0 = peekw(COLCRS), y0 = vmem[ROWCRS];
        position();
        int dx = (int)peekw(COLCRS) - x0, dy = (int)vmem[ROWCRS] - y0;
        dx = dx < 0 ? -dx : dx;
        dy = dy < 0 ? -dy : dy;
        basic_cost(C_PIXEL, (unsigned)(dx > dy ? dx : dy) + 1);
        vmem[ATACHR] = plot_color;
        io(cio_xio(6, 17, 12, 0, (const uint8_t *)"S:", 2));
        break;
    }
    case S_LOCATE: {
        position();
        comma();
        uint8_t v;
        io(cio_get(6, &v));
        store_uint(v);
        break;
    }
    case S_SETCOLOR:
        a = eval_int(); comma();
        b = eval_int(); comma();
        c = eval_int();
        if (a > 4 || b > 15 || c > 15)
            basic_throw(E_VALUE);
        vmem[COLOR0 + a] = (uint8_t)(b * 16 + c);   /* a shadow register */
        break;
    case S_SOUND:
        a = eval_int(); comma();
        b = eval_int(); comma();
        c = eval_int(); comma();
        d = eval_int();
        if (a > 3 || b > 255 || c > 15 || d > 15)
            basic_throw(E_VALUE);
        bus_write(AUDCTL, 0);
        bus_write((uint16_t)(AUDF1 + 2 * a), (uint8_t)b);
        bus_write((uint16_t)(AUDF1 + 2 * a + 1), (uint8_t)(c * 16 + d));
        break;
    case S_OPEN:
        expect(T_HASH);
        a = (unsigned)iocb_channel(); comma();
        b = eval_int(); comma();
        c = eval_int(); comma();
        spec_of(&spec);
        basic_cost(C_CIO, 3);
        io(cio_open((int)a, (uint8_t)b, (uint8_t)c, vmem + spec.addr, spec.len));
        break;
    case S_CLOSE:
        expect(T_HASH);
        basic_cost(C_CIO, 1);
        io(cio_close(iocb_channel()));
        break;
    case S_GET: {
        expect(T_HASH);
        int n = iocb_channel();
        comma();
        uint8_t v;
        basic_cost(C_CIO, 1);
        io(cio_get(n, &v));
        store_uint(v);
        break;
    }
    case S_PUT: {
        expect(T_HASH);
        int n = iocb_channel();
        comma();
        a = eval_int();
        if (a > 255)
            basic_throw(E_VALUE);
        basic_cost(C_CIO, 1);
        io(cio_put(n, (uint8_t)a));
        break;
    }
    case S_STATUS: {
        expect(T_HASH);
        int n = iocb_channel();
        comma();
        int st = cio_status(n);
        store_uint(st ? (unsigned)st : 1);
        break;
    }
    case S_NOTE: {                      /* NOTE #n,sector,byte */
        expect(T_HASH);
        int n = iocb_channel();
        unsigned sector, byte;
        comma();
        io(cio_note(n, &sector, &byte));
        store_uint(sector);
        comma();
        store_uint(byte);
        break;
    }
    case S_POINT: {                     /* POINT #n,sector,byte */
        expect(T_HASH);
        int n = iocb_channel();
        comma();
        a = eval_int(); comma();
        b = eval_int();
        io(cio_point(n, (unsigned)a, (unsigned)b));
        break;
    }
    case S_XIO: {
        a = eval_int(); comma();
        expect(T_HASH);
        int n = iocb_channel(); comma();
        b = eval_int(); comma();
        c = eval_int(); comma();
        spec_of(&spec);
        basic_cost(C_CIO, 1);
        if (a == 18)
            basic_cost(C_FILL, 40);
        io(cio_xio(n, (int)a, (uint8_t)b, (uint8_t)c, vmem + spec.addr, spec.len));
        break;
    }
    case S_DEG:
        deg_mode = 1;
        vmem[RADFLG] = 6;
        break;
    case S_RAD:
        deg_mode = 0;
        vmem[RADFLG] = 0;
        break;
    case S_DOS:
        st_dos();
        break;
    case S_BYE:                             /* XL/XE: BYE goes to the Self Test */
        selftest_run();
    default:
        basic_throw(E_GARBAGE);
    }
}

/* ---- the run loop ------------------------------------------------------------ */


static void execute(void)
{
    for (;;) {
        if (vmem[BRKKEY] == 0) {
            vmem[BRKKEY] = 0x80;
            basic_throw(E_BREAK);
        }
        unsigned len = vmem[line_addr + 2];
        if (stmt_off >= len) {
            if (peekw(line_addr) >= DIRECT_LINE)
                return;                     /* end of the direct-mode line */
            line_addr = (uint16_t)(line_addr + len);
            stmt_off = 3;
            if (peekw(line_addr) >= DIRECT_LINE)
                basic_throw(END_PROGRAM);   /* ran off the end of the program */
            continue;
        }
        set_bptr(STMCUR, line_addr);
        uint16_t s = (uint16_t)(line_addr + stmt_off);
        next_off = vmem[s];
        tp = (uint16_t)(s + 2);
        jumped = 0;
        expr_reset_temps();
        basic_cost(C_STMT, 1);
        statement(vmem[s + 1]);
        if (!jumped)
            stmt_off = next_off;
        machine_spend(basic_cost_take());   /* what the work cost on a real machine */
    }
}

/* Run from line_addr/stmt_off. Returns 1 if READY should be printed. */
static int run(void)
{
    basic_cost_take();                      /* work done before is not part of the run */
    for (;;) {
        int code = ksetjmp(err_jmp);
        if (code == 0) {
            execute();
            return 1;
        }
        if (code == END_PROGRAM || code == STOP_QUIET)
            return 1;
        cio_close(7);
        unsigned line = current_line();
        pokew_raw(STOPLN, (uint16_t)line);
        if (code != E_BREAK) {
            vmem[ERRSAVE] = (uint8_t)code;
            if (trap_line < DIRECT_LINE) {  /* TRAP: carry on at the trap line */
                unsigned t = trap_line;
                int exact;
                trap_line = NO_TRAP;
                uint16_t l = line_find(t, &exact);
                if (exact) {
                    line_addr = l;
                    stmt_off = 3;
                    continue;
                }
                code = E_NOLINE;
            }
        }
        report(code, line);
        return 0;
    }
}

static void show_syntax_error(const uint8_t *text, int len, int at)
{
    msg("ERROR-   ");
    for (int i = 0; i < len; i++) {
        uint8_t c = text[i];
        if (i == at)
            c ^= 0x80;
        uint8_t b = c & 0x7F;
        if ((b >= 0x1B && b <= 0x1F) || b >= 0x7D)
            cio_put(0, 0x1B);               /* show control characters, don't do them */
        cio_put(0, c);
    }
    if (at >= len)
        cio_put(0, ' ' | 0x80);
    msg_eol();
}

static int ready;

/* A typed line must always fit: if memory is full (e.g. after a runaway
 * GOSUB), the GOSUB/FOR entries are dropped first. */
static void make_room(int n)
{
    if ((uint32_t)bptr(BMEMTOP) + (unsigned)n > peekw(MEMTOP) && bptr(BMEMTOP) > bptr(RUNSTK)) {
        set_bptr(BMEMTOP, bptr(RUNSTK));
        pokew_raw(APPMHI, bptr(BMEMTOP));
    }
}

static void __attribute__((noreturn)) main_loop(int print_ready_first)
{
    ready = print_ready_first;
    for (;;) {
        int code = ksetjmp(err_jmp);
        if (code) {
            if (code >= 0x100)
                ready = 1;
            else
                report(code, DIRECT_LINE);
        }
        if (ready)
            print_ready();
        ready = 0;
        int len = 0, err = cio_get_record(0, inbuf, 120, &len);
        if (err == 136)
            continue;
        if (err)
            basic_throw(err);
        if (len == 0)
            continue;
        unsigned num;
        int toklen;
        int bad = parse_line(inbuf, len, &num, &toklen);
        if (bad) {
            show_syntax_error(inbuf, len, bad - 1);
            if (num != DIRECT_LINE) {
                parse_error_line(inbuf, len, num, &toklen);
                line_store(vmem + bptr(LOMEM), toklen);
            }
            continue;
        }
        make_room(toklen);
        if (num != DIRECT_LINE) {
            if (toklen == 3)
                line_delete(num);
            else
                line_store(vmem + bptr(LOMEM), toklen);
            continue;
        }
        line_store(vmem + bptr(LOMEM), toklen);
        int exact;
        line_addr = line_find(DIRECT_LINE, &exact);
        stmt_off = 3;
        ready = run();
    }
}

void basic_trap(uint8_t n)
{
    (void)n;
    if (machine_nested())                   /* JMP $A000 from inside other code: */
        machine_rerun((uint16_t)(cpu.pc - 2));  /* the C stack does not grow */
    cpu.s = 0xFF;                           /* like a start of the 6502 code: */
    cpu.p &= (uint8_t)~(FLAG_I | FLAG_D);   /* interrupts on, binary mode */
    int cold = !vmem[WARMST];               /* the OS says: first start */
    vmem[WARMST] = 0xFF;
    if (cold)
        basic_cold();
    basic_warm();
}

void basic_cold(void)
{
    bmem_new();
    vmem[PTABW] = 10;
    trap_line = NO_TRAP;
    data_line = data_off = 0;
    deg_mode = 0;
    plot_color = 0;
    main_loop(1);
}

/* RESET: the program and variables stay; the runtime stack is cleared. */
void basic_warm(void)
{
    set_bptr(BMEMTOP, bptr(RUNSTK));
    pokew_raw(APPMHI, bptr(BMEMTOP));
    vmem[PTABW] = 10;
    trap_line = NO_TRAP;
    main_loop(1);
}
