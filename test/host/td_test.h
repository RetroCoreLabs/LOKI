/**************************************************************************
** HOST TEST HARNESS - shared CHECK macros + TB_RESULT verdict           **
**                                                                       **
** Deliberately IDENTICAL in spirit to the per-file macros the            **
** NDDeviceCore host tests roll by hand (the test_*.c files there): the    **
** verdict line is the nd-120 Verilator convention "TB_RESULT: PASS|FAIL", **
** which CTest greps for (PASS_REGULAR_EXPRESSION). A test that can pass   **
** silently can fail silently, so the exit code alone is not trusted.      **
**                                                                       **
** One mental model across both test trees; this header just removes the   **
** copy-paste. Each test is a single translation unit, so the file-static  **
** counters below are per-executable - exactly what we want.              **
***************************************************************************/
#ifndef TD_TEST_H
#define TD_TEST_H

#include <stdio.h>
#include <string.h>   /* strcmp for CHECK_STR_EQ */

static int g_failures = 0;
static int g_checks   = 0;

/* Boolean check. */
#define CHECK(cond, msg) do {                                            \
        g_checks++;                                                      \
        if (!(cond)) {                                                   \
            printf("  FAIL: %s  (%s:%d)\n", (msg), __FILE__, __LINE__);  \
            g_failures++;                                                \
        }                                                               \
    } while (0)

/* Equality check. Values printed in OCTAL - ND-native, matching the core
 * tests so a mismatch reads the way the hardware manuals do. */
#define CHECK_EQ(actual, expected, msg) do {                             \
        g_checks++;                                                      \
        if ((unsigned long)(actual) != (unsigned long)(expected)) {     \
            printf("  FAIL: %s - expected %lo, got %lo (octal)  (%s:%d)\n", \
                   (msg), (unsigned long)(expected),                     \
                   (unsigned long)(actual), __FILE__, __LINE__);         \
            g_failures++;                                                \
        }                                                               \
    } while (0)

/* String-equality check. Prints both strings on mismatch so a format
 * regression is readable at a glance (used by the debug-formatter test). */
#define CHECK_STR_EQ(actual, expected, msg) do {                         \
        g_checks++;                                                      \
        if (strcmp((actual), (expected)) != 0) {                        \
            printf("  FAIL: %s - expected \"%s\", got \"%s\"  (%s:%d)\n", \
                   (msg), (expected), (actual), __FILE__, __LINE__);     \
            g_failures++;                                                \
        }                                                               \
    } while (0)

/* Emit the machine-checkable verdict and return the process exit code.
 * Use as the last statement of main():  TD_DONE();  */
#define TD_DONE() do {                                                   \
        printf("TB_RESULT: %s  (%d checks, %d failures)\n",              \
               (g_failures == 0) ? "PASS" : "FAIL", g_checks, g_failures); \
        return (g_failures == 0) ? 0 : 1;                               \
    } while (0)

#endif /* TD_TEST_H */
