// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "Vst3Controller.hpp"

#include "Binding.hpp"
#include "PlugView.hpp"
#include "StreamUtil.hpp"

#include "sim/model/StateCodec.hpp"

#include "base/source/fstring.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "public.sdk/source/vst/utility/stringconvert.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace sim::vst3 {

namespace {

/** A VST3 parameter whose mapping, display and text entry come from the ParamSpec. */
class SpecParameter : public Parameter
{
public:
    SpecParameter(const ParamSpec& s, UnitID unit) : spec_(s)
    {
        UString(info.title, str16BufferSize(String128)).fromAscii(s.name.c_str());
        UString(info.shortTitle, str16BufferSize(String128)).fromAscii(s.shortName.c_str());
        UString(info.units, str16BufferSize(String128)).fromAscii(s.unit.c_str());
        info.id = s.id;
        info.stepCount = stepCount(s);
        info.defaultNormalizedValue = sim::toNormalized(s, s.defaultValue);
        info.unitId = unit;
        info.flags = 0;
        if (s.flags & kParamAutomatable) info.flags |= ParameterInfo::kCanAutomate;
        if (s.curve == ParamCurve::List) info.flags |= ParameterInfo::kIsList;
        if (s.flags & kParamIsBypass) info.flags |= ParameterInfo::kIsBypass;
        if (s.flags & kParamHidden) info.flags |= ParameterInfo::kIsHidden;
        valueNormalized = info.defaultNormalizedValue;
        precision = 3;
    }
    void toString(ParamValue normalized, String128 string) const override
    {
        Steinberg::Vst::StringConvert::convert(formatValue(spec_, sim::toPlain(spec_, normalized)), string);
    }
    bool fromString(const TChar* string, ParamValue& normalized) const override
    {
        double plain;
        if (!parseValue(spec_, Steinberg::Vst::StringConvert::convert(string), plain)) return false;
        normalized = sim::toNormalized(spec_, plain);
        return true;
    }
    ParamValue toPlain(ParamValue normalized) const override { return sim::toPlain(spec_, normalized); }
    ParamValue toNormalized(ParamValue plain) const override { return sim::toNormalized(spec_, plain); }

private:
    const ParamSpec& spec_;
};

} // namespace

Controller::Controller() : desc_(descriptor())
{
    if (!desc_.presets.empty()) presetName_ = desc_.presets.front().name; // defaults == first preset
}
Controller::~Controller()
{
    if (view_) view_->detachController();
}

tresult PLUGIN_API Controller::initialize(FUnknown* context)
{
    const tresult r = EditControllerEx1::initialize(context);
    if (r != kResultOk) return r;

    // units from the ParamSpec group paths ("Mics/Mic 1" -> nested units)
    UnitInfo root {};
    root.id = kRootUnitId;
    root.parentUnitId = kNoParentUnitId;
    root.programListId = desc_.presets.empty() ? kNoProgramListId : kProgramListId;
    UString(root.name, str16BufferSize(String128)).assign(STR16("Root"));
    addUnit(new Unit(root));
    std::map<std::string, UnitID> units;
    UnitID nextUnit = 1;
    auto unitFor = [&](const std::string& path) -> UnitID {
        if (path.empty()) return kRootUnitId;
        UnitID parent = kRootUnitId;
        size_t pos = 0;
        while (pos <= path.size())
        {
            size_t slash = path.find('/', pos);
            if (slash == std::string::npos) slash = path.size();
            const std::string prefix = path.substr(0, slash);
            auto it = units.find(prefix);
            if (it == units.end())
            {
                String128 name;
                UString(name, str16BufferSize(String128)).fromAscii(path.substr(pos, slash - pos).c_str());
                addUnit(new Unit(name, nextUnit, parent));
                it = units.emplace(prefix, nextUnit++).first;
            }
            parent = it->second;
            pos = slash + 1;
        }
        return parent;
    };
    for (size_t i = 0; i < desc_.params.size(); ++i)
    {
        const ParamSpec& s = desc_.params.at(i);
        parameters.addParameter(new SpecParameter(s, unitFor(s.group)));
    }
    // one hidden proxy per MIDI controller: the engine maps controllers itself (editable map, MIDI learn)
    for (int cc = 0; cc < kMidiCCCount; ++cc)
    {
        String128 title;
        UString(title, str16BufferSize(String128)).fromAscii(("MIDI CC " + std::to_string(cc)).c_str());
        parameters.addParameter(title, nullptr, 0, 0.0, ParameterInfo::kIsHidden, kMidiCCParamBase + static_cast<ParamID>(cc), kRootUnitId);
    }
    if (!desc_.presets.empty())
    {
        auto* list = new ProgramList(STR16("Factory"), kProgramListId, kRootUnitId);
        for (const auto& p : desc_.presets)
        {
            String128 name;
            UString(name, str16BufferSize(String128)).fromAscii(p.name.c_str());
            list->addProgram(name);
        }
        addProgramList(list);
        Parameter* prog = list->getParameter();
        prog->getInfo().id = kProgramParamId;
        parameters.addParameter(prog);
    }
    dxReceiver_ = std::make_unique<DataExchangeReceiverHandler>(this);
    return kResultOk;
}

