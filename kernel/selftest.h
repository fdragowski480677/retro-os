/* selftest.h - the XL/XE Self Test, reached with BYE (or DOS when no DOS
 * has been booted). RESET returns to BASIC with the program intact. */
#ifndef SELFTEST_H
#define SELFTEST_H

void selftest_run(void) __attribute__((noreturn));

#endif
