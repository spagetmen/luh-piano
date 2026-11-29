// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 smoke-test host.
// Loads the built .vst3 through the SDK's hosting classes (like a DAW) and checks buses, audio, MIDI,
// automation, CC mapping, parameter strings, programs, state, and (on Windows) opens the editor in a
// hidden native window to exercise the whole GUI construction path.
//
//   vst3_host_test "path/to/Luh Piano.vst3"

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/vst/utility/stringconvert.h"
#include "public.sdk/source/vst/vstpresetfile.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstunits.h"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

static int gFailures = 0;
#define EXPECT(cond, ...)                                                                                                                  \
    do                                                                                                                                     \
    {                                                                                                                                      \
        if (!(cond))                                                                                                                       \
        {                                                                                                                                  \
            ++gFailures;                                                                                                                   \
            std::printf("  FAIL: " __VA_ARGS__);                                                                                           \
            std::printf("  (%s)\n", #cond);                                                                                                \
        }                                                                                                                                  \
        else                                                                                                                               \
        {                                                                                                                                  \
            std::printf("  ok:   " __VA_ARGS__);                                                                                           \
            std::printf("\n");                                                                                                             \
        }                                                                                                                                  \
    } while (0)

// parameter ids (stable, see core/dsp/include/sim/dsp/PianoParams.hpp)
constexpr ParamID kVolume = 100, kHardness = 201, kCoreE = 301, kWoundBreak = 306, kSustain = 407, kTemperament = 1001, kProgram = 0x7FFF0001;

struct Rig
{
    IPtr<IComponent> component;
    IPtr<IEditController> controller;
    FUnknownPtr<IAudioProcessor> processor;
    HostProcessData data;
    EventList events;
    ParameterChanges changes {64};
    ParameterChanges outChanges {64};
    std::vector<ParamID> reported; ///< parameters the plug-in reported as output changes
    int block = 256;
    double fs = 48000;

    std::vector<float> run(double seconds, std::vector<Event> evs = {}, std::vector<std::pair<ParamID, double>> params = {})
    {
        const int n = static_cast<int>(seconds * fs);
        std::vector<float> out(static_cast<size_t>(n), 0.0f);
        bool first = true;
        for (int pos = 0; pos < n; pos += block)
        {
            events.clear();
            changes.clearQueue();
            if (first)
            {
                for (auto& e : evs) events.addEvent(e);
                for (auto& p : params)
                {
                    int32 idx;
                    if (auto* q = changes.addParameterData(p.first, idx)) q->addPoint(0, p.second, idx);
                }
                first = false;
            }
            data.inputEvents = &events;
            data.inputParameterChanges = &changes;
            outChanges.clearQueue();
            data.outputParameterChanges = &outChanges;
            data.numSamples = block;
            processor->process(data);
            for (int32 i = 0; i < outChanges.getParameterCount(); ++i)
                if (auto* q = outChanges.getParameterData(i)) reported.push_back(q->getParameterId());
            for (int i = 0; i < block && pos + i < n; ++i) out[static_cast<size_t>(pos + i)] = data.outputs[0].channelBuffers32[0][i];
        }
        return out;
    }
};

static double peakDb(const std::vector<float>& x)
{
    float p = 0;
    for (float v : x) p = std::max(p, std::abs(v));
    return 20 * std::log10(p + 1e-20);
}

static bool finite(const std::vector<float>& x)
{
    for (float v : x)
        if (!std::isfinite(v)) return false;
    return true;
}

static double dominantHz(const std::vector<float>& x, double fs, size_t start, double lo, double hi)
{
    double best = 0, bestF = 0;
    const size_t n = std::min<size_t>(x.size() - start, 32768);
    for (double f = lo; f < hi; f += 0.1)
    {
        double re = 0, im = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const double w = 2 * 3.141592653589793 * f * i / fs;
            re += x[start + i] * std::cos(w);
            im += x[start + i] * std::sin(w);
        }
        if (re * re + im * im > best)
        {
            best = re * re + im * im;
            bestF = f;
        }
    }
    return bestF;
}

static Event noteOn(int pitch, float vel, int offset = 16)
{
    Event e {};
    e.type = Event::kNoteOnEvent;
    e.sampleOffset = offset;
    e.noteOn.pitch = static_cast<int16>(pitch);
    e.noteOn.velocity = vel;
    e.noteOn.noteId = -1;
    return e;
}

