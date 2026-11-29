// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// End-to-end tests through the format-neutral IProcessor (exactly what every plugin adapter uses).
#include "TestFramework.hpp"
#include "TestUtil.hpp"

#include "sim/dsp/Factory.hpp"
#include "sim/dsp/PianoParams.hpp"
#include "sim/model/StateCodec.hpp"

#include <chrono>
#include <complex>
#include <cstdlib>
#include <thread>

using namespace sim;
using namespace sim::dsp;

namespace {

std::unique_ptr<IProcessor> make(bool offline = true, double sr = 48000.0, int block = 256)
{
    auto p = createPianoProcessor();
    ProcessSetup s;
    s.sampleRate = sr;
    s.maxBlockSize = block;
    s.offline = offline;
    p->prepare(s);
    return p;
}

void set(IProcessor& p, ParamId id, double v) { p.setParam(id, v); }

double spectralCentroid(const std::vector<float>& x, size_t start, size_t len, double sr)
{
    double num = 0, den = 0;
    for (double f = 100; f < 8000; f *= 1.06)
    {
        const double m = tu::goertzel(x, start, len, f, sr);
        num += f * m * m;
        den += m * m;
    }
    return num / std::max(den, 1e-30);
}

} // namespace

TEST(silent_without_notes)
{
    auto p = make();
    auto out = tu::render(*p, 0.5, {});
    CHECK(tu::peak(out.L) == 0.0 && tu::peak(out.R) == 0.0);
}

TEST(a4_sounds_at_440)
{
    auto p = make();
    auto out = tu::render(*p, 2.5, {{0.0, tu::noteOn(69, 0.7f)}});
    const double pk = tu::peak(out.L);
    NOTE("A4 mf peak %.1f dBFS", tu::db(pk));
    CHECK(tu::allFinite(out.L) && tu::allFinite(out.R));
    CHECK(pk > 0.003 && pk < 1.0);
    const double f = tu::peakFrequency(out.L, 24000, 72000, 436.0, 444.0, 48000.0);
    NOTE("measured first partial %.3f Hz (%.2f cents)", f, tu::cents(f, 440.0));
    CHECK(std::abs(tu::cents(f, 440.0)) < 1.0);
    // second partial is sharp of 2*f1 (inharmonicity), but by < 5 cents at A4
    const double f2 = tu::peakFrequency(out.L, 24000, 72000, 874.0, 890.0, 48000.0);
    NOTE("second partial %.3f Hz (%.2f cents above 2 f1)", f2, tu::cents(f2, 2 * f));
    CHECK(tu::cents(f2, 2 * f) > 0.05 && tu::cents(f2, 2 * f) < 6.0);
}

TEST(velocity_controls_level_and_brightness)
{
    auto soft = make();
    auto loud = make();
    auto a = tu::render(*soft, 1.0, {{0.0, tu::noteOn(60, 0.2f)}});
    auto b = tu::render(*loud, 1.0, {{0.0, tu::noteOn(60, 1.0f)}});
    const double ra = tu::rms(a.L, 0, 24000), rb = tu::rms(b.L, 0, 24000);
    const double ca = spectralCentroid(a.L, 0, 8192, 48000.0), cb = spectralCentroid(b.L, 0, 8192, 48000.0);
    NOTE("pp %.1f dB, ff %.1f dB ; centroid pp %.0f Hz, ff %.0f Hz", tu::db(ra), tu::db(rb), ca, cb);
    CHECK(tu::db(rb) - tu::db(ra) > 15.0);
    CHECK(cb > ca);
    // spectral tilt of the bridge force (contact transducer): partials 8-16 relative to 1-3
    auto tilt = [](float vel, double hard = 1.0) {
        auto p = make();
        set(*p, kHammerHardness, hard);
        set(*p, kRoomMix, 0.0);
        set(*p, micParam(0, kMicType), 2.0);
        auto o = tu::render(*p, 0.5, {{0.0, tu::noteOn(60, vel)}});
        double lo = 0, hi = 0;
        for (int n = 1; n <= 3; ++n) lo += tu::db(tu::goertzel(o.L, 480, 8192, tu::peakFrequency(o.L, 480, 8192, 261.6 * n * 0.995, 261.6 * n * 1.02, 48000.0, 0.5), 48000.0));
        for (int n = 8; n <= 16; ++n) hi += tu::db(tu::goertzel(o.L, 480, 8192, tu::peakFrequency(o.L, 480, 8192, 261.6 * n * 0.995, 261.6 * n * 1.03, 48000.0, 0.5), 48000.0));
        return hi / 9.0 - lo / 3.0;
    };
    const double tp = tilt(0.2), tf = tilt(1.0);
    NOTE("partials 8-16 vs 1-3: pp %.1f dB, ff %.1f dB", tp, tf);
    CHECK(tilt(0.2f, 4.0) > tp + 3.0); // harder felt (voicing) brightens
    CHECK(tf - tp > 10.0);       // the felt hardens with velocity: loud notes are much brighter
    CHECK(tf > -45.0 && tp < -35.0); // plausible absolute balance for C4 (Askenfelt & Jansson measurements)
}

TEST(damper_stops_note_and_pedal_sustains)
{
    auto dry = make();
    auto ped = make();
    auto a = tu::render(*dry, 2.0, {{0.0, tu::noteOn(60, 0.8f)}, {0.5, tu::noteOff(60)}});
    auto b = tu::render(*ped, 2.0, {{0.0, tu::cc(64, 1.0f)}, {0.0, tu::noteOn(60, 0.8f)}, {0.5, tu::noteOff(60)}});
    const double la = tu::rms(a.L, 72000, 96000), lb = tu::rms(b.L, 72000, 96000);
    NOTE("1.5-2 s after release: dampers %.1f dB, pedal %.1f dB", tu::db(la), tu::db(lb));
    CHECK(tu::db(lb) - tu::db(la) > 25.0);
}

TEST(sympathetic_resonance_with_pedal)
{
    // pedal down, play a staccato C3 and stop: undamped strings keep a resonance alive vs. damped baseline
    auto p = make();
    set(*p, kRoomMix, 0.0);
    auto out = tu::render(*p, 3.0, {{0.0, tu::cc(64, 1.0f)}, {0.0, tu::noteOn(48, 0.9f)}, {0.2, tu::noteOff(48)}});
    CHECK(tu::allFinite(out.L));
    // the octave above (C4) was never played but should resonate at its own pitch
    const double c4 = tu::goertzel(out.L, 48000, 48000, 261.63 * 1.0, 48000.0);
    NOTE("C4 component with pedal: %.1f dB", tu::db(c4));
    CHECK(c4 > 0.0);
}

