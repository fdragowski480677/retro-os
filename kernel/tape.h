/* tape.h - the cassette recorder: a tape in the form of a .CAS file.
 *
 * A .CAS file ("FUJI" header, then chunks: id[4], u16 length, u16 aux, data)
 * holds the records of a tape: each "data" chunk is one 132-byte record
 * (55 55, control byte, 128 data bytes, checksum; in a short record the last
 * data byte is the number of bytes in use) and its aux
 * says how many milliseconds of silence (the inter-record gap) came before
 * it; a "baud" chunk sets the speed (600 by default).
 *
 * Programs reach the recorder in three ways:
 *   - the C: device (BASIC's CLOAD and CSAVE): records, at once;
 *   - SIOV with device $60 (read or write a record), and the boot from tape
 *     when START is held at power on;
 *   - POKEY's serial port: while the motor is on (PIA CA2 low) the bytes of
 *     the records arrive as 600 baud frames, after the gaps, in real time.
 * A tape written by the C: device is made in memory and put in the disk pack
 * as TAPEnnn.CAS when it is closed. */
#ifndef TAPE_H
#define TAPE_H
#include <stdint.h>

int  tape_insert(const uint8_t *cas, uint32_t len);   /* 1 if it is a .CAS file */
void tape_eject(void);
int  tape_present(void);
int  tape_is_boot(void);                /* its first record is a boot record */

/* One record, as the OS reads it from the next one on the tape: the control
 * byte ($FC full, $FA short, $FE end) and 128 bytes. 0 or an error: 136 end
 * of tape, 138 no tape, 143 checksum or framing error. */
int  tape_read_record(uint8_t *ctrl, uint8_t data[128]);
/* Write one at the end of the tape being recorded (starts one if none). */
int  tape_write_record(uint8_t ctrl, const uint8_t data[128], unsigned gap_ms);
int  tape_finish(void);                 /* the recording is over: it becomes the tape */
void tape_rewind(void);

/* the C: device: byte by byte, over the records */
int  tape_open(int write, uint8_t aux2);
int  tape_close(void);
int  tape_get(uint8_t *c);
int  tape_put(uint8_t c);

void tape_motor(int on);                /* PIA CA2: the recorder runs and plays */

#endif
