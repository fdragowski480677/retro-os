/* fp.h - floating point in the Atari's own 6-byte BCD format.
 *
 *   byte 0     bit 7 = sign, bits 0-6 = exponent: a power of 100, excess 64
 *   bytes 1-5  ten BCD digits, two per byte; byte 1 is non-zero for
 *              every number except zero (which is six zero bytes)
 *
 *   value = b1.b2b3b4b5 (base-100 digits) * 100^(exponent - 64)
 *   1 = 40 01 00 00 00 00    0.5 = 3F 50 00 00 00 00    -100 = C1 01 00 00 00 00
 *
 * Functions return 0 on success or an Atari BASIC error number:
 * 3 (value error, e.g. SQR(-1)) or 11 (overflow / division by zero).
 */
#ifndef FP_H
#define FP_H
#include <stdint.h>

typedef struct { uint8_t b[6]; } fp_t;

#define FP_ERR_VALUE  3
#define FP_ERR_FP     11

void fp_zero(fp_t *r);
int  fp_is_zero(const fp_t *a);
int  fp_is_neg(const fp_t *a);
void fp_from_uint(fp_t *r, uint32_t v);
void fp_from_int(fp_t *r, int32_t v);
int  fp_fpi(const fp_t *a, unsigned *out);   /* round to 0..65535, -1 if not possible */

int  fp_add(fp_t *r, const fp_t *a, const fp_t *b);
int  fp_sub(fp_t *r, const fp_t *a, const fp_t *b);
int  fp_mul(fp_t *r, const fp_t *a, const fp_t *b);
int  fp_div(fp_t *r, const fp_t *a, const fp_t *b);
int  fp_cmp(const fp_t *a, const fp_t *b);   /* -1, 0, 1 */
void fp_neg(fp_t *r, const fp_t *a);
void fp_abs(fp_t *r, const fp_t *a);
int  fp_sgn(const fp_t *a);                  /* -1, 0, 1 */
int  fp_int(fp_t *r, const fp_t *a);         /* INT: largest integer <= a */

/* AFP: parse a number at s[*pos]. Leading spaces are skipped; a sign is
 * accepted only when allow_sign. Returns 0 and advances *pos, -1 if there
 * is no number there, or FP_ERR_FP on overflow. */
int  fp_parse(const uint8_t *s, int len, int *pos, fp_t *r, int allow_sign);

/* FASC: format like the Atari ("0.5", "1E+10", "1.0E-03"). Returns length;
 * out needs 16 bytes. */
int  fp_format(const fp_t *a, char *out);

int  fp_sqr(fp_t *r, const fp_t *a);
int  fp_exp(fp_t *r, const fp_t *a);
int  fp_log(fp_t *r, const fp_t *a);
int  fp_clog(fp_t *r, const fp_t *a);
int  fp_sin(fp_t *r, const fp_t *a, int degrees);
int  fp_cos(fp_t *r, const fp_t *a, int degrees);
int  fp_atn(fp_t *r, const fp_t *a, int degrees);
int  fp_pow(fp_t *r, const fp_t *a, const fp_t *b);
void fp_rnd(fp_t *r, uint8_t (*random_byte)(void));

#endif
