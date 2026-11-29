// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// sim_render - headless "driver" for the engine. It uses nothing but the format-neutral contracts
// (PluginDescriptor + IProcessor), exactly like a plugin adapter would.
//
//   sim_render --out piano.wav --preset "Concert Grand" --notes "0:60:0.8:1.5,0.5:64:0.6:1" --seconds 5
//   sim_render --set hammer.hardness=2 --set "tuning.temperament=Werckmeister III" --chord 48,55,60,64
//   sim_render --list            (parameters with ranges and units)
//   sim_render --presets
#include "sim/dsp/Factory.hpp"
#include "sim/dsp/PianoParams.hpp"
#include "sim/model/StateCodec.hpp"
#include "../common/MidiFile.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace sim;

namespace {

struct Note
{
    double start, dur;
    int key;
    float vel;
};

bool writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R, int sr)
{
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    const uint32_t frames = static_cast<uint32_t>(L.size());
    const uint32_t dataBytes = frames * 2 * 4;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4);
    u32(36 + dataBytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(3); // IEEE float
    u16(2);
    u32(static_cast<uint32_t>(sr));
    u32(static_cast<uint32_t>(sr) * 8);
    u16(8);
    u16(32);
    f.write("data", 4);
    u32(dataBytes);
    for (uint32_t i = 0; i < frames; ++i)
    {
        f.write(reinterpret_cast<const char*>(&L[i]), 4);
        f.write(reinterpret_cast<const char*>(&R[i]), 4);
    }
    return static_cast<bool>(f);
}

std::vector<std::string> split(const std::string& s, char c)
{
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string t;
    while (std::getline(ss, t, c))
        if (!t.empty()) out.push_back(t);
    return out;
}

using tools::MidiCc;

bool readMidi(const std::string& path, std::vector<Note>& notes, std::vector<MidiCc>& ccs)
{
    std::vector<tools::MidiNote> mn;
    if (!tools::readMidiFile(path, mn, ccs)) return false;
    for (const auto& n : mn) notes.push_back({n.start, n.dur, n.key, n.vel});
    return true;
}