static Event noteOff(int pitch, int offset = 16)
{
    Event e {};
    e.type = Event::kNoteOffEvent;
    e.sampleOffset = offset;
    e.noteOff.pitch = static_cast<int16>(pitch);
    e.noteOff.velocity = 0.5f;
    e.noteOff.noteId = -1;
    return e;
}

static std::string paramString(IEditController* c, ParamID id, ParamValue n)
{
    String128 s;
    c->getParamStringByValue(id, n, s);
    return VST3::StringConvert::convert(reinterpret_cast<const char16_t*>(s));
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2)
    {
        std::printf("usage: vst3_host_test \"Luh Piano.vst3\"\n");
        return 2;
    }
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module)
    {
        std::printf("cannot load module: %s\n", err.c_str());
        return 1;
    }
    auto host = owned(new HostApplication);
    PluginContextFactory::instance().setPluginContext(host);
    IPtr<PlugProvider> provider;
    for (auto& ci : module->getFactory().classInfos())
        if (ci.category() == kVstAudioEffectClass) provider = owned(new PlugProvider(module->getFactory(), ci, true));
    if (!provider)
    {
        std::printf("no audio effect class\n");
        return 1;
    }

    Rig rig;
    rig.component = owned(provider->getComponent());
    rig.controller = owned(provider->getController());
    rig.processor = FUnknownPtr<IAudioProcessor>(rig.component);
    std::printf("[setup]\n");
    EXPECT(rig.component && rig.controller && rig.processor, "component, controller and processor available");
    EXPECT(rig.component->getBusCount(kAudio, kOutput) >= 1, "main stereo output bus (+ aux buses)");
    EXPECT(rig.component->getBusCount(kAudio, kInput) == 1, "excitation (aux) input bus");
    EXPECT(rig.component->getBusCount(kEvent, kInput) == 1, "MIDI input bus");
    ProcessSetup setup {kRealtime, kSample32, rig.block, rig.fs};
    EXPECT(rig.processor->setupProcessing(setup) == kResultOk, "setupProcessing 48 kHz / 256");
    EXPECT(rig.processor->canProcessSampleSize(kSample64) == kResultFalse, "64-bit processing declined cleanly");
    rig.component->setActive(true);
    rig.processor->setProcessing(true);
    rig.data.prepare(*rig.component, rig.block, kSample32);

    std::printf("[audio]\n");
    auto silent = rig.run(0.2);
    EXPECT(peakDb(silent) < -200, "silent before any note");
    auto a4 = rig.run(2.0, {noteOn(69, 0.7f)});
    EXPECT(finite(a4), "output finite");
    EXPECT(peakDb(a4) > -40 && peakDb(a4) < 0.0, "A4 mf peak %.1f dBFS", peakDb(a4));
    const double f = dominantHz(a4, rig.fs, 24000, 430, 450);
    EXPECT(std::abs(1200 * std::log2(f / 440.0)) < 3.0, "A4 sounds at %.1f Hz", f);
    rig.run(0.1, {noteOff(69)});
    rig.run(1.0);

    std::printf("[automation & MIDI mapping]\n");
    auto loud = rig.run(0.5, {noteOn(60, 0.8f)}, {{kVolume, (0.0 + 60.0) / 72.0}});
    rig.run(0.1, {noteOff(60)});
    rig.run(1.0);
    auto soft = rig.run(0.5, {noteOn(60, 0.8f)}, {{kVolume, (-24.0 + 60.0) / 72.0}});
    rig.run(0.1, {noteOff(60)});
    rig.run(1.0);
    EXPECT(peakDb(loud) - peakDb(soft) > 18.0, "master volume automation: %.1f dB -> %.1f dB", peakDb(loud), peakDb(soft));
    FUnknownPtr<IMidiMapping> mm(rig.controller);
    ParamID cc64 = 0;
    // every controller reaches the engine through its proxy parameter; the engine's map (CC64 = sustain by default)
    // moves the pedal and reports it back to the host as an output parameter change
    EXPECT(mm && mm->getMidiControllerAssignment(0, 0, kCtrlSustainOnOff, cc64) == kResultTrue && cc64 == 0x7FFE0000 + 64,
           "CC64 routed to its controller proxy");
    rig.run(0.05, {}, {{kVolume, (-3.0 + 60.0) / 72.0}});
    auto dry = rig.run(1.5, {noteOn(60, 0.8f), noteOff(60, 4800)});
    rig.run(2.0);
    rig.reported.clear();
    auto ped = rig.run(1.5, {noteOn(60, 0.8f), noteOff(60, 4800)}, {{cc64, 1.0}});
    const std::vector<float> dryTail(dry.end() - 12000, dry.end()), pedTail(ped.end() - 12000, ped.end());
    EXPECT(peakDb(pedTail) - peakDb(dryTail) > 20.0, "CC64 sustain keeps the note ringing (%.1f vs %.1f dBFS)", peakDb(pedTail), peakDb(dryTail));
    EXPECT(std::find(rig.reported.begin(), rig.reported.end(), kSustain) != rig.reported.end(), "sustain change reported to the host");
    rig.run(0.05, {}, {{cc64, 0.0}});

    std::printf("[controller]\n");
    const std::string e = paramString(rig.controller, kCoreE, rig.controller->getParamNormalized(kCoreE));
    EXPECT(e.find("GPa") != std::string::npos, "Young's modulus shows physical units: '%s'", e.c_str());
    ParamValue v = -1;
    String128 in;
    VST3::StringConvert::convert(std::string("900 MPa"), in);
    EXPECT(rig.controller->getParamValueByString(kCoreE, in, v) == kResultOk && v >= 0 && v < 0.2, "typed '900 MPa' accepted for a GPa parameter (norm %.3f)", v);
    EXPECT(paramString(rig.controller, kWoundBreak, rig.controller->getParamNormalized(kWoundBreak)) == "B2", "note-name parameter displays 'B2'");
    EXPECT(paramString(rig.controller, kTemperament, 0.0) == "Equal", "list parameter displays 'Equal'");
    FUnknownPtr<IUnitInfo> units(rig.controller);
    EXPECT(units && units->getUnitCount() >= 10, "parameter units exposed (%d)", units ? units->getUnitCount() : 0);
    EXPECT(units && units->getProgramListCount() == 1, "factory program list exposed");

    std::printf("[programs & state]\n");
    ProgramListInfo pli {};
    units->getProgramListInfo(0, pli);
    int bright = -1;
    for (int i = 0; i < pli.programCount; ++i)
    {
        String128 name;
        units->getProgramName(pli.id, i, name);
        if (VST3::StringConvert::convert(reinterpret_cast<const char16_t*>(name)) == "Bright Pop Grand") bright = i;
    }
    EXPECT(bright >= 0, "program 'Bright Pop Grand' found among %d", pli.programCount);
    const double progNorm = static_cast<double>(bright) / (pli.programCount - 1);
    rig.controller->setParamNormalized(kProgram, progNorm);
    const double hardPlain = 0.1 * std::pow(100.0, rig.controller->getParamNormalized(kHardness));
    EXPECT(std::abs(hardPlain - 1.9) < 1e-3, "controller follows program change (hardness %.3f)", hardPlain);
    rig.run(0.05, {}, {{kProgram, progNorm}});

    auto mem = owned(new MemoryStream);
    EXPECT(rig.component->getState(mem) == kResultOk, "getState");
    int64 size = 0;
    mem->seek(0, IBStream::kIBSeekEnd, &size);
    mem->seek(0, IBStream::kIBSeekSet, nullptr);
    std::string text(static_cast<size_t>(size), '\0');
    int32 got = 0;
    mem->read(text.data(), static_cast<int32>(size), &got);
    EXPECT(text.rfind("sim-state 1", 0) == 0 &&text.find("p hammer.hardness 1.9") != std::string::npos, "state is readable text (%d bytes)",
           static_cast<int>(size));
    mem->seek(0, IBStream::kIBSeekSet, nullptr);
    rig.controller->setParamNormalized(kHardness, 0.0);
    EXPECT(rig.controller->setComponentState(mem) == kResultOk && std::abs(rig.controller->getParamNormalized(kHardness) - std::log(19.0) / std::log(100.0)) < 1e-6,
           "controller restores from component state");
    mem->seek(0, IBStream::kIBSeekSet, nullptr);
    EXPECT(rig.component->setState(mem) == kResultOk, "component setState");
    auto after = rig.run(1.0, {noteOn(64, 0.7f)});
    EXPECT(finite(after) && peakDb(after) > -60, "plays after state restore (%.1f dBFS)", peakDb(after));

    std::printf("[editor]\n");
    IPtr<IPlugView> view = owned(rig.controller->createView(ViewType::kEditor));
    EXPECT(view, "createView(editor)");
    if (view)
    {
        ViewRect r;
        EXPECT(view->getSize(&r) == kResultOk && r.getWidth() >= 600 && r.getHeight() >= 400, "editor size %dx%d", r.getWidth(), r.getHeight());
#if defined(_WIN32)
        EXPECT(view->isPlatformTypeSupported(kPlatformTypeHWND) == kResultTrue, "HWND supported");
        HWND wnd = CreateWindowExW(0, L"STATIC", L"vst3 host test", WS_OVERLAPPEDWINDOW, 0, 0, r.getWidth(), r.getHeight(), nullptr, nullptr,
                                   GetModuleHandleW(nullptr), nullptr);
        EXPECT(wnd != nullptr, "hidden parent window created");
        if (wnd)
        {
            EXPECT(view->attached(wnd, kPlatformTypeHWND) == kResultOk, "editor attached (GUI built from the descriptor)");
            for (int i = 0; i < 20; ++i)
            {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                rig.run(0.01);
                Sleep(10);
            }
            rig.controller->setParamNormalized(kHardness, 0.5); // host -> editor notification path
            EXPECT(view->removed() == kResultOk, "editor removed cleanly");
            DestroyWindow(wnd);
        }
#endif
        view = nullptr;
    }

    rig.processor->setProcessing(false);
    rig.component->setActive(false);
    rig.data.unprepare();

    std::printf("[parameter flush while inactive (validator bypass persistence)]\n");
    {
        constexpr ParamID kBypass = 99;
        rig.processor->setProcessing(true);
        HostProcessData empty;
        ParameterChanges pc {4};
        int32 idx;
        if (auto* q = pc.addParameterData(kBypass, idx)) q->addPoint(0, 1.0, idx);
        empty.numSamples = 0;
        empty.inputParameterChanges = &pc;
        EXPECT(rig.processor->process(empty) == kResultOk, "flush with no buffers while inactive");
        rig.processor->setProcessing(false);
        auto s2 = owned(new MemoryStream);
        rig.component->getState(s2);
        int64 sz = 0;
        s2->seek(0, IBStream::kIBSeekEnd, &sz);
        s2->seek(0, IBStream::kIBSeekSet, nullptr);
        std::string t2(static_cast<size_t>(sz), '\0');
        s2->read(t2.data(), static_cast<int32>(sz), &got);
        EXPECT(t2.find("p global.bypass 1\n") != std::string::npos, "bypass flushed while inactive is saved");
        s2->seek(0, IBStream::kIBSeekSet, nullptr);
        rig.controller->setParamNormalized(kBypass, 0.0);
        rig.controller->setComponentState(s2);
        EXPECT(rig.controller->getParamNormalized(kBypass) > 0.5, "controller picks the bypass up from the state");

        // the validator's exact sequence: active, flush bypass on, save preset, flush off, load preset
        ProcessSetup odd {kRealtime, kSample32, rig.block, 1234567.8};
        rig.processor->setupProcessing(odd);
        rig.component->setActive(true);
        auto flush = [&](double v) {
            rig.processor->setProcessing(true);
            HostProcessData e2;
            ParameterChanges c2 {4};
            int32 i2;
            if (auto* q = c2.addParameterData(kBypass, i2)) q->addPoint(0, v, i2);
            e2.numSamples = 0;
            e2.inputParameterChanges = &c2;
            rig.processor->process(e2);
            rig.processor->setProcessing(false);
        };
        rig.controller->setParamNormalized(kBypass, 1.0);
        flush(1.0);
        FUID uid;
        provider->getComponentUID(uid);
        MemoryStream presetFile;
        EXPECT(PresetFile::savePreset(&presetFile, uid, rig.component, rig.controller, nullptr, 0), "PresetFile::savePreset");
        rig.controller->setParamNormalized(kBypass, 0.0);
        flush(0.0);
        presetFile.seek(0, IBStream::kIBSeekSet, nullptr);
        EXPECT(PresetFile::loadPreset(&presetFile, uid, rig.component, rig.controller), "PresetFile::loadPreset");
        EXPECT(rig.controller->getParamNormalized(kBypass) > 0.5, "validator bypass-persistence sequence");
        rig.component->setActive(false);
    }
    std::printf("\n%s (%d failure%s)\n", gFailures ? "FAILED" : "ALL PASSED", gFailures, gFailures == 1 ? "" : "s");
    return gFailures ? 1 : 0;
}
