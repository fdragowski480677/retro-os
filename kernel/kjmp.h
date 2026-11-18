/* kjmp.h - setjmp/longjmp for the kernel (the host simulator uses libc's).
 * RESET and BASIC errors jump back to a known point, much like the 6502
 * code resets its stack pointer. */
#ifndef KJMP_H
#define KJMP_H
#include <stdint.h>

#ifdef HOST_SIM
#include <setjmp.h>
typedef jmp_buf kjmp_buf;
#define ksetjmp(b)      setjmp(b)
#define klongjmp(b, v)  longjmp(b, v)
#else
typedef uint32_t kjmp_buf[6];          /* ebx, esi, edi, ebp, esp, eip */
int  ksetjmp(kjmp_buf b) __attribute__((returns_twice));
void klongjmp(kjmp_buf b, int value) __attribute__((noreturn));
#endif

#endif
