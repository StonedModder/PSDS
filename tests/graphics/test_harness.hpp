/*
 * PSDS graphics/audio - shared host-test harness.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Same conventions as tests/native: each test prints its name, the binary
 * ends with "<N> tests, <M> checks, <F> failures" plus "# all N tests
 * passed" on success. Exit code is non-zero on any failure.
 */
#pragma once

#include <cmath>
#include <cstdio>

inline int g_failures = 0;
inline int g_checks = 0;
inline int g_tests = 0;
inline const char *g_current = "";

inline void begin(const char *name)
{
    g_current = name;
    ++g_tests;
    std::printf("test %s\n", name);
}

inline void fail(const char *file, int line, const char *expr)
{
    ++g_failures;
    std::printf("FAIL %s (%s:%d): %s\n", g_current, file, line, expr);
}

inline void fail_value(const char *file, int line, const char *expr, double got, double want)
{
    ++g_failures;
    std::printf("FAIL %s (%s:%d): %s got %.12g want %.12g\n", g_current, file, line, expr, got, want);
}

inline int finish()
{
    std::printf("%d tests, %d checks, %d failures\n", g_tests, g_checks, g_failures);
    if (g_failures == 0)
        std::printf("# all %d tests passed\n", g_tests);
    return g_failures == 0 ? 0 : 1;
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++g_checks;                                                                                \
        if (!(expr))                                                                               \
            fail(__FILE__, __LINE__, #expr);                                                       \
    } while (false)

#define CHECK_EQ(got, want)                                                                        \
    do                                                                                             \
    {                                                                                              \
        ++g_checks;                                                                                \
        const double check_got = (double)(got);                                                    \
        const double check_want = (double)(want);                                                  \
        if (!(check_got == check_want))                                                            \
            fail_value(__FILE__, __LINE__, #got " == " #want, check_got, check_want);              \
    } while (false)

#define CHECK_CLOSE(got, want, tolerance)                                                          \
    do                                                                                             \
    {                                                                                              \
        ++g_checks;                                                                                \
        const double check_got = (double)(got);                                                    \
        const double check_want = (double)(want);                                                  \
        const double check_tolerance = (double)(tolerance);                                        \
        if (!(std::fabs(check_got - check_want) <= check_tolerance))                                \
            fail_value(__FILE__, __LINE__, #got " ~= " #want, check_got, check_want);              \
    } while (false)