tresult PLUGIN_API Controller::terminate()
{
    dxReceiver_.reset();
    return EditControllerEx1::terminate();
}

tresult PLUGIN_API Controller::setComponentState(IBStream* state)
{
    std::string text;
    if (!state || !readStream(state, text)) return kResultFalse;
    StateData d;
    if (!decodeState(desc_, text, d)) return kResultFalse;
    for (size_t i = 0; i < desc_.params.size(); ++i)
    {
        const ParamSpec& s = desc_.params.at(i);
        const double n = sim::toNormalized(s, d.values[i]);
        EditControllerEx1::setParamNormalized(s.id, n);
        if (view_) view_->editor().paramChanged(s.id, n);
    }
    props_.clear();
    for (auto& [k, v] : d.properties) props_[k] = v;
    presetName_ = d.presetName;
    if (view_) view_->editor().propertyChanged({});
    return kResultOk;
}

tresult PLUGIN_API Controller::setState(IBStream* state)
{
    std::string text;
    if (state && readStream(state, text)) uiState_ = text;
    return kResultOk;
}

tresult PLUGIN_API Controller::getState(IBStream* state)
{
    if (!state) return kResultFalse;
    return writeStream(state, uiState_.empty() ? std::string("zoom=1.000;page=0") : uiState_) ? kResultOk : kResultFalse;
}

IPlugView* PLUGIN_API Controller::createView(FIDString name)
{
    if (!name || std::strcmp(name, ViewType::kEditor) != 0) return nullptr;
    if (view_) return nullptr; // one editor at a time
    view_ = new PlugView(this, desc_);
    return view_;
}

void Controller::viewClosed(PlugView* view)
{
    if (view_ == view) view_ = nullptr;
}

void Controller::loadProgram(int index)
{
    if (index < 0 || index >= static_cast<int>(desc_.presets.size())) return;
    const PresetSpec& p = desc_.presets[static_cast<size_t>(index)];
    const auto values = presetValues(desc_, p);
    inProgramChange_ = true;
    for (size_t i = 0; i < desc_.params.size(); ++i)
    {
        const ParamSpec& s = desc_.params.at(i);
        if (s.flags & kParamIsBypass) continue;
        const double n = sim::toNormalized(s, values[i]);
        EditControllerEx1::setParamNormalized(s.id, n);
        if (view_) view_->editor().paramChanged(s.id, n);
    }
    inProgramChange_ = false;
    // properties are not parameters: send them to the processor explicitly
    for (const auto& ps : desc_.properties)
    {
        std::string v;
        for (const auto& x : p.properties)
            if (x.key == ps.key) v = x.value;
        setProperty(ps.key, v);
    }
    setPresetName(p.name);
    if (componentHandler) componentHandler->restartComponent(kParamValuesChanged);
}

tresult PLUGIN_API Controller::setParamNormalized(ParamID tag, ParamValue value)
{
    const tresult r = EditControllerEx1::setParamNormalized(tag, value);
    if (r != kResultOk) return r;
    if (tag == kProgramParamId)
    {
        if (!inProgramChange_ && !desc_.presets.empty())
            loadProgram(static_cast<int>(std::lround(value * static_cast<double>(desc_.presets.size() - 1))));
    }
    else if (view_)
        view_->editor().paramChanged(tag, value);
    return r;
}

tresult PLUGIN_API Controller::getMidiControllerAssignment(int32 busIndex, int16, CtrlNumber cc, ParamID& id)
{
    // every controller goes to its proxy; the engine's controller map (a property, editable / learnable in the editor)
    // decides what it moves, so remapping never needs the host to re-query this
    if (busIndex != 0 || cc < 0 || cc >= kMidiCCCount) return kResultFalse;
    id = kMidiCCParamBase + static_cast<ParamID>(cc);
    return kResultTrue;
}

