// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - IProcessor implementation for the piano. Everything thread-related that every plugin format
// would otherwise re-implement lives here: state handover, out-of-band parameter/event queues,
// model rebuild scheduling, MIDI controller -> parameter mapping, telemetry rate, and running the engine at
// an internal sample rate below the host's (resampled to the host rate).
#include "sim/dsp/Factory.hpp"
#include "sim/dsp/PianoParams.hpp"
#include "sim/model/MidiMap.hpp"
#include "sim/model/StateCodec.hpp"

#include "DesignWorker.hpp"
#include "Engine.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <xmmintrin.h>
#define SIM_HAS_MXCSR 1
#endif

namespace sim::dsp {

namespace {

/** Flush-to-zero + denormals-are-zero while the engine runs: decaying resonators otherwise end up in the
 *  denormal range, where every multiply costs ~100x. Restores the host's mode afterwards. */
struct DenormalGuard
{
#if SIM_HAS_MXCSR
    unsigned int saved = _mm_getcsr();
    DenormalGuard() { _mm_setcsr(saved | 0x8040u); }
    ~DenormalGuard() { _mm_setcsr(saved); }
#endif
};

/** Single-producer single-consumer ring. */
template <typename T, int N>
class SpscRing
{
public:
    bool push(const T& v)
    {
        const int w = write_.load(std::memory_order_relaxed);
        const int next = (w + 1) % N;
        if (next == read_.load(std::memory_order_acquire)) return false;
        buf_[static_cast<size_t>(w)] = v;
        write_.store(next, std::memory_order_release);
        return true;
    }
    bool pop(T& v)
    {
        const int r = read_.load(std::memory_order_relaxed);
        if (r == write_.load(std::memory_order_acquire)) return false;
        v = buf_[static_cast<size_t>(r)];
        read_.store((r + 1) % N, std::memory_order_release);
        return true;
    }

private:
    std::array<T, N> buf_ {};
    std::atomic<int> write_ {0}, read_ {0};
};

/** Band-limited interpolator from the engine's internal rate up to the host rate: windowed sinc (Kaiser, beta 8,
 *  kTaps taps at the internal rate, cut-off at 0.45 of the internal rate) from a polyphase table with linear
 *  interpolation between phases. Causal with a fixed delay of kHalf internal samples. */
class Upsampler
{
public:
    static constexpr int kTaps = 32;
    static constexpr int kHalf = kTaps / 2;
    static constexpr int kPhases = 512;
    static constexpr int kRing = 1 << 14; // internal samples kept per channel (power of two)

    Upsampler()
    {
        auto bessel0 = [](double x) {
            double s = 1.0, t = 1.0;
            for (int k = 1; k < 30; ++k)
            {
                t *= (x / (2.0 * k)) * (x / (2.0 * k));
                s += t;
            }
            return s;
        };
        constexpr double beta = 8.0, fc = 0.45, pi = 3.14159265358979323846;
        const double i0b = bessel0(beta);
        table_.assign(static_cast<size_t>((kPhases + 1) * kTaps), 0.0f);
        for (int p = 0; p <= kPhases; ++p)
        {
            const double frac = static_cast<double>(p) / kPhases;
            double sum = 0.0, h[kTaps];
            for (int i = 0; i < kTaps; ++i)
            {
                const double x = frac + (kHalf - 1 - i); // distance (internal samples) of tap i from the read time
                const double u = x / kHalf;
                const double w = std::abs(u) < 1.0 ? bessel0(beta * std::sqrt(1.0 - u * u)) / i0b : 0.0;
                h[i] = (std::abs(x) < 1e-12 ? 2.0 * fc : std::sin(2.0 * pi * fc * x) / (pi * x)) * w;
                sum += h[i];
            }
            for (int i = 0; i < kTaps; ++i) table_[static_cast<size_t>(p * kTaps + i)] = static_cast<float>(h[i] / sum); // unity DC
        }
    }

