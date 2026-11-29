// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - identifiers shared by processor and controller (engine independent).
#pragma once

#include "pluginterfaces/vst/vsttypes.h"

#include <cstdint>

namespace sim::vst3 {

/** Program-change parameter / program list id (outside every engine's id range). */
inline constexpr Steinberg::Vst::ParamID kProgramParamId = 0x7FFF0001;
inline constexpr Steinberg::Vst::ProgramListID kProgramListId = 0x7FFF0001;

/** Hidden proxy parameters, one per MIDI controller number (kMidiCCParamBase + cc). VST3 hosts deliver controllers
 *  only as parameter changes; mapping every controller to a proxy lets the engine apply its own (editable, learnable)
 *  controller map and see controllers that are not mapped yet. */
inline constexpr Steinberg::Vst::ParamID kMidiCCParamBase = 0x7FFE0000;
inline constexpr int kMidiCCCount = 128;
inline bool isMidiCCParam(Steinberg::Vst::ParamID id) { return id >= kMidiCCParamBase && id < kMidiCCParamBase + kMidiCCCount; }

// controller -> processor messages
inline constexpr const char* kMsgProperty = "sim.prop";       // attrs: key (binary), value (binary)
inline constexpr const char* kMsgNote = "sim.note";           // attrs: note, velocity, on
inline constexpr const char* kMsgPresetName = "sim.preset";   // attrs: name (binary)
inline constexpr const char* kMsgParam = "sim.param";         // attrs: id, value (plain): applied before a restart

} // namespace sim::vst3
