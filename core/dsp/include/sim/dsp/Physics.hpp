// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - closed-form physics used by the model designer. Pure functions, unit tested.
//
// Conventions: SI units everywhere (m, kg, s, N, Pa). Key index k = MIDI note - 21 (A0 = 0 .. C8 = 87).
#pragma once

#include <cmath>
#include <cstdint>

namespace sim::dsp {

constexpr int kLowestNote = 21; // A0
constexpr int kNumKeys = 88;    // A0..C8
constexpr int kMaxStrings = 3;
constexpr int kMaxModes = 160;     // per string and polarization (Ultra; only the bass needs that many below 18 kHz)
constexpr int kMaxSympModes = 32;  // sympathetic bank per key
constexpr int kMaxBoardModes = 256; // soundboard poles (dense fixed-pole bank, see Design.cpp)
constexpr int kMaxPlateIndex = 120; // largest half-wave count of the physical plate modes
constexpr int kMaxLong = 24;       // longitudinal modes per string (Bank-Sujbert excitation)
constexpr int kLongPairs = 9;       // transverse pairs per longitudinal mode (window around the resonant pair)
constexpr int kNumSegments = 12;   // bridge segments (sparse string<->board coupling)
constexpr int kNumMics = 4;
constexpr int kNumPlateModes = 8;
constexpr int kControlPeriod = 32; // samples between control-rate updates
constexpr int kBodyEqBands = 8;    // output EQ bands that follow the body's modes

constexpr double kPi = 3.14159265358979323846;
constexpr double kSpeedOfSound = 343.0; // m/s at 20 C
constexpr double kAirDensity = 1.204;   // kg/m^3

/** Kind of vibrating element (the "tension line" in cross-morphing terms). */
enum class Vibrator : uint8_t
{
    String, ///< stiff string, pinned ends: f_n = n f0 sqrt(1 + B n^2)
    Bar,    ///< free-free Euler-Bernoulli beam (marimba / vibraphone bar)
    Tine,   ///< clamped-free cantilever (tine / tuning fork prong)
};

enum class Exciter : uint8_t
{
    FeltHammer,
    Mallet,
    RubberHammer,
    Plectrum,
    EBow,
};

// ---------------------------------------------------------------------------------------------
// Mode shapes and frequencies
// ---------------------------------------------------------------------------------------------
/** beta_n * L for beam boundary conditions (n >= 1). Exact roots for small n, asymptotic beyond. */
double beamRoot(Vibrator v, int n);
/** f_n / f_1 for the given vibrator (B only used for strings). */
double modeRatio(Vibrator v, int n, double B);
/** Normalized mode shape phi_n(xi), xi = x/L in [0,1]. Strings: sin(n pi xi). Beams: unit-RMS shapes. */
double modeShape(Vibrator v, int n, double xi);
/** Spatial wavenumber of mode n times L (n pi for strings, beta_n L for beams). */
double modeWavenumber(Vibrator v, int n);
/** Rectangular contact of relative width w (fraction of L) centred on xi: averaged mode amplitude. */
double modeShapeAveraged(Vibrator v, int n, double xi, double w);

// ---------------------------------------------------------------------------------------------
// Strings
// ---------------------------------------------------------------------------------------------
struct WireSpec
{
    double coreDiameter = 1.0e-3; ///< m
    double wrapDiameter = 0.0;    ///< m, wrap wire diameter (0 = plain wire)
    double coreDensity = 7850.0;  ///< kg/m^3
    double wrapDensity = 8930.0;  ///< kg/m^3
    double youngs = 2.0e11;       ///< Pa (core)
    double wrapYoungs = 1.2e11;   ///< Pa (winding; annealed copper)
    /// Bending stiffness of the winding as a fraction of a solid tube of the same size (0 = ideal, freely bending
    /// turns; measured bass inharmonicity of grands corresponds to ~1.5 %).
    double wrapStiffness = 0.0;
};

struct StringPhysics
{
    double length = 0.0;       ///< speaking length L (m)
    double mu = 0.0;           ///< linear density (kg/m), core + wrap
    double tension = 0.0;      ///< N, from Mersenne: T = 4 L^2 f0^2 mu
    double B = 0.0;            ///< inharmonicity coefficient pi^3 E d^4 / (64 T L^2)
    double impedance = 0.0;    ///< Z0 = sqrt(T mu)  (kg/s)
    double longSpeed = 0.0;    ///< longitudinal wave speed sqrt(E A_core / mu)
    double EA = 0.0;           ///< axial stiffness of the core (N)
    double modalMass = 0.0;    ///< mu L / 2
};

/** Mersenne/Rayleigh string for an ideal (zero-stiffness) fundamental f0. The winding adds mass but no
 *  bending stiffness (Fletcher 1964), which is why wound bass strings have low B. */
StringPhysics solveString(double f0, double length, const WireSpec& w);

/** Concert-grand style speaking-length scale: ~0.39 m at A4 following L ~ f^-0.9, foreshortened in the
 *  bass towards maxLength (smooth min). */
double scaleLength(double f0, double maxLength);
/** Plain-wire core diameter for a key (gauge tapers from ~1.05 mm in the tenor to ~0.8 mm at C8, and
 *  thickens below the wound break). */
double defaultCoreDiameter(int key);
/** Wrap wire diameter: zero above the wound break, growing towards A0 to ratio * core diameter. */
double defaultWrapDiameter(int key, int woundBreakKey, double coreDiameter, double ratio);

// ---------------------------------------------------------------------------------------------
// Soundboard (orthotropic Kirchhoff plate with ribs)
// ---------------------------------------------------------------------------------------------
struct PlateSpec
{
    double width = 1.45;     ///< a, along the grain (x)
    double length = 1.80;    ///< b, across the grain (y)
    double thickness = 9e-3; ///< centre thickness
    double taper = 0.75;     ///< edge / centre thickness ratio
    double EL = 11.6e9, ER = 0.9e9, GLR = 0.75e9, density = 440.0, loss = 0.01;
    double nuLR = 0.37;
    int ribs = 13;
    double ribHeight = 0.020, ribWidth = 0.022, ribE = 11e9;
    double crownRadius = 18.0, downbearing = 2500.0;
    double rimRigidity = 0.7, rimAbsorption = 0.3;
};

struct PlateConstants
{
    double D1 = 0, D2 = 0, D3 = 0; ///< bending stiffnesses (N m)
    double massPerArea = 0;        ///< kg/m^2 including ribs
    double membraneN = 0;          ///< in-plane stress from crown/downbearing (N/m)
    double Yinf = 0;               ///< infinite-plate point admittance 1/(8 sqrt(D rho h)) (s/kg)
};

PlateConstants plateConstants(const PlateSpec& p);
/** Natural frequency (Hz) of mode (m, n) >= 1. Boundary blends simply supported -> clamped. */
double plateModeFrequency(const PlateSpec& p, const PlateConstants& c, int m, int n);

// ---------------------------------------------------------------------------------------------
// Small numeric helpers
// ---------------------------------------------------------------------------------------------
inline double dbToGain(double db) { return db <= -119.0 ? 0.0 : std::pow(10.0, db / 20.0); }
inline double clamp01(double x) { return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x); }
inline double lerp(double a, double b, double t) { return a + (b - a) * t; }
inline double sinc(double x) { return std::abs(x) < 1e-8 ? 1.0 : std::sin(x) / x; }

} // namespace sim::dsp
