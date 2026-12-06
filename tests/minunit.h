/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MINUNIT_H
#define MINUNIT_H

#include <stdio.h>
#include <string.h>

extern int mu_tests_run;
extern int mu_failures;

#define MU_ASSERT(msg, cond) do { \
	mu_tests_run++; \
	if (!(cond)) { \
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
		mu_failures++; \
	} \
} while (0)

#define MU_ASSERT_U32(msg, expect, actual) do { \
	mu_tests_run++; \
	uint32_t _e = (uint32_t)(expect), _a = (uint32_t)(actual); \
	if (_e != _a) { \
		printf("FAIL %s:%d: %s (expected 0x%08X, got 0x%08X)\n", \
		       __FILE__, __LINE__, (msg), _e, _a); \
		mu_failures++; \
	} \
} while (0)

#define MU_ASSERT_INT(msg, expect, actual) do { \
	mu_tests_run++; \
	long _e = (long)(expect), _a = (long)(actual); \
	if (_e != _a) { \
		printf("FAIL %s:%d: %s (expected %ld, got %ld)\n", \
		       __FILE__, __LINE__, (msg), _e, _a); \
		mu_failures++; \
	} \
} while (0)

/* Variadic: a test body may contain top-level commas (e.g. a multi-name
 * declaration), which would otherwise be read as extra macro arguments. */
#define MU_MAIN(...) \
	int mu_tests_run = 0; \
	int mu_failures = 0; \
	int main(void) { \
		__VA_ARGS__ \
		printf("%d assertions, %d failures\n", mu_tests_run, mu_failures); \
		return mu_failures ? 1 : 0; \
	}

#endif
