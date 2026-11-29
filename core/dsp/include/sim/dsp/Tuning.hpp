// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - temperaments, Scala (.scl/.kbm) and inharmonicity-driven stretch tuning.
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace sim::dsp {

enum class Temperament : int
{
    Equal,
    WerckmeisterIII,
    KirnbergerIII,
    Vallotti,
    MeantoneQuarterComma,
    Pythagorean,
    Just,
    Count
};

/** Pitch-class deviations from 12-TET in cents (index 0 = C), built from the temperament's circle of
 *  fifths and rotated so the temperament's "C" sits on `root`. Normalized so A = 0 (A4 stays at ref). */
std::array<double, 12> temperamentDeviation(Temperament t, int root);

/** Octave matching used by the stretch: partial 2q of the lower note = partial q of the upper note. */
enum class OctaveType : int
{
    Pure2to1, ///< q = 1
    Wide4to2, ///< q = 2
    Wide6to3, ///< q = 3
    Blend,    ///< 6:3 in the bass, 4:2 in the middle, 2:1 in the treble (aural-tuner style)
};

/** Parsed Scala scale (+ optional keyboard mapping). */
struct ScalaTuning
{
    std::string description;
    std::vector<double> cents; ///< degrees 1..N in cents (last = period)
    // .kbm
    int mapSize = 0; ///< 0 = linear mapping
    int firstNote = 0, lastNote = 127, middleNote = 60, referenceNote = 69;
    double referenceFreq = 440.0;
    int octaveDegree = 0;
    std::vector<int> mapping; ///< scale degree per map position, -1 = unmapped
    bool hasKbm = false;

    bool valid() const { return !cents.empty(); }
    /** Frequency of a MIDI note, or <= 0 when unmapped. refOverride > 0 replaces the .kbm reference. */
    double frequency(int note, double refOverride) const;
};

/** Parses .scl text. Returns false and leaves `out` unchanged on syntax errors. */
bool parseScl(std::string_view text, ScalaTuning& out, std::string* error = nullptr);
/** Parses .kbm text into an existing tuning. */
bool parseKbm(std::string_view text, ScalaTuning& out, std::string* error = nullptr);

struct TuningRequest
{
    double a4 = 440.0;
    Temperament temperament = Temperament::Equal;
    int root = 0;
    double stretch = 1.0; ///< 0 = pure temperament, 1 = full partial matching
    OctaveType octave = OctaveType::Blend;
    const ScalaTuning* scala = nullptr; ///< if valid, replaces the temperament
    const float* detuneCents = nullptr; ///< optional per-MIDI-note offsets [128]
};

/** Target frequency of the *first partial* (what a tuner hears) for MIDI notes 0..127, given each
 *  note's inharmonicity B (index by MIDI note; 0 where unknown). Notes unmapped by Scala get 0. */
std::array<double, 128> computeTuning(const TuningRequest& r, const std::array<double, 128>& B);

} // namespace sim::dsp
