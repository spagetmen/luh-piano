// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - parameter metadata.
//
// A ParamSpec fully describes one automatable value: identity (stable numeric id + stable text key),
// physical range in real units, the normalized<->plain mapping, display/parse rules and help text.
// The DSP declares these; plugin adapters and the GUI consume them generically. Nothing here knows
// about any plugin format.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sim {

using ParamId = uint32_t;

enum class ParamCurve : uint8_t
{
    Linear,  ///< plain = min + n * (max - min)
    Log,     ///< plain = min * (max/min)^n            (min > 0)
    Power,   ///< plain = min + n^shape * (max - min)
    Integer, ///< like Linear, rounded, stepCount = max - min
    List,    ///< integer index 0..items-1 shown by name
    Toggle,  ///< 0 / 1
};

/** How a plain value is shown (on top of the unit string). */
enum class ParamDisplay : uint8_t
{
    Number,   ///< "12.5 mm"
    NoteName, ///< MIDI note number shown as "C#3"
    Percent,  ///< plain 0..1 shown as "35 %"
    Decibel,  ///< plain already in dB; "-inf" at the minimum
    Pan,      ///< -1..1 as "30L" / "C" / "30R"
};

enum ParamFlags : uint32_t
{
    kParamAutomatable = 1u << 0,
    kParamRebuildsModel = 1u << 1, ///< changing it re-solves physics off the audio thread
    kParamHidden = 1u << 2,        ///< not offered to hosts (internal / legacy)
    kParamIsBypass = 1u << 3,
    /// System setting (performance / resolution): edited in the settings panel, not on the instrument pages. Saved
    /// with the state like any parameter; an editor may offer to keep the user's own values when loading presets.
    kParamSystem = 1u << 4,
    /// Takes effect at the next prepare() (e.g. the internal sample rate): adapters ask the host to restart the
    /// processor when it changes.
    kParamRestart = 1u << 5,
};

struct ParamSpec
{
    ParamId id = 0;
    std::string key;       ///< stable text id used in state files, e.g. "hammer.hardness"
    std::string name;      ///< "Felt hardness"
    std::string shortName; ///< "Hardness" (knob caption)
    std::string unit;      ///< SI-ish unit string, e.g. "mm", "GPa", "Hz", "dB"
    std::string group;     ///< host-side grouping path, e.g. "Hammer" or "Mics/Mic 1"
    double minValue = 0.0;
    double maxValue = 1.0;
    double defaultValue = 0.0;
    ParamCurve curve = ParamCurve::Linear;
    double shape = 1.0; ///< exponent for ParamCurve::Power
    ParamDisplay display = ParamDisplay::Number;
    std::vector<std::string> items; ///< List entries (or Toggle labels "Off","On")
    /// Continuous params: labelled points of the range (e.g. polar patterns). The value stays continuous for hosts
    /// and saved states; a value on a point displays and parses by its label, and a GUI may offer them as a menu.
    std::vector<std::pair<double, std::string>> namedValues;
    int precision = -1;             ///< decimals; -1 = 3 significant digits
    std::string help;
    uint32_t flags = kParamAutomatable;
    int midiCC = -1; ///< default MIDI CC assignment (e.g. 64 for sustain), -1 = none
};

/** Number of discrete steps (0 = continuous), as hosts expect it (items - 1 for lists). */
int stepCount(const ParamSpec& p);
double toNormalized(const ParamSpec& p, double plain);
double toPlain(const ParamSpec& p, double normalized);
double clampPlain(const ParamSpec& p, double plain);
/** Human readable value, e.g. "200 GPa", "C#3", "Cardioid", "-12.0 dB". */
std::string formatValue(const ParamSpec& p, double plain, bool withUnit = true);
/** Parses typed text. Accepts SI prefixes on the unit ("35 cm" for metres, "2 kHz", "900 MPa" for GPa),
 *  note names, list item names (case-insensitive prefix) and on/off. */
bool parseValue(const ParamSpec& p, std::string_view text, double& plainOut);
/** Index into p.namedValues of the point the plain value sits on (within round-off), or -1. */
int namedValueIndex(const ParamSpec& p, double plain);

/** Ordered parameter table with O(1) lookup by id and by key. */
class ParamRegistry
{
public:
    /** Appends a spec. Returns its dense index. Ids and keys must be unique. */
    int add(ParamSpec spec);
    size_t size() const { return specs_.size(); }
    const ParamSpec& at(size_t index) const { return specs_[index]; }
    const ParamSpec* find(ParamId id) const;
    int indexOf(ParamId id) const;
    const ParamSpec* findByKey(std::string_view key) const;
    int indexOfKey(std::string_view key) const;
    std::vector<double> defaults() const;
    const std::vector<ParamSpec>& all() const { return specs_; }

private:
    std::vector<ParamSpec> specs_;
    std::unordered_map<ParamId, int> byId_;
    std::unordered_map<std::string, int> byKey_;
};

/** "C#3" style note name (MIDI 60 = C4). */
std::string noteName(int midiNote);
bool parseNoteName(std::string_view text, int& midiNote);

} // namespace sim
