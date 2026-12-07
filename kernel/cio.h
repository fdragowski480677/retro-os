/* cio.h - Central I/O from C: how BASIC and the OS's C code use the 6502
 * machine's CIO.
 *
 * Eight channels (IOCB #0-#7) live in the Atari memory at $0340 and CIO is
 * the 6502 code in the OS ROM: these functions fill the IOCB the way a
 * program would, call CIOV and return the status Y. The devices
 *
 *   E:  screen editor (IOCB #0 is always open to it)
 *   S:  screen / graphics          K:  keyboard
 *   P:  printer - none connected, so ERROR 138 (timeout) like a real 65XE
 *   C:  cassette recorder: a .CAS tape (tape.c); CSAVE makes one in the pack
 *   D:  the program files on the boot disk (in xos.c)
 *
 * are handlers behind the tables in HATABS; the ones in C are the dev_*
 * functions below, called from the OS's traps. A handler that has nothing
 * to give yet (no key) returns K_WOULD_BLOCK (keyboard.h) and the OS puts
 * the PC back on the handler's trap.
 *
 * All functions return 0 or an Atari error number (128..). */
#ifndef CIO_H
#define CIO_H
#include <stdint.h>

int  cio_open(int n, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len);
int  cio_close(int n);
int  cio_put(int n, uint8_t c);
int  cio_get(int n, uint8_t *c);
int  cio_get_record(int n, uint8_t *buf, int max, int *len);   /* without the EOL */
int  cio_status(int n);
int  cio_xio(int n, int cmd, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len);
int  cio_note(int n, unsigned *sector, unsigned *byte);        /* where the next byte is */
int  cio_point(int n, unsigned sector, unsigned byte);          /* go there */
int  cio_device(int n);                /* device letter, 0 if closed */

/* the handlers in C: dev is 'E', 'S', 'K', 'P' or 'C' */
int  dev_open(char dev, uint8_t aux1, uint8_t aux2);
int  dev_close(char dev);
int  dev_get(char dev, uint8_t *c);
int  dev_put(char dev, uint8_t c);
int  dev_status(char dev);
int  dev_special(char dev, int cmd);

#endif
