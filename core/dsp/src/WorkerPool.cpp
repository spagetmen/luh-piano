// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "WorkerPool.hpp"

#include <chrono>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <immintrin.h>
#define SIM_POOL_X86 1
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace sim::dsp {

namespace {

void cpuRelax()
{
#if SIM_POOL_X86
    _mm_pause();
#else
    std::this_thread::yield();
#endif
}

// How long a worker keeps polling after a job before it sleeps: the engine posts one job per control period and does
// the board and the mics in between (tens of microseconds), so this covers a host block; between blocks it sleeps.
constexpr auto kSpinTime = std::chrono::microseconds(200);

} // namespace

void WorkerPool::start(int workers)
{
    stop();
    quit_.store(false);
    for (int i = 0; i < workers; ++i) threads_.emplace_back([this] { workerLoop(); });
}

void WorkerPool::stop()
{
    if (threads_.empty()) return;
    quit_.store(true);
    gen_.fetch_add(1);
    gen_.notify_all();
    for (auto& t : threads_) t.join();
    threads_.clear();
}

bool WorkerPool::claimAndRun(uint32_t gen)
{
    uint64_t v = next_.load(std::memory_order_acquire);
    for (;;)
    {
        if (static_cast<uint32_t>(v >> 32) != gen) return false;
        const uint32_t i = static_cast<uint32_t>(v);
        // n_ / fn_ / ctx_ belong to this job while one of its items is unclaimed (the caller waits for all of them)
        if (i >= static_cast<uint32_t>(n_.load(std::memory_order_relaxed))) return false;
        if (next_.compare_exchange_weak(v, v + 1, std::memory_order_acq_rel, std::memory_order_acquire))
        {
            fn_.load(std::memory_order_relaxed)(ctx_.load(std::memory_order_relaxed), static_cast<int>(i));
            done_.fetch_add(1, std::memory_order_release);
            return true;
        }
    }
}

void WorkerPool::run(int n, Fn fn, void* ctx)
{
    if (n <= 0) return;
    if (threads_.empty() || n == 1)
    {
        for (int i = 0; i < n; ++i) fn(ctx, i);
        return;
    }
    const uint32_t g = gen_.load(std::memory_order_relaxed) + 1;
    // Close claiming before the job fields change: a worker that read the old next_ and then a new n_ fails its
    // compare-exchange (next_ changed), so it can never claim an index past the old job's end.
    next_.exchange((static_cast<uint64_t>(g) << 32) | 0xFFFFFFFFu, std::memory_order_acq_rel);
    fn_.store(fn, std::memory_order_relaxed);
    ctx_.store(ctx, std::memory_order_relaxed);
    n_.store(n, std::memory_order_relaxed);
    done_.store(0, std::memory_order_relaxed);
    next_.store(static_cast<uint64_t>(g) << 32, std::memory_order_release);
    gen_.store(g); // seq_cst: pairs with the workers' sleepers_ increment (one of the two sees the other)
    if (sleepers_.load() > 0) gen_.notify_all();
    while (claimAndRun(g)) {}
    while (done_.load(std::memory_order_acquire) < n) cpuRelax();
}

void WorkerPool::workerLoop()
{
#if SIM_POOL_X86
    _mm_setcsr(_mm_getcsr() | 0x8040u); // FTZ / DAZ like the audio thread (decaying resonators go denormal)
#endif
#if defined(_WIN32)
    // the caller waits for the items a worker has claimed: a worker must not be preempted by ordinary threads
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif
    uint32_t seen = gen_.load();
    while (!quit_.load(std::memory_order_relaxed))
    {
        uint32_t g = gen_.load(std::memory_order_acquire);
        if (g == seen)
        {
            const auto until = std::chrono::steady_clock::now() + kSpinTime;
            int spins = 0;
            while ((g = gen_.load(std::memory_order_acquire)) == seen && !quit_.load(std::memory_order_relaxed))
            {
                cpuRelax();
                if ((++spins & 63) == 0 && std::chrono::steady_clock::now() > until)
                {
                    sleepers_.fetch_add(1);
                    gen_.wait(seen);
                    sleepers_.fetch_sub(1);
                }
            }
        }
        seen = g;
        while (claimAndRun(g)) {}
    }
}

} // namespace sim::dsp
