// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - parameter identifiers of the piano engine.
//
// Ids and keys are part of saved-state compatibility: add new ones, never renumber or rename.
// Only the engine (and tests) include this file; adapters and the GUI work from the descriptor.
#pragma once

#include "sim/model/Param.hpp"

namespace sim::dsp {

enum Param : ParamId
{
    // global
    kBypass = 99,
    kMasterVolume = 100,
    kVelocityCurve = 101,
    kQuality = 102,
    kTranspose = 103,

    // exciter / hammer / action
    kExciterType = 200,
    kHammerHardness = 201,
    kHardnessPP = 202,
    kHardnessMF = 203,
    kHardnessFF = 204,
    kFeltExponent = 205,
    kExponentVelocity = 206,
    kHammerMass = 207,
    kHysteresis = 208,
    kFeltMemory = 209,
    kFeltRecovery = 210,
    kStrikePoint = 211,
    kStrikeTilt = 212,
    kContactWidth = 213,
    kFlattening = 214,
    kUnisonTilt = 215,
    kHammerWear = 216,
    kVelocityMin = 217,
    kVelocityMax = 218,
    kLetOff = 219,
    kHammerNoise = 220,
    kHammerNoiseTone = 221,
    kKeybedKnock = 222,
    kKeybedHardness = 223,
    kKeyDip = 224,
    kUnaCordaShift = 225,
    kEbowDrive = 226,
    kImpactKnock = 227,

    // strings
    kCoreDensity = 300,
    kCoreYoungs = 301,
    kCoreLoss = 302,
    kDiameterScale = 303,
    kLengthScale = 304,
    kScaleLength = 305,
    kWoundBreak = 306,
    kWrapDensity = 307,
    kWrapRatio = 308,
    kWrapFriction = 309,
    kUnisonDetune = 310,
    kUnisonCount = 311,
    kBichordStart = 312,
    kTrichordStart = 313,
    kPolarization = 314,
    kPolarizationDetune = 315,
    kAirDamping = 316,
    kHfDamping = 317,
    kBridgeCoupling = 318,
    kNonlinearity = 319,
    kLongitudinal = 320,
    kAgraffeFriction = 321,
    kAgraffePlay = 322,
    kDuplexLevel = 323,
    kDuplexRatio = 324,
    kDuplexDamping = 325,
    kVibratorType = 326,
    kWrapStiffness = 327,
    kPartialIrregularity = 328,

    // dampers, pedals, sympathetic
    kDamperPosition = 400,
    kDamperStrength = 401,
    kDamperWidth = 402,
    kDamperWear = 403,
    kDamperTime = 404,
    kDamperTopKey = 405,
    kDamperGeometry = 406,
    kSustainPedal = 407,
    kSostenutoPedal = 408,
    kSoftPedal = 409,
    kHalfPedalCurve = 410,
    kSostenutoMode = 411,
    kPedalNoise = 412,
    kReleaseNoise = 413,
    kSympathetic = 414,
    kSympModes = 415,
    kCrossBleed = 416,

    // prepared piano
    kPrepType = 500,
    kPrepPosition = 501,
    kPrepMass = 502,
    kPrepDamping = 503,
    kPrepRattle = 504,
    kPrepAmount = 505,

    // soundboard + bridge
    kBoardEL = 600,
    kBoardER = 601,
    kBoardG = 602,
    kBoardDensity = 603,
    kBoardLoss = 604,
    kBoardThickness = 605,
    kBoardTaper = 606,
    kBoardScale = 607,
    kCrownRadius = 608,
    kDownbearing = 609,
    kRibCount = 610,
    kRibHeight = 611,
    kRibWidth = 612,
    kRibE = 613,
    kBridgeMass = 614,
    kBassBridge = 615,
    kPinAngle = 616,
    kBoardOutline = 617, ///< outline irregularity: net volume of the modes a rectangle leaves without one
    kBoardOverlap = 618, ///< scale of the minimum modal overlap (bridge admittance, resolved low modes)

    // case, plate, air, lid, floor
    kRimRigidity = 700,
    kRimAbsorption = 701,
    kPlateRing = 702,
    kPlateFreq = 703,
    kPlateQ = 704,
    kCavityVolume = 705,
    kCavityLevel = 706,
    kLidAngle = 707,
    kLidRemoved = 708,
    kLidReflect = 709,
    kFloorMaterial = 710,
    kFloorHeight = 711,
    kBodyDiffuse = 712,
    kBodyType = 713,

    // microphones: kMicBase + 20 * mic + field
    kMicBase = 800,
    kMicAlign = 880,
    kMicWidth = 881,

    // room
    kRoomMix = 900,
    kRoomSize = 901,
    kRoomDecay = 902,
    kRoomDamping = 903,
    kRoomPredelay = 904,
    kRoomOutput = 905, ///< output bus of the room return (0 = main, 1.. = aux)

    // tuning
    kA4 = 1000,
    kTemperament = 1001,
    kTemperamentRoot = 1002,
    kStretch = 1003,
    kOctaveType = 1004,
    kTuningSource = 1005,

    // hybrid / external drive
    kExtGain = 1100,
    kExtRoute = 1101,

