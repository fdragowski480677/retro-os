/* diskmenu.h - what BASIC's DOS statement shows when the boot disk has
 * files on it: the files of D1:, to run with one key. */
#ifndef DISKMENU_H
#define DISKMENU_H

enum { MENU_BASIC,          /* back to BASIC */
       MENU_RUN_BAS,        /* RUN "D:<name>" (a tokenized BASIC program) */
       MENU_ENTER_LST };    /* ENTER "D:<name>", then RUN (a listing) */

/* Binary files, boot disks and cartridges run from inside the menu; BASIC
 * programs are handed back to BASIC: name gets "D:NAME.EXT". */
int disk_menu(char name[20]);

#endif