    void prepare(int channels) { ring_.assign(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(kRing), 0.0f)); }
    void clear()
    {
        for (auto& r : ring_) std::fill(r.begin(), r.end(), 0.0f);
    }
    /** Stores internal samples [k0, k0 + n) of channel c (x = nullptr: zeros). */
    void push(int c, int64_t k0, const float* x, int n)
    {
        float* r = ring_[static_cast<size_t>(c)].data();
        for (int i = 0; i < n; ++i) r[static_cast<size_t>((k0 + i) & (kRing - 1))] = x ? x[i] : 0.0f;
    }
    /** Band-limited value of channel c at internal time t; reads samples floor(t) - kHalf + 1 .. floor(t) + kHalf. */
    float read(int c, double t) const
    {
        const double ft = std::floor(t);
        const int64_t kb = static_cast<int64_t>(ft);
        const double pf = (t - ft) * kPhases;
        const int p = std::min(static_cast<int>(pf), kPhases - 1);
        const float mix = static_cast<float>(pf - p);
        const float* h0 = table_.data() + static_cast<size_t>(p) * kTaps;
        const float* h1 = h0 + kTaps;
        const float* r = ring_[static_cast<size_t>(c)].data();
        float acc = 0.0f;
        for (int i = 0; i < kTaps; ++i) acc += (h0[i] + mix * (h1[i] - h0[i])) * r[static_cast<size_t>((kb - kHalf + 1 + i) & (kRing - 1))];
        return acc;
    }

private:
    std::vector<float> table_;
    std::vector<std::vector<float>> ring_;
};

const char* const kKeyMapKeys[kNumKeyMaps] = {kPropDetune, kPropGain, kPropStrike, kPropHardness, kPropDamper, kPropPrep, kPropUnison};

class PianoProcessor final : public IProcessor
{
public:
    PianoProcessor() : desc_(pianoDescriptor())
    {
        values_ = desc_.params.defaults();
        shared_ = values_;
        index_ = paramIndexTable();
        storeMidiMap(defaultMidiMap(desc_));
        scratchL_.assign(8192, 0.0f);
        scratchR_.assign(8192, 0.0f);
        pushPropertiesToWorker();
    }

    ~PianoProcessor() override { release(); }

    // ------------------------------------------------------------------ lifecycle
    void prepare(const ProcessSetup& setup) override
    {
        release();
        setup_ = setup;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            values_ = shared_;
            hostState_.store(false);
        }
        // internal rate: never above the host's; the engine and the model are built for it
        const int capIndex = std::clamp(static_cast<int>(values_[static_cast<size_t>(index_[kSysInternalRate])]), 0, 4);
        const double cap = kInternalRateCaps[capIndex];
        engineRate_ = cap > 0.0 ? std::min(setup.sampleRate, cap) : setup.sampleRate;
        resample_ = engineRate_ < setup.sampleRate - 0.5;
        ratio_ = engineRate_ / setup.sampleRate;
        const int maxBlock = std::max(setup.maxBlockSize, 32);
        scratchL_.assign(static_cast<size_t>(maxBlock), 0.0f);
        scratchR_.assign(static_cast<size_t>(maxBlock), 0.0f);
        for (auto& s : scratchAux_) s.assign(static_cast<size_t>(maxBlock), 0.0f);
        const int maxInternal = static_cast<int>(std::ceil(maxBlock * ratio_)) + 4;
        if (resample_)
        {
            for (auto& s : internal_) s.assign(static_cast<size_t>(maxInternal), 0.0f);
            for (auto& s : extInternal_) s.assign(static_cast<size_t>(maxInternal), 0.0f);
            up_.prepare(2 * kNumOutputBuses);
            hostPos_ = 0;
            enginePos_ = 0;
        }
        engine_.prepare(engineRate_, resample_ ? maxInternal : maxBlock, values_.data(), 0xA5E5EEDu);
        engine_.setThreads(std::clamp(static_cast<int>(values_[static_cast<size_t>(index_[kSysThreads])]), 0, 3) + 1);
        design_ = worker_.buildNow(values_, engineRate_).release();
        engine_.setDesign(design_);
        if (!setup.offline) worker_.start(engineRate_, values_);
        designDirty_ = false;
        propsDirty_.store(false);
        telCountdown_ = 0;
        prepared_ = true;
    }

