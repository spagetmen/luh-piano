// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - background solver for PianoDesign with a lock-free handover to the audio thread.
#pragma once

#include "sim/dsp/Design.hpp"
#include "sim/model/Telemetry.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace sim::dsp {

class DesignWorker
{
public:
    DesignWorker();
    ~DesignWorker();

    /** Starts the thread. `values` pre-sizes the realtime mailbox so submitValues never allocates. */
    void start(double sampleRate, const std::vector<double>& values);
    void stop();

    /** Non-realtime: replace the structured inputs (key maps, scala text). Triggers a rebuild. */
    void setProperties(const DesignInput& props);
    /** Realtime-safe: publish the current parameter vector (no allocation once sized). */
    void submitValues(const std::vector<double>& values);

    /** Realtime: take a freshly built design (or nullptr). Ownership passes to the caller until retire(). */
    PianoDesign* acquire();
    /** Realtime: hand back a design that is no longer used; freed on the worker thread. */
    void retire(PianoDesign* d);

    /** Synchronous build (offline rendering, prepare()). Uses the stored properties. */
    std::unique_ptr<PianoDesign> buildNow(const std::vector<double>& values, double sampleRate);

    double lastSolveMs() const { return lastMs_.load(std::memory_order_relaxed); }

private:
    void run();
    void collectGarbage();
    DesignInput snapshot(const std::vector<double>& values, double sampleRate);

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool quit_ = false;
    bool propsDirty_ = false;
    double sampleRate_ = 48000.0;
    DesignInput props_;              ///< guarded by mutex_
    std::vector<double> lastValues_; ///< worker thread only

    LatestValue<std::vector<double>> values_;
    std::atomic<PianoDesign*> ready_ {nullptr};
    std::array<std::atomic<PianoDesign*>, 8> garbage_ {};
    std::atomic<uint64_t> generation_ {0};
    std::atomic<double> lastMs_ {0.0};
};

} // namespace sim::dsp
