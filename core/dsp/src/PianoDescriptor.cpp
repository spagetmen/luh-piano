// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - the piano engine describes itself: parameters (physical units + help), per-key properties,
// telemetry, factory presets and the editor layout. Adapters and the GUI are generated from this.
#include "sim/dsp/Factory.hpp"
#include "sim/dsp/PianoParams.hpp"
#include "sim/dsp/Physics.hpp"

#include <string>
#include <vector>

namespace sim::dsp {

namespace {

constexpr uint32_t kLive = kParamAutomatable;
constexpr uint32_t kRebuild = kParamAutomatable | kParamRebuildsModel;
constexpr double kDefaultOutline = 0.7; // board.outline (see Design.cpp)
constexpr uint32_t kLegacy = kParamHidden; // kept for saved states, not shown, not automatable

struct Builder
{
    PluginDescriptor& d;

    ParamSpec& add(ParamId id, const char* key, const char* name, const char* shortName, const char* unit, const char* group, double lo,
                   double hi, double def, ParamCurve curve, uint32_t flags, const char* help)
    {
        ParamSpec p;
        p.id = id;
        p.key = key;
        p.name = name;
        p.shortName = shortName;
        p.unit = unit;
        p.group = group;
        p.minValue = lo;
        p.maxValue = hi;
        p.defaultValue = def;
        p.curve = curve;
        p.flags = flags;
        p.help = help;
        const int i = d.params.add(std::move(p));
        return const_cast<ParamSpec&>(d.params.at(static_cast<size_t>(i)));
    }
    void list(ParamId id, const char* key, const char* name, const char* shortName, const char* group, std::vector<std::string> items, int def,
              uint32_t flags, const char* help)
    {
        ParamSpec p;
        p.id = id;
        p.key = key;
        p.name = name;
        p.shortName = shortName;
        p.group = group;
        p.curve = ParamCurve::List;
        p.items = std::move(items);
        p.defaultValue = def;
        p.flags = flags;
        p.help = help;
        d.params.add(std::move(p));
    }
    void toggle(ParamId id, const char* key, const char* name, const char* shortName, const char* group, bool def, uint32_t flags, const char* help,
                int cc = -1)
    {
        ParamSpec p;
        p.id = id;
        p.key = key;
        p.name = name;
        p.shortName = shortName;
        p.group = group;
        p.curve = ParamCurve::Toggle;
        p.defaultValue = def ? 1.0 : 0.0;
        p.flags = flags;
        p.help = help;
        p.midiCC = cc;
        d.params.add(std::move(p));
    }
};

std::string auxName(int a) { return "Aux " + std::to_string(a + 1); }

/// Items of the output-routing menus: Main, then the aux buses in PluginDescriptor::auxOutputs order.
std::vector<std::string> outputNames()
{
    std::vector<std::string> v {"Main"};
    for (int a = 0; a < kNumAuxOutputs; ++a) v.push_back(auxName(a));
    return v;
}

MacroChoice choice(const char* name, std::vector<ParamId> ids, std::vector<double> values, const char* help = "")
{
    MacroChoice c;
    c.name = name;
    c.params = std::move(ids);
    c.values = std::move(values);
    c.help = help;
    return c;
}

void declareParams(Builder& b)
{
    using C = ParamCurve;
    // ---------------------------------------------------------------- global
    {
        ParamSpec p;
        p.id = kBypass;
        p.key = "global.bypass";
        p.name = "Bypass";
        p.group = "Global";
        p.curve = C::Toggle;
        p.flags = kParamAutomatable | kParamIsBypass;
        p.help = "Silences the output (the physics keeps running so un-bypassing is click free).";
        b.d.params.add(std::move(p));
    }
    b.add(kMasterVolume, "global.volume", "Master volume", "Volume", "dB", "Global", -60, 12, -3, C::Linear, kLive,
          "Output level after the microphone mix and room.")
        .display = ParamDisplay::Decibel;
    b.add(kVelocityCurve, "global.velocity_curve", "Velocity curve", "Vel curve", "", "Global", 0.3, 3.0, 1.0, C::Log, kLive,
          "Maps MIDI velocity to hammer speed: < 1 = easier to play loud, > 1 = more range at the soft end.");
    b.list(kQuality, "global.quality", "Model richness", "Richness", "System", {"Eco (32 partials)", "Standard (48)", "High (64)", "Ultra (up to 160)"}, 2,
           kParamRebuildsModel | kParamSystem,
           "Number of string partials per string and soundboard modes simulated. The budget is per key: single and two-string "
           "bass notes get the partials a three-string note would use (up to 160), so the low bass keeps its upper partials. "
           "Higher = brighter bass and denser body. CPU (10-note pedalled chord with bass, 48 kHz): Eco ~18 %, High ~22 %, "
           "Ultra ~23 % of one core (decayed partials are skipped, so Ultra mostly costs in the attack).");
    b.list(kSysInternalRate, "system.internal_rate", "Internal sample rate", "Internal rate", "System",
           {"Same as host", "Up to 96 kHz", "Up to 48 kHz", "Up to 44.1 kHz", "Up to 32 kHz"}, 2, kParamSystem | kParamRestart,
           "The physics runs at this rate (never above the host's) and is resampled to the host rate. At 88.2/96 kHz "
           "sessions 'Up to 48 kHz' halves the CPU load with no audible change; 32 kHz saves a third at 44.1/48 kHz "
           "but stops the strings at 14 kHz. Applies when the host restarts the plugin (adds a few samples of latency).");
    b.add(kSysPolyphony, "system.polyphony", "Max sounding keys", "Polyphony", "", "System", 4, 88, 88, C::Integer, kParamSystem,
          "Keys allowed to ring at once (each key is up to three strings). Beyond it the quietest released key fades out "
          "within ~20 ms. 88 = no limit. CPU grows with the sounding keys (~1-2 % of one core per ringing key at "
          "48 kHz): a limit caps the cost of long pedalled passages.");
    b.list(kSysDetail, "system.detail", "Decay detail", "Detail", "System", {"Full", "Balanced", "Lean", "Minimal"}, 1, kParamSystem,
           "How far below audibility decaying partials and keys keep being computed. Lean and Minimal stop the quiet tails of "
           "long pedalled passages earlier (much less CPU with many sustained notes); Full keeps every tail.");
    b.list(kSysBoardPoles, "system.board_poles", "Soundboard resolution", "Board poles", "System",
           {"From model richness", "48 poles", "64 poles", "96 poles", "128 poles", "192 poles", "256 poles"}, 0,
           kParamRebuildsModel | kParamSystem,
           "Resonances the soundboard is simulated with (above the lowest modes, each pole stands for a band of the "
           "board's ~1400 modes). More poles = a finer, less 'averaged' body colour in the mid and treble. CPU: the board "
           "and every air mic cost about in proportion (48 -> 128 poles ~ +2 %, 128 -> 256 ~ +3 % of one core with two mics "
           "at 48 kHz); model rebuilds take longer. 'From model richness': 48 / 64 / 96 / 128.");
    // item order is saved-state compatibility: item i = i + 1 threads
    b.list(kSysThreads, "system.threads", "Multithreading", "Threads", "System", {"Off", "2 threads", "3 threads", "4 threads"}, 0,
           kParamSystem | kParamRestart,
           "Spreads the strings of the sounding keys over more CPU cores (the soundboard, sympathetic strings and mics stay "
           "on the host's audio thread). The sound is identical. Helps with many keys at once: dense pedalled playing, "
           "high internal rates, Ultra richness, small host buffers. With few keys it does nothing (below 4 sounding "
           "keys everything stays on one thread). Costs a little CPU on the extra cores while notes sound (they wait "
           "briefly between steps) and competes with your other tracks: hosts already spread tracks over the cores, so "
           "leave it Off unless this instrument alone overloads one core. Applies when the host restarts the plug-in.");
    b.add(kTranspose, "global.transpose", "Transpose", "Transpose", "st", "Global", -12, 12, 0, C::Integer, kLive,
          "Shifts incoming MIDI notes (the instrument's tuning stays where it is).");

    // ---------------------------------------------------------------- exciter / hammer
    b.list(kExciterType, "exciter.type", "Exciter", "Exciter", "Hammer",
           {"Felt hammer", "Hard mallet", "Rubber hammer", "Plectrum", "E-Bow driver"}, 0, kRebuild,
           "What sets the vibrating element in motion. Hammers and mallets are a nonlinear contact (Hunt-Crossley/Stulov felt law); "
           "the plectrum drags and releases the string; the E-Bow drives it electromagnetically while the key is held.");
    b.add(kHammerHardness, "hammer.hardness", "Felt hardness", "Hardness", "x", "Hammer", 0.1, 10.0, 1.0, C::Log, kRebuild,
          "Scales the felt stiffness K of every hammer (voicing). Harder felt = shorter contact = brighter tone.");
    b.add(kHardnessPP, "hammer.hardness_pp", "Hardness at pp", "pp", "x", "Hammer", 0.3, 3.0, 0.8, C::Log, kLive,
          "Felt hardness multiplier for soft playing (voicing the pianissimo layer of the felt).");
    b.add(kHardnessMF, "hammer.hardness_mf", "Hardness at mf", "mf", "x", "Hammer", 0.3, 3.0, 1.0, C::Log, kLive,
          "Felt hardness multiplier for medium playing.");
    b.add(kHardnessFF, "hammer.hardness_ff", "Hardness at ff", "ff", "x", "Hammer", 0.3, 3.0, 1.3, C::Log, kLive,
          "Felt hardness multiplier for loud playing (the compressed felt core).");
    b.add(kFeltExponent, "hammer.exponent", "Felt exponent p", "Exponent", "", "Hammer", 1.2, 4.0, 2.5, C::Linear, kRebuild,
          "Exponent of the felt force law F = K d^p. Higher = stiffer under heavy compression = more dynamic timbre change.");
    b.add(kExponentVelocity, "hammer.exponent_vel", "Exponent vs. velocity", "p vel", "", "Hammer", 0.0, 1.0, 0.3, C::Linear, kLive,
          "Additional exponent at full velocity (velocity-dependent dynamic elasticity).");
    b.add(kHammerMass, "hammer.mass", "Hammer mass", "Mass", "x", "Hammer", 0.25, 4.0, 1.0, C::Log, kRebuild,
          "Scales the hammer head masses (about 11 g in the bass down to 5 g in the treble).");
    b.add(kHysteresis, "hammer.hysteresis", "Felt hysteresis", "Hysteresis", "us", "Hammer", 0.0, 200.0, 20.0, C::Linear, kRebuild,
          "Stulov relaxation time of the felt: the hammer pushes harder while compressing than while releasing.");
    b.add(kFeltMemory, "hammer.memory", "Felt memory", "Memory", "", "Hammer", 0.0, 1.0, 0.3, C::Linear, kLive,
          "Short-term felt compaction: fast repeated strikes on the same key hit with a harder hammer.");
    b.add(kFeltRecovery, "hammer.recovery", "Felt recovery", "Recovery", "ms", "Hammer", 10.0, 2000.0, 150.0, C::Log, kLive,
          "Time constant for the felt to regain its loft after a strike.");
    b.add(kStrikePoint, "hammer.strike_point", "Strike point x/L", "Strike pt", "", "Hammer", 0.02, 0.5, 0.122, C::Linear, kRebuild,
          "Where along the speaking length the hammer hits (fraction of L). Partials with a node there are not excited: 1/8 to 1/9 is classic, 1/2 removes all even partials.");
    b.add(kStrikeTilt, "hammer.strike_tilt", "Strike point tilt", "Tilt", "", "Hammer", -0.06, 0.06, -0.012, C::Linear, kRebuild,
          "Change of the strike point from the bass to the treble end of the keyboard.");
    b.add(kContactWidth, "hammer.width", "Contact width", "Width", "mm", "Hammer", 0.0, 40.0, 8.0, C::Linear, kRebuild,
          "Width of the felt contact patch along the string. Wider contact averages out short wavelengths (darker).");
    b.add(kFlattening, "hammer.flattening", "Felt flattening", "Flatten", "", "Hammer", 0.0, 1.0, 0.5, C::Linear, kRebuild,
          "How much the contact patch widens under compression during the impact (dynamic footprint).");
    b.add(kUnisonTilt, "hammer.unison_tilt", "Unison alignment", "Align", "", "Hammer", -1.0, 1.0, 0.15, C::Linear, kRebuild,
          "Hammer tilt across the 2-3 unison strings: they are struck fractions of a millisecond apart, which seeds beating and aftersound.");
    b.add(kHammerWear, "hammer.wear", "Felt wear", "Wear", "", "Hammer", 0.0, 1.0, 0.2, C::Linear, kRebuild,
          "String grooves in the felt: per-string irregularity and extra off-axis excitation.");
    b.add(kVelocityMin, "action.vel_min", "Hammer speed at pp", "Speed min", "m/s", "Action", 0.1, 2.0, 0.35, C::Log, kLive,
          "Hammer speed for MIDI velocity 1.");
    b.add(kVelocityMax, "action.vel_max", "Hammer speed at ff", "Speed max", "m/s", "Action", 1.0, 10.0, 5.5, C::Log, kLive,
          "Hammer speed for MIDI velocity 127.");
    b.add(kLetOff, "action.letoff", "Let-off threshold", "Let-off", "", "Action", 0.0, 0.25, 0.02, C::Linear, kLive,
          "Velocities below this do not reach the string (escapement): the key lifts its damper silently, useful for harmonics.")
        .display = ParamDisplay::Percent;
    b.add(kHammerNoise, "action.hammer_noise", "Hammer impact noise", "Impact", "dB", "Action", -60, 6, -26, C::Linear, kLive,
          "Felt-on-string impact and shank knock injected into the bridge.")
        .display = ParamDisplay::Decibel;
    b.add(kImpactKnock, "action.knock", "Impact knock", "Knock", "dB", "Action", -30, 20, 0, C::Linear, kLive,
          "Physical impact transient, 0 dB = as computed: the contact pulse reaching the bridge directly (the static "
          "reaction of the partials above the band limit), the hammer's reaction at the agraffe into the iron frame, and the "
          "backcheck catching the rebounding hammer. Scales with hammer mass and speed; strongest in the treble.")
        .display = ParamDisplay::Decibel;
    b.add(kHammerNoiseTone, "action.hammer_noise_tone", "Impact noise colour", "Colour", "Hz", "Action", 300, 8000, 2200, C::Log, kLive,
          "Centre frequency of the impact transient.");
    b.add(kKeybedKnock, "action.keybed", "Keybed knock", "Keybed", "dB", "Action", -60, 6, -32, C::Linear, kLive,
          "Thump of the key bottoming out on the front rail punching.")
        .display = ParamDisplay::Decibel;
    b.add(kKeybedHardness, "action.keybed_hardness", "Punching hardness", "Punching", "", "Action", 0.0, 1.0, 0.35, C::Linear, kLive,
          "0 = soft cloth punching (dull), 1 = hard wood-on-wood (sharp, clicky).");
    b.add(kKeyDip, "action.dip", "Key dip", "Key dip", "mm", "Action", 8.0, 13.0, 10.0, C::Linear, kLive,
          "Key travel; sets the delay between hammer strike and keybed knock at a given velocity.");
    b.add(kUnaCordaShift, "action.una_corda", "Una corda shift", "Shift", "mm", "Action", 0.0, 4.0, 2.5, C::Linear, kLive,
          "How far the soft pedal shifts the action: trichords lose their third string and are hit with unworn felt.");
    b.add(kEbowDrive, "exciter.ebow", "E-Bow drive", "Drive", "", "Hammer", 0.0, 1.0, 0.5, C::Linear, kLive,
          "Electromagnetic driver gain (E-Bow exciter only).");

    // ---------------------------------------------------------------- strings
    b.add(kCoreDensity, "string.core_density", "Core density", "Density", "kg/m3", "Strings", 900, 11500, 7850, C::Log, kRebuild,
          "Density of the core wire (steel 7850, brass 8500, gut 1300, nylon 1140).");
    b.add(kCoreYoungs, "string.core_E", "Core Young's modulus", "E", "GPa", "Strings", 1.0, 250.0, 207.0, C::Log, kRebuild,
          "Stiffness of the core wire. Sets the inharmonicity B = pi^3 E d^4 / (64 T L^2).");
    b.add(kCoreLoss, "string.core_loss", "Core loss factor", "Loss", "", "Strings", 1e-5, 2e-2, 3e-4, C::Log, kRebuild,
          "Internal (anelastic) loss of the wire: frequency-proportional decay of the partials.");
    b.add(kDiameterScale, "string.diameter", "Wire gauge", "Gauge", "x", "Strings", 0.4, 2.5, 1.0, C::Log, kRebuild,
          "Scales all core diameters. Thicker wire = more tension and inharmonicity for the same pitch.");
    b.add(kLengthScale, "string.length_scale", "Length scale", "Length", "x", "Strings", 0.1, 10.0, 1.0, C::Log, kRebuild,
          "Structural scaling of every speaking length at constant pitch. 10x = a 20 m piano with almost harmonic strings; 0.1x = toy-like metallic strings.");
    b.add(kScaleLength, "string.max_length", "Bass speaking length", "Bass L", "m", "Strings", 0.6, 3.0, 2.0, C::Linear, kRebuild,
          "Longest speaking length (concert grand ~2 m, upright ~1.2 m); the bass is foreshortened to fit.");
    {
        auto& p = b.add(kWoundBreak, "string.wound_break", "Wound string break", "Wound to", "", "Strings", 21, 72, 47, C::Integer, kRebuild,
                        "Notes below this use wound strings (copper wrap on a steel core).");
        p.display = ParamDisplay::NoteName;
    }
    b.add(kWrapDensity, "string.wrap_density", "Winding density", "Wrap rho", "kg/m3", "Strings", 1000, 11500, 8930, C::Log, kRebuild,
          "Density of the winding wire (annealed copper 8930, Swedish iron 7870).");
    b.add(kWrapRatio, "string.wrap_ratio", "Winding gauge ratio", "Wrap/core", "", "Strings", 0.0, 2.5, 1.2, C::Linear, kRebuild,
          "Winding wire diameter relative to the core at A0 (tapering to the wound break). More wrap = more mass, lower tension, lower B.");
    b.add(kWrapFriction, "string.wrap_friction", "Inter-winding friction", "Wrap fric", "", "Strings", 0.0, 1.0, 0.3, C::Linear, kRebuild,
          "Friction between turns of the winding damps high partials of wound strings.");
    b.add(kWrapStiffness, "string.wrap_stiffness", "Winding stiffness", "Wrap stiff", "%", "Strings", 0.0, 10.0, 1.5, C::Linear, kRebuild,
          "Bending stiffness the winding adds, as a share of a solid tube of the same size. Close-wound turns bend almost "
          "freely, but not entirely: this raises the inharmonicity of the lowest notes (B(A0) ~2e-4 at 1.5 %, as measured "
          "on grands) and gives them their metallic growl. 0 = ideal winding (core stiffness only).");
    b.add(kPartialIrregularity, "string.irregularity", "Partial irregularity", "Irregular", "cents", "Strings", 0.0, 10.0, 1.5, C::Power,
          kRebuild,
          "Real strings are not perfectly uniform (winding pitch, core eccentricity, terminations): each partial of each "
          "string and polarization sits slightly off the ideal stiff-string series. Gives false beats and a living, "
          "less 'pure' tone, strongest in the wound bass and the top octaves.")
        .shape = 2.0;
    b.add(kUnisonDetune, "string.unison_detune", "Unison detune", "Detune", "cents", "Strings", 0.0, 12.0, 0.9, C::Power, kRebuild,
          "Spread between the strings of a bichord/trichord (beating, swell, chorus).")
        .shape = 2.0;
    b.list(kUnisonCount, "string.unison_count", "Strings per note", "Unisons", "Strings", {"Piano (1/2/3)", "1", "2", "3"}, 0, kRebuild,
           "Override the number of unison strings per key.");
    {
        auto& p = b.add(kBichordStart, "string.bichord_start", "Bichords from", "Bichord", "", "Strings", 21, 60, 29, C::Integer, kRebuild,
                        "Lowest note with two strings.");
        p.display = ParamDisplay::NoteName;
        auto& q = b.add(kTrichordStart, "string.trichord_start", "Trichords from", "Trichord", "", "Strings", 21, 72, 45, C::Integer, kRebuild,
                        "Lowest note with three strings.");
        q.display = ParamDisplay::NoteName;
    }
    b.add(kPolarization, "string.polarization", "Horizontal polarization", "Aftersound", "", "Strings", 0.0, 0.5, 0.12, C::Linear, kRebuild,
          "Share of motion parallel to the soundboard. It couples weakly to the bridge and decays slowly: the long 'aftersound' of the double decay.");
    b.add(kPolarizationDetune, "string.pol_detune", "Polarization split", "Pol split", "cents", "Strings", 0.0, 5.0, 0.5, C::Linear, kRebuild,
          "Frequency difference between the two transverse polarizations (different bridge reactance).");
    b.add(kAirDamping, "string.air_damping", "Air damping", "Air", "1/s", "Strings", 0.0, 5.0, 0.5, C::Linear, kRebuild,
          "Frequency-independent decay (air viscosity) of the plain wires. Wound strings get less in proportion to their "
          "diameter / mass per length (drag acts per length): heavy bass strings ring longer.");
    b.add(kHfDamping, "string.hf_damping", "High-frequency damping", "HF damp", "x", "Strings", 0.1, 10.0, 1.0, C::Log, kRebuild,
          "Scales the omega^2 loss term (thermoelastic + viscous) that shortens high partials.");
    b.add(kBridgeCoupling, "string.bridge_coupling", "Bridge coupling", "Coupling", "x", "Strings", 0.1, 10.0, 1.0, C::Log, kRebuild,
          "Scales the energy flow string -> bridge (2 f0 Z0 Re Y). More = louder, faster decay.");
    b.add(kNonlinearity, "string.nonlinearity", "Tension modulation", "Pitch glide", "x", "Strings", 0.0, 4.0, 1.0, C::Linear, kLive,
          "Large amplitudes stretch the wire and raise the pitch; scales that physical effect.");
    b.add(kLongitudinal, "string.longitudinal", "Longitudinal / phantoms", "Phantoms", "dB", "Strings", -60, 6, -18, C::Linear, kLive,
          "Longitudinal modes and phantom partials (sum/difference tones from tension modulation) - the metallic bass 'ping'.")
        .display = ParamDisplay::Decibel;
    b.add(kAgraffeFriction, "string.agraffe_friction", "Agraffe friction", "Agraffe", "", "Strings", 0.0, 1.0, 0.3, C::Linear, kRebuild,
          "Clamping friction at the agraffe / pressure bar: high friction isolates the duplex segment.");
    b.add(kAgraffePlay, "string.agraffe_play", "Termination play", "Play", "", "Strings", 0.0, 1.0, 0.0, C::Linear, kRebuild,
          "Mechanical play at the termination: loud notes buzz against it.");
    b.add(kDuplexLevel, "string.duplex_level", "Duplex scale level", "Duplex", "", "Strings", 0.0, 1.0, 0.25, C::Linear, kLive,
          "Resonance of the aliquot/duplex string segments behind the bridge (shimmer in the treble).");
    b.add(kDuplexRatio, "string.duplex_ratio", "Duplex length ratio", "Duplex L", "", "Strings", 0.08, 0.5, 0.18, C::Linear, kRebuild,
          "Length of the rear segment relative to the speaking length (its pitch is f0 / ratio).");
    b.add(kDuplexDamping, "string.duplex_damping", "Duplex muting", "Duplex mute", "", "Strings", 0.0, 1.0, 0.2, C::Linear, kRebuild,
          "Felt muting of the duplex segments.");
    b.list(kVibratorType, "string.vibrator", "Vibrating element", "Element", "Strings", {"Stiff string", "Free bar", "Clamped tine"}, 0, kRebuild,
           "The 'tension line' of the instrument: piano wire, a marimba/vibraphone style free bar, or a tine (cantilever). "
           "Strike, damper and preparation positions apply to the new mode shapes.");

    // ---------------------------------------------------------------- dampers & pedals
    b.add(kDamperPosition, "damper.position", "Damper position x/L", "Position", "", "Dampers", 0.01, 0.5, 0.11, C::Linear, kRebuild,
          "Where the damper felt touches the string. At 1/2, 1/3, 1/4 ... partials with a node there keep ringing: flageolet releases.");
    b.add(kDamperStrength, "damper.strength", "Damper strength", "Strength", "x", "Dampers", 0.05, 20.0, 1.0, C::Log, kRebuild,
          "Scales how quickly a lowered damper stops the string.");
    b.add(kDamperWidth, "damper.width", "Felt contact width", "Width", "mm", "Dampers", 2.0, 80.0, 24.0, C::Linear, kRebuild,
          "Length of string covered by the damper felt.");
    b.add(kDamperWear, "damper.wear", "Felt wear / grooves", "Wear", "", "Dampers", 0.0, 1.0, 0.15, C::Linear, kRebuild,
          "Grooved felts let high partials bleed through after release.");
    b.add(kDamperTime, "damper.time", "Damper fall time", "Fall time", "ms", "Dampers", 2.0, 400.0, 28.0, C::Log, kLive,
          "Time for the damper to settle after release (scaled by release velocity when the controller sends it).");
    {
        auto& p = b.add(kDamperTopKey, "damper.top_key", "Highest damped note", "Top damper", "", "Dampers", 21, 109, 89, C::Integer, kLive,
                        "Notes above this have no damper and ring freely, as on a real piano (set to A0 to remove all dampers).");
        p.display = ParamDisplay::NoteName;
    }
    b.list(kDamperGeometry, "damper.geometry", "Damper geometry", "Geometry", "Dampers", {"Piano (wedge -> flat)", "Wedge (V)", "Split lap", "Flat"}, 0,
           kRebuild, "Felt cut: wedges grip unisons from the sides and damp harder; flat blocks rest on top of treble strings.");
    {
        auto& p = b.add(kSustainPedal, "pedal.sustain", "Sustain pedal", "Sustain", "", "Pedals", 0.0, 1.0, 0.0, C::Linear, kLive,
                        "Damper pedal (MIDI CC 64). Continuous values half-pedal: the dampers hover and partially damp.");
        p.midiCC = 64;
        p.display = ParamDisplay::Percent;
    }
    b.toggle(kSostenutoPedal, "pedal.sostenuto", "Middle pedal", "Middle", "Pedals", false, kLive,
             "Sostenuto (MIDI CC 66): holds the dampers of the keys that are down when it is pressed. See middle pedal mode.", 66);
    {
        auto& p = b.add(kSoftPedal, "pedal.soft", "Soft pedal", "Una corda", "", "Pedals", 0.0, 1.0, 0.0, C::Linear, kLive,
                        "Una corda (MIDI CC 67): shifts the action so fewer strings are hit, with softer felt.");
        p.midiCC = 67;
        p.display = ParamDisplay::Percent;
    }
    b.add(kHalfPedalCurve, "pedal.curve", "Half-pedal curve", "Pedal curve", "", "Pedals", 0.3, 3.0, 1.4, C::Log, kLive,
          "Damper lift versus sustain pedal position.");
    b.list(kSostenutoMode, "pedal.middle_mode", "Middle pedal mode", "Middle mode", "Pedals",
           {"Sostenuto", "Harmonic (partial lift)", "Bass sustain"}, 0, kLive,
           "Sostenuto = selective hold; Harmonic = all dampers hover just off the strings; Bass sustain = undamps everything below C4.");
    b.add(kPedalNoise, "pedal.noise", "Pedal mechanics", "Pedal noise", "dB", "Pedals", -60, 6, -30, C::Linear, kLive,
          "Damper lift-rail thump on press, felt re-seating on release.")
        .display = ParamDisplay::Decibel;
    b.add(kReleaseNoise, "key.release_noise", "Key release noise", "Release", "dB", "Pedals", -60, 6, -40, C::Linear, kLive,
          "Damper felt touching the vibrating string on key release.")
        .display = ParamDisplay::Decibel;
    b.add(kSympathetic, "sympathetic.amount", "Sympathetic resonance", "Sympathetic", "x", "Pedals", 0.0, 2.0, 1.0, C::Linear, kLive,
          "Coupling of undamped strings to the bridge motion (pedal resonance, silently held keys). 0 switches the open "
          "strings off entirely (saves ~7 % of one core while the pedal is down).");
    b.add(kSympModes, "sympathetic.modes", "Sympathetic partials", "Symp. modes", "", "System", 4, kMaxSympModes, 16, C::Integer,
          kParamRebuildsModel | kParamSystem,
          "Partials per string in the sympathetic resonator bank (sparse bridge-segment solver): more = the pedal halo "
          "reaches higher. CPU only while dampers are up: with the pedal down ~5 % of one core at 4, ~7 % at 16, ~10 % at 32.");
    b.add(kCrossBleed, "key.cross_bleed", "Keyframe cross-bleed", "Cross-bleed", "", "Pedals", 0.0, 1.0, 0.2, C::Linear, kLive,
          "Vibration through the keyframe nudges the dampers of neighbouring keys when a note is struck.");

    // ---------------------------------------------------------------- prepared
    b.list(kPrepType, "prep.type", "Preparation", "Object", "Prepared",
           {"Rubber wedge", "Felt mute", "Bolt", "Loose screw", "Paper strip", "Blu-tack", "Coin"}, 2, kRebuild,
           "Object placed on/between the strings of the keys painted in the 'Prepared' key map.");
    b.add(kPrepPosition, "prep.position", "Object position x/L", "Position", "", "Prepared", 0.02, 0.98, 0.29, C::Linear, kRebuild,
          "Where the object sits along the speaking length.");
    b.add(kPrepMass, "prep.mass", "Object mass", "Mass", "g", "Prepared", 0.1, 60.0, 6.0, C::Log, kRebuild,
          "Point mass: detunes partials individually (Rayleigh shift), producing bell-like inharmonic spectra.");
    b.add(kPrepDamping, "prep.damping", "Object damping", "Damping", "x", "Prepared", 0.05, 20.0, 1.0, C::Log, kRebuild,
          "Resistance of the object (rubber and felt damp strongly, metal barely).");
    b.add(kPrepRattle, "prep.rattle", "Rattle", "Rattle", "", "Prepared", 0.0, 1.0, 0.4, C::Linear, kRebuild,
          "Loose contact: the string slaps the object once its amplitude exceeds the gap.");
    b.add(kPrepAmount, "prep.amount", "Preparation amount", "Amount", "", "Prepared", 0.0, 1.0, 1.0, C::Linear, kRebuild,
          "Global scale of the per-key preparation map.");

    // ---------------------------------------------------------------- soundboard
    b.add(kBoardEL, "board.E_L", "E along grain", "E_L", "GPa", "Soundboard", 1.0, 80.0, 11.6, C::Log, kRebuild,
          "Young's modulus parallel to the grain.");
    b.add(kBoardER, "board.E_R", "E across grain", "E_R", "GPa", "Soundboard", 0.1, 8.0, 0.9, C::Log, kRebuild,
          "Young's modulus perpendicular to the grain (E_L/E_R is the anisotropy).");
    b.add(kBoardG, "board.G_LR", "Shear modulus", "G_LR", "GPa", "Soundboard", 0.1, 5.0, 0.75, C::Log, kRebuild, "In-plane shear modulus.");
    b.add(kBoardDensity, "board.density", "Board density", "Density", "kg/m3", "Soundboard", 150, 1800, 440, C::Log, kRebuild,
          "Wood density.");
    b.add(kBoardLoss, "board.loss", "Board loss factor", "Loss", "", "Soundboard", 0.002, 0.05, 0.01, C::Log, kRebuild,
          "Internal damping of the wood (eta = 1/Q).");
    b.add(kBoardThickness, "board.thickness", "Centre thickness", "Thickness", "mm", "Soundboard", 3.0, 15.0, 9.0, C::Linear, kRebuild,
          "Soundboard thickness at the centre.");
    b.add(kBoardTaper, "board.taper", "Edge taper", "Taper", "", "Soundboard", 0.3, 1.0, 0.75, C::Linear, kRebuild,
          "Edge thickness / centre thickness (diaphragmatic scalloping).");
    b.add(kBoardScale, "board.scale", "Soundboard scale", "Area", "x", "Soundboard", 0.05, 20.0, 1.0, C::Log, kRebuild,
          "Radiating area relative to a concert grand (pocket-sized to concert-hall ceiling).");
    b.add(kCrownRadius, "board.crown", "Crown radius", "Crown", "m", "Soundboard", 5.0, 100.0, 18.0, C::Log, kRebuild,
          "Radius of the spherical crown (100 m = practically flat). Tighter crowns stiffen the low modes.");
    b.add(kDownbearing, "board.downbearing", "Downbearing", "Bearing", "N", "Soundboard", 0.0, 8000.0, 2500.0, C::Linear, kRebuild,
          "Total string downbearing on the bridges (in-plane stress of the crowned board).");
    b.add(kRibCount, "ribs.count", "Ribs", "Ribs", "", "Soundboard", 0, 24, 13, C::Integer, kRebuild, "Number of cross-grain ribs.");
    b.add(kRibHeight, "ribs.height", "Rib height", "Rib h", "mm", "Soundboard", 5.0, 40.0, 20.0, C::Linear, kRebuild, "Rib cross-section height.");
    b.add(kRibWidth, "ribs.width", "Rib width", "Rib w", "mm", "Soundboard", 8.0, 40.0, 22.0, C::Linear, kRebuild, "Rib cross-section width.");
    b.add(kRibE, "ribs.E", "Rib Young's modulus", "Rib E", "GPa", "Soundboard", 4.0, 80.0, 11.0, C::Log, kRebuild,
          "Rib wood stiffness along its length (same or different species).");
    b.add(kBridgeMass, "bridge.mass", "Bridge mass", "Bridge kg", "kg", "Soundboard", 0.2, 4.0, 1.2, C::Log, kRebuild,
          "Mass of the bridge; it mass-loads the board and lowers the admittance at high frequencies.");
    b.add(kBassBridge, "bridge.bass_decoupling", "Bass bridge decoupling", "Bass bridge", "", "Soundboard", 0.0, 1.0, 0.6, C::Linear, kRebuild,
          "0 = bass strings continue on the treble bridge; 1 = separate cantilevered bass bridge near the rim.");
    b.add(kPinAngle, "bridge.pin_angle", "Bridge pin angle", "Pin angle", "deg", "Soundboard", 0.0, 35.0, 20.0, C::Linear, kRebuild,
          "Side-bearing angle: couples horizontal string motion into the board.");
    b.add(kBoardOutline, "board.outline", "Outline irregularity", "Outline", "", "Soundboard", 0.0, 1.0, kDefaultOutline, C::Linear, kRebuild,
          "How far the board's outline is from a rectangle. On a rectangle most low modes cancel their own air "
          "displacement and barely radiate; a grand's bent, tapering outline gives them net volume, which fills the "
          "bass's second and third partials (55-150 Hz) and warms the tenor. 0 = rectangle. No CPU cost.");
    b.add(kBoardOverlap, "board.overlap", "Modal overlap", "Overlap", "x", "Soundboard", 0.25, 4.0, 1.0, C::Log, kRebuild,
          "How much the board's resonances blur into each other (outline, ribs and joints split and spread them). Lower = "
          "more individual notes: some bloom, some die faster (wolf-like character, it moves with the board's size and "
          "density); higher = an even, smooth board. 1 = measured grand soundboards. No CPU cost.");

    // ---------------------------------------------------------------- case & air
    b.add(kRimRigidity, "rim.rigidity", "Rim rigidity", "Rigidity", "", "Case", 0.0, 1.0, 0.7, C::Linear, kRebuild,
          "Boundary condition of the board: 0 = hinged (simply supported), 1 = clamped by a massive rim.");
    b.add(kRimAbsorption, "rim.absorption", "Rim absorption", "Absorb", "", "Case", 0.0, 1.0, 0.3, C::Linear, kRebuild,
          "Low-frequency energy lost into the rim instead of reflected into the board.");
    b.add(kPlateRing, "plate.ring", "Iron plate ring", "Plate", "dB", "Case", -60, 0, -34, C::Linear, kLive,
          "Chime of the cast-iron frame under hard attacks.")
        .display = ParamDisplay::Decibel;
    b.add(kPlateFreq, "plate.freq", "Plate stiffness", "Plate f", "x", "Case", 0.4, 2.5, 1.0, C::Log, kRebuild,
          "Scales the plate's modal frequencies (material stiffness / web thickness).");
    b.add(kPlateQ, "plate.q", "Plate Q", "Plate Q", "", "Case", 30, 4000, 450, C::Log, kRebuild, "Ring time of the plate modes.");
    b.add(kCavityVolume, "cavity.volume", "Case air volume", "Volume", "m3", "Case", 0.05, 3.0, 0.6, C::Log, kRebuild,
          "Air volume enclosed by rim, board and lid (Helmholtz resonance with the lid opening).");
    b.add(kCavityLevel, "cavity.level", "Cavity resonance", "Cavity", "dB", "Case", -60, 0, -20, C::Linear, kLive, "Level of the air cavity mode.")
        .display = ParamDisplay::Decibel;
    b.add(kLidAngle, "lid.angle", "Lid angle", "Lid", "deg", "Case", 0.0, 90.0, 40.0, C::Linear, kLive,
          "0 = closed, ~15 short stick, ~30 half stick, ~45 full stick. Mics behind the lid are shadowed.");
    b.toggle(kLidRemoved, "lid.removed", "Lid removed", "No lid", "Case", false, kLive, "Takes the lid off: no reflection, no shadow.");
    b.add(kLidReflect, "lid.reflect", "Lid reflectivity", "Lid refl", "", "Case", 0.0, 1.0, 0.8, C::Linear, kLive, "Reflection coefficient of the lid panel.");
    b.list(kFloorMaterial, "floor.material", "Floor", "Floor", "Case", {"Anechoic (none)", "Hardwood", "Carpet on pad", "Polished concrete", "Stage linoleum"}, 1,
           kLive, "Floor under the instrument: reflection strength and HF absorption of the ground reflection.");
    b.add(kFloorHeight, "floor.height", "Board height", "Height", "m", "Case", 0.2, 2.0, 0.72, C::Linear, kLive,
          "Soundboard height above the floor (sets the comb filter of the ground reflection).");
    {
        // Legacy: the statistical diffuse body (FDN above the explicit modes) was replaced by the dense fixed-pole
        // soundboard, which covers the whole band. Kept registered for saved-state and automation compatibility.
        auto& p = b.add(kBodyDiffuse, "body.diffuse", "Diffuse body (legacy)", "Diffuse", "dB", "Case", -60, 6, -10, C::Linear,
                        kLive | kParamHidden, "Unused: the dense soundboard model now covers the high-frequency body response.");
        p.display = ParamDisplay::Decibel;
    }
    b.list(kBodyType, "body.type", "Resonator body", "Body", "Case", {"Soundboard", "Tuned tubes", "Open (no body)"}, 0, kLive,
           "Radiating structure: piano soundboard, marimba-style tuned tube per note, or bare elements.");

    // ---------------------------------------------------------------- microphones
    struct MicDefault
    {
        bool on;
        int type;
        double x, y, z, az, el, pattern, gain, pan;
    };
    const MicDefault mics[kNumMics] = {
        // close pair under the lid (over the bass side a full-stick lid is only ~0.5 m above the board)
        {true, 4, -0.32, 0.10, 0.30, 0, -90, 0.5, 0, -0.85},
        {true, 4, 0.32, 0.10, 0.32, 0, -90, 0.5, 0, 0.85},
        {false, 4, 2.6, -0.2, 1.3, -90, -12, 1.0, -6, 0.0},
        {false, 2, 0.0, 0.0, 0.0, 0, -90, 1.0, -12, 0.0},
    };
    static const char* micGroups[kNumMics] = {"Mics/Mic 1", "Mics/Mic 2", "Mics/Mic 3", "Mics/Mic 4"};
    for (int m = 0; m < kNumMics; ++m)
    {
        const std::string pre = "mic" + std::to_string(m + 1) + ".";
        const std::string nm = "Mic " + std::to_string(m + 1) + " ";
        const MicDefault& md = mics[m];
        auto keyOf = [&](const char* f) { return pre + f; };
        auto nameOf = [&](const char* f) { return nm + f; };
        {
            ParamSpec p;
            p.id = micParam(m, kMicEnabled);
            p.key = keyOf("on");
            p.name = nameOf("on");
            p.shortName = "On";
            p.group = micGroups[m];
            p.curve = C::Toggle;
            p.defaultValue = md.on ? 1 : 0;
            p.flags = kLive;
            p.help = "Enable this microphone.";
            b.d.params.add(std::move(p));
        }
        {
            ParamSpec p;
            p.id = micParam(m, kMicType);
            p.key = keyOf("type");
            p.name = nameOf("type");
            p.shortName = "Type";
            p.group = micGroups[m];
            p.curve = C::List;
            // item order is saved-state compatibility (the index is stored): only labels may change
            p.items = {"Air (image paths)", "Contact: soundboard", "Contact: bridge", "Contact: iron plate", "Air (multipole)"};
            p.defaultValue = md.type;
            p.flags = kLive;
            p.help = "Both air types hear the board's radiated field, its near field and the sound around each bridge "
                     "segment (so notes come from where they are played, with their own arrival times). Air (multipole), "
                     "the default: the radiated field as 6 multipoles about the board centre along one path - the timbre "
                     "changes smoothly as the mic moves, lid shadow; mics further out also hear the board's finer "
                     "directivity (spaced pairs a metre or more away decorrelate as in a room). Air (image paths): adds the vibration pattern under "
                     "the mic above coincidence (more spaced-pair width) and separate lid- and floor-reflection paths, "
                     "each hearing the board from its own mirror position (room-like, a little more position-dependent). "
                     "Contact: a boundary / contact transducer reading structural vibration directly (no pattern, no air "
                     "path). CPU: every mic that is on costs ~0.5 % of one core (air types alike, contact less).";
            b.d.params.add(std::move(p));
        }
        auto num = [&](MicField f, const char* k, const char* n, const char* s, const char* unit, double lo, double hi, double def, const char* help) -> ParamSpec& {
            ParamSpec p;
            p.id = micParam(m, f);
            p.key = keyOf(k);
            p.name = nameOf(n);
            p.shortName = s;
            p.unit = unit;
            p.group = micGroups[m];
            p.minValue = lo;
            p.maxValue = hi;
            p.defaultValue = def;
            p.flags = kLive;
            p.help = help;
            const int i = b.d.params.add(std::move(p));
            return const_cast<ParamSpec&>(b.d.params.at(static_cast<size_t>(i)));
        };
        // positions are relative to the instrument: metres on a concert-grand-sized board, scaled with the soundboard
        // area (Soundboard scale 4x = twice the distances), so a mic keeps its place when the instrument is resized
        num(kMicX, "x", "X", "X", "m", -10.0, 10.0, md.x,
            "Left (-) / right (+) of the board centre, seen from the player. Metres at soundboard scale 1x; scales with the board.");
        num(kMicY, "y", "Y", "Y", "m", -10.0, 10.0, md.y,
            "Towards the player (-) / towards the tail (+). Metres at soundboard scale 1x; scales with the board.");
        num(kMicZ, "z", "Height", "Height", "m", -1.0, 5.0, md.z,
            "Height above the soundboard (contact mics: ignored). Metres at soundboard scale 1x; scales with the board.");
        num(kMicAzimuth, "azimuth", "Azimuth", "Azimuth", "deg", -180, 180, md.az, "Aim direction in the horizontal plane (0 = towards the tail, 90 = to the right).");
        num(kMicElevation, "elevation", "Elevation", "Elevation", "deg", -90, 90, md.el, "Aim elevation (-90 = pointing straight down).");
        num(kMicPattern, "pattern", "Polar pattern", "Pattern", "", 0.0, 1.0, md.pattern,
            "Polar pattern (omni share of a first-order capsule): omni, wide cardioid, cardioid, super-, hypercardioid, "
            "figure-8. Shapes the sound three ways: sources off the aim axis are attenuated (and darkened), the "
            "pressure-gradient share adds proximity bass when close, and directional patterns hear less of the room "
            "(diffuse-field pickup: cardioid -4.8 dB, hypercardioid -6 dB vs. omni). Continuous: 0 = figure-8 .. 1 = omni.")
            .namedValues = {{1.0, "Omni"}, {0.7, "Wide cardioid"}, {0.5, "Cardioid"}, {0.37, "Supercardioid"}, {0.25, "Hypercardioid"}, {0.0, "Figure-8"}};
        num(kMicGain, "gain", "Gain", "Gain", "dB", -60, 12, md.gain, "Microphone level in the mix.").display = ParamDisplay::Decibel;
        num(kMicPan, "pan", "Pan", "Pan", "", -1.0, 1.0, md.pan, "Position in the stereo mix.").display = ParamDisplay::Pan;
        num(kMicProximity, "proximity", "Proximity", "Proximity", "", 0.0, 1.0, 1.0,
            "Proximity effect of the capsule's pressure-gradient part (air mics, directional patterns only): bass boost "
            "below c / (2 pi distance), up to +12 dB very close. 100 % = the physical amount; omni has none.")
            .display = ParamDisplay::Percent;
        num(kMicAirAbsorb, "air_absorption", "Air absorption", "Air abs.", "", 0.0, 2.0, 1.0,
            "Air (multipole) only: high-frequency absorption of the air path (1 = about -0.15 dB per metre at 10 kHz).")
            .display = ParamDisplay::Percent;
        {
            ParamSpec p;
            p.id = micParam(m, kMicOutput);
            p.key = keyOf("output");
            p.name = nameOf("output");
            p.shortName = "Output";
            p.group = micGroups[m];
            p.curve = C::List;
            p.items = outputNames();
            p.defaultValue = 0;
            p.flags = kLive;
            p.help = "Output bus of this microphone. Aux buses must be enabled in the host; an unconnected aux plays on Main.";
            b.d.params.add(std::move(p));
        }
    }
    b.toggle(kMicAlign, "mics.align", "Align mic delays", "Align", "Mics", true, kLive,
             "Removes the common propagation delay of the air mics (keeps their relative delays).");
    b.add(kMicWidth, "mics.width", "Stereo width", "Width", "", "Mics", 0.0, 2.0, 1.0, C::Linear, kLive, "Mid/side width of the microphone mix.")
        .display = ParamDisplay::Percent;

    // ---------------------------------------------------------------- room
    b.add(kRoomMix, "room.mix", "Room level", "Room", "", "Room", 0.0, 1.0, 0.18, C::Linear, kLive, "Level of the room reverberation.")
        .display = ParamDisplay::Percent;
    b.add(kRoomSize, "room.size", "Room size", "Size", "m", "Room", 3.0, 60.0, 14.0, C::Log, kLive, "Characteristic room dimension.");
    b.add(kRoomDecay, "room.decay", "Reverb time", "RT60", "s", "Room", 0.2, 10.0, 1.7, C::Log, kLive, "Reverberation time (T60).");
    b.add(kRoomDamping, "room.damping", "HF absorption", "Absorption", "", "Room", 0.0, 1.0, 0.45, C::Linear, kLive, "Air and wall absorption of highs.");
    b.add(kRoomPredelay, "room.predelay", "Pre-delay", "Pre-delay", "ms", "Room", 0.0, 100.0, 12.0, C::Linear, kLive, "Delay before the reverberation.");
    b.list(kRoomOutput, "room.output", "Room output", "Output", "Room", outputNames(), 0, kLive,
           "Output bus of the room return (fed by all mics wherever they go). An unconnected aux plays on Main.");

    // ---------------------------------------------------------------- tuning
    b.add(kA4, "tuning.a4", "Reference A4", "A4", "Hz", "Tuning", 380.0, 480.0, 440.0, C::Linear, kRebuild, "Pitch of A4 (first partial).")
        .precision = 1;
    b.list(kTemperament, "tuning.temperament", "Temperament", "Temperament", "Tuning",
           {"Equal", "Werckmeister III", "Kirnberger III", "Vallotti", "1/4-comma meantone", "Pythagorean", "Just (5-limit)"}, 0, kRebuild,
           "Historical temperaments are built from their circle of fifths (exact comma fractions).");
    b.list(kTemperamentRoot, "tuning.root", "Temperament key", "Key", "Tuning", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}, 0,
           kRebuild, "Key centre of the temperament (and tonic of just intonation).");
    b.add(kStretch, "tuning.stretch", "Stretch", "Stretch", "", "Tuning", 0.0, 1.5, 1.0, C::Linear, kRebuild,
          "Railsback stretch computed from the actual string inharmonicity: octaves are tuned so partials beat zero. 0 = theoretical pitch.")
        .display = ParamDisplay::Percent;
    b.list(kOctaveType, "tuning.octave", "Octave type", "Octaves", "Tuning", {"2:1 (narrow)", "4:2", "6:3 (wide)", "Aural blend"}, 3, kRebuild,
           "Which partials are matched when stretching the octaves.");
    b.list(kTuningSource, "tuning.source", "Tuning source", "Source", "Tuning", {"Temperament", "Scala file"}, 0, kRebuild,
           "Use the temperament above, or the loaded Scala .scl/.kbm (microtonal, non-octave scales).");

