/*
 * ps5-3ds - host tests for the PSDS guest OS service layer.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Test harness matching tests/native conventions: one line per test,
 * "# all N tests passed" on success. Register tests with:
 *
 *   TEST(display_name, function_name) { ... CHECK(expr); ... }
 */
#pragma once

#include <cstdio>
#include <string>
#include <vector>

namespace harness
{

inline int failures = 0;
inline int current = 0;
inline const char *current_name = "";

inline bool check(bool condition, const char *expression, int line,
                  const char *file)
{
    if (!condition)
    {
        std::printf("not ok %d - %s (%s:%d): %s\n", current, current_name, file,
                    line, expression);
        ++failures;
    }
    return condition;
}

#define CHECK(expr)                                                            \
    do                                                                         \
    {                                                                          \
        if (!::harness::check((expr), #expr, __LINE__, __FILE__))              \
            return;                                                            \
    } while (0)

struct Test
{
    const char *name;
    void (*fn)();
};

inline std::vector<Test> &registry()
{
    static std::vector<Test> tests;
    return tests;
}

struct Registrar
{
    Registrar(const char *name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline void run(const char *name, void (*fn)())
{
    ++current;
    current_name = name;
    const int before = failures;
    fn();
    if (failures == before)
        std::printf("ok %d - %s\n", current, name);
}

inline int run_all()
{
    for (const auto &test : registry())
        run(test.name, test.fn);
    if (failures != 0)
    {
        std::printf("# %d of %d checks failed\n", failures, current);
        return 1;
    }
    std::printf("# all %d tests passed\n", current);
    return 0;
}

} // namespace harness

#define TEST(display, fn_name)                                                 \
    static void fn_name();                                                     \
    static ::harness::Registrar reg_##fn_name(display, fn_name);               \
    static void fn_name()
