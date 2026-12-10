/* basic.h - Atari BASIC (revision C behaviour), built into RETRO OS.
 *
 * The program lives in the Atari memory exactly the way Atari BASIC keeps
 * it, which is why FRE(0) says 37902 after power-on, like a real 65XE:
 *
 *   LOMEM ($80)   256-byte token buffer for the line being typed
 *   VNTP  ($82)   variable names (last character has bit 7 set)
 *   VNTD  ($84)   end of the names (a zero byte)
 *   VVTP  ($86)   variable values, 8 bytes per variable
 *   STMTAB($88)   tokenized program lines, sorted, ending with the
 *                 direct-mode line 32768
 *   STARP ($8C)   DIMensioned strings and arrays
 *   RUNSTK($8E)   GOSUB and FOR entries
 *   BMEMTOP($90)  top of BASIC's memory; FRE(0) = MEMTOP - BMEMTOP
 *
 * Token values are Atari BASIC's own (PRINT = $20, '+' = $25, ...).
 */
#ifndef BASIC_H
#define BASIC_H
#include <stdint.h>
#include "fp.h"

void basic_cold(void) __attribute__((noreturn));
void basic_warm(void) __attribute__((noreturn));

/* The trap at the start of BASIC's ROM ($A000): the OS starts it like a
 * cartridge. BASIC's C code runs inside the trap and never returns. */
#define BASIC_TRAP_START 1
void basic_trap(uint8_t n);

/* ---- statement tokens ---- */
enum {
    S_REM, S_DATA, S_INPUT, S_COLOR, S_LIST, S_ENTER, S_LET, S_IF, S_FOR,
    S_NEXT, S_GOTO, S_GO_TO, S_GOSUB, S_TRAP, S_BYE, S_CONT, S_COM, S_CLOSE,
    S_CLR, S_DEG, S_DIM, S_END, S_NEW, S_OPEN, S_LOAD, S_SAVE, S_STATUS,
    S_NOTE, S_POINT, S_XIO, S_ON, S_POKE, S_PRINT, S_RAD, S_READ, S_RESTORE,
    S_RETURN, S_RUN, S_STOP, S_POP, S_QPRINT, S_GET, S_PUT, S_GRAPHICS,
    S_PLOT, S_POSITION, S_DOS, S_DRAWTO, S_SETCOLOR, S_LOCATE, S_SOUND,
    S_LPRINT, S_CSAVE, S_CLOAD, S_ILET, S_ERROR, S_COUNT
};

/* ---- expression tokens ---- */
enum {
    T_NUM = 0x0E, T_STR = 0x0F,
    T_COMMA = 0x12, T_EOS = 0x14, T_SEMI = 0x15, T_EOL = 0x16,
    T_GOTO = 0x17, T_GOSUB = 0x18, T_TO = 0x19, T_STEP = 0x1A, T_THEN = 0x1B,
    T_HASH = 0x1C,
    T_LE = 0x1D, T_NE, T_GE, T_LT, T_GT, T_EQ,            /* numeric compare */
    T_POW = 0x23, T_MUL, T_ADD, T_SUB, T_DIV,
    T_NOT = 0x28, T_OR, T_AND,
    T_LPAR = 0x2B, T_RPAR, T_ASSIGN, T_SASSIGN,
    T_SLE = 0x2F, T_SNE, T_SGE, T_SLT, T_SGT, T_SEQ,      /* string compare */
    T_UPLUS = 0x35, T_UMINUS,
    T_SLPAR = 0x37,     /* ( after a string variable: substring */
    T_ALPAR,            /* ( after an array variable */
    T_DALPAR,           /* ( in DIM, numeric array */
    T_FLPAR,            /* ( after a function name */
    T_DSLPAR,           /* ( in DIM, string */
    T_ACOMMA,           /* , between subscripts */
    F_STR = 0x3D, F_CHR, F_USR, F_ASC, F_VAL, F_LEN, F_ADR, F_ATN, F_COS,
    F_PEEK, F_SIN, F_RND, F_FRE, F_EXP, F_LOG, F_CLOG, F_SQR, F_SGN, F_ABS,
    F_INT, F_PADDLE, F_STICK, F_PTRIG, F_STRIG, F_LAST = F_STRIG
};

