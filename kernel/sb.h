/* sb.h - Sound Blaster (2.0 or newer, ISA) output by auto-init DMA. */
#ifndef SB_H
#define SB_H

void sb_init(void);             /* look for a card; if found, sound goes there */
void sb_tick(void);             /* from the timer IRQ: keep the DMA buffer filled */

#endif
