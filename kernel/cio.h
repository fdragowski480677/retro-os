/* cio.h - Central I/O: eight channels (IOCBs #0-#7) and the devices.
 *
 *   E:  screen editor (IOCB #0 is always open to it)
 *   S:  screen / graphics          K:  keyboard
 *   P:  printer - none connected, so ERROR 138 (timeout) like a real 65XE
 *   C:  cassette - a "tape" in RAM: CSAVE then CLOAD works until power-off
 *   D:  the program files on the boot disk (read-only: ERROR 144 when
 *       writing); with none there, no DOS was booted: ERROR 130
 *
 * All functions return 0 or an Atari error number (128..). */
#ifndef CIO_H
#define CIO_H
#include <stdint.h>

void cio_reset(void);                  /* close everything, IOCB #0 = E: */
int  cio_open(int n, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len);
int  cio_close(int n);
int  cio_put(int n, uint8_t c);
int  cio_get(int n, uint8_t *c);
int  cio_get_record(int n, uint8_t *buf, int max, int *len);   /* without the EOL */
int  cio_status(int n);
int  cio_xio(int n, int cmd, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len);
int  cio_device(int n);                /* device letter, 0 if closed */

#endif
