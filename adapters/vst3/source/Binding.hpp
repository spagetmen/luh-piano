// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - the ONLY engine-specific file of the adapter.
//
// Everything else in adapters/vst3 is generic over (PluginDescriptor, IProcessor): to ship another
// engine as VST3, copy this folder and change this file (factory functions, class ids, names).
#pragma once

#include "sim/dsp/Factory.hpp"

#include "pluginterfaces/base/funknown.h"

namespace sim::vst3 {

inline const PluginDescriptor& descriptor() { return dsp::pianoDescriptor(); }
inline std::unique_ptr<IProcessor> createEngine() { return dsp::createPianoProcessor(); }

// Never change these: hosts identify saved projects by them.
static const Steinberg::FUID kProcessorUID(0x2B014BF2, 0x06E34945, 0x94471568, 0xD2852DC7);
static const Steinberg::FUID kControllerUID(0x20CB5E39, 0xD43E4490, 0xBA0D2A7C, 0x7030D09C);

inline constexpr const char* kPluginName = "Luh Piano";
inline constexpr const char* kVendor = "Luke Faez";
inline constexpr const char* kVersion = "0.2.0";
inline constexpr const char* kSubCategory = "Instrument|Piano";

} // namespace sim::vst3
