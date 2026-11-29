// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "TestFramework.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <new>

namespace tf {
std::atomic<long> gAllocations {0};
thread_local bool gCountAllocations = false;
} // namespace tf

// Count heap allocations (used to prove the audio path is allocation-free).
void* operator new(std::size_t n)
{
    if (tf::gCountAllocations) tf::gAllocations.fetch_add(1);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void* operator new(std::size_t n, std::align_val_t al)
{
    if (tf::gCountAllocations) tf::gAllocations.fetch_add(1);
#if defined(_MSC_VER)
    if (void* p = _aligned_malloc(n ? n : 1, static_cast<size_t>(al))) return p;
#else
    if (void* p = std::aligned_alloc(static_cast<size_t>(al), ((n ? n : 1) + static_cast<size_t>(al) - 1) / static_cast<size_t>(al) * static_cast<size_t>(al))) return p;
#endif
    throw std::bad_alloc();
}
void* operator new[](std::size_t n, std::align_val_t al) { return ::operator new(n, al); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
#if defined(_MSC_VER)
void operator delete(void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { _aligned_free(p); }
#else
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
#endif

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0;
    for (const auto& t : tf::registry())
    {
        if (filter && !std::strstr(t.name, filter)) continue;
        tf::currentTest() = t.name;
        const int before = tf::failures();
        const auto t0 = std::chrono::steady_clock::now();
        t.fn();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s %-52s %9.1f ms\n", tf::failures() == before ? "[ OK ]" : "[FAIL]", t.name, ms);
        ++run;
    }
    std::printf("\n%d tests, %d failed checks\n", run, tf::failures());
    return tf::failures() == 0 ? 0 : 1;
}
