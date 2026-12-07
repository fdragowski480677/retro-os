/* kindtest.c - file_kind(): what a file is, from its contents. */
#include <stdio.h>
#include <string.h>
#include "filekind.h"

static int checks, failed;

#define expect(ok, ...) do { checks++; if (!(ok)) { failed++; \
    printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t buf[200000];

static int kind(const char *name, const char *start, uint32_t len)
{
    memset(buf, 0, sizeof buf);
    memcpy(buf, start, strlen(start));
    return file_kind(name, buf, len);
}

int main(void)
{
    expect(kind("A.XEX", "\xFF\xFF\x00\x20\x01\x20\x60", 20) == FK_XEX, "binary file");
    expect(kind("A", "\xFF\xFF\x00\x20\x01\x20\x60", 20) == FK_XEX, "the name does not matter");
    expect(kind("A.ATR", "\x96\x02\x80\x16\x80", 16 + 92160) == FK_DISK, "ATR");
    expect(kind("A.BIN", "\x96\x02\x80\x16\x80", 16 + 92160) == FK_DISK, "an ATR by its header");
    expect(kind("A.XFD", "", 92160) == FK_DISK && kind("A.XFD", "", 133120) == FK_DISK &&
           kind("A.XFD", "", 184320) == FK_DISK, "XFD: three sizes of disk");
    expect(kind("A.XFD", "", 92161) == FK_UNKNOWN, "an XFD of no disk size");
    expect(kind("A.CAS", "FUJI\0\0\0\0", 100) == FK_CAS, "tape");

    uint8_t car[16 + 8192] = { 'C', 'A', 'R', 'T', 0, 0, 0, 1 };
    expect(file_kind("A.CAR", car, sizeof car) == FK_CAR, "8K cartridge");
    car[7] = 99;
    expect(file_kind("A.CAR", car, sizeof car) == FK_UNKNOWN, "a cartridge type nobody knows");
    car[7] = 2;
    expect(file_kind("A.CAR", car, sizeof car) == FK_UNKNOWN, "a cartridge of the wrong size for its type");

    expect(kind("A.ROM", "", 2048) == FK_ROM && kind("A.ROM", "", 4096) == FK_ROM &&
           kind("A.ROM", "", 8192) == FK_ROM && kind("A.ROM", "", 16384) == FK_ROM, "raw ROMs of 2K to 16K");
    expect(kind("A.ROM", "", 3000) == FK_UNKNOWN && kind("A.ROM", "", 32768) == FK_UNKNOWN, "other sizes of ROM");
    expect(kind("A.BIN", "", 8192) == FK_UNKNOWN, "a raw ROM needs the name .ROM");

    uint8_t bas[100] = { 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 0x10, 1, 0x1f, 1 };      /* LOMEM 0, VNTP $100 ... */
    expect(file_kind("A.BAS", bas, sizeof bas) == FK_BASIC, "a SAVEd BASIC program");
    expect(file_kind("A", bas, sizeof bas) == FK_BASIC, "...whatever its name");
    bas[3] = 2;
    expect(file_kind("A.BAS", bas, sizeof bas) == FK_UNKNOWN, "a BASIC header with another VNTP");
    expect(kind("A.LST", "10 PRINT \"HI\"\x9b" "20 GOTO 10\x9b", 25) == FK_LISTING, "a listing");
    expect(kind("A.LST", "10 PRINT \"HI\"\x9b" "XX GOTO 10\x9b", 25) == FK_UNKNOWN, "a line without a number");
    expect(kind("A.TXT", "HELLO WORLD\x9b", 12) == FK_UNKNOWN, "text that is not a program");
    expect(kind("A.LST", "10 PRINT", 8) == FK_UNKNOWN, "a listing ends with EOL");
    expect(kind("A.LST", "", 0) == FK_UNKNOWN && kind("A", "\xFF", 1) == FK_UNKNOWN, "tiny files");

    expect(!strcmp(file_kind_text(FK_XEX), "BINARY FILE") && !strcmp(file_kind_text(FK_DISK), "BOOT DISK") &&
           !strcmp(file_kind_text(FK_CAR), "CARTRIDGE") && !strcmp(file_kind_text(FK_ROM), "CARTRIDGE") &&
           !strcmp(file_kind_text(FK_CAS), "CASSETTE TAPE") && !strcmp(file_kind_text(FK_BASIC), "BASIC PROGRAM") &&
           !strcmp(file_kind_text(FK_LISTING), "BASIC LISTING") && !strcmp(file_kind_text(FK_UNKNOWN), ""),
           "texts");

    printf("kind: %d passed, %d failed\n", checks - failed, failed);
    return failed != 0;
}