int usage()
{
    std::printf("usage: sim_render [--out file.wav] [--preset name] [--set key=value]... [--notes t:key:vel:dur,...]\n"
                "                  [--chord k1,k2,...] [--pedal] [--seconds s] [--sr hz] [--block n] [--list] [--presets]\n"
                "                  [--state file.luhpiano] (saved state / preset file; --set applies on top)\n"
                "                  [--midi file.mid] (notes, velocities and controllers such as the sustain pedal)\n"
                "                  [--realtime] (plugin path: background model solver, paced like a host)\n"
                "                  [--repeat n] (block load = per-block minimum of n identical runs)\n");
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    const PluginDescriptor& d = dsp::pianoDescriptor();
    std::string out = "sim_render.wav", presetName, stateFile;
    std::vector<std::pair<std::string, std::string>> sets;
    std::vector<Note> notes;
    std::vector<MidiCc> ccs;
    double seconds = 0.0, sr = 48000.0;
    int block = 256;
    bool pedal = false, realtime = false;
    int repeat = 1, spikes = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--out") out = next();
        else if (a == "--preset") presetName = next();
        else if (a == "--state") stateFile = next();
        else if (a == "--midi")
        {
            const std::string m = next();
            if (!readMidi(m, notes, ccs))
            {
                std::printf("cannot read MIDI file '%s'\n", m.c_str());
                return 1;
            }
        }
        else if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--sr") sr = std::atof(next().c_str());
        else if (a == "--block") block = std::max(1, std::atoi(next().c_str()));
        else if (a == "--pedal") pedal = true;
        else if (a == "--realtime") realtime = true;
        else if (a == "--repeat") repeat = std::max(1, std::atoi(next().c_str()));
        else if (a == "--spikes") spikes = std::max(0, std::atoi(next().c_str()));
        else if (a == "--set")
        {
            const std::string kv = next();
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) return usage();
            sets.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
        }
        else if (a == "--notes")
            for (const auto& tok : split(next(), ','))
            {
                const auto f = split(tok, ':');
                if (f.size() < 2) return usage();
                notes.push_back({std::atof(f[0].c_str()), f.size() > 3 ? std::atof(f[3].c_str()) : 1.0, std::atoi(f[1].c_str()),
                                 f.size() > 2 ? static_cast<float>(std::atof(f[2].c_str())) : 0.7f});
            }
        else if (a == "--chord")
            for (const auto& tok : split(next(), ',')) notes.push_back({0.0, 2.0, std::atoi(tok.c_str()), 0.7f});
        else if (a == "--list")
        {
            for (const auto& p : d.params.all())
                std::printf("%-28s %-28s %10s .. %-10s default %-14s %s\n", p.key.c_str(), p.name.c_str(), formatValue(p, p.minValue).c_str(),
                            formatValue(p, p.maxValue).c_str(), formatValue(p, p.defaultValue).c_str(), p.group.c_str());
            return 0;
        }
        else if (a == "--presets")
        {
            for (const auto& p : d.presets) std::printf("%-14s %s\n", p.category.c_str(), p.name.c_str());
            return 0;
        }
        else
            return usage();
    }
    if (notes.empty()) notes = {{0.0, 1.2, 48, 0.75f}, {0.0, 1.2, 55, 0.6f}, {0.0, 1.2, 64, 0.65f}, {1.5, 1.5, 72, 0.9f}, {1.5, 1.5, 36, 0.9f}};

    StateData state;
    state.values = d.params.defaults();
    if (!presetName.empty())
    {
        const PresetSpec* pr = nullptr;
        for (const auto& p : d.presets)
            if (p.name == presetName) pr = &p;
        if (!pr)
        {
            std::printf("unknown preset '%s' (try --presets)\n", presetName.c_str());
            return 1;
        }
        state.values = presetValues(d, *pr);
        for (const auto& x : pr->properties) state.properties.emplace_back(x.key, x.value);
    }
    if (!stateFile.empty())
    {
        std::ifstream sf(stateFile, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
        if (!sf || !decodeState(d, text, state))
        {
            std::printf("cannot load state file '%s'\n", stateFile.c_str());
            return 1;
        }
    }
    for (const auto& [k, v] : sets)
    {
        const int idx = d.params.indexOfKey(k);
        if (idx < 0)
        {
            std::printf("unknown parameter '%s' (try --list)\n", k.c_str());
            return 1;
        }
        double plain;
        if (!parseValue(d.params.at(static_cast<size_t>(idx)), v, plain))
        {
            std::printf("cannot parse '%s' for %s\n", v.c_str(), k.c_str());
            return 1;
        }
        state.values[static_cast<size_t>(idx)] = plain;
    }

    double end = 0.0;
    for (const auto& n : notes) end = std::max(end, n.start + n.dur);
    if (seconds <= 0.0) seconds = end + 3.0;
    struct Timed
    {
        double t;
        Event e;
    };
    std::vector<Timed> events;
    if (pedal)
    {
        Event e;
        e.kind = EventKind::Controller;
        e.number = 64;
        e.value = 1.0f;
        events.push_back({0.0, e});
    }
    for (const auto& c : ccs)
    {
        Event e;
        e.kind = EventKind::Controller;
        e.number = static_cast<int16_t>(c.cc);
        e.value = c.value;
        events.push_back({c.t, e});
    }
    for (const auto& n : notes)
    {
        Event on;
        on.kind = EventKind::NoteOn;
        on.number = static_cast<int16_t>(n.key);
        on.value = n.vel;
        events.push_back({n.start, on});
        Event off = on;
        off.kind = EventKind::NoteOff;
        off.value = 0.5f;
        events.push_back({n.start + n.dur, off});
    }
    std::stable_sort(events.begin(), events.end(), [](const Timed& a, const Timed& b) { return a.t < b.t; });

    const int total = static_cast<int>(seconds * sr);
    std::vector<float> L(static_cast<size_t>(total)), R(static_cast<size_t>(total));
    const size_t numBlocks = static_cast<size_t>((total + block - 1) / block);
    std::vector<double> blockSec(numBlocks, 1e30);
    double el = 0.0;
    for (int run = 0; run < repeat; ++run)
    {
        auto proc = dsp::createPianoProcessor();
        proc->loadState(encodeState(d, state));
        ProcessSetup setup;
        setup.sampleRate = sr;
        setup.maxBlockSize = block;
        setup.offline = !realtime; // --realtime: the plugin path (background model solver), paced like a host
        proc->prepare(setup);
        float lastGeneration = -1.0f;
        std::vector<Event> be;
        size_t ei = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (int pos = 0; pos < total; pos += block)
        {
            const auto tb = std::chrono::steady_clock::now();
            const int len = std::min(block, total - pos);
            be.clear();
            while (ei < events.size() && events[ei].t * sr < pos + len)
            {
                Event e = events[ei].e;
                e.sampleOffset = std::max(0, static_cast<int>(events[ei].t * sr) - pos);
                be.push_back(e);
                ++ei;
            }
            float* outs[2] = {L.data() + pos, R.data() + pos};
            ProcessData pd;
            pd.numSamples = len;
            pd.outputs = outs;
            pd.numOutputs = 2;
            pd.events = be.data();
            pd.numEvents = static_cast<int>(be.size());
            const ProcessStatus st = proc->process(pd);
            if (st.telemetry && run == 0)
            {
                const float g = st.telemetry->values[dsp::kTelGeneration];
                if (lastGeneration >= 0.0f && g != lastGeneration) std::printf("model swap (generation %.0f) near %.3f s\n", g, pos / sr);
                lastGeneration = g;
            }
            const size_t bi = static_cast<size_t>(pos / block);
            blockSec[bi] = std::min(blockSec[bi], std::chrono::duration<double>(std::chrono::steady_clock::now() - tb).count());
            if (realtime) std::this_thread::sleep_until(t0 + std::chrono::duration<double>((pos + len) / sr));
        }
        const double e = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        el = run == 0 ? e : std::min(el, e);
    }
    {
        // DSP load per host block (the sleep of --realtime excluded): spikes, not the average, cause dropouts.
        // With --repeat N each block's time is the minimum over N identical runs (removes other processes' noise).
        const double budget = block / sr;
        int over = 0;
        size_t worst = 0;
        for (size_t i = 0; i < blockSec.size(); ++i)
        {
            over += blockSec[i] > budget ? 1 : 0;
            if (blockSec[i] > blockSec[worst]) worst = i;
        }
        std::vector<double> s = blockSec;
        std::sort(s.begin(), s.end());
        auto pct = [&](double q) { return 100.0 * s[std::min(s.size() - 1, static_cast<size_t>(q * static_cast<double>(s.size())))] / budget; };
        std::printf("block load (%% of a %d-sample budget): median %.0f, p99 %.0f, max %.0f at %.3f s; %d of %zu blocks over budget\n", block,
                    pct(0.5), pct(0.99), 100.0 * blockSec[worst] / budget, static_cast<double>(worst) * block / sr, over, blockSec.size());
        if (spikes > 0)
        {
            std::vector<size_t> idx(blockSec.size());
            for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
            std::partial_sort(idx.begin(), idx.begin() + std::min(idx.size(), static_cast<size_t>(spikes)), idx.end(),
                              [&](size_t a, size_t b) { return blockSec[a] > blockSec[b]; });
            for (int i = 0; i < spikes && i < static_cast<int>(idx.size()); ++i)
                std::printf("  spike %3.0f%% at %8.3f s\n", 100.0 * blockSec[idx[static_cast<size_t>(i)]] / budget,
                            static_cast<double>(idx[static_cast<size_t>(i)]) * block / sr);
        }
    }
    float pk = 0.0f;
    for (size_t i = 0; i < L.size(); ++i) pk = std::max(pk, std::max(std::abs(L[i]), std::abs(R[i])));
    if (!writeWav(out, L, R, static_cast<int>(sr)))
    {
        std::printf("cannot write %s\n", out.c_str());
        return 1;
    }
    std::printf("%s: %.2f s @ %.0f Hz, peak %.1f dBFS, rendered in %.2f s (%.1fx realtime)\n", out.c_str(), seconds, sr,
                20.0 * std::log10(std::max(pk, 1e-12f)), el, seconds / el);
    return 0;
}
