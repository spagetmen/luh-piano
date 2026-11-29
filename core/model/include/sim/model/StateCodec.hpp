// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - plugin-format-neutral state serialization.
//
// Text, line based, keyed by stable parameter *keys* (not ids, not indices), so states survive
// parameter additions/reordering and are diffable. Unknown keys are ignored, missing keys keep
// defaults. Any adapter stores the resulting string as an opaque blob.
//
//   sim-state 1                          (older files: "ase-state 1", read the same way)
//   engine <name>
//   preset <name>
//   p hammer.hardness 1.25
//   x keymap.detune 0,0,0.5,...          (property; value escaped: \n \\ )
#pragma once

#include "sim/model/Descriptor.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sim {

struct StateData
{
    std::string presetName;
    std::vector<double> values; ///< dense, registry order
    std::vector<std::pair<std::string, std::string>> properties;
};

std::string encodeState(const PluginDescriptor& d, const StateData& s);
/** Fills `out` (values start from defaults). Returns false only for unrecognized text. */
bool decodeState(const PluginDescriptor& d, std::string_view text, StateData& out);

} // namespace sim
