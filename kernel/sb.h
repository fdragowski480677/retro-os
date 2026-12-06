/* sb.h - Sound Blaster (2.0 or newer, ISA) output by auto-init DMA. */
#ifndef SB_H
#define SB_H

int  sb_init(void);             /* look for a card: 1 if one plays now */
void sb_tick(void);             /* from the timer IRQ: keep the DMA buffer filled */

#endif
