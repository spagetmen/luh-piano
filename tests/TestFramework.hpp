// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Minimal self-contained test framework (no external dependencies).
#pragma once

#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace tf {

struct TestCase
{
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry()
{
    static std::vector<TestCase> r;
    return r;
}

inline int& failures()
{
    static int f = 0;
    return f;
}

inline const char*& currentTest()
{
    static const char* c = "";
    return c;
}

struct Registrar
{
    Registrar(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};

inline void fail(const char* file, int line, const std::string& msg)
{
    ++failures();
    std::printf("    FAIL %s:%d [%s] %s\n", file, line, currentTest(), msg.c_str());
}

extern std::atomic<long> gAllocations;
extern thread_local bool gCountAllocations; ///< counts allocations made by the calling thread only

} // namespace tf

#define TF_CAT2(a, b) a##b
#define TF_CAT(a, b) TF_CAT2(a, b)
#define TEST(name)                                                                                                     \
    static void TF_CAT(test_, name)();                                                                                 \
    static tf::Registrar TF_CAT(reg_, name)(#name, TF_CAT(test_, name));                                               \
    static void TF_CAT(test_, name)()

#define CHECK(cond)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond)) tf::fail(__FILE__, __LINE__, "CHECK(" #cond ")");                                                 \
    } while (0)

#define CHECK_MSG(cond, ...)                                                                                           \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            char b_[512];                                                                                              \
            std::snprintf(b_, sizeof b_, __VA_ARGS__);                                                                 \
            tf::fail(__FILE__, __LINE__, std::string("CHECK(" #cond ") ") + b_);                                       \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                                          \
    do                                                                                                                 \
    {                                                                                                                  \
        const double a_ = (a), b_ = (b), t_ = (tol);                                                                   \
        if (!(std::abs(a_ - b_) <= t_))                                                                                \
        {                                                                                                              \
            char m_[256];                                                                                              \
            std::snprintf(m_, sizeof m_, "%s = %.10g vs %s = %.10g (tol %.3g)", #a, a_, #b, b_, t_);                   \
            tf::fail(__FILE__, __LINE__, m_);                                                                          \
        }                                                                                                              \
    } while (0)

/** Print an informational line (shown with the test output). */
#define NOTE(...)                                                                                                      \
    do                                                                                                                 \
    {                                                                                                                  \
        std::printf("       ");                                                                                        \
        std::printf(__VA_ARGS__);                                                                                      \
        std::printf("\n");                                                                                             \
    } while (0)