TEST(sympathetic_halo_stays_below_the_note)
{
    // One soft held C4, all other dampers up vs. down. The open strings may bloom in the tail, but must not swell
    // over the note itself (they used to: +6 dB after 1 s, +10 dB after 2 s - a twangy, phasing halo).
    auto level = [](bool pedal, double t0, double t1, double coupling = 1.0) {
        auto p = make();
        set(*p, kRoomMix, 0.0);
        set(*p, kBridgeCoupling, coupling);
        // measured with the image-path mics the halo limits were calibrated with (the multipole mics weight the
        // board's low modes differently; the string physics under test is the same)
        set(*p, micParam(0, kMicType), 0.0);
        set(*p, micParam(1, kMicType), 0.0);
        std::vector<tu::TimedEvent> ev;
        if (pedal) ev.push_back({0.0, tu::cc(64, 1.0f)});
        ev.push_back({0.0, tu::noteOn(60, 0.3f)});
        auto o = tu::render(*p, t1 + 0.1, ev);
        return tu::db(tu::rms(o.L, static_cast<size_t>(t0 * 48000), static_cast<size_t>(t1 * 48000)));
    };
    const double early = level(true, 0.5, 1.0) - level(false, 0.5, 1.0);
    const double late = level(true, 2.0, 2.5) - level(false, 2.0, 2.5);
    NOTE("pedal halo vs. dampers down: 0.5-1 s %+.1f dB, 2-2.5 s %+.1f dB", early, late);
    // With the prompt decay (in-phase unison motion decaying through the bridge), by 0.5 s the halo reaches about the
    // note's own level (+3 dB in the sum); it must not exceed it.
    CHECK(early < 4.0);
    CHECK(late > -6.0 && late < 7.0); // absorption by the open strings may also cancel a little (one channel)
    // Energy consistency: the open strings are driven through the admittance their own losses see and share the
    // bridge with the other strings at their frequencies, so the halo saturates as the coupling grows instead of
    // growing ~coupling^2 (it did: +11 dB at 5x before the bridge loading).
    const double earlyStrong = level(true, 0.5, 1.0, 3.0) - level(false, 0.5, 1.0, 3.0);
    NOTE("halo at 3x bridge coupling: 0.5-1 s %+.1f dB", earlyStrong);
    CHECK(earlyStrong < early + 2.0);
}

TEST(pedal_press_on_held_notes_blooms_without_a_step)
{
    // A held chord, sustain pressed early in its decay. Off resonance a damped string reacts on the bridge like an open
    // one, so lifting the dampers may only add what builds up at the open strings' resonances: nothing in the first
    // milliseconds (the full open-string response used to switch in at once: an audible broadband step), and no more
    // than with the pedal down before the notes.
    auto render = [](double pedalAt) {
        auto p = make();
        set(*p, kRoomMix, 0.0);
        set(*p, kPedalNoise, -100.0);
        std::vector<tu::TimedEvent> ev;
        for (int n : {36, 48, 52, 55}) ev.push_back({0.1, tu::noteOn(n, 0.85f)});
        if (pedalAt >= 0.0) ev.push_back({pedalAt, tu::cc(64, 1.0f)});
        return tu::render(*p, 1.6, ev);
    };
    const auto dry = render(-1.0), mid = render(0.5), early = render(0.0);
    auto diff = [&](const tu::Stereo& a, double t0, double t1) {
        double e = 0.0;
        for (size_t i = static_cast<size_t>(t0 * 48000); i < static_cast<size_t>(t1 * 48000); ++i)
        {
            const double d = a.L[i] - dry.L[i];
            e += d * d;
        }
        return tu::db(std::sqrt(e / ((t1 - t0) * 48000)));
    };
    const double onset = diff(mid, 0.5, 0.505), later = diff(mid, 1.0, 1.5), before = diff(early, 1.0, 1.5);
    NOTE("halo after a mid-decay press: first 5 ms %.1f dB, 1-1.5 s %.1f dB (pedal before the notes %.1f dB)", onset, later, before);
    CHECK(onset < later - 15.0);
    CHECK(later < before + 3.0);
}

TEST(reprepare_at_a_lower_sample_rate)
{
    // hosts re-activate at other rates: the delay lines shrink, positions and delays must follow (heap corruption)
    auto p = make(false, 192000.0, 512);
    tu::render(*p, 0.3, {{0.0, tu::noteOn(60, 0.8f)}}, 192000.0, 512);
    for (double sr : {22050.0, 1234.5678, 96000.0})
    {
        ProcessSetup s;
        s.sampleRate = sr;
        s.maxBlockSize = 512;
        p->prepare(s);
        auto o = tu::render(*p, 0.5, {{0.0, tu::noteOn(48, 0.9f)}}, sr, 512);
        CHECK_MSG(tu::allFinite(o.L) && tu::allFinite(o.R) && tu::peak(o.L) < 4.0, "%.1f Hz", sr);
    }
}

TEST(flageolet_damper_release)
{
    auto p = make();
    set(*p, kDamperPosition, 0.5);
    set(*p, kDamperWidth, 2.0);
    set(*p, kDamperStrength, 8.0);
    set(*p, kRoomMix, 0.0);
    auto out = tu::render(*p, 2.5, {{0.0, tu::noteOn(45, 0.9f)}, {0.6, tu::noteOff(45)}});
    const double f1 = 110.0;
    const double p1Before = tu::goertzel(out.L, 9600, 16384, f1, 48000.0), p2Before = tu::goertzel(out.L, 9600, 16384, 2 * f1 * 1.0004, 48000.0);
    const double p1After = tu::goertzel(out.L, 72000, 16384, f1, 48000.0), p2After = tu::goertzel(out.L, 72000, 16384, 2 * f1 * 1.0004, 48000.0);
    NOTE("partial 1: %.1f -> %.1f dB ; partial 2: %.1f -> %.1f dB", tu::db(p1Before), tu::db(p1After), tu::db(p2Before), tu::db(p2After));
    CHECK(tu::db(p1Before) - tu::db(p1After) > tu::db(p2Before) - tu::db(p2After) + 15.0);
}

TEST(offline_is_block_size_invariant)
{
    std::vector<tu::TimedEvent> ev = {{0.0, tu::noteOn(40, 0.9f)}, {0.013, tu::noteOn(64, 0.5f)}, {0.21, tu::cc(64, 1.0f)}, {0.3, tu::noteOff(40)}};
    auto a = make(true, 48000.0, 1024);
    auto b = make(true, 48000.0, 1024);
    auto oa = tu::render(*a, 0.6, ev, 48000.0, 64);
    auto ob = tu::render(*b, 0.6, ev, 48000.0, 333);
    size_t first = oa.L.size();
    for (size_t i = 0; i < oa.L.size(); ++i)
        if (oa.L[i] != ob.L[i] || oa.R[i] != ob.R[i])
        {
            first = i;
            break;
        }
    CHECK_MSG(first == oa.L.size(), "first difference at sample %zu", first);
}

TEST(unison_coupling_gives_two_stage_decay)
{
    // Weinreich: in-phase unison motion loads the bridge N-fold (prompt sound), the out-of-phase remainder decays
    // slowly (aftersound). Bridge-force pickup of a held C4 trichord with the bridge dominating the losses (as in
    // real pianos): first-partial decay 1.1-3.5 s vs 3.5-6 s.
    auto p = make();
    set(*p, kRoomMix, 0.0);
    set(*p, kAirDamping, 0.05);
    set(*p, kCoreLoss, 5e-5);
    set(*p, kBridgeCoupling, 4.0);
    set(*p, micParam(0, kMicType), 2.0);
    set(*p, micParam(1, kMicEnabled), 0.0);
    auto o = tu::render(*p, 7.0, {{0.0, tu::noteOn(60, 0.7f)}});
    const double f1 = tu::peakFrequency(o.L, 4800, 48000, 258.0, 266.0, 48000.0);
    auto lvl = [&](double t) { return tu::db(tu::goertzel(o.L, static_cast<size_t>(t * 48000.0), 9600, f1, 48000.0)); };
    const double prompt = (lvl(3.5) - lvl(1.1)) / 2.4, after = (lvl(6.0) - lvl(3.5)) / 2.5;
    NOTE("C4 first partial: prompt %.1f dB/s, aftersound %.1f dB/s", prompt, after);
    CHECK(prompt < after - 3.0);
}

