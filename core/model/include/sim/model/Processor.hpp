// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - the format-neutral processor contract.
//
// Every plugin-format adapter (VST3, CLAP, VST2, AU, standalone, offline renderer) drives an engine
// exclusively through this interface plus the PluginDescriptor. Values cross the boundary in plain
// physical units; adapters convert to/from their format's normalized representation with the
// mapping functions in Param.hpp.
#pragma once

#include "sim/model/Param.hpp"
#include "sim/model/Telemetry.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace sim {

struct ProcessSetup
{
    double sampleRate = 48000.0;
    int maxBlockSize = 512;
    bool offline = false; ///< offline: deterministic (physics solved synchronously), may block
};

enum class EventKind : uint8_t
{
    NoteOn,          ///< number = MIDI key, value = velocity 0..1
    NoteOff,         ///< number = MIDI key, value = release velocity 0..1 (0.5 if unknown)
    Controller,      ///< number = CC 0..127, value = 0..1
    PitchBend,       ///< value = -1..1
    PolyPressure,    ///< number = key, value = 0..1
    ChannelPressure, ///< value = 0..1
    AllNotesOff,
};

struct Event
{
    int32_t sampleOffset = 0;
    EventKind kind = EventKind::NoteOn;
    uint8_t channel = 0;
    int16_t number = 0;
    float value = 0.0f;
};

struct ParamChange
{
    int32_t sampleOffset = 0;
    ParamId id = 0;
    double plain = 0.0;
};

/** One extra output bus (PluginDescriptor::auxOutputs order). channels == nullptr or numChannels == 0 means the
 *  host did not connect / activate it: the engine then sends whatever is routed there to the main output. */
struct AudioBus
{
    float* const* channels = nullptr;
    int numChannels = 0;
};

struct ProcessData
{
    int numSamples = 0;
    const float* const* inputs = nullptr; ///< optional excitation input channels (may be null)
    int numInputs = 0;
    float* const* outputs = nullptr; ///< main output channels
    int numOutputs = 0;
    const AudioBus* auxOutputs = nullptr; ///< optional extra output buses (may be null)
    int numAuxOutputs = 0;
    const Event* events = nullptr; ///< sorted by sampleOffset
    int numEvents = 0;
    const ParamChange* paramChanges = nullptr; ///< sorted by sampleOffset
    int numParamChanges = 0;
};

struct ProcessStatus
{
    bool silent = false;                       ///< all outputs are exactly zero
    const TelemetryFrame* telemetry = nullptr; ///< a fresh frame (~30 Hz), valid until the next process()
    /// Parameters the engine changed itself during this block (MIDI controllers mapped to parameters), in plain
    /// units: adapters report them to the host / editor as output parameter changes. Valid until the next process().
    const ParamChange* changed = nullptr;
    int numChanged = 0;
};

class IProcessor
{
public:
    virtual ~IProcessor() = default;

    // --- lifecycle (non-realtime thread, not concurrent with process()) ---
    virtual void prepare(const ProcessSetup& setup) = 0;
    virtual void release() = 0;

    // --- realtime thread: never allocates, locks or blocks ---
    virtual ProcessStatus process(const ProcessData& data) noexcept = 0;

    // --- any non-realtime thread, safe while process() runs ---
    virtual void setParam(ParamId id, double plain) = 0; ///< out-of-band change (e.g. host set on UI thread)
    virtual double getParam(ParamId id) const = 0;
    virtual std::string saveState() const = 0;
    virtual bool loadState(std::string_view text) = 0;
    virtual void setProperty(std::string_view key, std::string_view value) = 0;
    virtual std::string getProperty(std::string_view key) const = 0;
    /** Display name stored with the state (preset / file name). */
    virtual void setPresetName(std::string_view name) = 0;
    /** Inject an event from a non-audio thread (e.g. on-screen keyboard). Single producer. */
    virtual void queueEvent(const Event& e) = 0;
    /** Silences everything (panic). */
    virtual void requestReset() = 0;
    virtual double tailSeconds() const = 0;
    /** Output latency in host samples for the current setup (e.g. internal-rate resampling); valid after prepare(). */
    virtual int latencySamples() const { return 0; }
};

} // namespace sim
