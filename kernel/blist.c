/* blist.c - LIST: tokens back to text, spaced exactly like Atari BASIC.
 * Statement names are followed by a space; operators have no spaces,
 * except the word operators (" AND ", " TO ", " THEN ", ...). */
#include "basic.h"
#include "atari.h"
#include "cio.h"
#include "lib.h"

const char *const statement_names[S_COUNT] = {
    "REM", "DATA", "INPUT", "COLOR", "LIST", "ENTER", "LET", "IF", "FOR",
    "NEXT", "GOTO", "GO TO", "GOSUB", "TRAP", "BYE", "CONT", "COM", "CLOSE",
    "CLR", "DEG", "DIM", "END", "NEW", "OPEN", "LOAD", "SAVE", "STATUS",
    "NOTE", "POINT", "XIO", "ON", "POKE", "PRINT", "RAD", "READ", "RESTORE",
    "RETURN", "RUN", "STOP", "POP", "?", "GET", "PUT", "GRAPHICS", "PLOT",
    "POSITION", "DOS", "DRAWTO", "SETCOLOR", "LOCATE", "SOUND", "LPRINT",
    "CSAVE", "CLOAD", "", "ERROR-",
};

const char *const operator_names[F_LAST + 1] = {
    [T_COMMA] = ",", [0x13] = "$", [T_EOS] = ":", [T_SEMI] = ";", [T_EOL] = "",
    [T_GOTO] = " GOTO ", [T_GOSUB] = " GOSUB ", [T_TO] = " TO ",
    [T_STEP] = " STEP ", [T_THEN] = " THEN ", [T_HASH] = "#",
    [T_LE] = "<=", [T_NE] = "<>", [T_GE] = ">=", [T_LT] = "<", [T_GT] = ">",
    [T_EQ] = "=", [T_POW] = "^", [T_MUL] = "*", [T_ADD] = "+", [T_SUB] = "-",
    [T_DIV] = "/", [T_NOT] = " NOT ", [T_OR] = " OR ", [T_AND] = " AND ",
    [T_LPAR] = "(", [T_RPAR] = ")", [T_ASSIGN] = "=", [T_SASSIGN] = "=",
    [T_SLE] = "<=", [T_SNE] = "<>", [T_SGE] = ">=", [T_SLT] = "<",
    [T_SGT] = ">", [T_SEQ] = "=", [T_UPLUS] = "+", [T_UMINUS] = "-",
    [T_SLPAR] = "(", [T_ALPAR] = "(", [T_DALPAR] = "(", [T_FLPAR] = "(",
    [T_DSLPAR] = "(", [T_ACOMMA] = ",",
    [F_STR] = "STR$", [F_CHR] = "CHR$", [F_USR] = "USR", [F_ASC] = "ASC",
    [F_VAL] = "VAL", [F_LEN] = "LEN", [F_ADR] = "ADR", [F_ATN] = "ATN",
    [F_COS] = "COS", [F_PEEK] = "PEEK", [F_SIN] = "SIN", [F_RND] = "RND",
    [F_FRE] = "FRE", [F_EXP] = "EXP", [F_LOG] = "LOG", [F_CLOG] = "CLOG",
    [F_SQR] = "SQR", [F_SGN] = "SGN", [F_ABS] = "ABS", [F_INT] = "INT",
    [F_PADDLE] = "PADDLE", [F_STICK] = "STICK", [F_PTRIG] = "PTRIG",
    [F_STRIG] = "STRIG",
};

static int err;
static int iocb_out;

static void put(uint8_t c)
{
    basic_cost_char(iocb_out);
    if (!err)
        err = cio_put(iocb_out, c);
}

static void puts_(const char *s)
{
    while (*s)
        put((uint8_t)*s++);
}

static void put_fp(const uint8_t *b)
{
    fp_t v;
    char buf[16];
    memcpy(v.b, b, 6);
    fp_format(&v, buf);
    puts_(buf);
}

static uint16_t raw(uint16_t q)             /* REM / DATA / ERROR- text */
{
    while (vmem[q] != 0x9B)
        put(vmem[q++]);
    return q;
}

int list_line(int iocb, uint16_t line)
{
    err = 0;
    iocb_out = iocb;
    fp_t num;
    char buf[16];
    fp_from_uint(&num, peekw(line));
    fp_format(&num, buf);
    puts_(buf);
    put(' ');

    uint16_t p = (uint16_t)(line + 3), end = (uint16_t)(line + vmem[line + 2]);
    while (p < end && !err) {
        uint16_t next = (uint16_t)(line + vmem[p]);
        uint8_t s = vmem[p + 1];
        uint16_t q = (uint16_t)(p + 2);
        if (s == S_ERROR) {
            puts_("ERROR-   ");
            raw(q);
        } else {
            if (s != S_ILET) {
                puts_(statement_names[s < S_COUNT ? s : S_ERROR]);
                put(' ');
            }
            if (s == S_REM || s == S_DATA) {
                raw(q);
            } else {
                while (q < next) {
                    uint8_t t = vmem[q++];
                    if (t == T_EOL)
                        break;
                    if (t & 0x80) {                 /* variable */
                        int len;
                        uint16_t name = var_name(t & 0x7F, &len);
                        for (int i = 0; i < len; i++)
                            put(vmem[name + i] & 0x7F);
                        if ((vmem[name + len - 1] & 0x7F) == '(' &&
                            (vmem[q] == T_ALPAR || vmem[q] == T_DALPAR))
                            q++;                    /* the '(' is part of the name */
                    } else if (t == T_NUM) {
                        put_fp(vmem + q);
                        q += 6;
                    } else if (t == T_STR) {
                        int n = vmem[q++];
                        put('"');
                        for (int i = 0; i < n; i++)
                            put(vmem[q + i]);
                        put('"');
                        q = (uint16_t)(q + n);
                    } else if (t <= F_LAST && operator_names[t]) {
                        puts_(operator_names[t]);
                    }
                }
            }
        }
        p = next;
    }
    put(0x9B);
    return err;
}
