// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/dsp/Physics.hpp"

#include <algorithm>

namespace sim::dsp {

namespace {
constexpr double kFreeFreeRoots[] = {4.730040744862704, 7.853204624095838, 10.995607838001671, 14.137165491257464,
                                     17.278759657399480};
constexpr double kClampedFreeRoots[] = {1.875104068711961, 4.694091132974175, 7.854757438237613, 10.995540734875467,
                                        14.137168391046471};
} // namespace

double beamRoot(Vibrator v, int n)
{
    if (n < 1) n = 1;
    switch (v)
    {
        case Vibrator::Bar: return n <= 5 ? kFreeFreeRoots[n - 1] : (2.0 * n + 1.0) * kPi * 0.5;
        case Vibrator::Tine: return n <= 5 ? kClampedFreeRoots[n - 1] : (2.0 * n - 1.0) * kPi * 0.5;
        case Vibrator::String: break;
    }
    return n * kPi;
}

double modeWavenumber(Vibrator v, int n) { return v == Vibrator::String ? n * kPi : beamRoot(v, n); }

double modeRatio(Vibrator v, int n, double B)
{
    if (v == Vibrator::String) return n * std::sqrt((1.0 + B * n * n) / (1.0 + B));
    const double r = beamRoot(v, n) / beamRoot(v, 1);
    return r * r;
}

double modeShape(Vibrator v, int n, double xi)
{
    xi = std::clamp(xi, 0.0, 1.0);
    if (v == Vibrator::String) return std::sin(n * kPi * xi);
    // Beam shapes, evaluated in an overflow-free form (see derivation in docs/PHYSICS.md):
    //   cosh x - s sinh x = e^-x (1+s)/2 + e^x (1-s)/2, with (1-s) = 2 num e^-b / den.
    const double b = beamRoot(v, n);
    const double x = b * xi;
    const double eb = std::exp(-b);
    double num, den, s, phi;
    if (v == Vibrator::Bar)
    {
        num = std::cos(b) - std::sin(b) - eb;
        den = 1.0 - eb * eb - 2.0 * std::sin(b) * eb;
        s = 1.0 - 2.0 * num * eb / den;
        phi = std::exp(-x) * (1.0 + s) * 0.5 + num * std::exp(x - b) / den + std::cos(x) - s * std::sin(x);
    }
    else
    {
        num = std::sin(b) - std::cos(b) - eb;
        den = 1.0 - eb * eb + 2.0 * std::sin(b) * eb;
        s = 1.0 - 2.0 * num * eb / den;
        phi = std::exp(-x) * (1.0 + s) * 0.5 + num * std::exp(x - b) / den - std::cos(x) + s * std::sin(x);
    }
    // Standard beam shapes have mean square 1; scale to 1/2 so every vibrator has modal mass mu L / 2.
    return phi * 0.70710678118654752;
}

double modeShapeAveraged(Vibrator v, int n, double xi, double w)
{
    if (w <= 1e-6) return modeShape(v, n, xi);
    if (v == Vibrator::String) return std::sin(n * kPi * xi) * sinc(n * kPi * w * 0.5);
    double acc = 0.0;
    constexpr int kTaps = 7;
    for (int i = 0; i < kTaps; ++i) acc += modeShape(v, n, xi + w * ((i + 0.5) / kTaps - 0.5));
    return acc / kTaps;
}

// ---------------------------------------------------------------------------------------------
StringPhysics solveString(double f0, double length, const WireSpec& w)
{
    StringPhysics s;
    s.length = length;
    const double coreArea = kPi * 0.25 * w.coreDiameter * w.coreDiameter;
    double mu = w.coreDensity * coreArea;
    const double d2 = w.coreDiameter * w.coreDiameter;
    double EI64 = w.youngs * d2 * d2; // 64 E I / pi of the core
    if (w.wrapDiameter > 0.0)
    {
        // Single close-wound layer of round wire: annulus area times the packing of round wire (pi/4).
        const double outer = w.coreDiameter + 2.0 * w.wrapDiameter;
        const double annulus = kPi * 0.25 * (outer * outer - w.coreDiameter * w.coreDiameter);
        mu += w.wrapDensity * annulus * (kPi * 0.25);
        // the winding's (small) share of the bending stiffness, relative to a solid tube of the same size
        const double o2 = outer * outer;
        EI64 += w.wrapStiffness * w.wrapYoungs * (o2 * o2 - d2 * d2);
    }
    s.mu = mu;
    s.tension = 4.0 * length * length * f0 * f0 * mu;
    s.B = kPi * kPi * kPi * EI64 / (64.0 * s.tension * length * length);
    s.impedance = std::sqrt(s.tension * mu);
    s.EA = w.youngs * coreArea;
    s.longSpeed = std::sqrt(s.EA / mu);
    s.modalMass = 0.5 * mu * length;
    return s;
}

double scaleLength(double f0, double maxLength)
{
    const double free = 0.39 * std::pow(440.0 / f0, 0.9);
    return std::pow(std::pow(free, -4.0) + std::pow(maxLength, -4.0), -0.25);
}

double defaultCoreDiameter(int key)
{
    if (key >= 48) return 1.0e-3 - (key - 48) * (0.2e-3 / 39.0);
    return 1.0e-3 + (48 - key) * (0.6e-3 / 48.0);
}

double defaultWrapDiameter(int key, int woundBreakKey, double coreDiameter, double ratio)
{
    if (key >= woundBreakKey || woundBreakKey <= 0) return 0.0;
    const double t = static_cast<double>(woundBreakKey - key) / woundBreakKey;
    return ratio * coreDiameter * (0.25 + 0.75 * t);
}

// ---------------------------------------------------------------------------------------------
PlateConstants plateConstants(const PlateSpec& p)
{
    PlateConstants c;
    const double h = p.thickness;
    const double t = std::clamp(p.taper, 0.1, 1.0);
    const double hMass = h * 0.5 * (1.0 + t);
    const double hBend = h * std::cbrt(0.5 * (1.0 + t * t * t));
    const double h3 = hBend * hBend * hBend;
    const double nuRL = p.nuLR * p.ER / p.EL;
    const double denom = 1.0 - p.nuLR * nuRL;
    // Ribs run across the grain (along y), spaced along x; their stiffness is scaled by 0.3 to account
    // for the tapered rib ends and partial composite action with the board.
    const double spacing = p.width / (p.ribs + 1);
    const double ribI = p.ribs > 0 ? p.ribWidth * p.ribHeight * p.ribHeight * p.ribHeight / 12.0 : 0.0;
    const double ribD = p.ribs > 0 ? 0.3 * p.ribE * ribI / spacing : 0.0;
    c.D1 = p.EL * h3 / (12.0 * denom);
    c.D2 = p.ER * h3 / (12.0 * denom) + ribD;
    c.D3 = c.D1 * nuRL + 2.0 * p.GLR * h3 / 12.0;
    c.massPerArea = p.density * hMass + (p.ribs > 0 ? p.density * p.ribWidth * p.ribHeight / spacing : 0.0);
    c.membraneN = p.downbearing * (18.0 / std::max(p.crownRadius, 1.0)) / (p.width + p.length);
    c.Yinf = 1.0 / (8.0 * std::sqrt(std::sqrt(c.D1 * c.D2) * c.massPerArea));
    return c;
}

double plateModeFrequency(const PlateSpec& p, const PlateConstants& c, int m, int n)
{
    // Boundary: simply supported (r=0) -> clamped (r=1) via the effective half-wave count m + r/2
    // (exact for beams in the large-m limit, within 1 % of 4.730/pi for m = 1).
    const double r = std::clamp(p.rimRigidity, 0.0, 1.0);
    const double km = (m + 0.5 * r) / p.width;
    const double kn = (n + 0.5 * r) / p.length;
    constexpr double kBridgeStiffening = 3.0; // bridges + cut-off bars + rim lining, lumped
    const double pi4 = kPi * kPi * kPi * kPi;
    const double bend = kBridgeStiffening * pi4 / c.massPerArea
                        * (c.D1 * km * km * km * km + 2.0 * c.D3 * km * km * kn * kn + c.D2 * kn * kn * kn * kn);
    const double membrane = c.membraneN * kPi * kPi * (km * km + kn * kn) / c.massPerArea;
    // Shallow spherical shell: curvature adds a uniform stiffness term E / (rho R^2).
    const double Eeff = std::sqrt(p.EL * p.ER);
    const double shell = Eeff / (p.density * p.crownRadius * p.crownRadius);
    return std::sqrt(bend + membrane + shell) / (2.0 * kPi);
}

} // namespace sim::dsp
