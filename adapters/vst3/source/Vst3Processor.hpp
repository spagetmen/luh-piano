// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - audio processor. Translates VST3 buses, events, automation and state into the
// format-neutral sim::IProcessor calls. Knows nothing about the engine beyond its descriptor.
#pragma once

#include "Common.hpp"

#include "sim/model/Descriptor.hpp"
#include "sim/model/Processor.hpp"

#include "public.sdk/source/vst/utility/dataexchange.h"
#include "public.sdk/source/vst/vstaudioeffect.h"

#include <memory>
#include <vector>

namespace sim::vst3 {

class Processor : public Steinberg::Vst::AudioEffect
{
public:
    Processor();
    ~Processor() override;
    static Steinberg::FUnknown* createInstance(void*) { return static_cast<Steinberg::Vst::IAudioProcessor*>(new Processor); }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOuts) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getTailSamples() SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API connect(Steinberg::Vst::IConnectionPoint* other) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API disconnect(Steinberg::Vst::IConnectionPoint* other) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) SMTG_OVERRIDE;

private:
    void collectParams(Steinberg::Vst::IParameterChanges* changes);
    void collectEvents(Steinberg::Vst::IEventList* events);
    void reportChanges(const ProcessStatus& st, Steinberg::Vst::IParameterChanges* out);

    const PluginDescriptor& desc_;
    std::unique_ptr<IProcessor> engine_;
    std::vector<ParamChange> paramBuf_; ///< pre-sized, reused every block
    std::vector<Event> eventBuf_;
    std::vector<std::vector<double>> presetTable_; ///< preset values for the host's program-change parameter
    std::vector<sim::AudioBus> auxBuf_;                 ///< pre-sized to the descriptor's aux outputs
    std::unique_ptr<Steinberg::Vst::DataExchangeHandler> dataExchange_;
    Steinberg::FUnknown* hostContext_ = nullptr;
};

} // namespace sim::vst3
