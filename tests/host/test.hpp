// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The host tests' framework (no dependency): each TEST is a function registered at start-up, CHECK counts failures, and
// test_main.cpp's main runs them all and prints RESULT: PASSED or FAILED. Tests live in several files.
#pragma once

#include <cstdio>
#include <functional>
#include <utility>
#include <vector>

namespace omos::test {

inline int failures = 0, checks = 0;
inline std::vector<std::pair<const char *, std::function<void()>>> &Tests()
{
    static std::vector<std::pair<const char *, std::function<void()>>> tests;
    return tests;
}
struct Register {
    Register(const char *name, std::function<void()> f) { Tests().emplace_back(name, std::move(f)); }
};

}  // namespace omos::test

#define TEST(name) static void name(); static omos::test::Register register_##name(#name, name); static void name()
#define CHECK(cond) do { omos::test::checks++; if (!(cond)) { omos::test::failures++; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
