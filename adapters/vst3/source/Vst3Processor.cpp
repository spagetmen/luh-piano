// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "Vst3Processor.hpp"

#include "Binding.hpp"
#include "StreamUtil.hpp"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <string>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace sim::vst3 {

Processor::Processor() : desc_(descriptor()) { setControllerClass(kControllerUID); }
Processor::~Processor() = default;

tresult PLUGIN_API Processor::initialize(FUnknown* context)
{
    const tresult r = AudioEffect::initialize(context);
    if (r != kResultOk) return r;
    hostContext_ = context;
    addEventInput(STR16("MIDI In"), 16);
    addAudioOutput(STR16("Main"), desc_.audioOutputChannels >= 2 ? SpeakerArr::kStereo : SpeakerArr::kMono, BusTypes::kMain,
                   BusInfo::kDefaultActive);
    // extra outputs (inactive until the host / user enables them; the engine plays their sources on Main then)
    for (const auto& bus : desc_.auxOutputs)
    {
        std::u16string name(bus.name.begin(), bus.name.end()); // descriptor names are ASCII
        addAudioOutput(reinterpret_cast<const TChar*>(name.c_str()), bus.channels >= 2 ? SpeakerArr::kStereo : SpeakerArr::kMono, BusTypes::kAux, 0);
    }
    auxBuf_.assign(desc_.auxOutputs.size(), sim::AudioBus {});
    if (desc_.audioInputChannels > 0)
        addAudioInput(STR16("Excitation"), desc_.audioInputChannels >= 2 ? SpeakerArr::kStereo : SpeakerArr::kMono, BusTypes::kAux, 0);

    engine_ = createEngine();
    paramBuf_.reserve(4096);
    eventBuf_.reserve(2048);
    presetTable_.clear();
    for (const auto& p : desc_.presets) presetTable_.push_back(presetValues(desc_, p));

    dataExchange_ = std::make_unique<DataExchangeHandler>(this, [](DataExchangeHandler::Config& config, const Steinberg::Vst::ProcessSetup&) {
        config.blockSize = static_cast<uint32>(sizeof(TelemetryFrame));
        config.numBlocks = 6;
        config.alignment = 32;
        config.userContextID = 0;
        return true;
    });
    return kResultOk;
}

tresult PLUGIN_API Processor::terminate()
{
    if (engine_) engine_->release();
    dataExchange_.reset();
    hostContext_ = nullptr;
    return AudioEffect::terminate();
}