TEST(body_eq_follows_the_modes)
{
    // The legacy output EQ is gone: its parameters still load but change nothing. The body EQ is flat by default;
    // a band boosts the body's response at the mode it tracks (centre reported in telemetry) and leaves the rest.
    auto noise = [] {
        std::vector<float> x(48000 * 2);
        uint32_t r = 12345u;
        for (auto& v : x)
        {
            r = r * 1664525u + 1013904223u;
            v = 0.05f * (static_cast<float>(r >> 8) / 8388608.0f - 1.0f);
        }
        return x;
    }();
    auto render = [&](ParamId id, double v, float* centreOut = nullptr) {
        auto p = make();
        set(*p, kRoomMix, 0.0);
        set(*p, kExtGain, 0.0);
        set(*p, kExtRoute, 0.0);
        if (id) set(*p, id, v);
        if (centreOut)
        {
            float l[64], r[64];
            float* outs[2] = {l, r};
            ProcessData d;
            d.numSamples = 64;
            d.outputs = outs;
            d.numOutputs = 2;
            const ProcessStatus st = p->process(d);
            *centreOut = st.telemetry ? st.telemetry->values[kTelBodyEqHz0 + 1] : 0.0f;
        }
        return tu::render(*p, 2.0, {}, 48000.0, 256, &noise);
    };
    const auto flat = render(0, 0.0);
    const auto legacy = render(kEqLowGain, 12.0);
    CHECK(flat.L == legacy.L && flat.R == legacy.R);
    float centre = 0.0f;
    const auto boost = render(kBodyEqGainBase + 1, 12.0, &centre); // band 2: the 110 Hz octave
    NOTE("band 2 tracks the mode at %.1f Hz", centre);
    CHECK(centre > 77.0f && centre < 156.0f);
    auto level = [](const tu::Stereo& o, double f) {
        double s = 0.0;
        for (int k = -2; k <= 2; ++k) s += tu::goertzel(o.L, 24000, 48000, f * std::pow(2.0, k / 96.0), 48000.0);
        return tu::db(s);
    };
    const double dc = level(boost, centre) - level(flat, centre), dHi = level(boost, 2000.0) - level(flat, 2000.0);
    NOTE("+12 dB band: %+.1f dB at its centre, %+.1f dB at 2 kHz", dc, dHi);
    CHECK(dc > 8.0 && dc < 13.0);
    CHECK(std::abs(dHi) < 1.0);
}

TEST(internal_rate_resamples_to_the_host)
{
    // A 96 kHz host with the default "up to 48 kHz" engine: pitch stays exact, latency is reported, and offline renders
    // stay bit-identical for any host block size.
    auto p = make(true, 96000.0, 512);
    const int lat = p->latencySamples();
    NOTE("latency at 96 kHz host / 48 kHz engine: %d samples", lat);
    CHECK(lat == 32);
    auto out = tu::render(*p, 2.0, {{0.0, tu::noteOn(69, 0.7f)}}, 96000.0, 512);
    CHECK(tu::allFinite(out.L) && tu::peak(out.L) > 0.003);
    const double f = tu::peakFrequency(out.L, 48000, 96000, 436.0, 444.0, 96000.0);
    NOTE("A4 first partial %.3f Hz (%.2f cents)", f, tu::cents(f, 440.0));
    CHECK(std::abs(tu::cents(f, 440.0)) < 0.5);
    // nothing above the engine's band (24 kHz) beyond the interpolator's stop band
    const double hi = tu::goertzel(out.L, 48000, 16384, 30000.0, 96000.0), mid = tu::goertzel(out.L, 48000, 16384, 880.0, 96000.0);
    NOTE("30 kHz vs 880 Hz: %.1f dB", tu::db(hi) - tu::db(mid));
    CHECK(tu::db(hi) - tu::db(mid) < -60.0);
    std::vector<tu::TimedEvent> ev = {{0.0, tu::noteOn(40, 0.9f)}, {0.0131, tu::noteOn(64, 0.5f)}, {0.21, tu::cc(64, 1.0f)}, {0.3, tu::noteOff(40)}};
    auto a = make(true, 96000.0, 1024);
    auto b = make(true, 96000.0, 1024);
    auto oa = tu::render(*a, 0.6, ev, 96000.0, 64);
    auto ob = tu::render(*b, 0.6, ev, 96000.0, 333);
    CHECK(oa.L == ob.L && oa.R == ob.R);
}

TEST(polyphony_limit_fades_out_the_quietest)
{
    auto p = make();
    set(*p, kSysPolyphony, 4.0);
    std::vector<tu::TimedEvent> ev = {{0.0, tu::cc(64, 1.0f)}};
    for (int i = 0; i < 10; ++i) ev.push_back({0.05 * i, tu::noteOn(48 + 2 * i, 0.3f + 0.05f * i)});
    tu::render(*p, 0.8, ev);
    float l[256], r[256];
    float* outs[2] = {l, r};
    ProcessData d;
    d.numSamples = 256;
    d.outputs = outs;
    d.numOutputs = 2;
    float keys = 99.0f;
    for (int b = 0; b < 400 && keys > 50.0f; ++b)
        if (const ProcessStatus st = p->process(d); st.telemetry) keys = st.telemetry->values[kTelActiveKeys];
    NOTE("sounding keys with a limit of 4 after 10 strikes: %.0f", keys);
    CHECK(keys <= 4.0f);
    CHECK(tu::allFinite(std::vector<float>(l, l + 256)));
}

TEST(midi_map_routes_controllers)
{
    auto p = make();
    p->setProperty(kPropMidiMap, "1=room.mix");
    float l[64], r[64];
    float* outs[2] = {l, r};
    Event e[2] = {tu::cc(1, 1.0f), tu::cc(64, 1.0f)};
    e[1].sampleOffset = 10;
    ProcessData d;
    d.numSamples = 64;
    d.outputs = outs;
    d.numOutputs = 2;
    d.events = e;
    d.numEvents = 2;
    const ProcessStatus st = p->process(d);
    CHECK(st.numChanged == 1 && st.changed && st.changed[0].id == kRoomMix && st.changed[0].plain == 1.0);
    p->process(ProcessData {});
    CHECK(p->getParam(kRoomMix) == 1.0);
    CHECK(p->getParam(kSustainPedal) == 0.0); // CC64 is no longer mapped
    p->setProperty(kPropMidiMap, ""); // defaults again
    d.events = e + 1;
    d.numEvents = 1;
    p->process(d);
    p->process(ProcessData {});
    CHECK(p->getParam(kSustainPedal) == 1.0);
}

TEST(switching_a_mic_on_plays_no_stale_audio)
{
    // Mic 3 hears a loud note, is switched off, moved and switched on again after the note has decayed: it must start
    // from the present (it used to replay the audio left in its delay line and sweep from its old delay). Reference: the
    // same mic left on all the time at the new position.
    for (double type : {0.0, 4.0})
    {
        auto run = [&](bool toggle) {
            auto p = make();
            set(*p, kRoomMix, 0.0);
            set(*p, micParam(0, kMicEnabled), 0.0);
            set(*p, micParam(1, kMicEnabled), 0.0);
            set(*p, micParam(2, kMicType), type);
            set(*p, micParam(2, kMicEnabled), 1.0);
            tu::render(*p, 0.2, {{0.0, tu::noteOn(72, 1.0f)}, {0.15, tu::noteOff(72)}});
            if (toggle) set(*p, micParam(2, kMicEnabled), 0.0);
            tu::render(*p, 2.0, {});
            set(*p, micParam(2, kMicX), 1.0);
            set(*p, micParam(2, kMicEnabled), 1.0);
            return tu::render(*p, 0.3, {});
        };
        const auto on = run(false), toggled = run(true);
        NOTE("type %.0f: after switching on %.1f dBFS, left on %.1f dBFS", type, tu::db(tu::peak(toggled.L)), tu::db(tu::peak(on.L)));
        CHECK(tu::peak(toggled.L) < 2.0 * tu::peak(on.L) + 1e-7);
    }
}

