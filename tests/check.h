/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * check.h — the unit tests' assertion. CHECK() counts a condition and, when it
 * fails, prints its file, line and a printf() message; a test program's main()
 * returns check_report(). The programs build for the host and for the 68k
 * (run.sh), so a message passes every value through a cast to a plain C type
 * (unsigned long, or check_u64() for 64 bits).
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#ifndef CHECK_H
#define CHECK_H

#include <stdint.h>
#include <stdio.h>

extern unsigned long check_count;       /* CHECK()s evaluated */
extern unsigned long check_failures;    /* those that failed */

#define CHECK(condition, ...)                                                               \
	do                                                                                      \
	{                                                                                       \
		check_count++;                                                                      \
		if (!(condition))                                                                   \
		{                                                                                   \
			check_failures++;                                                               \
			printf("%s:%d: CHECK(%s) failed: ", __FILE__, __LINE__, #condition);            \
			printf(__VA_ARGS__);                                                            \
			printf("\n");                                                                   \
		}                                                                                   \
	} while (0)

/* Format a 64-bit value in decimal; four results stay valid at a time. */
const char *check_u64(uint64_t value);

/* Print a suite's totals; return its exit code: 0 when every CHECK() passed. */
int check_report(const char *suite);

#endif
