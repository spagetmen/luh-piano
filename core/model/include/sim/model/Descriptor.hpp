// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - the complete self-description an engine hands to adapters and editors.
#pragma once

#include "sim/model/Layout.hpp"
#include "sim/model/Param.hpp"

#include <string>
#include <utility>
#include <vector>

namespace sim {

/** Non-automatable, structured state (per-key curves, tuning files). Persisted with the plugin state,
 *  edited by the GUI through IEditorHost::setProperty, applied by IProcessor::setProperty. */
struct PropertySpec
{
    enum class Kind : uint8_t
    {
        KeyCurve, ///< one float per MIDI note (128), stored as "v0,v1,...". Empty = all default.
        Text,     ///< free text (e.g. a Scala .scl file body)
    };
    std::string key;
    std::string name;
    Kind kind = Kind::KeyCurve;
    std::string unit;
    float minValue = 0.0f;
    float maxValue = 1.0f;
    float defaultValue = 0.0f;
    std::string help;
    std::string fileExtension; ///< Text: suggested file extension for load dialogs ("scl")
};

/** One labelled value in TelemetryFrame::values. */
struct TelemetrySpec
{
    int slot = 0;
    std::string key;
    std::string name;
    std::string unit;
    int precision = 1;
};

struct PresetSpec
{
    struct Value
    {
        std::string key;
        double plain = 0.0;
    };
    struct Prop
    {
        std::string key;
        std::string value;
    };
    std::string name;
    std::string category;
    std::vector<Value> values; ///< overrides on top of parameter defaults
    std::vector<Prop> properties;
};

/** An extra output bus beside the main output (multi-out instruments). Adapters expose them in this order. */
struct OutputBusSpec
{
    std::string name;
    int channels = 2;
};

struct PluginDescriptor
{
    std::string name;
    std::string vendor;
    std::string version;
    std::string url;
    std::string email;
    std::string description;
    std::string license;         ///< e.g. "GPL-3.0-or-later"
    std::string sourceUrl;       ///< where the source code lives (shown in About)
    std::string donateUrl;       ///< optional support link (editor shows it unobtrusively; empty = none)
    std::vector<std::string> aboutLines; ///< About page text (credits, licence notice)
    /// Key of a Text property holding the MIDI controller -> parameter map (see MidiMap.hpp); empty = none.
    std::string midiMapProperty;
    int audioInputChannels = 0;  ///< optional sidechain / excitation input (0 = none)
    int audioOutputChannels = 2; ///< main output
    std::vector<OutputBusSpec> auxOutputs; ///< optional extra outputs (ProcessData::auxOutputs)
    int keyLow = 0;              ///< playable MIDI range
    int keyHigh = 127;

    ParamRegistry params;
    std::vector<PropertySpec> properties;
    std::vector<TelemetrySpec> telemetry;
    std::vector<PresetSpec> presets;
    UiLayout layout;

    const PropertySpec* findProperty(std::string_view key) const;
};

/** Checks internal consistency (layout references, ranges, defaults, preset keys). Returns problems. */
std::vector<std::string> validate(const PluginDescriptor& d);

/** Parameter values (dense, registry order) for a preset. */
std::vector<double> presetValues(const PluginDescriptor& d, const PresetSpec& preset);

// --- per-key curve helpers (PropertySpec::Kind::KeyCurve) -----------------------------------------
std::vector<float> decodeKeyCurve(std::string_view text, float defaultValue);
std::string encodeKeyCurve(const std::vector<float>& values, float defaultValue);

} // namespace sim