TEST(multithreading_renders_identically)
{
    // the struck strings of a dense chord spread over 4 threads: bit-identical to one thread (each key renders into
    // its own buffers and the keys are summed in key order), for any block size
    std::vector<tu::TimedEvent> ev = {{0.0, tu::cc(64, 1.0f)}};
    for (int n : {24, 31, 36, 43, 48, 52, 55, 60, 64, 67, 72, 79}) ev.push_back({0.002 * (n - 24), tu::noteOn(n, 0.8f)});
    ev.push_back({0.25, tu::noteOff(60)});
    auto threaded = [](int item) {
        auto p = createPianoProcessor();
        p->setParam(kSysThreads, item);
        ProcessSetup s;
        s.sampleRate = 48000.0;
        s.maxBlockSize = 512;
        s.offline = true;
        p->prepare(s);
        return p;
    };
    auto one = threaded(0), four = threaded(3);
    const auto a = tu::render(*one, 0.5, ev, 48000.0, 256);
    const auto b = tu::render(*four, 0.5, ev, 48000.0, 97);
    size_t first = a.L.size();
    for (size_t i = 0; i < a.L.size(); ++i)
        if (a.L[i] != b.L[i] || a.R[i] != b.R[i])
        {
            first = i;
            break;
        }
    CHECK(tu::peak(a.L) > 1e-3);
    CHECK_MSG(first == a.L.size(), "first difference at sample %zu", first);
}

TEST(no_allocations_on_the_audio_thread)
{
    // with the worker pool on: posting jobs to it must not allocate either
    auto p = createPianoProcessor();
    p->setParam(kSysThreads, 3);
    {
        ProcessSetup s;
        s.sampleRate = 48000.0;
        s.maxBlockSize = 256;
        s.offline = false;
        p->prepare(s);
    }
    // warm up (first notes, design pickup)
    tu::render(*p, 0.3, {{0.0, tu::noteOn(60, 0.8f)}});
    std::vector<float> L(256), R(256);
    float* outs[2] = {L.data(), R.data()};
    Event evs[7] = {tu::noteOn(36, 1.0f), tu::noteOn(64, 0.6f), tu::cc(64, 1.0f), tu::noteOff(60),
                    tu::noteOn(48, 0.7f), tu::noteOn(55, 0.7f), tu::noteOn(72, 0.7f)}; // >= 4 keys: the pool runs
    ParamChange pcs[2] = {{0, kHammerHardness, 2.0}, {10, kMasterVolume, -6.0}};
    tf::gAllocations = 0;
    tf::gCountAllocations = true;
    for (int b = 0; b < 200; ++b)
    {
        ProcessData d;
        d.numSamples = 256;
        d.outputs = outs;
        d.numOutputs = 2;
        if (b == 3)
        {
            d.events = evs;
            d.numEvents = 7;
            d.paramChanges = pcs;
            d.numParamChanges = 2;
        }
        p->process(d);
        if (b == 50) std::this_thread::sleep_for(std::chrono::milliseconds(60)); // let the worker publish a new model
    }
    tf::gCountAllocations = false;
    CHECK_MSG(tf::gAllocations == 0, "%ld allocations", tf::gAllocations.load());
}

TEST(state_roundtrip_through_processor)
{
    auto p = make();
    set(*p, kHammerHardness, 2.5);
    p->setProperty(kPropDetune, "0,0,0,5");
    const std::string s = p->saveState();
    auto q = make();
    CHECK(q->loadState(s));
    CHECK(std::abs(q->getParam(kHammerHardness) - 2.5) < 1e-12);
    CHECK(q->getProperty(kPropDetune) == "0,0,0,5");
    CHECK(!q->loadState("not a state"));
}

TEST(keymap_detune_moves_pitch)
{
    auto p = make();
    std::vector<float> det(128, 0.0f);
    det[69] = 50.0f;
    p->setProperty(kPropDetune, encodeKeyCurve(det, 0.0f));
    auto out = tu::render(*p, 2.0, {{0.0, tu::noteOn(69, 0.7f)}});
    const double f = tu::peakFrequency(out.L, 24000, 48000, 445.0, 460.0, 48000.0);
    NOTE("A4 +50 cents -> %.2f Hz (%.2f cents)", f, tu::cents(f, 440.0));
    CHECK(std::abs(tu::cents(f, 440.0) - 50.0) < 1.5);
}

TEST(temperament_changes_pitch)
{
    auto p = make();
    set(*p, kTemperament, 1.0); // Werckmeister III
    set(*p, kStretch, 0.0);
    auto out = tu::render(*p, 2.0, {{0.0, tu::noteOn(64, 0.7f)}}); // E4
    const double et = 440.0 * std::pow(2.0, -5.0 / 12.0);
    const double f = tu::peakFrequency(out.L, 24000, 48000, et * 0.99, et * 1.01, 48000.0);
    NOTE("E4 in Werckmeister III: %.2f cents vs ET (expected +1.96)", tu::cents(f, et));
    CHECK(std::abs(tu::cents(f, et) - 1.955) < 0.8);
}

TEST(sustained_stress_is_stable)
{
    auto p = make();
    set(*p, kSympathetic, 2.0);
    std::vector<tu::TimedEvent> ev;
    ev.push_back({0.0, tu::cc(64, 1.0f)});
    for (int i = 0; i < 40; ++i)
    {
        const int note = 21 + (i * 7) % 88;
        ev.push_back({0.1 * i, tu::noteOn(note, 0.3f + 0.7f * ((i * 13) % 10) / 10.0f)});
        ev.push_back({0.1 * i + 0.05, tu::noteOff(note)});
    }
    auto out = tu::render(*p, 8.0, ev);
    CHECK(tu::allFinite(out.L) && tu::allFinite(out.R));
    const double pk = tu::peak(out.L);
    const double tail = tu::peak(out.L, 7 * 48000);
    NOTE("cluster peak %.1f dBFS, tail %.1f dBFS", tu::db(pk), tu::db(tail));
    CHECK(pk < 16.0); // 40 hard notes, pedal, double sympathetic coupling: loud, but bounded
    CHECK(tail < pk * 0.5);
}

TEST(all_presets_render)
{
    const auto& d = pianoDescriptor();
    for (const auto& pr : d.presets)
    {
        auto p = make();
        StateData s;
        s.values = presetValues(d, pr);
        for (const auto& x : pr.properties) s.properties.emplace_back(x.key, x.value);
        CHECK(p->loadState(encodeState(d, s)));
        auto out = tu::render(*p, 1.5, {{0.0, tu::noteOn(48, 0.8f)}, {0.0, tu::noteOn(64, 0.6f)}, {0.0, tu::noteOn(79, 0.7f)}, {1.0, tu::noteOff(64)}});
        const double pk = tu::peak(out.L);
        NOTE("%-28s peak %6.1f dBFS", pr.name.c_str(), tu::db(pk));
        CHECK_MSG(tu::allFinite(out.L) && pk > 1e-4 && pk < 4.0, "%s", pr.name.c_str());
    }
}

TEST(external_drive_excites_resonator)
{
    auto p = make();
    set(*p, kExtGain, 12.0);
    set(*p, kSustainPedal, 1.0);
    std::vector<float> ext(48000, 0.0f);
    for (int i = 0; i < 480; ++i) ext[static_cast<size_t>(i)] = (i % 2 ? 0.5f : -0.5f) * (1.0f - i / 480.0f); // click
    auto out = tu::render(*p, 1.0, {}, 48000.0, 256, &ext);
    const double tail = tu::rms(out.L, 24000, 48000);
    NOTE("resonance 0.5-1 s after a click: %.1f dBFS", tu::db(tail));
    CHECK(tu::allFinite(out.L) && tail > 1e-7);
}