#define DIRECT_LINE 32768u

/* Atari BASIC error numbers */
enum {
    E_MEMORY = 2, E_VALUE = 3, E_VARS = 4, E_STRLEN = 5, E_DATA = 6,
    E_LINE32K = 7, E_INPUT = 8, E_DIM = 9, E_STACK = 10, E_FP = 11,
    E_NOLINE = 12, E_NOFOR = 13, E_TOOLONG = 14, E_GONE = 15, E_RETURN = 16,
    E_GARBAGE = 17, E_BADSTR = 18, E_LOADLONG = 19, E_DEVNUM = 20,
    E_LOADFILE = 21, E_BREAK = 128
};

extern const char *const statement_names[S_COUNT];
extern const char *const operator_names[F_LAST + 1];

/* ---- bmem.c: memory, variables, lines, runtime stack ---- */
uint16_t bptr(int zp);
void set_bptr(int zp, uint16_t v);
void bmem_new(void);                      /* NEW */
void bmem_clr(void);                      /* CLR */
void bmem_expand(uint16_t at, unsigned n, int first_zp);
void bmem_contract(uint16_t at, unsigned n, int first_zp);
int  var_count(void);
int  var_find(const uint8_t *name, int len);
int  var_add(const uint8_t *name, int len);   /* returns index; throws E_VARS/E_MEMORY */
uint16_t var_entry(int index);             /* address of its 8-byte VVT entry */
uint16_t var_name(int index, int *len);    /* address and length of its name */
uint16_t line_find(unsigned number, int *exact);
void line_store(const uint8_t *tokens, int len);
void line_delete(unsigned number);
void rs_push(const uint8_t *data, int len);
int  rs_top(uint8_t *hdr);                 /* 0 if empty; copies the 4-byte header */
void rs_pop(int len);

/* ---- bparse.c ---- */
/* Tokenize one typed line into the buffer at LOMEM. Returns 0 on success,
 * else the position of the syntax error + 1. *number = line number or
 * DIRECT_LINE, *len = token bytes. */
int  parse_line(const uint8_t *text, int len, unsigned *number, int *toklen);
void parse_error_line(const uint8_t *text, int len, unsigned number, int *toklen);

/* ---- blist.c ---- */
int  list_line(int iocb, uint16_t line);  /* returns a CIO error or 0 */

/* ---- bexpr.c ---- */
typedef struct { uint16_t addr; uint16_t len; int temp; } bstr_t;
extern uint16_t tp;                       /* token pointer while executing */
extern int deg_mode;
fp_t eval_num(void);
unsigned eval_int(void);                  /* 0..65535, else E_VALUE */
bstr_t eval_str(void);
int  eval_any(fp_t *num, bstr_t *str);    /* 1 if the item was a string */
int  token_starts_string(void);           /* next operand is a string expression */
uint16_t eval_numvar_addr(int *is_array);  /* address of a numeric variable/element */
void expr_reset_temps(void);
void expect(int token);
fp_t fp_load(uint16_t addr);
void fp_store(uint16_t addr, const fp_t *v);

/* ---- bcost.c: what BASIC's work costs on a real machine ---- */
enum {
    C_STMT, C_CONST, C_VAR, C_STORE, C_INDEX, C_FPI, C_IFP, C_ADD, C_MUL,
    C_DIV, C_POW, C_CMP, C_LOGIC, C_NEG, C_SIN, C_ATN, C_EXP, C_LOG, C_SQR,
    C_INT, C_RND, C_FUNC, C_FASC, C_AFP, C_LINE, C_SEARCH, C_STRBYTE,
    C_STRING, C_PUTCHAR, C_IOPUT, C_POKE, C_PIXEL, C_FILL, C_GRAPHICS, C_CIO,
    C_FRAME, C_COUNT
};
void basic_cost(int what, unsigned n);    /* add n times the cost of `what` */
void basic_cost_char(int iocb);           /* one character sent to a channel */
uint32_t basic_cost_take(void);           /* cycles to spend now; starts again at 0 */

/* ---- bexec.c ---- */
void basic_throw(int err) __attribute__((noreturn));
void bout(int iocb, uint8_t c);            /* PRINT a character */
void bout_str(int iocb, const char *s);

#endif
