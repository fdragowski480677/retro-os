#include "memmap.h"
#include "video.h"
#include "editor.h"
#include "keyboard.h"
#include "bootinfo.h"

uint8_t vmem[65536];
static volatile uint8_t colors_dirty;

void memmap_init(void)
{
    vmem[LMARGN] = 2;
    vmem[RMARGN] = 39;
    vmem[SAVMSC] = SCREEN_ADDR & 0xFF;
    vmem[SAVMSC + 1] = SCREEN_ADDR >> 8;
    vmem[SHFLOK] = 64;
    vmem[COLOR0] = 0x28;
    vmem[COLOR1] = 0xCA;    /* light text ...         */
    vmem[COLOR2] = 0x94;    /* ... on the famous blue */
    vmem[COLOR3] = 0x46;
    vmem[COLOR4] = 0x00;    /* black border           */
}

/* In attract mode the Atari XORs every colour with a changing value and
 * darkens it (DRKMSK = $F6) so a forgotten computer doesn't burn the TV. */
void memmap_apply_colors(void)
{
    uint8_t c1 = vmem[COLOR1], c2 = vmem[COLOR2], c4 = vmem[COLOR4];
    if (vmem[ATRACT] & 0x80) {
        uint8_t x = vmem[RTCLOK + 1];
        c1 = (c1 ^ x) & 0xF6;
        c2 = (c2 ^ x) & 0xF6;
        c4 = (c4 ^ x) & 0xF6;
    }
    video_set_colors(c1, c2, c4);
}

uint8_t peek(uint32_t addr)
{
    return vmem[addr & 0xFFFF];
}

void poke(uint32_t addr, uint8_t value)
{
    addr &= 0xFFFF;
    vmem[addr] = value;

    if ((addr >= COLOR0 && addr <= COLOR4) || addr == ATRACT)
        memmap_apply_colors();
    else if (addr >= SCREEN_ADDR && addr < SCREEN_ADDR + SCREEN_SIZE)
        e_redraw_cell((int)(addr - SCREEN_ADDR));
    else if (addr == CRSINH || addr == ROWCRS || addr == COLCRS)
        e_cursor_update();
    else if (addr == SHFLOK)
        kbd_update_leds();
}

/* Runs 50 times a second (from the timer interrupt). Keep it short and
 * don't touch hardware here - just update memory and set flags. */
void memmap_vbi(void)
{
    if (++vmem[RTCLOK + 2] != 0)
        return;
    if (++vmem[RTCLOK + 1] == 0)        /* every 256 jiffies (~5 s) ... */
        ++vmem[RTCLOK];
    if (!(vmem[ATRACT] & 0x80) && (++vmem[ATRACT] & 0x80))
        vmem[ATRACT] = 0xFE;            /* ... ~11 minutes idle: attract mode */
    if (vmem[ATRACT] & 0x80)
        colors_dirty = 1;
}

void memmap_idle(void)
{
    if (colors_dirty) {
        colors_dirty = 0;
        memmap_apply_colors();
    }
}

void memmap_key_pressed(void)
{
    int was_attract = vmem[ATRACT] & 0x80;
    vmem[ATRACT] = 0;
    if (was_attract)
        memmap_apply_colors();
}

#ifdef HOST_SIM
uint32_t mem_free_bytes(void)
{
    return 128u * 1024 * 1024 - 0x30000;
}
#else
extern char __kernel_end[];             /* from linker.ld */
extern const struct bootinfo bootinfo;  /* linker.ld puts it at BOOTINFO_ADDR */

uint32_t mem_free_bytes(void)
{
    uint64_t total = 1024ull * 1024
                   + (uint64_t)bootinfo.ext_kb_1m_16m * 1024
                   + (uint64_t)bootinfo.ext_64k_16m * 65536;
    uint64_t used = (uint32_t)__kernel_end;
    uint64_t free = total > used ? total - used : 0;
    return free > 0x7FFFFFFF ? 0x7FFFFFFF : (uint32_t)free;
}
#endif
