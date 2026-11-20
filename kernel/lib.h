/* lib.h - the tiny "C library" a freestanding kernel has to bring itself. */
#ifndef LIB_H
#define LIB_H
#include <stddef.h>
#include <stdint.h>

#ifdef HOST_SIM
#include <string.h>
#else
void *memset(void *dst, int value, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strchr(const char *s, int c);
#endif

/* Format numbers into buf (needs 12 bytes); return buf. */
char *fmt_int(char *buf, int32_t value);
char *fmt_hex(char *buf, uint32_t value, int digits);

#endif
