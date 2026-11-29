// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - MIDI controller -> parameter map, stored as a text property (PluginDescriptor::midiMapProperty).
//
// Text form: "cc=key" entries separated by ';', e.g. "64=pedal.sustain;1=room.mix". Parameters are named by key,
// so maps survive id changes like saved states do. An empty text means "the descriptor's defaults"
// (ParamSpec::midiCC); "none" is an explicitly empty map.
#pragma once

#include "sim/model/Descriptor.hpp"

#include <array>
#include <string>
#include <string_view>

namespace sim {

/** One entry per controller number 0..127: the dense parameter index it drives, or -1. */
using MidiMap = std::array<int, 128>;

MidiMap defaultMidiMap(const PluginDescriptor& d);
MidiMap decodeMidiMap(const PluginDescriptor& d, std::string_view text);
/** Returns "" when the map equals the defaults. */
std::string encodeMidiMap(const PluginDescriptor& d, const MidiMap& map);
/** Common controller names ("Mod wheel", "Sustain"...), empty for unnamed numbers. */
const char* midiControllerName(int cc);

} // namespace sim