TEST(body_transfer_response)
{
    // Body transfer sampled at the partials of a real note: air mics vs. a bridge contact transducer.
    auto partials = [](bool air) {
        auto p = make();
        set(*p, kRoomMix, 0.0);
        for (int m = 0; m < 2; ++m) set(*p, micParam(m, kMicType), air ? 0.0 : 2.0);
        auto out = tu::render(*p, 1.0, {{0.0, tu::noteOn(48, 0.8f)}}); // C3, f1 ~ 131 Hz
        std::vector<double> a;
        for (int n = 1; n <= 40; ++n)
        {
            const double f = tu::peakFrequency(out.L, 2400, 16384, 130.8 * n * 0.995, 130.8 * n * 1.02, 48000.0, 0.5);
            a.push_back(tu::db(tu::goertzel(out.L, 2400, 16384, f, 48000.0)));
        }
        return a;
    };
    const auto air = partials(true), bridge = partials(false);
    auto band = [&](int lo, int hi) {
        double s = 0;
        for (int n = lo; n <= hi; ++n) s += air[static_cast<size_t>(n - 1)] - bridge[static_cast<size_t>(n - 1)];
        return s / (hi - lo + 1);
    };
    const double t1 = band(1, 3), t2 = band(4, 8), t3 = band(9, 16), t4 = band(17, 30), t5 = band(31, 40);
    NOTE("air/bridge transfer (dB, relative): partials 1-3 %.1f | 4-8 %.1f | 9-16 %.1f | 17-30 %.1f | 31-40 %.1f", 0.0, t2 - t1, t3 - t1,
         t4 - t1, t5 - t1);
    // a soundboard radiates efficiently up to and above coincidence: no deep hole above the explicit modes
    CHECK(t3 - t1 > -15.0 && t4 - t1 > -20.0);
}

TEST(model_swap_cost_on_the_audio_thread)
{
    // Plugin path: a structural parameter changes while a pedalled chord rings (GUI tweak / automation). The
    // worker solves the model; the audio thread only swaps it in. That block must stay cheap.
    auto p = make(false, 48000.0, 128);
    const int block = 128;
    std::vector<float> L(block), R(block);
    float* outs[2] = {L.data(), R.data()};
    std::vector<Event> ev;
    ev.push_back(tu::cc(64, 1.0f));
    for (int n : {36, 43, 48, 52, 55, 60, 64, 67, 72, 76}) ev.push_back(tu::noteOn(n, 0.8f));
    std::vector<double> times;
    double swapMs = -1.0;
    float gen = -1.0f;
    float lastL = 0.0f;
    double worstJump = 0.0;
    for (int b = 0; b < 48000 * 4 / block; ++b)
    {
        ProcessData d;
        d.numSamples = block;
        d.outputs = outs;
        d.numOutputs = 2;
        d.events = b == 0 ? ev.data() : nullptr;
        d.numEvents = b == 0 ? static_cast<int>(ev.size()) : 0;
        if (b == 48000 / block) p->setParam(kDiameterScale, 1.05);
        const auto t0 = std::chrono::steady_clock::now();
        const ProcessStatus st = p->process(d);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        times.push_back(ms);
        const float g = st.telemetry ? st.telemetry->values[kTelGeneration] : gen;
        if (gen >= 0.0f && g != gen && b > 48000 / block) swapMs = ms;
        gen = g;
        worstJump = std::max(worstJump, static_cast<double>(std::abs(L[0] - lastL)));
        for (int i = 1; i < block; ++i) worstJump = std::max(worstJump, static_cast<double>(std::abs(L[static_cast<size_t>(i)] - L[static_cast<size_t>(i - 1)])));
        lastL = L[static_cast<size_t>(block - 1)];
        if (swapMs < 0.0) std::this_thread::sleep_for(std::chrono::microseconds(200)); // let the worker run
    }
    std::vector<double> s = times;
    std::sort(s.begin(), s.end());
    NOTE("block %d: median %.3f ms, swap block %.3f ms (budget %.3f ms); largest sample step %.4f", block, s[s.size() / 2], swapMs,
         1000.0 * block / 48000.0, worstJump);
    CHECK(swapMs >= 0.0);
    CHECK(swapMs < 1000.0 * block / 48000.0); // the swap fits in one block's budget
}

TEST(model_swap_is_seamless)
{
    // A rebuild that changes (almost) nothing must not be audible: render a ringing chord twice, once with a 1e-6
    // nudge of a structural parameter at 1 s (full rebuild + swap), and compare the 50 ms after the swap.
    auto run = [](bool nudge) {
        auto p = make(true, 48000.0, 256);
        set(*p, kRoomMix, 0.0);
        std::vector<float> L;
        std::vector<float> bl(256), br(256);
        float* outs[2] = {bl.data(), br.data()};
        std::vector<Event> ev;
        ev.push_back(tu::cc(64, 1.0f));
        for (int n : {28, 40, 52, 60, 64, 67, 76, 88}) ev.push_back(tu::noteOn(n, 0.8f));
        for (int b = 0; b < 48000 * 3 / 2 / 256; ++b)
        {
            if (nudge && b == 48000 / 256) p->setParam(kPrepPosition, 0.31); // no preparation applied: identical sound, full rebuild
            ProcessData d;
            d.numSamples = 256;
            d.outputs = outs;
            d.numOutputs = 2;
            d.events = b == 0 ? ev.data() : nullptr;
            d.numEvents = b == 0 ? static_cast<int>(ev.size()) : 0;
            p->process(d);
            L.insert(L.end(), bl.begin(), bl.end());
        }
        return L;
    };
    const auto a = run(false), b = run(true);
    const size_t s0 = 48000 / 256 * 256, s1 = s0 + 2400;
    double ea = 0.0, ed = 0.0;
    for (size_t i = s0; i < s1; ++i)
    {
        ea += static_cast<double>(a[i]) * a[i];
        ed += static_cast<double>(a[i] - b[i]) * (a[i] - b[i]);
    }
    const double rel = 10.0 * std::log10(ed / std::max(ea, 1e-30) + 1e-30);
    NOTE("difference after a no-op rebuild: %.1f dB re signal", rel);
    {
        // a real structural change (5 % gauge: tension and every bridge force change) must not click either: the
        // largest sample step right after the swap stays within the signal's own steps just before
        auto p = make(true, 48000.0, 256);
        set(*p, kRoomMix, 0.0);
        std::vector<float> L, bl(256), br(256);
        float* outs[2] = {bl.data(), br.data()};
        std::vector<Event> ev;
        ev.push_back(tu::cc(64, 1.0f));
        for (int n : {28, 40, 52, 60, 64, 67, 76, 88}) ev.push_back(tu::noteOn(n, 0.8f));
        for (int blk = 0; blk < 48000 * 3 / 2 / 256; ++blk)
        {
            if (blk == 48000 / 256) p->setParam(kDiameterScale, 1.05);
            ProcessData d;
            d.numSamples = 256;
            d.outputs = outs;
            d.numOutputs = 2;
            d.events = blk == 0 ? ev.data() : nullptr;
            d.numEvents = blk == 0 ? static_cast<int>(ev.size()) : 0;
            p->process(d);
            L.insert(L.end(), bl.begin(), bl.end());
        }
        // a click is a broadband step: compare the second difference (high-passed) after vs before the swap
        auto hp = [&](size_t i) { return std::abs(static_cast<double>(L[i]) - 2.0 * L[i - 1] + L[i - 2]); };
        double before = 0.0, after = 0.0;
        for (size_t i = s0 - 4800; i < s0; ++i) before = std::max(before, hp(i));
        for (size_t i = s0; i < s0 + 480; ++i) after = std::max(after, hp(i));
        NOTE("5%% gauge change: largest 2nd difference after the swap %.2e vs before %.2e (%+.1f dB)", after, before,
             20.0 * std::log10(after / std::max(before, 1e-30)));
        CHECK(after < 2.0 * before);
    }
    CHECK(rel < -50.0);
}