    void release() override
    {
        worker_.stop();
        if (PianoDesign* d = worker_.acquire()) delete d;
        engine_.setDesign(nullptr);
        delete design_;
        design_ = nullptr;
        prepared_ = false;
    }

    int latencySamples() const override { return resample_ ? static_cast<int>(std::lround(Upsampler::kHalf / ratio_)) : 0; }

    // ------------------------------------------------------------------ realtime
    ProcessStatus process(const ProcessData& data) noexcept override
    {
        ProcessStatus status;
        numChanged_ = 0;
        if (!prepared_)
        {
            // parameter flush while inactive (hosts and the validator do this): keep the values
            if (data.numParamChanges > 0)
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                for (int i = 0; i < data.numParamChanges; ++i)
                {
                    const ParamChange& c = data.paramChanges[i];
                    if (c.id >= kMaxParamId || index_[c.id] < 0) continue;
                    const double v = clampPlain(desc_.params.at(static_cast<size_t>(index_[c.id])), c.plain);
                    values_[static_cast<size_t>(index_[c.id])] = v;
                    shared_[static_cast<size_t>(index_[c.id])] = v;
                }
            }
            status.silent = true;
            return status;
        }
        const DenormalGuard ftz;
        const auto t0 = std::chrono::steady_clock::now();

        // 1. state from the host (setState / preset load on another thread)
        if (hostState_.load(std::memory_order_acquire) && stateMutex_.try_lock())
        {
            values_ = shared_; // same size: no allocation
            hostState_.store(false, std::memory_order_release);
            stateMutex_.unlock();
            designDirty_ = true;
            engine_.allNotesOff();
        }
        if (resetRequested_.exchange(false))
        {
            engine_.reset();
            if (resample_) up_.clear();
        }

        // 2. out-of-band parameter changes (before the rebuild check, so offline renders see them at once)
        ParamChange pc;
        while (oobParams_.pop(pc)) applyParam(pc.id, pc.plain);

        // 3. model rebuilds
        if (propsDirty_.exchange(false)) designDirty_ = true;
        if (setup_.offline)
        {
            if (designDirty_)
            {
                // offline: solve synchronously so renders are deterministic (allowed to block)
                PianoDesign* d = worker_.buildNow(values_, engineRate_).release();
                engine_.setDesign(d);
                delete design_;
                design_ = d;
                designDirty_ = false;
            }
        }
        else if (PianoDesign* d = worker_.acquire())
        {
            engine_.setDesign(d);
            worker_.retire(design_);
            design_ = d;
        }

        // 4. UI events (on-screen keyboard)
        Event ev;
        while (uiEvents_.pop(ev)) applyEvent(ev);

        // 5. sample-accurate events and automation
        const int n = data.numSamples;
        float* outL = data.numOutputs > 0 && data.outputs ? data.outputs[0] : nullptr;
        float* outR = data.numOutputs > 1 && data.outputs ? data.outputs[1] : outL;
        const bool bypass = values_[static_cast<size_t>(index_[kBypass])] > 0.5;
        if (n > static_cast<int>(scratchL_.size())) return status; // host broke its maxBlockSize promise
        float* L = bypass || !outL ? scratchL_.data() : outL;
        float* R = bypass || !outR || outR == outL ? scratchR_.data() : outR;
        // output buses: main + connected aux pairs (a mono aux renders into scratch and is folded below)
        float* base[2 * kNumOutputBuses] {};
        base[0] = L;
        base[1] = R;
        const int numAux = bypass ? 0 : std::min(data.auxOutputs ? data.numAuxOutputs : 0, kNumAuxOutputs);
        for (int a = 0; a < numAux; ++a)
        {
            const AudioBus& bus = data.auxOutputs[a];
            if (!bus.channels || bus.numChannels < 1 || !bus.channels[0]) continue;
            base[2 + 2 * a] = bus.channels[0];
            base[3 + 2 * a] = bus.numChannels > 1 && bus.channels[1] ? bus.channels[1] : scratchAux_[static_cast<size_t>(a)].data();
        }
        if (resample_)
            renderResampled(data, base, n);
        else
            renderDirect(data, base, n);