    // Legacy output EQ (shelves + 6 peaks). Replaced by the body EQ below; still registered (hidden, not processed)
    // so saved states and automation keep loading.
    kEqLowFreq = 1150,
    kEqLowGain = 1151,
    kEqPeak1Freq = 1152,
    kEqPeak1Gain = 1153,
    kEqPeak1Q = 1154,
    kEqPeak2Freq = 1155,
    kEqPeak2Gain = 1156,
    kEqPeak2Q = 1157,
    kEqHighFreq = 1158,
    kEqHighGain = 1159,
    // further peaking bands: kEqPeakBase + 3 * band + {0 freq, 1 gain, 2 Q}, bands 3..6 (body / room matching)
    kEqPeakBase = 1160, // .. 1171

    // body EQ: kBodyEqBands peaking bands whose centres follow the body's most prominent modes (BoardDesign::eqHz)
    kBodyEqGainBase = 1180, // .. 1187
    kBodyEqQ = 1188,

    // system settings (performance; kParamSystem)
    kSysInternalRate = 1300, ///< internal sample-rate cap (applied at prepare)
    kSysPolyphony = 1301,    ///< max sounding keys (quietest released key is faded out)
    kSysDetail = 1302,       ///< audibility thresholds for partial culling / voice shutdown
    kSysBoardPoles = 1303,   ///< soundboard pole count (0 = from the model richness)
    kSysThreads = 1304,      ///< threads for the struck strings (item i = i + 1 threads; applied at prepare)

    kMaxParamId = 1400
};

/// kSysInternalRate items: the engine runs at min(host rate, cap) and is resampled to the host rate.
inline constexpr double kInternalRateCaps[] = {0.0, 96000.0, 48000.0, 44100.0, 32000.0}; // 0 = same as host

/// kSysDetail items: bridge-force threshold below which an 8-partial block stops being computed, and the key level
/// below which a free-ringing key shuts down. "Balanced" is the calibrated default.
struct DetailLevel
{
    float cullForce, silentLevel;
};
inline constexpr DetailLevel kDetailLevels[] = {{2e-10f, 5e-8f}, {2e-9f, 2e-7f}, {1e-8f, 6e-7f}, {4e-8f, 2e-6f}};

enum MicField : ParamId
{
    kMicEnabled = 0,
    kMicType = 1,
    kMicX = 2,
    kMicY = 3,
    kMicZ = 4,
    kMicAzimuth = 5,
    kMicElevation = 6,
    kMicPattern = 7,
    kMicGain = 8,
    kMicPan = 9,
    kMicOutput = 10, ///< output bus (0 = main, 1.. = aux); not part of the geometry cache
    kMicProximity = 11, ///< Air (modal): near-field / proximity bass boost of the gradient part
    kMicAirAbsorb = 12, ///< Air (modal): distance HF air absorption multiplier
};
constexpr int kNumMicFields = 13;

constexpr ParamId micParam(int mic, MicField f) { return kMicBase + 20u * static_cast<ParamId>(mic) + f; }

/// Output buses: main + one aux stereo pair per mic and one for the room, so every source can go out separately.
constexpr int kNumAuxOutputs = 5;
constexpr int kNumOutputBuses = 1 + kNumAuxOutputs;

enum class MicType : int
{
    Air,          ///< "Air (image paths)": mode shapes under the mic + direct / lid / floor image paths
    ContactBoard,
    ContactBridge,
    ContactPlate,
    AirModal ///< "Air (multipole)", the default: board motion on 6 multipoles at the board centre, one path (no combing)
};
constexpr bool isAirMic(int type) { return type == static_cast<int>(MicType::Air) || type == static_cast<int>(MicType::AirModal); }

// telemetry slots (declared to the GUI by the descriptor)
enum TelemetrySlot : int
{
    kTelCpu = 0,
    kTelActiveKeys = 1,
    kTelActiveModes = 2,
    kTelSustain = 3,
    kTelSoft = 4,
    kTelPeakL = 5,
    kTelPeakR = 6,
    kTelBoardModes = 7,
    kTelLastFreq = 8,
    kTelLastB = 9,
    kTelLastTension = 10,
    kTelLastT60 = 11,
    kTelGeneration = 12,
    kTelSostenuto = 13,
    kTelHammerSpeed = 14,
    kTelContactMs = 15,
    kTelMicPeak0 = 16, // .. 19
    kTelLowestBoardMode = 20,
    kTelLastLength = 21,
    kTelLastNote = 22,
    kTelDesignMs = 23,
    kTelRoomPeak = 24,
    kTelLastCC = 25,      ///< last MIDI controller number received (-1 = none yet), for MIDI learn
    kTelLastCCValue = 26, ///< its value 0..1
    kTelInternalRate = 27, ///< kHz the engine runs at
    kTelLatency = 28,      ///< ms of resampling latency
    kTelBodyEqHz0 = 29,    ///< .. 36: body EQ band centres (Hz)
};

// property keys
inline constexpr const char* kPropDetune = "keymap.detune";
inline constexpr const char* kPropGain = "keymap.gain";
inline constexpr const char* kPropStrike = "keymap.strike";
inline constexpr const char* kPropHardness = "keymap.hardness";
inline constexpr const char* kPropDamper = "keymap.damper";
inline constexpr const char* kPropPrep = "keymap.prep";
inline constexpr const char* kPropUnison = "keymap.unison";
inline constexpr const char* kPropScl = "tuning.scl";
inline constexpr const char* kPropKbm = "tuning.kbm";
inline constexpr const char* kPropMidiMap = "midi.map"; ///< MIDI controller -> parameter map (sim/model/MidiMap.hpp)

} // namespace sim::dsp