TEST(realtime_performance)
{
    auto p = make(true, 48000.0, 512);
    std::vector<tu::TimedEvent> ev = {{0.0, tu::cc(64, 1.0f)}};
    const int chord[] = {36, 43, 48, 52, 55, 60, 64, 67, 72, 76};
    for (int n : chord) ev.push_back({0.0, tu::noteOn(n, 0.8f)});
    const auto t0 = std::chrono::steady_clock::now();
    auto out = tu::render(*p, 4.0, ev, 48000.0, 512);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    NOTE("10-note chord + pedal: %.2fx realtime (%.1f%% of one core)", 4.0 / sec, sec / 4.0 * 100.0);
    CHECK(sec < 4.0 * 2.0); // generous: debug builds and slow CI machines
}

namespace {

/** Renders with the main pair and `numAux` connected aux pairs (offline, block 256); returns [bus][channel] signals. */
std::vector<tu::Stereo> renderBuses(IProcessor& p, double seconds, const std::vector<Event>& ev, int numAux,
                                    const std::vector<std::pair<int, std::pair<ParamId, double>>>& changes = {})
{
    const int block = 256, blocks = static_cast<int>(seconds * 48000.0) / block;
    std::vector<tu::Stereo> out(static_cast<size_t>(1 + numAux));
    std::vector<std::vector<float>> buf(static_cast<size_t>(2 * (1 + numAux)), std::vector<float>(block));
    std::vector<float*> ptr;
    for (auto& b : buf) ptr.push_back(b.data());
    std::vector<AudioBus> aux(static_cast<size_t>(numAux));
    for (int a = 0; a < numAux; ++a) aux[static_cast<size_t>(a)] = {ptr.data() + 2 + 2 * a, 2};
    for (int blk = 0; blk < blocks; ++blk)
    {
        for (const auto& c : changes)
            if (c.first == blk) p.setParam(c.second.first, c.second.second);
        ProcessData d;
        d.numSamples = block;
        d.outputs = ptr.data();
        d.numOutputs = 2;
        d.auxOutputs = numAux ? aux.data() : nullptr;
        d.numAuxOutputs = numAux;
        d.events = blk == 0 ? ev.data() : nullptr;
        d.numEvents = blk == 0 ? static_cast<int>(ev.size()) : 0;
        p.process(d);
        for (int b = 0; b <= numAux; ++b)
        {
            auto& o = out[static_cast<size_t>(b)];
            o.L.insert(o.L.end(), buf[static_cast<size_t>(2 * b)].begin(), buf[static_cast<size_t>(2 * b)].end());
            o.R.insert(o.R.end(), buf[static_cast<size_t>(2 * b + 1)].begin(), buf[static_cast<size_t>(2 * b + 1)].end());
        }
    }
    return out;
}

double relDiffDb(const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t to)
{
    double ea = 0.0, ed = 0.0;
    for (size_t i = from; i < to && i < a.size() && i < b.size(); ++i)
    {
        ea += static_cast<double>(a[i]) * a[i];
        ed += (static_cast<double>(a[i]) - b[i]) * (static_cast<double>(a[i]) - b[i]);
    }
    return 10.0 * std::log10(ed / std::max(ea, 1e-30) + 1e-30);
}

} // namespace

TEST(mic_move_with_align_lands_on_the_aligned_delay)
{
    // With "Align" on, moving one mic must leave it at its aligned delay (the regression: a moved mic was compared
    // against the already-aligned others and kept its full propagation delay -> a large delay glide, heard as a pop).
    // After the move has settled, the output must match a render that had the mic there from the start.
    const std::vector<Event> ev {tu::cc(64, 1.0f), tu::noteOn(48, 0.8f), tu::noteOn(64, 0.7f), tu::noteOn(79, 0.7f)};
    auto ref = make();
    set(*ref, kRoomMix, 0.0);
    set(*ref, micParam(1, kMicZ), 0.9);
    auto a = renderBuses(*ref, 3.0, ev, 0);
    auto mov = make();
    set(*mov, kRoomMix, 0.0);
    auto b = renderBuses(*mov, 3.0, ev, 0, {{48000 / 256 / 2, {micParam(1, kMicZ), 0.9}}});
    const double rel = relDiffDb(a[0].L, b[0].L, 48000 * 5 / 2, 48000 * 3 - 256);
    NOTE("moved mic vs mic placed there from the start (2.5-3 s): %.1f dB re signal", rel);
    CHECK(rel < -60.0);
}

namespace {

/** One mic (mic 1, the others off), no room. type 0 = Air, 4 = Air (modal). */
std::unique_ptr<IProcessor> oneMic(int type, double x, double y, double z, double pattern = 1.0, double az = 0, double el = -90)
{
    auto p = make();
    set(*p, kRoomMix, 0.0);
    set(*p, micParam(1, kMicEnabled), 0.0);
    set(*p, micParam(0, kMicType), type);
    set(*p, micParam(0, kMicX), x);
    set(*p, micParam(0, kMicY), y);
    set(*p, micParam(0, kMicZ), z);
    set(*p, micParam(0, kMicPattern), pattern);
    set(*p, micParam(0, kMicAzimuth), az);
    set(*p, micParam(0, kMicElevation), el);
    set(*p, micParam(0, kMicPan), 0.0);
    return p;
}

/** Levels (dB) in 1/3-octave bands 100 Hz .. 10 kHz of x[from, from + len). */
std::vector<double> thirdOctaves(const std::vector<float>& x, size_t from, size_t len)
{
    std::vector<double> bands;
    for (double fc = 100.0; fc < 10500.0; fc *= 1.259921)
    {
        double e = 0.0;
        for (double f = fc / 1.122; f < fc * 1.122; f *= 1.01)
        {
            const double m = tu::goertzel(x, from, len, f, 48000.0);
            e += m * m;
        }
        bands.push_back(10.0 * std::log10(e + 1e-30));
    }
    return bands;
}

} // namespace

