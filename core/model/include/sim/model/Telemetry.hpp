// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - realtime telemetry frame (engine -> editor).
//
// Fixed-size, trivially copyable, so any adapter can move it across threads or processes
// (VST3 DataExchange, a CLAP shared buffer, a pipe) with a memcpy. Slot meaning is declared
// by the descriptor (TelemetrySpec), so the GUI never hardcodes engine internals.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace sim {

struct TelemetryFrame
{
    static constexpr uint32_t kMagic = 0x53494D32; // "SIM2" (layout version: bump when the frame changes)
    static constexpr int kSlots = 48;
    static constexpr int kKeys = 128;

    enum KeyFlag : uint8_t
    {
        kKeyDown = 1u << 0,
        kKeyUndamped = 1u << 1,
        kKeyPrepared = 1u << 2,
        kKeyStruck = 1u << 3, ///< hammer in contact during this frame
    };

    uint32_t magic = kMagic;
    uint32_t sequence = 0;
    float values[kSlots] {};    ///< see TelemetrySpec in the descriptor
    float keyLevel[kKeys] {};   ///< 0..1 (perceptual) level per MIDI note
    uint8_t keyFlags[kKeys] {}; ///< KeyFlag bits per MIDI note
};
static_assert(std::is_trivially_copyable_v<TelemetryFrame>, "telemetry must be memcpy-able");

/** Single-producer / single-consumer "latest value" mailbox (lock-free triple buffer). */
template <typename T>
class LatestValue
{
public:
    /** Producer: write into the back buffer, then publish. */
    T& back() { return buf_[back_]; }
    void publish()
    {
        const int prev = middle_.exchange(back_ | kFresh, std::memory_order_acq_rel);
        back_ = prev & kIndexMask;
    }
    /** Consumer: returns true if a new value was swapped in; read it with front(). */
    bool fetch()
    {
        if (!(middle_.load(std::memory_order_relaxed) & kFresh)) return false;
        const int prev = middle_.exchange(front_, std::memory_order_acq_rel);
        front_ = prev & kIndexMask;
        return true;
    }
    const T& front() const { return buf_[front_]; }
    /** Not thread safe: pre-size / reset all slots before producer and consumer start. */
    void initAll(const T& v)
    {
        buf_[0] = v;
        buf_[1] = v;
        buf_[2] = v;
        middle_.store(2, std::memory_order_relaxed);
        back_ = 0;
        front_ = 1;
    }

private:
    static constexpr int kFresh = 4;
    static constexpr int kIndexMask = 3;
    T buf_[3] {};
    int back_ = 0;
    int front_ = 1;
    std::atomic<int> middle_ {2};
};

} // namespace sim