tresult PLUGIN_API Processor::setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs, int32 numOuts)
{
    const int32 wantIns = desc_.audioInputChannels > 0 ? 1 : 0;
    if (numIns != wantIns || numOuts < 1 || numOuts > 1 + static_cast<int32>(desc_.auxOutputs.size())) return kResultFalse;
    for (int32 i = 0; i < numOuts; ++i)
        if (outputs[i] != SpeakerArr::kStereo && outputs[i] != SpeakerArr::kMono) return kResultFalse;
    if (numIns == 1 && inputs[0] != SpeakerArr::kStereo && inputs[0] != SpeakerArr::kMono) return kResultFalse;
    return AudioEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API Processor::canProcessSampleSize(int32 symbolicSampleSize)
{
    return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
}

tresult PLUGIN_API Processor::setActive(TBool state)
{
    if (state)
    {
        sim::ProcessSetup s;
        s.sampleRate = processSetup.sampleRate;
        s.maxBlockSize = std::max<int32>(processSetup.maxSamplesPerBlock, 32);
        s.offline = processSetup.processMode == kOffline;
        engine_->prepare(s);
        if (dataExchange_) dataExchange_->onActivate(processSetup);
    }
    else
    {
        if (dataExchange_) dataExchange_->onDeactivate();
        engine_->release();
    }
    return AudioEffect::setActive(state);
}

void Processor::collectParams(IParameterChanges* changes)
{
    paramBuf_.clear();
    if (!changes) return;
    const int32 n = changes->getParameterCount();
    for (int32 i = 0; i < n; ++i)
    {
        IParamValueQueue* q = changes->getParameterData(i);
        if (!q) continue;
        const ParamID id = q->getParameterId();
        const int32 points = q->getPointCount();
        if (id == kProgramParamId)
        {
            ParamValue v;
            int32 off;
            if (points <= 0 || presetTable_.empty() || q->getPoint(points - 1, off, v) != kResultOk) continue;
            const auto idx = static_cast<size_t>(std::lround(v * static_cast<double>(presetTable_.size() - 1)));
            const auto& values = presetTable_[std::min(idx, presetTable_.size() - 1)];
            for (size_t k = 0; k < values.size() && paramBuf_.size() < paramBuf_.capacity(); ++k)
                if (!(desc_.params.at(k).flags & kParamIsBypass)) paramBuf_.push_back({off, desc_.params.at(k).id, values[k]});
            continue;
        }
        if (isMidiCCParam(id))
        {
            // a MIDI controller (see kMidiCCParamBase): the engine applies its own controller map
            for (int32 p = 0; p < points && eventBuf_.size() < eventBuf_.capacity(); ++p)
            {
                ParamValue v;
                int32 off;
                if (q->getPoint(p, off, v) != kResultOk) continue;
                sim::Event e;
                e.sampleOffset = off;
                e.kind = EventKind::Controller;
                e.number = static_cast<int16_t>(id - kMidiCCParamBase);
                e.value = static_cast<float>(v);
                eventBuf_.push_back(e);
            }
            continue;
        }
        const ParamSpec* spec = desc_.params.find(id);
        if (!spec) continue;
        for (int32 p = 0; p < points && paramBuf_.size() < paramBuf_.capacity(); ++p)
        {
            ParamValue v;
            int32 off;
            if (q->getPoint(p, off, v) == kResultOk) paramBuf_.push_back({off, id, toPlain(*spec, v)});
        }
    }
    std::stable_sort(paramBuf_.begin(), paramBuf_.end(), [](const ParamChange& a, const ParamChange& b) { return a.sampleOffset < b.sampleOffset; });
}

void Processor::collectEvents(IEventList* events)
{
    eventBuf_.clear();
    if (!events) return;
    const int32 n = events->getEventCount();
    for (int32 i = 0; i < n && eventBuf_.size() < eventBuf_.capacity(); ++i)
    {
        Steinberg::Vst::Event e {};
        if (events->getEvent(i, e) != kResultOk) continue;
        sim::Event out;
        out.sampleOffset = e.sampleOffset;
        switch (e.type)
        {
            case Steinberg::Vst::Event::kNoteOnEvent:
                out.kind = EventKind::NoteOn;
                out.channel = static_cast<uint8_t>(e.noteOn.channel);
                out.number = e.noteOn.pitch;
                out.value = e.noteOn.velocity;
                break;
            case Steinberg::Vst::Event::kNoteOffEvent:
                out.kind = EventKind::NoteOff;
                out.channel = static_cast<uint8_t>(e.noteOff.channel);
                out.number = e.noteOff.pitch;
                out.value = e.noteOff.velocity > 0.0f ? e.noteOff.velocity : 0.5f;
                break;
            case Steinberg::Vst::Event::kPolyPressureEvent:
                out.kind = EventKind::PolyPressure;
                out.number = e.polyPressure.pitch;
                out.value = e.polyPressure.pressure;
                break;
            default: continue;
        }
        eventBuf_.push_back(out);
    }
    std::stable_sort(eventBuf_.begin(), eventBuf_.end(), [](const sim::Event& a, const sim::Event& b) { return a.sampleOffset < b.sampleOffset; });
}

tresult PLUGIN_API Processor::process(Steinberg::Vst::ProcessData& data)
{
    collectEvents(data.inputEvents);
    collectParams(data.inputParameterChanges); // also appends MIDI controllers to eventBuf_
    std::stable_sort(eventBuf_.begin(), eventBuf_.end(), [](const sim::Event& a, const sim::Event& b) { return a.sampleOffset < b.sampleOffset; });

    sim::ProcessData pd;
    pd.numSamples = data.numSamples;
    pd.events = eventBuf_.data();
    pd.numEvents = static_cast<int>(eventBuf_.size());
    pd.paramChanges = paramBuf_.data();
    pd.numParamChanges = static_cast<int>(paramBuf_.size());
    if (data.numSamples > 0 && data.symbolicSampleSize != kSample32) return kResultFalse;
    if (data.numOutputs > 0 && data.outputs && data.outputs[0].channelBuffers32)
    {
        pd.outputs = data.outputs[0].channelBuffers32;
        pd.numOutputs = data.outputs[0].numChannels;
    }
    // aux outputs: only buses the host activated and handed buffers for
    for (size_t a = 0; a < auxBuf_.size(); ++a)
    {
        const int32 bus = static_cast<int32>(a) + 1;
        sim::AudioBus& ab = auxBuf_[a];
        ab = sim::AudioBus {};
        auto* info = getAudioOutput(bus);
        if (bus < data.numOutputs && data.outputs && info && info->isActive() && data.outputs[bus].channelBuffers32)
        {
            ab.channels = data.outputs[bus].channelBuffers32;
            ab.numChannels = data.outputs[bus].numChannels;
        }
    }
    pd.auxOutputs = auxBuf_.data();
    pd.numAuxOutputs = static_cast<int>(auxBuf_.size());
    if (data.numInputs > 0 && data.inputs && data.inputs[0].channelBuffers32 && data.inputs[0].silenceFlags == 0)
    {
        pd.inputs = data.inputs[0].channelBuffers32;
        pd.numInputs = data.inputs[0].numChannels;
    }
    const ProcessStatus st = engine_->process(pd);
    reportChanges(st, data.outputParameterChanges);
    for (int32 b = 0; data.outputs && b < data.numOutputs; ++b)
        data.outputs[b].silenceFlags = st.silent ? (static_cast<uint64>(1) << data.outputs[b].numChannels) - 1 : 0;

    if (st.telemetry && dataExchange_)
    {
        auto block = dataExchange_->getCurrentOrNewBlock();
        if (block.blockID != InvalidDataExchangeBlockID && block.size >= sizeof(TelemetryFrame) && block.data)
        {
            std::memcpy(block.data, st.telemetry, sizeof(TelemetryFrame));
            dataExchange_->sendCurrentBlock();
        }
    }
    return kResultOk;
}

tresult PLUGIN_API Processor::setState(IBStream* state)
{
    std::string text;
    if (!state || !readStream(state, text)) return kResultFalse;
    return engine_->loadState(text) ? kResultOk : kResultFalse;
}

tresult PLUGIN_API Processor::getState(IBStream* state)
{
    if (!state) return kResultFalse;
    const std::string st = engine_->saveState();
    return writeStream(state, st) ? kResultOk : kResultFalse;
}

void Processor::reportChanges(const ProcessStatus& st, IParameterChanges* out)
{
    // parameters the engine moved itself (mapped MIDI controllers): the host and the editor follow
    if (!out || st.numChanged <= 0 || !st.changed) return;
    for (int i = 0; i < st.numChanged; ++i)
    {
        const ParamChange& c = st.changed[i];
        const ParamSpec* spec = desc_.params.find(c.id);
        if (!spec) continue;
        int32 index = 0;
        if (IParamValueQueue* q = out->addParameterData(c.id, index))
        {
            int32 pointIndex = 0;
            q->addPoint(c.sampleOffset, toNormalized(*spec, c.plain), pointIndex);
        }
    }
}

uint32 PLUGIN_API Processor::getLatencySamples() { return engine_ ? static_cast<uint32>(std::max(0, engine_->latencySamples())) : 0; }

uint32 PLUGIN_API Processor::getTailSamples()
{
    return static_cast<uint32>(engine_->tailSeconds() * std::max(processSetup.sampleRate, 8000.0));
}

tresult PLUGIN_API Processor::connect(IConnectionPoint* other)
{
    const tresult r = AudioEffect::connect(other);
    if (r == kResultOk && dataExchange_) dataExchange_->onConnect(other, hostContext_);
    return r;
}

tresult PLUGIN_API Processor::disconnect(IConnectionPoint* other)
{
    if (dataExchange_) dataExchange_->onDisconnect(other);
    return AudioEffect::disconnect(other);
}

tresult PLUGIN_API Processor::notify(IMessage* message)
{
    if (!message) return kInvalidArgument;
    const char* id = message->getMessageID();
    IAttributeList* attr = message->getAttributes();
    if (id && attr && std::strcmp(id, kMsgProperty) == 0)
    {
        std::string key, value;
        if (getBinaryString(attr, "key", key) && getBinaryString(attr, "value", value)) engine_->setProperty(key, value);
        return kResultOk;
    }
    if (id && attr && std::strcmp(id, kMsgParam) == 0)
    {
        int64 pid = 0;
        double v = 0.0;
        if (attr->getInt("id", pid) == kResultOk && attr->getFloat("value", v) == kResultOk) engine_->setParam(static_cast<ParamId>(pid), v);
        return kResultOk;
    }
    if (id && attr && std::strcmp(id, kMsgPresetName) == 0)
    {
        std::string name;
        if (getBinaryString(attr, "name", name)) engine_->setPresetName(name);
        return kResultOk;
    }
    if (id && attr && std::strcmp(id, kMsgNote) == 0)
    {
        int64 note = 60, on = 0;
        double vel = 0.0;
        attr->getInt("note", note);
        attr->getInt("on", on);
        attr->getFloat("velocity", vel);
        sim::Event e;
        e.kind = on ? EventKind::NoteOn : EventKind::NoteOff;
        e.number = static_cast<int16_t>(note);
        e.value = static_cast<float>(on ? vel : 0.5);
        engine_->queueEvent(e);
        return kResultOk;
    }
    return AudioEffect::notify(message);
}

} // namespace sim::vst3