TEST(modal_mic_level_polar_and_smooth_moves)
{
    const std::vector<tu::TimedEvent> ev {{0.0, tu::cc(64, 1.0f)}, {0.0, tu::noteOn(40, 0.8f)}, {0.0, tu::noteOn(59, 0.7f)}, {0.0, tu::noteOn(83, 0.7f)}};
    auto level = [&](int type, double x, double y, double z, double pattern = 1.0, double az = 0, double el = -90) {
        auto p = oneMic(type, x, y, z, pattern, az, el);
        return tu::render(*p, 1.0, ev);
    };
    // level comparable with the "Air" mic at the default close position
    const auto air = level(0, -0.32, 0.10, 0.30), modal = level(4, -0.32, 0.10, 0.30);
    CHECK(tu::allFinite(modal.L));
    const double la = tu::db(tu::rms(air.L, 4800, 43200)), lm = tu::db(tu::rms(modal.L, 4800, 43200));
    const double fa = tu::db(tu::rms(level(0, 3.0, -0.3, 1.5, 0.5, -97, -12).L, 4800, 43200));
    const double fm = tu::db(tu::rms(level(4, 3.0, -0.3, 1.5, 0.5, -97, -12).L, 4800, 43200));
    NOTE("close mic level: Air %.1f dBFS, Air (modal) %.1f dBFS; audience 3 m: Air %.1f, modal %.1f dBFS", la, lm, fa, fm);
    CHECK(std::abs(lm - la) < 2.0);
    // both types share the far field, the near field and the direct bridge field: they agree at a distance too
    // (they differed by ~11 dB at 3 m while the image-path mic's close level came from the raw velocity under it)
    CHECK(fm < lm - 15.0 && std::abs(fm - fa) < 3.0);
    // figure-8 aimed sideways from straight above the centre: the board centre is in its null, the bridge segments
    // (the direct field) are off to the sides and are heard
    const auto null8 = level(4, 0.0, 0.0, 1.0, 0.0, 90, 0);
    const double ln = tu::db(tu::rms(null8.L, 4800, 43200));
    const double lo = tu::db(tu::rms(level(4, 0.0, 0.0, 1.0, 1.0).L, 4800, 43200));
    NOTE("above the centre: omni %.1f dBFS, sideways figure-8 %.1f dBFS", lo, ln);
    CHECK(lo - ln > 10.0);
    // moving a mic by 5 mm changes the third-octave spectrum by a small fraction of a dB (no combing)
    auto bandDiff = [&](int type) {
        const auto a = thirdOctaves(level(type, -0.32, 0.10, 0.30).L, 2400, 16384);
        const auto b = thirdOctaves(level(type, -0.315, 0.105, 0.305).L, 2400, 16384);
        double worst = 0.0;
        for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs(a[i] - b[i]));
        return worst;
    };
    const double dAir = bandDiff(0), dModal = bandDiff(4);
    NOTE("5 mm move, largest 1/3-octave change: Air %.2f dB, Air (modal) %.2f dB", dAir, dModal);
    CHECK(dModal < 1.0 && dModal < 0.5 * dAir);
}

TEST(modal_mic_is_block_size_invariant)
{
    std::vector<tu::TimedEvent> ev = {{0.0, tu::noteOn(40, 0.9f)}, {0.013, tu::noteOn(64, 0.5f)}, {0.21, tu::cc(64, 1.0f)}, {0.3, tu::noteOff(40)}};
    auto a = make(true, 48000.0, 1024);
    auto b = make(true, 48000.0, 1024);
    for (auto* p : {a.get(), b.get()})
    {
        set(*p, micParam(0, kMicType), 4.0);
        set(*p, micParam(1, kMicType), 4.0);
        set(*p, micParam(1, kMicPattern), 0.25);
    }
    auto oa = tu::render(*a, 0.6, ev, 48000.0, 64);
    auto ob = tu::render(*b, 0.6, ev, 48000.0, 333);
    size_t first = oa.L.size();
    for (size_t i = 0; i < oa.L.size(); ++i)
        if (oa.L[i] != ob.L[i] || oa.R[i] != ob.R[i])
        {
            first = i;
            break;
        }
    CHECK(tu::peak(oa.L) > 1e-4);
    CHECK_MSG(first == oa.L.size(), "first difference at sample %zu", first);
}

namespace {

/** Power spectrum (Hann window) of x[from, from + n), n a power of two. */
std::vector<double> powerSpectrum(const std::vector<float>& x, size_t from, size_t n)
{
    std::vector<std::complex<double>> a(n);
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(n));
        a[i] = from + i < x.size() ? x[from + i] * w : 0.0;
    }
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w(1.0);
            for (size_t k = 0; k < len / 2; ++k, w *= wl)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
    std::vector<double> p(n / 2);
    for (size_t i = 0; i < n / 2; ++i) p[i] = std::norm(a[i]);
    return p;
}

/** How a spaced air pair (default close pair, mic 1 hard left, mic 2 hard right) renders single notes against the
 *  bridge force (contact: bridge) of the same note: inter-channel level difference, note-to-note level and colour
 *  variation, and partial-to-partial ripple of the radiation transfer (combing). */
struct PairReport
{
    double localize = 0.0;  ///< mean ILD (L - R, dB) of the bass notes minus that of the treble notes
    double meanIld = 0.0;   ///< mean ILD over all notes
    double trebleIld = 0.0; ///< mean ILD of the treble notes (keys above 72: the right half of the treble bridge)
    double ildJitter = 0.0; ///< std of the ILD about a straight line over the keyboard
    double lvlJitter = 0.0; ///< std of the mic / bridge level about a straight line over the keyboard (both mics)
    double colour = 0.0;    ///< std over notes of the 1/3-octave transfer, averaged over bands (both mics)
    double ripple = 0.0;    ///< rms difference of the transfer between neighbouring partials above 400 Hz (dB)
};

