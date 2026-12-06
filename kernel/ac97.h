/* ac97.h - AC'97 audio (Intel ICH and compatibles, PCI), output only. */
#ifndef AC97_H
#define AC97_H

int  ac97_init(void);           /* 1 if a codec was found and plays */
void ac97_tick(void);

#endif