        auto clearBus = [n](float* const* ch, int numCh, int from) {
            for (int c = from; c < numCh; ++c)
                if (ch[c]) std::memset(ch[c], 0, sizeof(float) * static_cast<size_t>(n));
        };
        if (bypass)
        {
            if (data.outputs) clearBus(data.outputs, data.numOutputs, 0);
            for (int a = 0; data.auxOutputs && a < data.numAuxOutputs; ++a)
                if (data.auxOutputs[a].channels) clearBus(data.auxOutputs[a].channels, data.auxOutputs[a].numChannels, 0);
        }
        else
        {
            if (outL && outR == outL) // mono host bus: fold down
                for (int i = 0; i < n; ++i) outL[i] = 0.5f * (L[i] + R[i]);
            if (data.outputs) clearBus(data.outputs, data.numOutputs, 2);
            for (int a = 0; data.auxOutputs && a < data.numAuxOutputs; ++a)
            {
                const AudioBus& bus = data.auxOutputs[a];
                if (!bus.channels) continue;
                if (a >= numAux)
                    clearBus(bus.channels, bus.numChannels, 0);
                else if (bus.numChannels == 1 && bus.channels[0])
                    for (int i = 0; i < n; ++i) bus.channels[0][i] = 0.5f * (bus.channels[0][i] + scratchAux_[static_cast<size_t>(a)][static_cast<size_t>(i)]);
                else
                    clearBus(bus.channels, bus.numChannels, 2);
            }
        }

        // 6. ask for a new model if structural parameters moved (worker coalesces bursts)
        if (designDirty_ && !setup_.offline)
        {
            worker_.submitValues(values_);
            designDirty_ = false;
        }
        publishShared();

        status.silent = bypass || engine_.isSilent();
        status.changed = changed_.data();
        status.numChanged = numChanged_;
        const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double budget = n / setup_.sampleRate;
        cpu_ = 0.9f * cpu_ + 0.1f * static_cast<float>(used / std::max(budget, 1e-9));
        telCountdown_ -= n;
        if (telCountdown_ <= 0)
        {
            telCountdown_ = static_cast<int>(setup_.sampleRate / 30.0);
            engine_.fillTelemetry(tel_);
            tel_.values[kTelCpu] = cpu_ * 100.0f;
            tel_.values[kTelLastCC] = static_cast<float>(lastCC_);
            tel_.values[kTelLastCCValue] = lastCCValue_;
            tel_.values[kTelInternalRate] = static_cast<float>(engineRate_ * 1e-3);
            tel_.values[kTelLatency] = static_cast<float>(latencySamples() * 1000.0 / setup_.sampleRate);
            ++tel_.sequence;
            status.telemetry = &tel_;
        }
        return status;
    }

    // ------------------------------------------------------------------ non-realtime API
    void setParam(ParamId id, double plain) override
    {
        const ParamSpec* p = desc_.params.find(id);
        if (!p) return;
        plain = clampPlain(*p, plain);
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            shared_[static_cast<size_t>(index_[id])] = plain;
        }
        if (prepared_)
            oobParams_.push(ParamChange {0, id, plain});
        else
            values_[static_cast<size_t>(index_[id])] = plain;
    }

    double getParam(ParamId id) const override
    {
        if (!desc_.params.find(id)) return 0.0;
        std::lock_guard<std::mutex> lock(stateMutex_);
        return shared_[static_cast<size_t>(index_[id])];
    }

    std::string saveState() const override
    {
        StateData s;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            s.values = shared_;
            s.presetName = presetName_;
        }
        {
            std::lock_guard<std::mutex> lock(propMutex_);
            for (const auto& [k, v] : props_) s.properties.emplace_back(k, v);
        }
        return encodeState(desc_, s);
    }

    bool loadState(std::string_view text) override
    {
        StateData s;
        if (!decodeState(desc_, text, s)) return false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            shared_ = s.values;
            presetName_ = s.presetName;
            if (!prepared_) values_ = shared_;
        }
        std::string midi;
        {
            std::lock_guard<std::mutex> lock(propMutex_);
            props_.clear();
            for (auto& [k, v] : s.properties) props_[k] = v;
            const auto it = props_.find(kPropMidiMap);
            if (it != props_.end()) midi = it->second;
        }
        storeMidiMap(decodeMidiMap(desc_, midi));
        pushPropertiesToWorker();
        hostState_.store(true, std::memory_order_release);
        return true;
    }

    void setProperty(std::string_view key, std::string_view value) override
    {
        if (!desc_.findProperty(key)) return;
        {
            std::lock_guard<std::mutex> lock(propMutex_);
            props_[std::string(key)] = std::string(value);
        }
        if (key == kPropMidiMap)
        {
            storeMidiMap(decodeMidiMap(desc_, value)); // a controller map needs no model rebuild
            return;
        }
        pushPropertiesToWorker();
    }

    std::string getProperty(std::string_view key) const override
    {
        std::lock_guard<std::mutex> lock(propMutex_);
        const auto it = props_.find(std::string(key));
        return it == props_.end() ? std::string() : it->second;
    }

    void setPresetName(std::string_view name) override
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        presetName_ = std::string(name);
    }

    void queueEvent(const Event& e) override { uiEvents_.push(e); }
    void requestReset() override { resetRequested_.store(true); }
    double tailSeconds() const override { return 30.0; }

