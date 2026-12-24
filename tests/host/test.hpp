// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The host tests' framework (no dependency): each TEST is a function registered at start-up, CHECK counts failures, and
// test_main.cpp's main runs them all and prints RESULT: PASSED or FAILED. Tests live in several files.
#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <functional>
#include <utility>
#include <vector>

namespace omos::test {

inline int failures = 0, checks = 0;

// --sampled (the fast tier): the power-cut tests cut at a sample of their write cycles instead of every one. The first and
// last 32 cycles always run (a save's first erase and its finishing writes), then every 17th: 17 shares no factor with a
// program's 4 write cycles or an erase's 6, so the sample still lands on every phase of each command.
inline bool sampled = false;
inline bool CutPointSelected(long cut, long last)
{
    return !sampled || cut <= 32 || cut > last - 32 || cut % 17 == 0;
}
inline std::vector<std::pair<const char *, std::function<void()>>> &Tests()
{
    static std::vector<std::pair<const char *, std::function<void()>>> tests;
    return tests;
}
struct Register {
    Register(const char *name, std::function<void()> f) { Tests().emplace_back(name, std::move(f)); }
};

// Runs every registered test, or those whose names contain one of the arguments; --sampled, --share and --list as test_main.cpp says.
inline int RunTests(int argc, char **argv)
{
    std::vector<std::string> names;
    unsigned share = 0, shares = 1, index = 0;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "--sampled") == 0) {
            sampled = true;
        } else if (std::sscanf(argv[i], "--share=%u/%u", &share, &shares) == 2) {
            if (share >= shares) {
                std::printf("--share=K/N: K from 0 to N - 1\n");
                return 1;
            }
        } else if (std::strcmp(argv[i], "--list") == 0) {
            for (auto &entry : Tests())
                std::printf("%s\n", entry.first);
            return 0;
        } else {
            names.emplace_back(argv[i]);
        }
    }
    int ran = 0;
    for (auto &[name, test] : Tests()) {
        bool wanted = names.empty();
        for (const std::string &n : names)
            wanted = wanted || std::strstr(name, n.c_str()) != nullptr;
        if (!wanted || index++ % shares != share)
            continue;
        int before = failures;
        test();
        ran++;
        std::printf("%s %s\n", failures == before ? "PASS" : "FAIL", name);
        std::fflush(stdout);
    }
    if (ran == 0) {
        std::printf("no test matches\nRESULT: FAILED\n");
        return 1;
    }
    std::printf("%d tests%s, %d checks, %d failures\nRESULT: %s\n", ran, sampled ? " (power cuts sampled)" : "", checks, failures,
                failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}

}  // namespace omos::test

#define TEST(name) static void name(); static omos::test::Register register_##name(#name, name); static void name()
#define CHECK(cond) do { omos::test::checks++; if (!(cond)) { omos::test::failures++; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