    // ---------------------------------------------------------------- hybrid
    b.add(kExtGain, "ext.gain", "External drive", "Ext drive", "dB", "Hybrid", -60, 24, -60, C::Linear, kLive,
          "Feeds the plugin's audio input into the instrument as a physical force: the strings and body become a resonator.")
        .display = ParamDisplay::Decibel;
    b.list(kExtRoute, "ext.route", "Drive point", "Drive pt", "Hybrid", {"Soundboard", "Strings (undamped)", "Both"}, 2, kLive,
           "Where the external signal enters: the bridge/board, or directly into every undamped string.");

    // ---------------------------------------------------------------- legacy output EQ (hidden, not processed: replaced by the body EQ)
    auto eqGain = [&](ParamId id, const char* key, const char* name, const char* shortName, const char* help) {
        b.add(id, key, name, shortName, "dB", "Legacy/EQ", -24.0, 24.0, 0.0, C::Linear, kLegacy, help).display = ParamDisplay::Decibel;
    };
    b.add(kEqLowFreq, "eq.low_freq", "Low shelf frequency", "Low freq", "Hz", "Legacy/EQ", 20.0, 1000.0, 120.0, C::Log, kLegacy,
          "Corner of the low shelf (recording-chain EQ on the final mix).");
    eqGain(kEqLowGain, "eq.low_gain", "Low shelf gain", "Low", "Boost or cut below the low shelf frequency.");
    b.add(kEqPeak1Freq, "eq.peak1_freq", "Peak 1 frequency", "P1 freq", "Hz", "Legacy/EQ", 20.0, 20000.0, 250.0, C::Log, kLegacy, "Centre of peaking band 1.");
    eqGain(kEqPeak1Gain, "eq.peak1_gain", "Peak 1 gain", "P1 gain", "Boost or cut of peaking band 1.");
    b.add(kEqPeak1Q, "eq.peak1_q", "Peak 1 Q", "P1 Q", "", "Legacy/EQ", 0.2, 8.0, 0.7, C::Log, kLegacy, "Bandwidth of peaking band 1 (higher = narrower).");
    b.add(kEqPeak2Freq, "eq.peak2_freq", "Peak 2 frequency", "P2 freq", "Hz", "Legacy/EQ", 20.0, 20000.0, 2500.0, C::Log, kLegacy, "Centre of peaking band 2.");
    eqGain(kEqPeak2Gain, "eq.peak2_gain", "Peak 2 gain", "P2 gain", "Boost or cut of peaking band 2.");
    b.add(kEqPeak2Q, "eq.peak2_q", "Peak 2 Q", "P2 Q", "", "Legacy/EQ", 0.2, 8.0, 0.7, C::Log, kLegacy, "Bandwidth of peaking band 2 (higher = narrower).");
    b.add(kEqHighFreq, "eq.high_freq", "High shelf frequency", "High freq", "Hz", "Legacy/EQ", 1000.0, 18000.0, 6000.0, C::Log, kLegacy,
          "Corner of the high shelf.");
    eqGain(kEqHighGain, "eq.high_gain", "High shelf gain", "High", "Boost or cut above the high shelf frequency.");
    static const double kExtraFreq[4] = {100.0, 400.0, 1000.0, 5000.0};
    for (int i = 0; i < 4; ++i)
    {
        const ParamId base = kEqPeakBase + 3u * static_cast<ParamId>(i);
        const std::string n = std::to_string(i + 3);
        const std::string kf = "eq.peak" + n + "_freq", nf = "Peak " + n + " frequency", sf = "P" + n + " freq";
        const std::string kg = "eq.peak" + n + "_gain", ng = "Peak " + n + " gain", sg = "P" + n + " gain";
        const std::string kq = "eq.peak" + n + "_q", nq = "Peak " + n + " Q", sq = "P" + n + " Q";
        b.add(base, kf.c_str(), nf.c_str(), sf.c_str(), "Hz", "Legacy/EQ", 20.0, 20000.0, kExtraFreq[i], C::Log, kLegacy,
              "Centre of this peaking band (narrow body / room corrections).");
        eqGain(base + 1, kg.c_str(), ng.c_str(), sg.c_str(), "Boost or cut of this peaking band.");
        b.add(base + 2, kq.c_str(), nq.c_str(), sq.c_str(), "", "Legacy/EQ", 0.2, 8.0, 2.0, C::Log, kLegacy, "Bandwidth (higher = narrower).");
    }