PairReport measurePair(int type, bool audience, bool print, double pattern = 0.5)
{
    const int keys[] = {23, 28, 33, 38, 43, 48, 53, 58, 63, 68, 73, 78, 83, 88, 93};
    constexpr size_t N = 32768;
    const double sr = 48000.0, df = sr / static_cast<double>(N);
    std::vector<double> kk, ild, lvl[2];
    std::vector<std::vector<double>> bandT[2];
    double rippleSum = 0.0;
    int rippleN = 0;
    PairReport r;
    double bassIld = 0.0, trebIld = 0.0;
    int nb = 0, nt = 0;
    for (int key : keys)
    {
        const std::vector<tu::TimedEvent> ev {{0.0, tu::noteOn(key, 0.7f)}};
        auto pair = make();
        set(*pair, kRoomMix, 0.0);
        for (int m = 0; m < 2; ++m)
        {
            set(*pair, micParam(m, kMicType), type);
            set(*pair, micParam(m, kMicPan), m == 0 ? -1.0 : 1.0);
            set(*pair, micParam(m, kMicPattern), pattern);
            if (audience)
            {
                // audience pair on the lid side, 2.6 m out, aimed at the instrument
                set(*pair, micParam(m, kMicX), 2.6);
                set(*pair, micParam(m, kMicY), m == 0 ? 0.3 : -0.3);
                set(*pair, micParam(m, kMicZ), 1.3);
                set(*pair, micParam(m, kMicAzimuth), -90.0);
                set(*pair, micParam(m, kMicElevation), -12.0);
            }
        }
        const auto o = tu::render(*pair, 0.75, ev);
        auto ref = make();
        set(*ref, kRoomMix, 0.0);
        set(*ref, micParam(1, kMicEnabled), 0.0);
        set(*ref, micParam(0, kMicType), 2.0);
        set(*ref, micParam(0, kMicPan), 0.0);
        const auto c = tu::render(*ref, 0.75, ev);
        const auto pr = powerSpectrum(c.L, 0, N);
        const std::vector<double> pm[2] = {powerSpectrum(o.L, 0, N), powerSpectrum(o.R, 0, N)};
        const double lr = tu::db(tu::rms(c.L, 0, N));
        const double l = tu::db(tu::rms(o.L, 0, N)), rr = tu::db(tu::rms(o.R, 0, N));
        kk.push_back(key);
        ild.push_back(l - rr);
        lvl[0].push_back(l - lr);
        lvl[1].push_back(rr - lr);
        if (key < 48) bassIld += l - rr, ++nb;
        if (key > 72) trebIld += l - rr, ++nt;
        // 1/3-octave transfer, bands where the bridge force has energy
        double maxB = -1e9;
        std::vector<double> bref, bm[2];
        for (double fc = 100.0; fc < 8000.0; fc *= 1.259921)
        {
            double e = 0.0, em[2] = {0.0, 0.0};
            for (size_t b = static_cast<size_t>(fc / 1.122 / df); b < static_cast<size_t>(fc * 1.122 / df); ++b)
            {
                e += pr[b];
                em[0] += pm[0][b];
                em[1] += pm[1][b];
            }
            bref.push_back(10.0 * std::log10(e + 1e-30));
            for (int m = 0; m < 2; ++m) bm[m].push_back(10.0 * std::log10(em[m] + 1e-30));
            maxB = std::max(maxB, bref.back());
        }
        for (int m = 0; m < 2; ++m)
        {
            bandT[m].emplace_back(bref.size(), std::nan(""));
            for (size_t b = 0; b < bref.size(); ++b)
                if (bref[b] > maxB - 45.0) bandT[m].back()[b] = bm[m][b] - bref[b];
        }
        // partial-to-partial transfer: peaks of the bridge force spectrum (local maxima within 40 dB of the largest)
        const double f0 = 440.0 * std::pow(2.0, (key - 69) / 12.0);
        double pmax = 0.0;
        for (double v : pr) pmax = std::max(pmax, v);
        std::vector<double> tp[2];
        const size_t half = std::max<size_t>(3, static_cast<size_t>(0.4 * f0 / df));
        for (size_t b = static_cast<size_t>(400.0 / df); b < static_cast<size_t>(9000.0 / df); ++b)
        {
            bool isPeak = pr[b] > pmax * 1e-4;
            for (size_t q = b - half; isPeak && q <= b + half; ++q) isPeak = q == b || pr[q] < pr[b];
            if (!isPeak) continue;
            for (int m = 0; m < 2; ++m)
            {
                double e = 0.0, er = 0.0;
                for (size_t q = b - 2; q <= b + 2; ++q) e += pm[m][q], er += pr[q];
                tp[m].push_back(10.0 * std::log10((e + 1e-30) / (er + 1e-30)));
            }
        }
        for (int m = 0; m < 2; ++m)
            for (size_t q = 1; q < tp[m].size(); ++q)
            {
                const double d = tp[m][q] - tp[m][q - 1];
                rippleSum += d * d;
                ++rippleN;
            }
        if (print)
            NOTE("type %d key %3d: L %6.1f R %6.1f dB re bridge, ILD %+5.1f dB, partials %zu", type, key, l - lr, rr - lr, l - rr, tp[0].size());
    }
    auto residualStd = [&](const std::vector<double>& y) {
        const double n = static_cast<double>(y.size());
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = 0; i < y.size(); ++i) sx += kk[i], sy += y[i], sxx += kk[i] * kk[i], sxy += kk[i] * y[i];
        const double b = (n * sxy - sx * sy) / (n * sxx - sx * sx), a = (sy - b * sx) / n;
        double s = 0.0;
        for (size_t i = 0; i < y.size(); ++i) s += (y[i] - a - b * kk[i]) * (y[i] - a - b * kk[i]);
        return std::sqrt(s / n);
    };
    r.localize = bassIld / nb - trebIld / nt;
    r.trebleIld = trebIld / nt;
    for (double v : ild) r.meanIld += v / static_cast<double>(ild.size());
    r.ildJitter = residualStd(ild);
    r.lvlJitter = 0.5 * (residualStd(lvl[0]) + residualStd(lvl[1]));
    double cs = 0.0;
    int cn = 0;
    for (int m = 0; m < 2; ++m)
        for (size_t b = 0; b < bandT[m][0].size(); ++b)
        {
            double s = 0.0, s2 = 0.0;
            int n = 0;
            for (const auto& t : bandT[m])
                if (!std::isnan(t[b])) s += t[b], s2 += t[b] * t[b], ++n;
            if (n < 4) continue;
            cs += std::sqrt(std::max(0.0, s2 / n - (s / n) * (s / n)));
            ++cn;
        }
    r.colour = cn ? cs / cn : 0.0;
    r.ripple = rippleN ? std::sqrt(rippleSum / rippleN) : 0.0;
    return r;
}

} // namespace

TEST(air_pair_localizes_and_stays_smooth)
{
    // A symmetric spaced pair must not lean to one side for every note (regression: the grid poles' super-modes, sums
    // of shapes with positive coefficients, piled up over the bass side: +5.7 dB mean ILD for both air types, the
    // treble leaning left like the bass), the close pair must put the bass left and the treble right (the multipole
    // pair had it reversed, -3 dB), and the image-path mic's inter-channel level must not jump around from note to
    // note (5.4 dB about the trend before its far field and near field were made physical). The close pair's mean ILD
    // is positive by geometry: the bass bridge and the tenor end of the treble bridge (C3-A#3) lie under or near the
    // left mic, most of the treble bridge near the middle. SIM_PAIR_VERBOSE=1 prints every note.
    const bool verbose = std::getenv("SIM_PAIR_VERBOSE") != nullptr;
    for (bool audience : {false, true})
        for (int type : {0, 4})
        {
            const PairReport r = measurePair(type, audience, verbose);
            NOTE("%s %s pair: bass-minus-treble ILD %+.1f dB, mean ILD %+.1f dB (treble %+.1f dB), ILD jitter %.1f dB, level jitter %.1f dB, "
                 "note-to-note colour %.1f dB, partial ripple %.1f dB",
                 type == 0 ? "Air (image paths)" : "Air (multipole)", audience ? "audience" : "close", r.localize, r.meanIld, r.trebleIld,
                 r.ildJitter, r.lvlJitter, r.colour, r.ripple);
            if (audience) CHECK(std::abs(r.meanIld) < 2.0);
            else CHECK(r.trebleIld < 1.0 && r.meanIld < 4.0);
            CHECK(r.ildJitter < 4.0);
            if (!audience) CHECK(r.localize > (type == 4 ? 3.0 : 1.0));
        }
}

TEST(aux_outputs_split_the_mix)
{
    // Mic 2 -> Aux 1, room -> Aux 2: main + aux buses = the unrouted mix. Unconnected aux buses fall back to main.
    const std::vector<Event> ev {tu::noteOn(48, 0.8f), tu::noteOn(67, 0.7f)};
    auto ref = make();
    auto base = renderBuses(*ref, 1.0, ev, 0);
    auto route = [](IProcessor& p) {
        set(p, micParam(1, kMicOutput), 1.0);
        set(p, kRoomOutput, 2.0);
    };
    auto split = make();
    route(*split);
    auto s = renderBuses(*split, 1.0, ev, kNumAuxOutputs);
    std::vector<float> sumL(s[0].L.size()), sumR(s[0].R.size());
    for (size_t i = 0; i < sumL.size(); ++i)
    {
        sumL[i] = s[0].L[i] + s[1].L[i] + s[2].L[i];
        sumR[i] = s[0].R[i] + s[1].R[i] + s[2].R[i];
    }
    const double sumErr = std::max(relDiffDb(base[0].L, sumL, 0, sumL.size()), relDiffDb(base[0].R, sumR, 0, sumR.size()));
    const double aux1 = tu::db(tu::rms(s[1].L, 0, s[1].L.size())), aux2 = tu::db(tu::rms(s[2].L, 0, s[2].L.size()));
    const double unused = tu::peak(s[3].L) + tu::peak(s[4].L) + tu::peak(s[5].R);
    auto fallback = make();
    route(*fallback);
    auto f = renderBuses(*fallback, 1.0, ev, 0);
    const double fbErr = relDiffDb(base[0].L, f[0].L, 0, f[0].L.size());
    NOTE("sum of buses vs unrouted mix %.1f dB; aux 1 %.1f dBFS rms, aux 2 %.1f dBFS rms; unconnected fallback %.1f dB", sumErr, aux1, aux2, fbErr);
    CHECK(sumErr < -100.0);
    CHECK(aux1 > -80.0 && aux2 > -100.0);
    CHECK(unused == 0.0);
    CHECK(fbErr < -100.0);
}
