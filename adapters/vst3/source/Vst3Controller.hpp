// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - edit controller: parameters, units, programs and state from the descriptor, and the
// IEditorHost implementation the format-neutral GUI talks to.
#pragma once

#include "Common.hpp"

#include "sim/gui/Editor.hpp"
#include "sim/model/Descriptor.hpp"

#include "pluginterfaces/vst/ivstdataexchange.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "public.sdk/source/vst/utility/dataexchange.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <map>
#include <memory>
#include <string>

namespace sim::vst3 {

class PlugView;

class Controller : public Steinberg::Vst::EditControllerEx1,
                   public Steinberg::Vst::IMidiMapping,
                   public Steinberg::Vst::IDataExchangeReceiver,
                   public sim::gui::IEditorHost
{
public:
    Controller();
    ~Controller() override;
    static Steinberg::FUnknown* createInstance(void*) { return static_cast<Steinberg::Vst::IEditController*>(new Controller); }

    // EditController
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) SMTG_OVERRIDE;

    // IMidiMapping (CC -> parameter from ParamSpec::midiCC)
    Steinberg::tresult PLUGIN_API getMidiControllerAssignment(Steinberg::int32 busIndex, Steinberg::int16 channel,
                                                              Steinberg::Vst::CtrlNumber midiControllerNumber,
                                                              Steinberg::Vst::ParamID& id) SMTG_OVERRIDE;

    // IDataExchangeReceiver (telemetry)
    void PLUGIN_API queueOpened(Steinberg::Vst::DataExchangeUserContextID, Steinberg::uint32, Steinberg::TBool& background) SMTG_OVERRIDE;
    void PLUGIN_API queueClosed(Steinberg::Vst::DataExchangeUserContextID) SMTG_OVERRIDE;
    void PLUGIN_API onDataExchangeBlocksReceived(Steinberg::Vst::DataExchangeUserContextID, Steinberg::uint32 numBlocks,
                                                 Steinberg::Vst::DataExchangeBlock* blocks, Steinberg::TBool onBackgroundThread) SMTG_OVERRIDE;

    // sim::gui::IEditorHost
    double paramValue(ParamId id) const override;
    void beginGesture(ParamId id) override;
    void performGesture(ParamId id, double normalized) override;
    void endGesture(ParamId id) override;
    std::string getProperty(std::string_view key) const override;
    void setProperty(std::string_view key, std::string_view value) override;
    void playNote(int midiNote, float velocity, bool on) override;
    bool pollTelemetry(TelemetryFrame& out) override;
    bool requestResize(int width, int height) override;
    std::string getUiState() const override { return uiState_; }
    void setUiState(std::string_view s) override { uiState_ = std::string(s); }
    std::string presetName() const override { return presetName_; }
    void setPresetName(std::string_view name) override;

    void viewClosed(PlugView* view);

    OBJ_METHODS(Controller, EditControllerEx1)
    DEFINE_INTERFACES
        DEF_INTERFACE(IMidiMapping)
        DEF_INTERFACE(IDataExchangeReceiver)
    END_DEFINE_INTERFACES(EditControllerEx1)
    REFCOUNT_METHODS(EditControllerEx1)

private:
    void loadProgram(int index);
    void sendProperty(std::string_view key, std::string_view value);

    const PluginDescriptor& desc_;
    std::map<std::string, std::string, std::less<>> props_;
    std::string presetName_;
    std::string uiState_;
    bool inProgramChange_ = false;
    PlugView* view_ = nullptr;
    std::unique_ptr<Steinberg::Vst::DataExchangeReceiverHandler> dxReceiver_;
    TelemetryFrame telemetry_ {};
    uint32_t telemetrySeen_ = 0;
};

} // namespace sim::vst3