    // ---------------------------------------------------------------- body EQ (bands follow the body's modes)
    for (int i = 0; i < kBodyEqBands; ++i)
    {
        const std::string n = std::to_string(i + 1);
        const std::string k = "body_eq.band" + n + "_gain", nm = "Body mode band " + n, sn = "Band " + n;
        b.add(kBodyEqGainBase + static_cast<ParamId>(i), k.c_str(), nm.c_str(), sn.c_str(), "dB", "Room/Body EQ", -18.0, 18.0, 0.0, C::Linear, kLive,
              "Boost or cut at the soundboard's most prominent mode in this octave (55 Hz .. 7 kHz bands). The centre "
              "follows the model: change the wood, size or ribs and the band moves with the resonance it shapes.")
            .display = ParamDisplay::Decibel;
    }
    b.add(kBodyEqQ, "body_eq.q", "Body EQ band Q", "Q", "", "Room/Body EQ", 0.5, 12.0, 3.0, C::Log, kLive,
          "Width of every body EQ band (higher = only the mode itself, lower = its whole neighbourhood).");
}

// ---------------------------------------------------------------------------------------------
void declareProperties(PluginDescriptor& d)
{
    auto curve = [&](const char* key, const char* name, const char* unit, float lo, float hi, float def, const char* help) {
        PropertySpec p;
        p.key = key;
        p.name = name;
        p.unit = unit;
        p.kind = PropertySpec::Kind::KeyCurve;
        p.minValue = lo;
        p.maxValue = hi;
        p.defaultValue = def;
        p.help = help;
        d.properties.push_back(p);
    };
    curve(kPropDetune, "Detune", "cents", -50.f, 50.f, 0.f, "Per-key tuning offset on top of temperament and stretch.");
    curve(kPropGain, "Volume", "dB", -24.f, 12.f, 0.f, "Per-key level (regulation).");
    curve(kPropStrike, "Strike point", "x/L", -0.1f, 0.1f, 0.f, "Per-key offset of the hammer strike point.");
    curve(kPropHardness, "Hardness", "oct", -2.f, 2.f, 0.f, "Per-key felt voicing in octaves of stiffness (needling / lacquering).");
    curve(kPropDamper, "Damper", "oct", -4.f, 3.f, 0.f, "Per-key damper strength in octaves (-4 = practically undamped).");
    curve(kPropPrep, "Prepared", "", 0.f, 1.f, 0.f, "Which keys carry the preparation object (and how firmly).");
    curve(kPropUnison, "Unison spread", "x", 0.f, 4.f, 1.f, "Per-key multiplier of the unison detune.");
    PropertySpec scl;
    scl.key = kPropScl;
    scl.name = "Scala scale";
    scl.kind = PropertySpec::Kind::Text;
    scl.fileExtension = "scl";
    scl.help = "Scala scale file (.scl). Select 'Scala file' as tuning source to use it.";
    d.properties.push_back(scl);
    PropertySpec kbm = scl;
    kbm.key = kPropKbm;
    kbm.name = "Keyboard mapping";
    kbm.fileExtension = "kbm";
    kbm.help = "Optional Scala keyboard mapping (.kbm). Without it, note 60 is the scale root and A4 sets the reference.";
    d.properties.push_back(kbm);
    PropertySpec midi;
    midi.key = kPropMidiMap;
    midi.name = "MIDI controller map";
    midi.kind = PropertySpec::Kind::Text;
    midi.help = "Which MIDI controller moves which parameter (empty = defaults: CC64 sustain, CC66 middle, CC67 soft pedal).";
    d.properties.push_back(midi);
    d.midiMapProperty = kPropMidiMap;
}

void declareTelemetry(PluginDescriptor& d)
{
    auto t = [&](int slot, const char* key, const char* name, const char* unit, int prec) {
        TelemetrySpec s;
        s.slot = slot;
        s.key = key;
        s.name = name;
        s.unit = unit;
        s.precision = prec;
        d.telemetry.push_back(s);
    };
    t(kTelCpu, "cpu", "DSP load", "%", 0);
    t(kTelActiveKeys, "keys", "Sounding keys", "", 0);
    t(kTelActiveModes, "modes", "Active modes", "", 0);
    t(kTelSustain, "sustain", "Sustain", "", 2);
    t(kTelSoft, "soft", "Una corda", "", 2);
    t(kTelPeakL, "peak_l", "Peak L", "", 3);
    t(kTelPeakR, "peak_r", "Peak R", "", 3);
    t(kTelBoardModes, "board_modes", "Board modes", "", 0);
    t(kTelLastFreq, "last_f", "Fundamental", "Hz", 2);
    t(kTelLastB, "last_B", "Inharmonicity B", "e-4", 2);
    t(kTelLastTension, "last_T", "Tension", "N", 0);
    t(kTelLastT60, "last_t60", "T60 (1st partial)", "s", 1);
    t(kTelGeneration, "gen", "Model generation", "", 0);
    t(kTelSostenuto, "sostenuto", "Middle pedal", "", 0);
    t(kTelHammerSpeed, "hammer_v", "Hammer speed", "m/s", 2);
    t(kTelContactMs, "contact", "Contact time", "ms", 2);
    for (int m = 0; m < kNumMics; ++m)
    {
        TelemetrySpec s;
        s.slot = kTelMicPeak0 + m;
        s.key = "mic_peak" + std::to_string(m + 1);
        s.name = "Mic " + std::to_string(m + 1) + " peak";
        s.precision = 3;
        d.telemetry.push_back(s);
    }
    t(kTelLowestBoardMode, "board_f1", "Lowest board mode", "Hz", 1);
    t(kTelLastLength, "last_L", "Speaking length", "m", 3);
    t(kTelLastNote, "last_note", "Last note", "note", 0); // unit "note": shown as a note name
    t(kTelDesignMs, "design_ms", "Model solve time", "ms", 1);
    t(kTelRoomPeak, "room_peak", "Room peak", "", 3);
    t(kTelLastCC, "last_cc", "Last MIDI controller", "", 0);       // MIDI learn (GUI convention: "last_cc")
    t(kTelLastCCValue, "last_cc_value", "Controller value", "", 2);
    t(kTelInternalRate, "internal_rate", "Internal rate", "kHz", 1);
    t(kTelLatency, "latency", "Latency", "ms", 2);
    for (int i = 0; i < kBodyEqBands; ++i)
    {
        TelemetrySpec s;
        s.slot = kTelBodyEqHz0 + i;
        s.key = "body_eq.band" + std::to_string(i + 1) + "_hz"; // GUI convention: the gain key with "_hz"
        s.name = "Band " + std::to_string(i + 1) + " centre";
        s.unit = "Hz";
        s.precision = 0;
        d.telemetry.push_back(s);
    }
}

// ---------------------------------------------------------------------------------------------
void declareLayout(PluginDescriptor& d)
{
    UiLayout& L = d.layout;
    auto sec = [](const char* title, Accent a, int cols, std::vector<LayoutItem> items, const char* help = "") {
        LayoutSection s;
        s.title = title;
        s.accent = a;
        s.columns = cols;
        s.items = std::move(items);
        s.help = help;
        return s;
    };

    // macros ---------------------------------------------------------------------------------
    MacroSpec wire {"Wire material",
                    {choice("High-tensile steel", {kCoreDensity, kCoreYoungs, kCoreLoss}, {7850, 207, 3e-4}),
                     choice("Wrought iron", {kCoreDensity, kCoreYoungs, kCoreLoss}, {7700, 190, 6e-4}),
                     choice("Brass", {kCoreDensity, kCoreYoungs, kCoreLoss}, {8500, 100, 9e-4}),
                     choice("Phosphor bronze", {kCoreDensity, kCoreYoungs, kCoreLoss}, {8800, 110, 7e-4}),
                     choice("Gut", {kCoreDensity, kCoreYoungs, kCoreLoss}, {1300, 5.0, 5e-3}),
                     choice("Nylon", {kCoreDensity, kCoreYoungs, kCoreLoss}, {1140, 3.5, 8e-3})}};
    MacroSpec wrap {"Winding material",
                    {choice("Annealed copper", {kWrapDensity, kWrapFriction}, {8930, 0.3}),
                     choice("Swedish iron", {kWrapDensity, kWrapFriction}, {7870, 0.15}),
                     choice("Nickel-plated copper", {kWrapDensity, kWrapFriction}, {8900, 0.45})}};
    const std::vector<ParamId> woodIds {kBoardEL, kBoardER, kBoardG, kBoardDensity, kBoardLoss};
    MacroSpec wood {"Wood species",
                    {choice("Sitka spruce", woodIds, {11.6, 0.9, 0.75, 440, 0.010}),
                     choice("Adirondack spruce", woodIds, {12.4, 0.95, 0.8, 470, 0.009}),
                     choice("European spruce (Val di Fiemme)", woodIds, {12.8, 0.75, 0.7, 430, 0.008}),
                     choice("Western red cedar", woodIds, {8.0, 0.65, 0.6, 370, 0.012}),
                     choice("Carbon-fibre composite", woodIds, {70.0, 5.0, 3.5, 1500, 0.004})}};
    MacroSpec rim {"Rim construction",
                   {choice("Hard-rock maple laminate", {kRimRigidity, kRimAbsorption}, {0.8, 0.2}),
                    choice("Beech laminate", {kRimRigidity, kRimAbsorption}, {0.75, 0.25}),
                    choice("Solid mahogany", {kRimRigidity, kRimAbsorption}, {0.6, 0.35}),
                    choice("Spruce core + veneer", {kRimRigidity, kRimAbsorption}, {0.45, 0.45}),
                    choice("Polymer composite", {kRimRigidity, kRimAbsorption}, {0.95, 0.1})}};
    MacroSpec plate {"Plate material",
                     {choice("Cast iron", {kPlateFreq, kPlateQ}, {1.0, 450}), choice("Ductile steel", {kPlateFreq, kPlateQ}, {1.15, 900}),
                      choice("Aluminium", {kPlateFreq, kPlateQ}, {1.3, 1500}), choice("Bell bronze", {kPlateFreq, kPlateQ}, {0.8, 2500})}};
    const std::vector<ParamId> voiceIds {kHammerHardness, kHardnessPP, kHardnessMF, kHardnessFF, kFeltExponent, kHammerWear};
    MacroSpec voicing {"Hammer voicing",
                       {choice("Mellow (needled)", voiceIds, {0.55, 0.65, 0.8, 1.05, 2.3, 0.35}),
                        choice("Concert", voiceIds, {1.0, 0.8, 1.0, 1.3, 2.5, 0.2}),
                        choice("Bright (lacquered)", voiceIds, {1.9, 1.0, 1.25, 1.6, 2.8, 0.1}),
                        choice("Worn upright", voiceIds, {1.4, 0.9, 1.1, 1.2, 2.2, 0.8})}};
    auto micSetup = [](const char* name, std::vector<std::vector<double>> perMic) {
        // perMic: {on, type, x, y, z, az, el, pattern} for mics 1..3
        MacroChoice c;
        c.name = name;
        for (int m = 0; m < static_cast<int>(perMic.size()); ++m)
        {
            const auto& v = perMic[static_cast<size_t>(m)];
            const MicField f[] = {kMicEnabled, kMicType, kMicX, kMicY, kMicZ, kMicAzimuth, kMicElevation, kMicPattern};
            for (size_t i = 0; i < v.size(); ++i)
            {
                c.params.push_back(micParam(m, f[i]));
                c.values.push_back(v[i]);
            }
        }
        return c;
    };
    // Air mics in the setups are the multipole type (index 4, the default); contact setups keep their transducers
    MacroSpec micSetups {"Mic setup",
                         {micSetup("Close pair over the hammers", {{1, 4, -0.32, 0.10, 0.30, 0, -90, 0.5}, {1, 4, 0.32, 0.10, 0.32, 0, -90, 0.5}, {0, 4, 2.6, -0.2, 1.3, -90, -12, 1.0}}),
                          micSetup("Player's ears", {{1, 4, -0.09, -1.25, 0.55, 0, -20, 1.0}, {1, 4, 0.09, -1.25, 0.55, 0, -20, 1.0}, {0, 4, 2.6, -0.2, 1.3, -90, -12, 1.0}}),
                          micSetup("Audience, lid side (3 m)", {{1, 4, 3.0, -0.3, 1.5, -97, -12, 0.5}, {1, 4, 3.0, 0.5, 1.5, -83, -12, 0.5}, {1, 4, 7.0, 0.0, 3.0, -90, -15, 1.0}}),
                          micSetup("Under the board", {{1, 4, -0.35, 0.3, -0.45, 0, 90, 0.5}, {1, 4, 0.35, 0.3, -0.45, 0, 90, 0.5}, {0, 4, 2.6, -0.2, 1.3, -90, -12, 1.0}}),
                          micSetup("Contact transducers", {{1, 1, -0.3, 0.3, 0, 0, -90, 1.0}, {1, 1, 0.35, -0.1, 0, 0, -90, 1.0}, {1, 2, 0, 0, 0, 0, -90, 1.0}})}};

    // Every page is a stack of rows on a 12-column grid; the sections of a row add up to 12 columns (`width`), so
    // panels line up and share heights. A section's own `columns` is its item grid.
    auto at = [](LayoutSection s, int width, bool newRow = false) {
        s.width = width;
        s.newRow = newRow;
        return s;
    };
    auto span = [](LayoutItem i, int n) {
        i.span = n;
        return i;
    };

    // header -------------------------------------------------------------------------------
    L.header = {item(kMasterVolume, Widget::Knob), item(kSustainPedal, Widget::Knob), item(kSoftPedal, Widget::Knob),
                item(kSostenutoPedal, Widget::Toggle), readoutItem(kTelCpu, "DSP load")};
    L.footer = customItem("keyboard", 0, 1);

    // pages --------------------------------------------------------------------------------
    {
        LayoutPage p;
        p.title = "Instrument";
        p.sections.push_back(at(sec("Morphing", Accent::Hybrid, 6,
                                    {span(item(kExciterType, Widget::Menu), 2), span(item(kVibratorType, Widget::Menu), 2),
                                     span(item(kBodyType, Widget::Menu), 2), item(kLengthScale), item(kBoardScale), item(kHammerHardness),
                                     item(kStrikePoint), item(kBridgeCoupling), item(kTranspose)},
                                    "Swap the exciter, the vibrating element and the radiating body independently, then scale the structure."),
                                6, true));
        p.sections.push_back(at(sec("Touch", Accent::Hammer, 3,
                                    {item(kVelocityCurve), item(kVelocityMin), item(kVelocityMax), item(kLetOff), macroItem(voicing, 2)}),
                                3));
        p.sections.push_back(at(sec("Pedals", Accent::Damper, 3,
                                    {item(kSustainPedal), item(kSoftPedal), item(kSostenutoPedal, Widget::Toggle), item(kHalfPedalCurve),
                                     span(item(kSostenutoMode, Widget::Menu), 2)}),
                                3));
        p.sections.push_back(at(sec("Space & tuning", Accent::Air, 6,
                                    {macroItem(micSetups, 3), item(kLidAngle), item(kRoomMix), item(kRoomDecay), item(kMicWidth),
                                     item(kSympathetic), item(kA4), span(item(kTemperament, Widget::Menu), 3)}),
                                6, true));
        p.sections.push_back(at(sec("String at last note", Accent::String, 6,
                                    {readoutItem(kTelLastNote, "Note"), readoutItem(kTelLastFreq, "f1"), readoutItem(kTelLastB, "B x1e4"),
                                     readoutItem(kTelLastTension, "Tension"), readoutItem(kTelLastLength, "Length"), readoutItem(kTelLastT60, "T60"),
                                     readoutItem(kTelHammerSpeed, "Hammer"), readoutItem(kTelContactMs, "Contact"),
                                     readoutItem(kTelLowestBoardMode, "Board f1"), readoutItem(kTelBoardModes, "Board poles"),
                                     readoutItem(kTelDesignMs, "Solve ms"), readoutItem(kTelActiveModes, "Modes")},
                                    "Physical quantities the model derived for the most recently played key."),
                                6));
        L.pages.push_back(std::move(p));
    }
    {
        LayoutPage p;
        p.title = "Hammer & Action";
        p.sections.push_back(at(sec("Felt", Accent::Hammer, 8,
                                    {item(kHammerHardness), item(kFeltExponent), item(kExponentVelocity), item(kHysteresis), item(kHammerMass),
                                     item(kHammerWear), item(kFeltMemory), item(kFeltRecovery), item(kHardnessPP), item(kHardnessMF),
                                     item(kHardnessFF), macroItem(voicing, 3)}),
                                8, true));
        p.sections.push_back(at(sec("Exciter", Accent::Hybrid, 4, {span(item(kExciterType, Widget::Menu), 3), item(kEbowDrive)}), 4));
        p.sections.push_back(at(sec("Contact geometry", Accent::Hammer, 6,
                                    {item(kStrikePoint), item(kStrikeTilt), item(kContactWidth), item(kFlattening), item(kUnisonTilt), rowBreak(),
                                     customItem("string_diagram", 6, 2)}),
                                6, true));
        p.sections.push_back(at(sec("Action & keybed", Accent::Hammer, 6,
                                    {item(kVelocityMin), item(kVelocityMax), item(kLetOff), item(kKeyDip), item(kUnaCordaShift), rowBreak(),
                                     item(kImpactKnock), item(kHammerNoise), item(kHammerNoiseTone), item(kKeybedKnock), item(kKeybedHardness)}),
                                6));
        L.pages.push_back(std::move(p));
    }
    {
        LayoutPage p;
        p.title = "Strings";
        p.sections.push_back(at(sec("Wire", Accent::String, 6,
                                    {macroItem(wire, 3), item(kCoreDensity), item(kCoreYoungs), item(kCoreLoss), item(kDiameterScale),
                                     item(kAirDamping), item(kHfDamping)}),
                                6, true));
        p.sections.push_back(at(sec("Wound bass strings", Accent::String, 6,
                                    {macroItem(wrap, 3), item(kWoundBreak), item(kWrapRatio), item(kWrapDensity), item(kWrapFriction),
                                     item(kWrapStiffness)}),
                                6));
        p.sections.push_back(at(sec("Scale design", Accent::String, 6,
                                    {item(kScaleLength), item(kLengthScale), item(kBichordStart), item(kTrichordStart), item(kUnisonDetune),
                                     item(kPartialIrregularity), span(item(kUnisonCount, Widget::Menu), 3)}),
                                6, true));
        p.sections.push_back(at(sec("Vibration & coupling", Accent::String, 6,
                                    {item(kPolarization), item(kPolarizationDetune), item(kBridgeCoupling), item(kNonlinearity), item(kLongitudinal),
                                     rowBreak(), span(item(kVibratorType, Widget::Menu), 3)}),
                                6));
        p.sections.push_back(at(sec("Terminations & duplex", Accent::String, 12,
                                    {item(kAgraffeFriction), item(kAgraffePlay), item(kDuplexLevel), item(kDuplexRatio), item(kDuplexDamping)}),
                                12, true));
        L.pages.push_back(std::move(p));
    }
    {
        LayoutPage p;
        p.title = "Dampers & Pedals";
        p.sections.push_back(at(sec("Dampers", Accent::Damper, 6,
                                    {item(kDamperPosition), item(kDamperStrength), item(kDamperWidth), item(kDamperWear), item(kDamperTime),
                                     item(kDamperTopKey), span(item(kDamperGeometry, Widget::Menu), 3)}),
                                6, true));
        p.sections.push_back(at(sec("Pedals & resonance", Accent::Damper, 6,
                                    {item(kSustainPedal), item(kHalfPedalCurve), item(kSoftPedal), item(kSostenutoPedal, Widget::Toggle),
                                     span(item(kSostenutoMode, Widget::Menu), 2), item(kSympathetic), item(kCrossBleed), item(kPedalNoise),
                                     item(kReleaseNoise)}),
                                6));
        p.sections.push_back(at(sec("Prepared piano", Accent::Hybrid, 12,
                                    {span(item(kPrepType, Widget::Menu), 2), item(kPrepPosition), item(kPrepMass), item(kPrepDamping),
                                     item(kPrepRattle), item(kPrepAmount), rowBreak(), customItem("string_diagram", 12, 2)},
                                    "Paint the keys to prepare in the Tuning & Key maps page ('Prepared' curve)."),
                                12, true));
        L.pages.push_back(std::move(p));
    }
    {
        LayoutPage p;
        p.title = "Soundboard & Case";
        p.sections.push_back(at(sec("Soundboard wood", Accent::Body, 6,
                                    {macroItem(wood, 3), item(kBoardEL), item(kBoardER), item(kBoardG), item(kBoardDensity), item(kBoardLoss),
                                     item(kBoardThickness), item(kBoardTaper), item(kBoardScale)}),
                                6, true));
        p.sections.push_back(at(sec("Crown, ribs & bridge", Accent::Body, 6,
                                    {item(kCrownRadius), item(kDownbearing), item(kRibCount), item(kRibHeight), item(kRibWidth), item(kRibE),
                                     item(kBridgeMass), item(kBassBridge), item(kPinAngle), item(kBoardOutline), item(kBoardOverlap)}),
                                6));
        p.sections.push_back(at(sec("Rim & plate", Accent::Body, 6,
                                    {macroItem(rim, 3), item(kRimRigidity), item(kRimAbsorption), macroItem(plate, 3), item(kPlateRing),
                                     item(kPlateFreq), item(kPlateQ)}),
                                6, true));
        p.sections.push_back(at(sec("Air, lid & floor", Accent::Air, 6,
                                    {item(kCavityVolume), item(kCavityLevel), item(kLidAngle), item(kLidReflect), item(kFloorHeight),
                                     item(kLidRemoved, Widget::Toggle), span(item(kFloorMaterial, Widget::Menu), 3),
                                     span(item(kBodyType, Widget::Menu), 3)}),
                                6));
        L.pages.push_back(std::move(p));
    }
    {
        LayoutPage p;
        p.title = "Mics & Room";
        p.sections.push_back(at(sec("Microphones", Accent::Air, 7,
                                    {customItem("mic_placement", 7, 3), macroItem(micSetups, 3), item(kMicAlign, Widget::Toggle),
                                     span(item(kMicWidth, Widget::Value), 3)},
                                    "Drag mics in the plan / side views; wheel zooms, dragging empty space pans. Positions scale with "
                                    "the soundboard. Align removes the common delay of the air mics."),
                                7, true));
        {
            std::vector<LayoutItem> room {item(kRoomMix), item(kRoomSize), item(kRoomDecay), item(kRoomDamping), item(kRoomPredelay),
                                          span(item(kRoomOutput, Widget::Menu), 3), rowBreak(), customItem("mode_eq", 8, 2),
                                          span(item(kBodyEqQ, Widget::Value), 4), span(meterItem(kTelRoomPeak), 4)};
            p.sections.push_back(at(sec("Room & body EQ", Accent::Air, 8, std::move(room),
                                        "Room return (fed by every mic; route it to its own output to process it separately), and "
                                        "eight EQ bands that sit on the body's strongest mode in each octave and follow it when the "
                                        "soundboard changes."),
                                    5));
        }
        // one channel strip per microphone
        for (int m = 0; m < kNumMics; ++m)
        {
            const std::string t = "Mic " + std::to_string(m + 1);
            LayoutItem type = item(micParam(m, kMicType), Widget::Menu);
            type.span = 1;
            type.caption = false;
            LayoutSection s = sec(t.c_str(), Accent::Air, 2,
                                  {item(micParam(m, kMicEnabled), Widget::Toggle), type, item(micParam(m, kMicX)), item(micParam(m, kMicY)),
                                   item(micParam(m, kMicZ)), item(micParam(m, kMicAzimuth)), item(micParam(m, kMicElevation)),
                                   item(micParam(m, kMicProximity)), span(item(micParam(m, kMicPattern), Widget::Menu), 2),
                                   item(micParam(m, kMicAirAbsorb)), item(micParam(m, kMicPan)), item(micParam(m, kMicGain)),
                                   meterItem(kTelMicPeak0 + m, 1), span(item(micParam(m, kMicOutput), Widget::Menu), 2)});
            s.style = SectionStyle::Strip;
            p.sections.push_back(at(std::move(s), 3, m == 0));
        }
        L.pages.push_back(std::move(p));
    }
    {
        LayoutPage p;
        p.title = "Tuning & Key maps";
        p.sections.push_back(at(sec("Tuning", Accent::Tuning, 8,
                                    {item(kA4), span(item(kTemperament, Widget::Menu), 2), span(item(kTemperamentRoot, Widget::Menu), 1),
                                     item(kStretch), span(item(kOctaveType, Widget::Menu), 2), item(kTuningSource, Widget::Menu),
                                     customItem("scala_loader", 6, 1)}),
                                8, true));
        p.sections.push_back(at(sec("Hybrid input", Accent::Hybrid, 4, {item(kExtGain), span(item(kExtRoute, Widget::Menu), 3)}), 4));
        p.sections.push_back(at(sec("Per-key maps", Accent::Tuning, 12, {customItem("keymap_editor", 12, 4)},
                                    "Draw per-key curves: tuning offsets, regulation, voicing, damper strength, preparation."),
                                12, true));
        L.pages.push_back(std::move(p));
    }

    // system settings (the editor adds its own interface preferences and the About page) ----------
    L.settings.push_back(at(sec("Performance", Accent::Default, 8,
                                {span(item(kSysInternalRate, Widget::Menu), 2), span(item(kQuality, Widget::Menu), 2),
                                 span(item(kSysDetail, Widget::Menu), 2), span(item(kSysBoardPoles, Widget::Menu), 2),
                                 span(item(kSysThreads, Widget::Menu), 2), item(kSysPolyphony), item(kSympModes), span(readoutItem(kTelCpu, "DSP load"), 2),
                                 span(readoutItem(kTelInternalRate, "Engine rate"), 2), span(readoutItem(kTelLatency, "Latency"), 2),
                                 span(readoutItem(kTelActiveModes, "Active modes"), 2), span(readoutItem(kTelActiveKeys, "Sounding keys"), 2)},
                                "Saved with every preset and project (they change the sound slightly)."),
                            12));
    L.settings.push_back(at(sec("MIDI controllers", Accent::Default, 8, {customItem("midi_map", 8, 4)},
                                "Controllers mapped to parameters, saved with the preset / project. Learn: pick a parameter, then move "
                                "a knob or pedal on your controller."),
                            12));
    L.helpLines = {
        "LUH PIANO  -  physically modelled piano",
        "",
        "Playing",
        "  The keyboard at the bottom plays the instrument (click / drag; vertical position = velocity).",
        "  Key colours show each string's live energy; a lighter frame marks undamped strings.",
        "  MIDI: CC64 sustain (half-pedal aware), CC66 middle pedal, CC67 una corda; remap or learn in Settings > MIDI.",
        "",
        "Controls",
        "  Drag knobs vertically (Shift = fine), mouse wheel to nudge, double-click to reset.",
        "  Value fields: drag left/right (Ctrl = fine), Shift-click resets, double-click to type with units:",
        "  '35 cm', '2 kHz', '900 MPa', 'C#3', '-6 dB'.",
        "  Mics & Room: wheel zooms the mic views, drag empty space to pan, the reset button restores the view.",
        "  Each mic and the room can play on its own output (enable the plugin's extra outputs in the host).",
        "  Menus marked with a diamond are macros: they set several physical parameters at once.",
        "  The gear opens the settings: performance, MIDI mapping, look and the About page.",
        "",
        "Physics",
        "  Every string is a sum of exact modes of a stiff string (or bar/tine): positions of hammer, damper and",
        "  preparations are projections onto mode shapes, so harmonics appear and vanish exactly as on the instrument.",
        "  Structural changes re-solve the model on a worker thread; notes keep ringing through the change.",
        "",
        "Click anywhere to close.",
    };
}

// ---------------------------------------------------------------------------------------------
void declarePresets(PluginDescriptor& d)
{
    auto preset = [&](const char* name, const char* cat, std::vector<PresetSpec::Value> v, std::vector<PresetSpec::Prop> props = {}) {
        PresetSpec p;
        p.name = name;
        p.category = cat;
        p.values = std::move(v);
        p.properties = std::move(props);
        d.presets.push_back(std::move(p));
    };
    preset("Concert Grand", "Piano", {});
    preset("Studio Upright", "Piano",
           {{"string.max_length", 1.25}, {"board.scale", 0.55}, {"lid.angle", 0}, {"cavity.volume", 0.25}, {"hammer.hardness", 1.25},
            {"string.bridge_coupling", 1.4}, {"room.mix", 0.1}, {"room.size", 6}, {"room.decay", 0.7}, {"mic1.y", -0.27}, {"mic2.y", -0.27},
            {"mic1.z", 0.81}, {"mic2.z", 0.81}, {"string.wound_break", 50}, {"hammer.wear", 0.5}, {"rim.rigidity", 0.5}});
    preset("Felt Piano", "Piano",
           {{"hammer.hardness", 0.3}, {"hammer.hardness_ff", 0.9}, {"string.hf_damping", 2.5}, {"action.hammer_noise", -38}, {"action.keybed", -20},
            {"pedal.noise", -22}, {"key.release_noise", -26}, {"room.mix", 0.28}, {"mic1.z", 0.2}, {"mic2.z", 0.2}, {"hammer.width", 18},
            {"hammer.hysteresis", 160}, {"action.vel_max", 3.5}, {"global.volume", -10}});
    preset("Bright Pop Grand", "Piano",
           {{"hammer.hardness", 1.9}, {"hammer.hardness_ff", 1.6}, {"hammer.exponent", 2.8}, {"mic1.z", 0.22}, {"mic2.z", 0.22},
            {"room.mix", 0.08}, {"string.longitudinal", -12}});
    preset("Historical Werckmeister", "Piano",
           {{"tuning.temperament", 1}, {"tuning.a4", 415}, {"hammer.hardness", 0.7}, {"string.max_length", 1.7}, {"board.thickness", 7.5},
            {"string.unison_detune", 1.6}, {"room.decay", 2.4}});
    {
        std::vector<float> prep(128, 0.0f);
        for (int n = 48; n <= 84; ++n) prep[static_cast<size_t>(n)] = (n % 3 == 0) ? 1.0f : (n % 3 == 1 ? 0.6f : 0.0f);
        preset("Prepared (Bolts & Screws)", "Prepared",
               {{"prep.type", 3}, {"prep.position", 0.27}, {"prep.mass", 9}, {"prep.rattle", 0.55}, {"room.mix", 0.22}},
               {{kPropPrep, encodeKeyCurve(prep, 0.0f)}});
        std::vector<float> rub(128, 0.0f);
        for (int n = 36; n <= 96; ++n) rub[static_cast<size_t>(n)] = 1.0f;
        preset("Prepared (Rubber Mutes)", "Prepared", {{"prep.type", 0}, {"prep.position", 0.2}, {"prep.mass", 2}, {"prep.damping", 3}},
               {{kPropPrep, encodeKeyCurve(rub, 0.0f)}});
    }
    preset("Flageolet Dampers", "Experimental",
           {{"damper.position", 0.5}, {"damper.width", 3}, {"damper.strength", 4}, {"damper.wear", 0}, {"room.mix", 0.3}, {"room.decay", 3.5}});
    preset("Harpsichord Hybrid", "Hybrid",
           {{"exciter.type", 3}, {"hammer.hardness", 2.0}, {"string.core_density", 8500}, {"string.core_E", 100}, {"string.core_loss", 9e-4},
            {"string.diameter", 0.45}, {"string.unison_count", 2}, {"string.max_length", 1.9}, {"board.thickness", 3.5}, {"board.scale", 0.6},
            {"ribs.count", 6}, {"damper.strength", 3}, {"damper.top_key", 109}, {"hammer.strike_point", 0.1}, {"string.wound_break", 21},
            {"action.hammer_noise", -30}, {"room.mix", 0.25}});
    preset("Marimba Hybrid", "Hybrid",
           {{"exciter.type", 1}, {"string.vibrator", 1}, {"body.type", 1}, {"damper.top_key", 21}, {"hammer.strike_point", 0.5},
            {"hammer.hardness", 0.6}, {"string.core_loss", 4e-3}, {"string.air_damping", 1.5}, {"pedal.sustain", 0}, {"room.mix", 0.25},
            {"string.longitudinal", -60}, {"string.duplex_level", 0}});
    preset("Tine Electric", "Hybrid",
           {{"exciter.type", 2}, {"string.vibrator", 2}, {"body.type", 2}, {"hammer.strike_point", 0.05}, {"string.core_loss", 1.5e-4},
            {"mic1.type", 2}, {"mic1.pan", -0.4}, {"mic2.pan", 0.4}, {"mic2.z", 0.15}, {"mic2.gain", 12}, {"room.mix", 0.12}, {"string.longitudinal", -60}, {"plate.ring", -60}});
    preset("Giant (20 m strings)", "Experimental",
           {{"string.length_scale", 8}, {"string.max_length", 3}, {"board.scale", 8}, {"room.size", 40}, {"room.decay", 5}, {"room.mix", 0.35},
            {"mic1.z", 0.35}, {"mic2.z", 0.35}, {"mic1.x", -0.42}, {"mic2.x", 0.42}});
    preset("Toy Piano", "Experimental",
           {{"exciter.type", 1}, {"string.vibrator", 2}, {"string.length_scale", 0.15}, {"board.scale", 0.06}, {"board.thickness", 4},
            {"hammer.hardness", 3}, {"damper.top_key", 21}, {"room.mix", 0.1}, {"body.type", 0}, {"mic1.z", 0.41}, {"mic2.z", 0.41},
            {"mic1.gain", 12}, {"mic2.gain", 12}, {"global.volume", 0}});
    preset("E-Bow Drones", "Experimental",
           {{"exciter.type", 4}, {"exciter.ebow", 0.6}, {"pedal.sustain", 1}, {"sympathetic.amount", 1.6}, {"room.mix", 0.4}, {"room.decay", 6}});
    preset("Carbon Soundboard", "Experimental",
           {{"board.E_L", 70}, {"board.E_R", 5}, {"board.G_LR", 3.5}, {"board.density", 1500}, {"board.loss", 0.004}, {"board.thickness", 4}});
}

PluginDescriptor buildDescriptor()
{
    PluginDescriptor d;
    d.name = "Luh Piano";
    d.vendor = "Luke Faez";
    d.version = "0.2.0";
    d.url = "https://lukefaez.com";
    d.email = "";
    d.description = "Physically modelled piano: modal stiff strings, nonlinear felt hammers, orthotropic soundboard, multi-mic room.";
    d.license = "GPL-3.0-or-later";
    // campaign tags let the site's analytics count visits from the plugin without the plugin sending anything itself
    d.donateUrl = "https://lukefaez.com/donate?utm_source=luh-piano&utm_medium=plugin&utm_campaign=support";
    d.aboutLines = {
        "Luh Piano is a physically modelled piano: every string, hammer, damper, the soundboard, the case and the",
        "microphones are simulated from their physics - nothing is sampled.",
        "",
        "Free software under the GNU General Public License, version 3 or later. You may use it for anything,",
        "including commercial music, and share or modify it under the same licence. It comes with no warranty.",
        "",
        "Made by Luke Faez. If it is useful to you, an optional contribution keeps it going; it unlocks nothing and",
        "the plugin never sends any data anywhere.",
        "",
        "Built with the Steinberg VST3 SDK (MIT licence) and VSTGUI (BSD licence). VST is a trademark of Steinberg",
        "Media Technologies GmbH.",
    };
    d.audioInputChannels = 2; // external excitation (sidechain)
    d.audioOutputChannels = 2;
    for (int a = 0; a < kNumAuxOutputs; ++a) d.auxOutputs.push_back({auxName(a), 2});
    d.keyLow = kLowestNote;
    d.keyHigh = kLowestNote + kNumKeys - 1;
    Builder b {d};
    declareParams(b);
    declareProperties(d);
    declareTelemetry(d);
    declareLayout(d);
    declarePresets(d);
    return d;
}

} // namespace

const PluginDescriptor& pianoDescriptor()
{
    static const PluginDescriptor d = buildDescriptor();
    return d;
}

} // namespace sim::dsp
