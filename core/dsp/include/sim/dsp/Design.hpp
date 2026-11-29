// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - the physical "design": every coefficient the realtime engine needs, solved from the
// parameters off the audio thread (DesignWorker) and swapped in atomically. Immutable once built.
#pragma once

#include "sim/dsp/Physics.hpp"
#include "sim/dsp/Tuning.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sim::dsp {

/** Per-string modal bank. Arrays have 2*stride entries: [vertical polarization | horizontal]. */
struct StringBank
{
    int modes = 0;  ///< modes per polarization
    int stride = 0; ///< modes rounded up to a multiple of 8 (SIMD); padding has zero gains
    std::vector<float> cosw, sinw;  ///< per-sample rotation of each mode
    std::vector<float> omega;       ///< rad/s (tension modulation)
    std::vector<float> sigma;       ///< free decay rate (1/s)
    std::vector<float> sigmaDamp;   ///< extra decay with the damper fully down (1/s)
    std::vector<float> in;          ///< impulse gain per newton of hammer force (narrow contact), horizontal scaled
    std::vector<float> inWide;      ///< same for the fully flattened felt footprint
    std::vector<float> disp;        ///< contact-patch-averaged mode shape (vertical only)
    std::vector<float> dispWide;
    std::vector<float> out;         ///< bridge force (N) per metre of modal amplitude
    std::vector<float> nlw;         ///< tension modulation weight: dT/T = sum nlw |z|^2
    std::vector<float> prep;        ///< mode shape at the preparation (vertical only)
    std::vector<float> prepIn;      ///< impulse gain per newton applied at the preparation (vertical only)
    /// Unison coupling through the bridge (Weinreich): sqrt(T sigma_bridge) x vertical component per mode. The
    /// engine applies z_i -= w_i sum_{j != i} w_j z_j each sample, so the in-phase unison mode is damped N-fold
    /// (prompt sound) and the out-of-phase modes keep only their own losses (aftersound).
    std::vector<float> bridgeW;
    std::vector<float> sigmaB;      ///< the bridge share of sigma (1/s), per mode
    float tension = 0, length = 0, mu = 0, B = 0, p1 = 0;
};

struct HammerDesign
{
    Exciter type = Exciter::FeltHammer;
    float mass = 0.008f;    ///< kg
    float K = 1e9f;         ///< N / m^p
    float p = 2.5f;
    float alphaOverT = 0;   ///< hysteresis time constant / sample period
    float offset[kMaxStrings] {};  ///< unison alignment (m): later contact for positive offsets
    float horizontal[kMaxStrings] {};
    float contactWidth = 0; ///< m
    float flatten = 0;      ///< widening per metre of compression (fraction of the wide patch)
};

struct SympBank
{
    int modes = 0, stride = 0;
    std::vector<float> cosw, sinw, sigma, sigmaDamp;
    std::vector<float> in;  ///< impulse gain per (m/s^2) of bridge acceleration
    std::vector<float> out; ///< bridge force per metre (all unison strings together)
    /// Bridge loading. Open strings resonating at the same frequency share the bridge motion: each one's back-force
    /// cancels part of it (a single resonator removes the share N sigma_b / (N sigma_b + sigma_rest) at resonance;
    /// together v -> v / (1 + sum lambda_r), lambda_r = N sigma_b,r / sigma_rest,r x frequency overlap). Without it
    /// every coincident open string drew as if alone (ten strings at the octave: +25 dB over the source partial).
    /// The engine divides each mode's drive by 1 + sum over its neighbours (other keys) of
    /// nbW x loadNum / (restSigma + engage x sigmaDamp) of the neighbour mode.
    std::vector<float> loadNum;   ///< N sigma_bridge of this mode (all unison strings)
    std::vector<float> restSigma; ///< its other losses without the damper (1/s)
    std::vector<int> nbBegin;     ///< per mode (modes + 1): range into nbKey / nbMode / nbW
    std::vector<int16_t> nbKey, nbMode;
    std::vector<float> nbW;       ///< frequency overlap 1 / (1 + (dw / (s_j + s_r))^2)
};

struct KeyDesign
{
    int note = 60;
    int strings = 3;
    bool hasDamper = true;
    int segment = 0;
    float p1 = 440.0f; ///< first partial (Hz)
    float B = 0;
    float gain = 1.0f;
    float t60 = 0;     ///< free decay time of the first partial (s), for display
    StringBank str[kMaxStrings];
    HammerDesign hammer;
    SympBank symp;
    /// Longitudinal modes (Bank & Sujbert 2005). Mode k (shape sin(k pi x/L), f = k c_L / 2L) is driven by the
    /// k-th spatial component of the squared slope, G_k = -EA k pi^3 / (4 L^2) sum n (n+k) q_n q_{n+k}
    /// (+ sum-index terms far below resonance). Only the transverse pairs whose sum frequency lies near the mode's
    /// resonance matter, so each mode reads a short window of pairs. Bridge force EA (k pi / L) (-1)^k xi_k.
    int longModes = 0;
    int longK[kMaxLong] {};     ///< spatial index k of each computed longitudinal mode
    float longCos[kMaxLong] {}, longSin[kMaxLong] {}, longDecay[kMaxLong] {};
    float longIn[kMaxLong] {};  ///< impulse per unit pair sum: T * (-EA k pi^3 / 4L^2) / (M_L omega_k)
    float longOut[kMaxLong] {}; ///< bridge force per metre of longitudinal modal amplitude
    int longPair0[kMaxLong] {}; ///< first transverse index n (0-based) of the pair window (n, n+k)
    int longPairCount[kMaxLong] {};
    float longPairW[kMaxLong][kLongPairs] {}; ///< n (n+k) per pair
    float longDrive = 0;   ///< EA/2 / T^2 scaling: direct in-plane force per (bridge force)^2
    /// Impact transient. The modal sum misses the quasi-static bridge reaction of the partials above the band
    /// limit; the hammer force feeds it directly (per newton of contact force). The agraffe end takes (1 - xi) of
    /// the force into the frame.
    float strikeResidual = 0;
    float agraffeShare = 0;
    // duplex segment resonator driven by the bridge force
    float duplexCos = 1, duplexSin = 0, duplexDecay = 0;
    // tuned tube (marimba resonator) on the radiated output
    float tubeCos = 1, tubeSin = 0, tubeDecay = 0;
    // preparation (rattle)
    float prepAmount = 0;
    float prepGap = 0;      ///< m
    float prepStiff = 0;    ///< N/m when in contact
    float playGap = 0;      ///< agraffe play gap (m), 0 = none
    float playStiff = 0;
    // damper
    float damperScale = 1;
};

