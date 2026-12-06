/* hda.h - Intel High Definition Audio (PCI), output only. */
#ifndef HDA_H
#define HDA_H

int  hda_init(void);            /* 1 if a codec was found and plays */
void hda_tick(void);

#endif