private:
    /** Engine at the host rate: render between events, sample accurate. */
    void renderDirect(const ProcessData& data, float* const* base, int n)
    {
        int pos = 0, ei = 0, pi = 0;
        while (pos < n)
        {
            while (pi < data.numParamChanges && data.paramChanges[pi].sampleOffset <= pos)
            {
                applyParam(data.paramChanges[pi].id, data.paramChanges[pi].plain);
                ++pi;
            }
            while (ei < data.numEvents && data.events[ei].sampleOffset <= pos) applyEvent(data.events[ei++]);
            int next = n;
            if (pi < data.numParamChanges) next = std::min(next, std::max(data.paramChanges[pi].sampleOffset, pos + 1));
            if (ei < data.numEvents) next = std::min(next, std::max(data.events[ei].sampleOffset, pos + 1));
            const float* ext[2] = {nullptr, nullptr};
            int numExt = 0;
            if (data.inputs && data.numInputs > 0)
            {
                numExt = std::min(data.numInputs, 2);
                for (int c = 0; c < numExt; ++c) ext[c] = data.inputs[c] ? data.inputs[c] + pos : nullptr;
            }
            float* out[2 * kNumOutputBuses] {};
            for (int c = 0; c < 2 * kNumOutputBuses; ++c) out[c] = base[c] ? base[c] + pos : nullptr;
            engine_.render(out, numExt ? ext : nullptr, numExt, next - pos);
            pos = next;
        }
        for (; pi < data.numParamChanges; ++pi) applyParam(data.paramChanges[pi].id, data.paramChanges[pi].plain);
        for (; ei < data.numEvents; ++ei) applyEvent(data.events[ei]);
    }

    /** Engine at the internal rate, upsampled to the host rate. An event at absolute host sample e is applied before
     *  internal sample ceil(e * ratio): independent of how the host splits its blocks (renders stay deterministic). */
    void renderResampled(const ProcessData& data, float* const* base, int n)
    {
        // internal samples needed for this block: through floor((hostPos + n - 1) * ratio)
        const int64_t need = static_cast<int64_t>(std::floor(static_cast<double>(hostPos_ + n - 1) * ratio_)) + 1;
        const int count = static_cast<int>(std::clamp<int64_t>(need - enginePos_, 0, static_cast<int64_t>(internal_[0].size())));
        auto internalIndex = [&](int32_t offset) { // block-relative internal position of a host sample offset
            const int64_t k = static_cast<int64_t>(std::ceil(static_cast<double>(hostPos_ + offset) * ratio_ - 1e-9)) - enginePos_;
            return static_cast<int>(std::clamp<int64_t>(k, 0, count));
        };
        // external excitation input: linear interpolation onto the internal grid (an excitation, not a programme)
        int numExt = 0;
        const float* extBase[2] = {nullptr, nullptr};
        if (data.inputs && data.numInputs > 0)
        {
            numExt = std::min(data.numInputs, 2);
            for (int c = 0; c < numExt; ++c)
            {
                float* dst = extInternal_[static_cast<size_t>(c)].data();
                const float* src = data.inputs[c];
                for (int i = 0; i < count; ++i)
                {
                    const double ht = static_cast<double>(enginePos_ + i) / ratio_ - static_cast<double>(hostPos_);
                    const int h0 = std::clamp(static_cast<int>(std::floor(ht)), 0, n - 1), h1 = std::min(h0 + 1, n - 1);
                    const float f = static_cast<float>(std::clamp(ht - h0, 0.0, 1.0));
                    dst[i] = src ? src[h0] + f * (src[h1] - src[h0]) : 0.0f;
                }
                extBase[c] = dst;
            }
        }
        int pos = 0, ei = 0, pi = 0;
        while (pos < count)
        {
            while (pi < data.numParamChanges && internalIndex(data.paramChanges[pi].sampleOffset) <= pos)
            {
                applyParam(data.paramChanges[pi].id, data.paramChanges[pi].plain);
                ++pi;
            }
            while (ei < data.numEvents && internalIndex(data.events[ei].sampleOffset) <= pos) applyEvent(data.events[ei++]);
            int next = count;
            if (pi < data.numParamChanges) next = std::min(next, std::max(internalIndex(data.paramChanges[pi].sampleOffset), pos + 1));
            if (ei < data.numEvents) next = std::min(next, std::max(internalIndex(data.events[ei].sampleOffset), pos + 1));
            const float* ext[2] = {extBase[0] ? extBase[0] + pos : nullptr, extBase[1] ? extBase[1] + pos : nullptr};
            float* out[2 * kNumOutputBuses] {};
            for (int c = 0; c < 2 * kNumOutputBuses; ++c) out[c] = base[c] ? internal_[static_cast<size_t>(c)].data() + pos : nullptr;
            engine_.render(out, numExt ? ext : nullptr, numExt, next - pos);
            pos = next;
        }
        // changes that map past this block's last internal sample apply before the next one (nothing renders between)
        for (; pi < data.numParamChanges; ++pi) applyParam(data.paramChanges[pi].id, data.paramChanges[pi].plain);
        for (; ei < data.numEvents; ++ei) applyEvent(data.events[ei]);
        // an unconnected bus stores zeros, so connecting it later does not replay old audio
        for (int c = 0; c < 2 * kNumOutputBuses; ++c) up_.push(c, enginePos_, base[c] ? internal_[static_cast<size_t>(c)].data() : nullptr, count);
        enginePos_ += count;
        // host samples: internal time j * ratio - kHalf (the interpolator's fixed delay; newest tap = floor(j * ratio))
        for (int c = 0; c < 2 * kNumOutputBuses; ++c)
        {
            if (!base[c]) continue;
            float* dst = base[c];
            for (int j = 0; j < n; ++j) dst[j] = up_.read(c, static_cast<double>(hostPos_ + j) * ratio_ - Upsampler::kHalf);
        }
        hostPos_ += n;
    }

    void applyParam(ParamId id, double plain)
    {
        if (id >= kMaxParamId || index_[id] < 0) return;
        const ParamSpec& p = desc_.params.at(static_cast<size_t>(index_[id]));
        plain = clampPlain(p, plain);
        double& slot = values_[static_cast<size_t>(index_[id])];
        if (slot == plain) return;
        slot = plain;
        if (p.flags & kParamRebuildsModel) designDirty_ = true;
        publishPending_ = true;
    }

    void applyEvent(const Event& e)
    {
        switch (e.kind)
        {
            case EventKind::NoteOn:
            {
                const int note = e.number + static_cast<int>(values_[static_cast<size_t>(index_[kTranspose])]);
                if (e.value <= 0.0f)
                    engine_.noteOff(note, 0.5f);
                else
                    engine_.noteOn(note, e.value);
                break;
            }
            case EventKind::NoteOff:
                engine_.noteOff(e.number + static_cast<int>(values_[static_cast<size_t>(index_[kTranspose])]), e.value);
                break;
            case EventKind::Controller:
                if (e.number >= 0 && e.number < 128)
                {
                    lastCC_ = e.number;
                    lastCCValue_ = e.value;
                    const int idx = ccMap_[static_cast<size_t>(e.number)].load(std::memory_order_relaxed);
                    if (idx >= 0 && idx < static_cast<int>(desc_.params.size()))
                    {
                        const ParamSpec& p = desc_.params.at(static_cast<size_t>(idx));
                        const double plain = p.curve == ParamCurve::Toggle ? (e.value >= 0.5f ? 1.0 : 0.0) : toPlain(p, e.value);
                        applyParam(p.id, plain);
                        // let the host / editor follow (the parameter moved without the host sending it)
                        if (numChanged_ < static_cast<int>(changed_.size())) changed_[static_cast<size_t>(numChanged_++)] = {e.sampleOffset, p.id, plain};
                    }
                    else if (e.number == 120 || e.number == 123)
                        engine_.allNotesOff();
                }
                break;
            case EventKind::AllNotesOff: engine_.allNotesOff(); break;
            default: break;
        }
    }

    void storeMidiMap(const MidiMap& m)
    {
        for (size_t i = 0; i < ccMap_.size(); ++i) ccMap_[i].store(m[i], std::memory_order_relaxed);
    }

    void publishShared()
    {
        if (!publishPending_) return;
        if (stateMutex_.try_lock())
        {
            if (!hostState_.load(std::memory_order_acquire)) shared_ = values_;
            stateMutex_.unlock();
            publishPending_ = false;
        }
    }

    void pushPropertiesToWorker()
    {
        DesignInput in;
        {
            std::lock_guard<std::mutex> lock(propMutex_);
            for (int i = 0; i < kNumKeyMaps; ++i)
            {
                const PropertySpec* ps = desc_.findProperty(kKeyMapKeys[i]);
                const auto it = props_.find(kKeyMapKeys[i]);
                in.keymaps[i] = decodeKeyCurve(it == props_.end() ? std::string_view() : std::string_view(it->second), ps ? ps->defaultValue : 0.0f);
            }
            const auto s = props_.find(kPropScl);
            const auto k = props_.find(kPropKbm);
            if (s != props_.end()) in.scl = s->second;
            if (k != props_.end()) in.kbm = k->second;
        }
        worker_.setProperties(in);
        propsDirty_.store(true, std::memory_order_release);
    }

    const PluginDescriptor& desc_;
    const int16_t* index_ = nullptr;
    std::array<std::atomic<int>, 128> ccMap_ {}; ///< controller -> dense parameter index (-1 = none); written from any thread
    int lastCC_ = -1;
    float lastCCValue_ = 0.0f;
    std::array<ParamChange, 256> changed_ {};
    int numChanged_ = 0;
    ProcessSetup setup_;
    bool prepared_ = false;

    // internal rate
    double engineRate_ = 48000.0, ratio_ = 1.0;
    bool resample_ = false;
    int64_t hostPos_ = 0, enginePos_ = 0;
    Upsampler up_;
    std::array<std::vector<float>, 2 * kNumOutputBuses> internal_;
    std::array<std::vector<float>, 2> extInternal_;

    std::vector<double> values_; ///< audio thread (or any thread while not prepared)
    mutable std::mutex stateMutex_;
    std::vector<double> shared_; ///< guarded by stateMutex_
    std::string presetName_;
    std::atomic<bool> hostState_ {false};
    bool publishPending_ = false;
    bool designDirty_ = false;
    std::atomic<bool> propsDirty_ {false};
    std::atomic<bool> resetRequested_ {false};

    mutable std::mutex propMutex_;
    std::map<std::string, std::string> props_;

    SpscRing<ParamChange, 512> oobParams_;
    SpscRing<Event, 256> uiEvents_;

    Engine engine_;
    DesignWorker worker_;
    PianoDesign* design_ = nullptr;
    std::vector<float> scratchL_, scratchR_;
    std::array<std::vector<float>, kNumAuxOutputs> scratchAux_; ///< right channel of a mono aux bus

    TelemetryFrame tel_ {};
    int telCountdown_ = 0;
    float cpu_ = 0.0f;
};

} // namespace

std::unique_ptr<IProcessor> createPianoProcessor() { return std::make_unique<PianoProcessor>(); }

} // namespace sim::dsp
