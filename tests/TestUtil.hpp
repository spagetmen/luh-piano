// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Helpers to drive an sim::IProcessor offline and analyse the output.
#pragma once

#include "sim/model/Processor.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace tu {

struct Stereo
{
    std::vector<float> L, R;
};

struct TimedEvent
{
    double time;
    sim::Event ev;
};

inline sim::Event noteOn(int note, float vel)
{
    sim::Event e;
    e.kind = sim::EventKind::NoteOn;
    e.number = static_cast<int16_t>(note);
    e.value = vel;
    return e;
}

inline sim::Event noteOff(int note)
{
    sim::Event e;
    e.kind = sim::EventKind::NoteOff;
    e.number = static_cast<int16_t>(note);
    e.value = 0.5f;
    return e;
}

inline sim::Event cc(int number, float value)
{
    sim::Event e;
    e.kind = sim::EventKind::Controller;
    e.number = static_cast<int16_t>(number);
    e.value = value;
    return e;
}

/** Renders `seconds` of audio with events at absolute times, in blocks of `block` samples. */
inline Stereo render(sim::IProcessor& p, double seconds, std::vector<TimedEvent> events, double sr = 48000.0, int block = 256,
                     const std::vector<float>* extIn = nullptr)
{
    std::sort(events.begin(), events.end(), [](const TimedEvent& a, const TimedEvent& b) { return a.time < b.time; });
    const int n = static_cast<int>(seconds * sr);
    Stereo out;
    out.L.assign(static_cast<size_t>(n), 0.0f);
    out.R.assign(static_cast<size_t>(n), 0.0f);
    std::vector<sim::Event> blockEvents;
    blockEvents.reserve(64);
    size_t ei = 0;
    for (int pos = 0; pos < n; pos += block)
    {
        const int len = std::min(block, n - pos);
        blockEvents.clear();
        while (ei < events.size() && events[ei].time * sr < pos + len)
        {
            sim::Event e = events[ei].ev;
            e.sampleOffset = std::max(0, static_cast<int>(events[ei].time * sr) - pos);
            blockEvents.push_back(e);
            ++ei;
        }
        float* outs[2] = {out.L.data() + pos, out.R.data() + pos};
        const float* ins[2] = {nullptr, nullptr};
        sim::ProcessData d;
        d.numSamples = len;
        d.outputs = outs;
        d.numOutputs = 2;
        d.events = blockEvents.data();
        d.numEvents = static_cast<int>(blockEvents.size());
        if (extIn)
        {
            ins[0] = ins[1] = extIn->data() + pos;
            d.inputs = ins;
            d.numInputs = 2;
        }
        p.process(d);
    }
    return out;
}

inline double peak(const std::vector<float>& x, size_t from = 0, size_t to = 0)
{
    if (to == 0 || to > x.size()) to = x.size();
    float p = 0.0f;
    for (size_t i = from; i < to; ++i) p = std::max(p, std::abs(x[i]));
    return p;
}

inline double rms(const std::vector<float>& x, size_t from, size_t to)
{
    to = std::min(to, x.size());
    if (to <= from) return 0.0;
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / static_cast<double>(to - from));
}

inline double db(double x) { return 20.0 * std::log10(std::max(x, 1e-20)); }

inline bool allFinite(const std::vector<float>& x)
{
    for (float v : x)
        if (!std::isfinite(v)) return false;
    return true;
}

/** Magnitude of the DFT at frequency f over [start, start+len) with a Hann window. */
inline double goertzel(const std::vector<float>& x, size_t start, size_t len, double f, double sr)
{
    double re = 0.0, im = 0.0;
    const double w = 2.0 * 3.14159265358979323846 * f / sr;
    for (size_t i = 0; i < len && start + i < x.size(); ++i)
    {
        const double win = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * i / (len - 1));
        re += x[start + i] * win * std::cos(w * i);
        im -= x[start + i] * win * std::sin(w * i);
    }
    return std::sqrt(re * re + im * im) / (0.5 * static_cast<double>(len));
}

/** Frequency of the strongest component in [fLo, fHi] (scan + parabolic refinement). */
inline double peakFrequency(const std::vector<float>& x, size_t start, size_t len, double fLo, double fHi, double sr, double step = 0.05)
{
    double best = -1.0, bestF = fLo;
    for (double f = fLo; f <= fHi; f += step)
    {
        const double m = goertzel(x, start, len, f, sr);
        if (m > best)
        {
            best = m;
            bestF = f;
        }
    }
    const double a = goertzel(x, start, len, bestF - step, sr), c = goertzel(x, start, len, bestF + step, sr);
    const double den = a - 2.0 * best + c;
    return den < 0.0 ? bestF + 0.5 * step * (a - c) / den : bestF;
}

inline double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }

} // namespace tu
