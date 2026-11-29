// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - a tiny fork/join pool for the audio thread: run(n, fn, ctx) calls fn(ctx, i) for i in [0, n) on the
// calling thread and the workers, and returns when every item is done. No allocation, no locks on the calling side.
//
// Items are claimed from one 64-bit atomic (job generation << 32 | next index), so a worker that wakes late can never
// claim an item of a newer job, and a claimed item keeps its job's parameters valid (the caller waits for all of them).
// Workers spin for a short while after each job (the engine posts one per control period, ~0.7 ms at 48 kHz) and then
// sleep on the generation counter; the caller works on items too, so a sleeping or preempted worker only costs speed.
// Threads are created and joined in start() / stop(), never on the audio thread.
#pragma once

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace sim::dsp {

class WorkerPool
{
public:
    using Fn = void (*)(void* ctx, int item);

    WorkerPool() = default;
    ~WorkerPool() { stop(); }
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    /** Starts `workers` threads (0 = none; the caller then runs every item itself). Not realtime-safe. */
    void start(int workers);
    void stop();
    int workers() const { return static_cast<int>(threads_.size()); }

    /** Realtime: fn(ctx, i) for every i in [0, n), spread over the caller and the workers. */
    void run(int n, Fn fn, void* ctx);

private:
    void workerLoop();
    bool claimAndRun(uint32_t gen);

    std::vector<std::thread> threads_;
    std::atomic<uint64_t> next_ {0};      ///< generation << 32 | next unclaimed item
    std::atomic<uint32_t> gen_ {0};       ///< bumped per job; workers sleep on it
    std::atomic<int> done_ {0};           ///< items finished in the current job
    std::atomic<int> sleepers_ {0};
    std::atomic<bool> quit_ {false};
    // the job (published by the release store of next_; relaxed atomics: a late worker may read them while the next
    // job is being posted, and then fails its claim)
    std::atomic<Fn> fn_ {nullptr};
    std::atomic<void*> ctx_ {nullptr};
    std::atomic<int> n_ {0};
};

} // namespace sim::dsp
