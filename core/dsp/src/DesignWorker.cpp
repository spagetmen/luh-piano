// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "DesignWorker.hpp"

#include <chrono>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace sim::dsp {

DesignWorker::DesignWorker()
{
    for (auto& g : garbage_) g.store(nullptr);
}

DesignWorker::~DesignWorker()
{
    stop();
    delete ready_.exchange(nullptr);
    collectGarbage();
}

void DesignWorker::start(double sampleRate, const std::vector<double>& values)
{
    stop();
    sampleRate_ = sampleRate;
    values_.initAll(values);
    lastValues_ = values;
    quit_ = false;
    thread_ = std::thread([this] { run(); });
}

void DesignWorker::stop()
{
    if (!thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

void DesignWorker::setProperties(const DesignInput& props)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int i = 0; i < kNumKeyMaps; ++i) props_.keymaps[i] = props.keymaps[i];
        props_.scl = props.scl;
        props_.kbm = props.kbm;
        propsDirty_ = true;
    }
    cv_.notify_one();
}

void DesignWorker::submitValues(const std::vector<double>& values)
{
    auto& back = values_.back();
    if (back.size() != values.size()) return; // not started (slots are pre-sized by start())
    std::copy(values.begin(), values.end(), back.begin());
    values_.publish();
}

PianoDesign* DesignWorker::acquire() { return ready_.exchange(nullptr, std::memory_order_acq_rel); }

void DesignWorker::retire(PianoDesign* d)
{
    if (!d) return;
    for (auto& g : garbage_)
    {
        PianoDesign* expected = nullptr;
        if (g.compare_exchange_strong(expected, d, std::memory_order_acq_rel)) return;
    }
    // All slots full (worker stalled): leak rather than free on the audio thread. Practically unreachable.
}

void DesignWorker::collectGarbage()
{
    for (auto& g : garbage_) delete g.exchange(nullptr, std::memory_order_acq_rel);
}

DesignInput DesignWorker::snapshot(const std::vector<double>& values, double sampleRate)
{
    DesignInput in;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int i = 0; i < kNumKeyMaps; ++i) in.keymaps[i] = props_.keymaps[i];
        in.scl = props_.scl;
        in.kbm = props_.kbm;
    }
    in.values = values;
    in.sampleRate = sampleRate;
    return in;
}

std::unique_ptr<PianoDesign> DesignWorker::buildNow(const std::vector<double>& values, double sampleRate)
{
    auto d = std::make_unique<PianoDesign>();
    buildDesign(snapshot(values, sampleRate), *d);
    d->generation = ++generation_;
    lastMs_.store(d->solveMs, std::memory_order_relaxed);
    return d;
}

void DesignWorker::run()
{
#if defined(_WIN32)
    // Solves take tens of milliseconds of a full core and run back to back during knob drags: they must never
    // compete with the host's audio threads (underruns were heard as pops after parameter changes).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    for (;;)
    {
        bool props = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(4), [this] { return quit_ || propsDirty_; });
            if (quit_) return;
            props = propsDirty_;
            propsDirty_ = false;
        }
        collectGarbage();
        bool fresh = values_.fetch();
        if (fresh) lastValues_ = values_.front();
        if (!(fresh || props) || lastValues_.empty()) continue;
        // Coalesce bursts (knob drags): wait briefly for the stream of changes to settle.
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (values_.fetch()) lastValues_ = values_.front();
        auto d = buildNow(lastValues_, sampleRate_);
        delete ready_.exchange(d.release(), std::memory_order_acq_rel); // an unconsumed older design is simply dropped
    }
}

} // namespace sim::dsp