tresult PLUGIN_API Controller::notify(IMessage* message)
{
    if (dxReceiver_ && dxReceiver_->onMessage(message)) return kResultOk;
    return EditControllerEx1::notify(message);
}

void PLUGIN_API Controller::queueOpened(DataExchangeUserContextID, uint32, TBool& background) { background = false; }
void PLUGIN_API Controller::queueClosed(DataExchangeUserContextID) {}

void PLUGIN_API Controller::onDataExchangeBlocksReceived(DataExchangeUserContextID, uint32 numBlocks, DataExchangeBlock* blocks, TBool)
{
    for (int32 i = static_cast<int32>(numBlocks) - 1; i >= 0; --i) // only the newest frame matters
    {
        const DataExchangeBlock& b = blocks[i];
        if (b.size < sizeof(TelemetryFrame) || !b.data) continue;
        const auto* f = static_cast<const TelemetryFrame*>(b.data);
        if (f->magic != TelemetryFrame::kMagic) continue;
        std::memcpy(static_cast<void*>(&telemetry_), f, sizeof(TelemetryFrame));
        break;
    }
}

// ---------------------------------------------------------------------------------------------
// sim::gui::IEditorHost
double Controller::paramValue(ParamId id) const { return const_cast<Controller*>(this)->EditControllerEx1::getParamNormalized(id); }

void Controller::beginGesture(ParamId id) { EditControllerEx1::beginEdit(id); }

void Controller::performGesture(ParamId id, double normalized)
{
    EditControllerEx1::setParamNormalized(id, normalized);
    EditControllerEx1::performEdit(id, normalized);
    const ParamSpec* spec = desc_.params.find(id);
    if (spec && (spec->flags & kParamRestart) && componentHandler)
    {
        // takes effect at the next activation: hand the value to the processor now (the host may restart before it
        // delivers the edit), then ask for the restart (the latency may change too)
        if (auto msg = owned(allocateMessage()))
        {
            msg->setMessageID(kMsgParam);
            msg->getAttributes()->setInt("id", static_cast<int64>(id));
            msg->getAttributes()->setFloat("value", sim::toPlain(*spec, normalized));
            sendMessage(msg);
        }
        componentHandler->restartComponent(kLatencyChanged);
    }
}

void Controller::endGesture(ParamId id) { EditControllerEx1::endEdit(id); }

std::string Controller::getProperty(std::string_view key) const
{
    const auto it = props_.find(key);
    return it == props_.end() ? std::string() : it->second;
}

void Controller::sendProperty(std::string_view key, std::string_view value)
{
    if (auto msg = owned(allocateMessage()))
    {
        msg->setMessageID(kMsgProperty);
        setBinaryString(msg->getAttributes(), "key", key);
        setBinaryString(msg->getAttributes(), "value", value);
        sendMessage(msg);
    }
}

void Controller::setProperty(std::string_view key, std::string_view value)
{
    props_[std::string(key)] = std::string(value);
    sendProperty(key, value);
    if (FUnknownPtr<IComponentHandler2> h2 {componentHandler}) h2->setDirty(true); // properties are not parameters
}

void Controller::setPresetName(std::string_view name)
{
    presetName_ = std::string(name);
    if (auto msg = owned(allocateMessage()))
    {
        msg->setMessageID(kMsgPresetName);
        setBinaryString(msg->getAttributes(), "name", name);
        sendMessage(msg);
    }
}

void Controller::playNote(int midiNote, float velocity, bool on)
{
    if (auto msg = owned(allocateMessage()))
    {
        msg->setMessageID(kMsgNote);
        msg->getAttributes()->setInt("note", midiNote);
        msg->getAttributes()->setInt("on", on ? 1 : 0);
        msg->getAttributes()->setFloat("velocity", velocity);
        sendMessage(msg);
    }
}

bool Controller::pollTelemetry(TelemetryFrame& out)
{
    if (telemetry_.sequence == telemetrySeen_) return false;
    telemetrySeen_ = telemetry_.sequence;
    std::memcpy(static_cast<void*>(&out), &telemetry_, sizeof(TelemetryFrame));
    return true;
}

bool Controller::requestResize(int width, int height) { return view_ && view_->resize(width, height); }

} // namespace sim::vst3
