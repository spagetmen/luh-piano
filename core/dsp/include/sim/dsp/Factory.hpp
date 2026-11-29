// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - the only header a plugin-format adapter needs from the engine.
//
//   const sim::PluginDescriptor& d = sim::dsp::pianoDescriptor();   // inject into GUI + host glue
//   std::unique_ptr<sim::IProcessor> p = sim::dsp::createPianoProcessor();
#pragma once

#include "sim/model/Descriptor.hpp"
#include "sim/model/Processor.hpp"

#include <memory>

namespace sim::dsp {

/** Static description of the piano engine: parameters, properties, telemetry, presets, editor layout.
 *  Built once on first use, immutable afterwards, safe to share between threads. */
const PluginDescriptor& pianoDescriptor();

std::unique_ptr<IProcessor> createPianoProcessor();

} // namespace sim::dsp