/** Soundboard as a dense set of fixed, shared poles (Bank's fixed-pole parallel filter, as in his real-time modal
 *  piano). The poles are log-spaced and damped at least as much as their spacing, so neighbours overlap (no deep
 *  notches between sparse modes, no reverb-like ring-up). Every physical plate mode (hundreds, up to the band
 *  limit) is projected onto the poles around its frequency with its mobility power preserved: pole k is a
 *  "super-mode" with shape Phi_k = sum_j sqrt(kappa_kj sigma_k / sigma_j) phi_j, kappa = a log-frequency kernel
 *  at least as wide as the local physical mode spacing. Shapes stay consistent between the bridge segments and
 *  the radiating surface (reciprocal, spatially decorrelated mics). */
struct BoardDesign
{
    int modes = 0, stride = 0; ///< poles
    int lowPoles = 0;          ///< the first lowPoles poles are resolved physical modes (exact shapes), then the grid
    std::vector<float> cosw, sinw, omega, sigma;
    float width = 1.45f, length = 1.8f;
    std::array<std::vector<float>, kNumSegments> segIn;  ///< impulse gain per newton at each bridge segment
    std::array<std::vector<float>, kNumSegments> segPhi; ///< pole shape at each segment
    std::vector<float> volume; ///< pole volume velocity weight (drives the air cavity)
    // physical plate modes and their projection onto the poles (CSR): pole mapPole[i] gets mapCoef[i] phi_j for
    // i in [physBegin[j], physBegin[j+1]). The engine evaluates mic weights from these (mic positions are live).
    std::vector<int16_t> physM, physN;
    std::vector<float> physOmega, physSigma;
    std::vector<float> physRad; ///< sqrt of the radiation efficiency of each physical mode (0..1)
    /// net-volume moment a non-rectangular outline gives a mode the rectangle leaves without one (odd-even, even-even),
    /// in the units of the monopole moment of the separable integrals (odd-odd: (4 / m pi)(4 / n pi)); 0 for odd-odd
    std::vector<float> physMono;
    std::vector<int> physBegin;
    std::vector<int16_t> mapPole;
    std::vector<float> mapCoef;
    float segX[kNumSegments] {}, segY[kNumSegments] {};
    float lowest = 0;
    float eqHz[kBodyEqBands] {}; ///< body EQ band centres: the most prominent physical mode of each octave region
    // iron plate / frame: old "chime" (ad-hoc |F| F drive) and the physical frame modes driven by the hammer reaction
    float plateCos[kNumPlateModes] {}, plateSin[kNumPlateModes] {}, plateDecay[kNumPlateModes] {}, plateGain[kNumPlateModes] {};
    float frameIn[kNumPlateModes] {};  ///< velocity per newton-sample of force at the capo / action (T phi / M_modal)
    float frameRad[kNumPlateModes] {}; ///< radiated pressure at 1 m per m/s of modal velocity (Pa s/m)
    // air cavity
    float cavityW = 0, cavityQ = 6;
    float cavityVolume = 0.6f;
    float yinf = 1e-3f; ///< infinite-plate point admittance (s/kg) incl. bridge stiffening
    float massPerArea = 4.0f; ///< kg/m^2 incl. ribs (mass law of the direct bridge field)
    float gridHz = 200.0f;    ///< where the resolved low modes end and the pole grid begins
    float coincidenceHz = 1500.0f; ///< bending wave speed = speed of sound
    /// Direct bridge field above coincidence relative to the mass law: the free bending wave around a point drive radiates
    /// sqrt(Y_inf eta_rad / (eta_rad + eta) * 12 pi c m''^2 / rho0) times the mass-law pressure (radiated power ratio)
    float directShelf = 8.0f;
};

struct DesignInput
{
    std::vector<double> values;      ///< dense parameter values (registry order)
    std::vector<float> keymaps[7];   ///< detune, gain, strike, hardness, damper, prep, unison (128 each)
    std::string scl, kbm;
    double sampleRate = 48000.0;
};

struct PianoDesign
{
    uint64_t generation = 0;
    double sampleRate = 48000.0;
    double solveMs = 0;
    std::array<KeyDesign, kNumKeys> keys;
    BoardDesign board;
};

/** Index of keymaps in DesignInput::keymaps. */
enum KeyMap : int
{
    kMapDetune,
    kMapGain,
    kMapStrike,
    kMapHardness,
    kMapDamper,
    kMapPrep,
    kMapUnison,
    kNumKeyMaps
};

/** Solves the whole instrument. Pure function of its input (deterministic). */
void buildDesign(const DesignInput& in, PianoDesign& out);

/** Fast id -> dense index table for the piano descriptor (built once). */
const int16_t* paramIndexTable();
inline double pv(const std::vector<double>& v, uint32_t id) { return v[static_cast<size_t>(paramIndexTable()[id])]; }

} // namespace sim::dsp
