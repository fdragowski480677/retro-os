/* menu.h - the F12 menu.
 *
 * F12 stops the machine and draws a menu over its picture: run programs
 * from the boot disk, put disk images in the drives D1:-D4:, handle the
 * cassette and the cartridge, RESET or switch off and on, and the settings
 * (TV system, volume, joysticks, BASIC). Esc goes back a page, F12 closes
 * the menu, and the machine goes on exactly where it stopped.
 *
 * The menu is modal: it runs inside the machine's frame loop (machine.c) and
 * reads its keys from keyboard.c's menu queue, so nothing it does can be
 * reached by the program that was running. In the host simulator the keys
 * come from the script ({F12}, {UP}, {RET}, letters ...). */
#ifndef MENU_H
#define MENU_H

void menu_run(void);                    /* returns when the menu is closed */
void menu_frame(void);                  /* once a frame: types for BASIC what the menu asked for */

/* For tests: row r (0-24) of the menu's 40-column text, in out[41]; 0 if the
 * menu is not open. */
int  menu_text(int r, char out[41]);

#endif
