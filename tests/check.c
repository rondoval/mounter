/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * check.c — the counters and helpers behind check.h.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "check.h"

#define U64_DIGITS      20      /* decimal digits of the largest 64-bit value */
#define U64_RESULTS     4       /* check_u64() results valid at a time */
#define DECIMAL         10

unsigned long check_count;
unsigned long check_failures;

/**
 * check_u64() - Format a 64-bit value in decimal.
 * @value: the value
 *
 * For messages: the C library of the 68k build may not print 64-bit values.
 *
 * Return: the digits, in one of U64_RESULTS buffers used in turn
 */
const char *check_u64(uint64_t value)
{
	static char results[U64_RESULTS][U64_DIGITS + 1];
	static unsigned int next;
	char *end = results[next] + U64_DIGITS;
	next = (next + 1) % U64_RESULTS;
	*end = '\0';
	do
	{
		*--end = (char)('0' + value % DECIMAL);
		value /= DECIMAL;
	} while (value);
	return end;
}

/**
 * check_report() - Print a suite's totals.
 * @suite: its name
 *
 * Return: 0 when every CHECK() passed, else 1
 */
int check_report(const char *suite)
{
	printf("%s: %lu checks, %lu failed\n", suite, check_count, check_failures);
	return check_failures ? 1 : 0;
}
