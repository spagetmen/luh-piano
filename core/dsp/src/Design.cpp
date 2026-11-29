// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/dsp/Design.hpp"

#include "sim/dsp/Factory.hpp"
#include "sim/dsp/PianoParams.hpp"

#include <algorithm>
#include <chrono>
#include <complex>

namespace sim::dsp {

const int16_t* paramIndexTable()
{
    static const std::array<int16_t, kMaxParamId> table = [] {
        std::array<int16_t, kMaxParamId> t {};
        t.fill(-1);
        const auto& reg = pianoDescriptor().params;
        for (size_t i = 0; i < reg.size(); ++i) t[reg.at(i).id] = static_cast<int16_t>(i);
        return t;
    }();
    return table.data();
}

namespace {

constexpr int kQualityModes[] = {32, 48, 64, 160}; // Ultra: every partial below the band limit, up to 160 (the bass)
constexpr int kQualityBoard[] = {48, 64, 96, 128}; // soundboard poles (dense fixed-pole bank)
constexpr int kBoardPoleChoices[] = {0, 48, 64, 96, 128, 192, 256}; // kSysBoardPoles items (0: from the richness)
constexpr int kMaxPhysModes = 2000;                // physical plate modes projected onto the poles
constexpr int kAdmittanceModes = 200;              // physical modes summed exactly for the bridge admittance
// resolved low board modes: damping raised to at least this share of the overlap with their neighbours
// (sigma = share * pi * spacing; 1 = neighbours cross at -3 dB). Fills the anti-resonance notches between them
// (25-35 dB deep before, absent in recordings) without smearing the lowest resonances into each other.
constexpr double kLowModeOverlap = 0.35;
// minimum modal overlap of the bridge admittance (string losses): kAdmOverlap at kAdmOverlapHz, ~f^1.5 below and ~f
// above (constant modal density, constant loss factor: the overlap grows with frequency). Both overlaps scale with
// "Modal overlap" (kBoardOverlap, 1 = these measured values).
constexpr double kAdmOverlap = 0.7, kAdmOverlapHz = 500.0;
// Calibration constants (see docs/PHYSICS.md "Calibration").
// Real bridges are stiffer than the bare plate model (bridge + ribs + crown). At the former 0.05 the bridge loss was a
// small share of the intrinsic losses (C4 partial 1: 0.09 of 0.45 /s), so in-phase and out-of-phase unison motion
// decayed alike (~6 dB in the first 0.4 s; recordings ~10 dB). At 0.2 the in-phase motion dominates the first second.
// This relies on the energy-consistent sympathetic drive (admittance match + bridge loading, see the symp bank).
constexpr double kBridgeLossScale = 0.2;
constexpr double kHfLoss = 1.1e-9;        // s, omega^2 loss coefficient (Chaigne & Askenfelt b3 order)
constexpr double kWrapLoss = 3.0e-9;      // s, additional omega^2 loss of wound strings at full friction
constexpr double kDeltaRef = 0.4e-3;      // m, reference felt compression for the stiffness scale

int roundUp8(int n) { return (n + 7) & ~7; }

double hashUnit(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return (h & 0xFFFFFF) / static_cast<double>(0x7FFFFF) - 1.0; // [-1, 1]
}

struct PrepTraits
{
    double massScale, sigma, gapMm, stiff;
};
// Rubber wedge, felt mute, bolt, loose screw, paper, blu-tack, coin
constexpr PrepTraits kPrep[] = {
    {0.3, 90.0, 0.0, 0.0}, {0.2, 55.0, 0.0, 0.0}, {1.0, 2.5, 0.25, 4e4}, {0.6, 4.0, 0.12, 8e4},
    {0.02, 7.0, 0.05, 6e3}, {0.5, 32.0, 0.0, 0.0}, {0.8, 1.5, 0.15, 6e4},
};

// Radiation efficiency of plate mode (m, n) of an a x b simply supported baffled plate at frequency f (fc: coincidence).
// Low modes: Wallace's (1972) exact far-field integral
//   sigma = 64 k^2 a b / (pi^6 m^2 n^2) int_0^pi/2 int_0^pi/2 [F_m(alpha) F_n(beta)]^2 sin(theta) dtheta dphi,
//   F_q(x) = {cos, sin}(x / 2) / ((x / (q pi))^2 - 1) for odd / even q, alpha = k a sin(theta) cos(phi),
//   beta = k b sin(theta) sin(phi),
// which tends to 32 k^2 a b / (pi^5 m^2 n^2) for odd-odd modes (net volume), ~k^4 for odd-even (dipoles), ~k^6 for
// even-even (quadrupoles). The former model gave every mode (f / fc)^2 plus a fixed monopole floor for odd-odd ones:
// the (1, 1) mode at ~38 Hz was over-efficient and the dipole modes between it and ~150 Hz 8-10x too weak (a 20 dB hole
// at 55-90 Hz in the radiated bass). Above ~500 Hz the integrand oscillates fast; there the band-average edge / corner
// regime (f / fc)^2 / (1 + (f / fc)^2) (close to Maidanik's average) takes over, blended over 300-500 Hz.
double radiationEfficiency(int m, int n, double f, double a, double b, double fc)
{
    const double r2 = (f / fc) * (f / fc);
    const double hi = r2 / (1.0 + r2);
    constexpr double fA = 300.0, fB = 500.0;
    if (f >= fB) return hi;
    const double k = 2.0 * kPi * f / kSpeedOfSound;
    auto F = [](int q, double x) {
        const double qp = q * kPi, den = (x / qp) * (x / qp) - 1.0;
        if (std::abs(den) < 1e-6) return (q & 1) ? -std::sin(0.5 * qp) * 0.25 * qp : std::cos(0.5 * qp) * 0.25 * qp; // removable
        return ((q & 1) ? std::cos(0.5 * x) : std::sin(0.5 * x)) / den;
    };
    constexpr int N = 48;
    const double h = 0.5 * kPi / N;
    double sum = 0.0;
    for (int it = 0; it < N; ++it)
    {
        const double th = (it + 0.5) * h, st = std::sin(th);
        for (int ip = 0; ip < N; ++ip)
        {
            const double ph = (ip + 0.5) * h;
            const double v = F(m, k * a * st * std::cos(ph)) * F(n, k * b * st * std::sin(ph));
            sum += v * v * st;
        }
    }
    const double low = std::min(1.5, 64.0 * k * k * a * b / (std::pow(kPi, 6) * m * m * n * n) * sum * h * h);
    if (f <= fA) return low;
    const double t = (f - fA) / (fB - fA), s = t * t * (3.0 - 2.0 * t);
    return (1.0 - s) * low + s * hi;
}

// The board of a grand is open underneath: at long wavelengths the anti-phase underside radiation reaches the top
// around the rim and cancels part of the field (acoustic short circuit, ~(k d)^2 in power for k d << 1), d ~ half the
// board's size. The reason a low A0-D1 fundamental is weak in recordings although the bridge drives it fully.
double shortCircuit(double f, double a, double b)
{
    const double fsc = kSpeedOfSound / (2.0 * kPi * 0.5 * std::sqrt(a * b));
    const double x2 = (f / fsc) * (f / fsc);
    return x2 / (1.0 + x2);
}

void sizeBank(StringBank& b, int modes)
{
    b.modes = modes;
    b.stride = roundUp8(std::max(modes, 1));
    const size_t n = static_cast<size_t>(2 * b.stride);
    for (auto* v : {&b.cosw, &b.sinw, &b.omega, &b.sigma, &b.sigmaDamp, &b.in, &b.inWide, &b.disp, &b.dispWide, &b.out, &b.nlw, &b.prep, &b.prepIn,
                    &b.bridgeW, &b.sigmaB})
        v->assign(n, 0.0f);
    // padding rotates by 0 (cos 1) with zero gains: inert
    for (size_t i = 0; i < n; ++i) b.cosw[i] = 1.0f;
}

} // namespace

// ---------------------------------------------------------------------------------------------
void buildDesign(const DesignInput& in, PianoDesign& D)
{
    const auto t0 = std::chrono::steady_clock::now();
    const auto& v = in.values;
    auto P = [&](uint32_t id) { return pv(v, id); };
    const double sr = in.sampleRate;
    const double T = 1.0 / sr;
    const double fMax = std::min(0.45 * sr, 18000.0);
    D.sampleRate = sr;

    const int quality = std::clamp(static_cast<int>(P(kQuality)), 0, 3);
    const int maxModes = std::min(kQualityModes[quality], kMaxModes);
    const auto vib = static_cast<Vibrator>(std::clamp(static_cast<int>(P(kVibratorType)), 0, 2));
    const auto exc = static_cast<Exciter>(std::clamp(static_cast<int>(P(kExciterType)), 0, 4));
    const bool isString = vib == Vibrator::String;

    auto keymap = [&](int map, int note, float def) -> float {
        const auto& m = in.keymaps[map];
        return m.size() == 128 ? m[static_cast<size_t>(note)] : def;
    };

    // ----------------------------------------------------------------- soundboard
    BoardDesign& bd = D.board;
    PlateSpec ps;
    const double area = P(kBoardScale);
    ps.width = 1.45 * std::sqrt(area);
    ps.length = 1.80 * std::sqrt(area);
    ps.thickness = P(kBoardThickness) * 1e-3;
    ps.taper = P(kBoardTaper);
    ps.EL = P(kBoardEL) * 1e9;
    ps.ER = P(kBoardER) * 1e9;
    ps.GLR = P(kBoardG) * 1e9;
    ps.density = P(kBoardDensity);
    ps.loss = P(kBoardLoss);
    ps.ribs = static_cast<int>(P(kRibCount));
    ps.ribHeight = P(kRibHeight) * 1e-3;
    ps.ribWidth = P(kRibWidth) * 1e-3;
    ps.ribE = P(kRibE) * 1e9;
    ps.crownRadius = P(kCrownRadius);
    ps.downbearing = P(kDownbearing);
    ps.rimRigidity = P(kRimRigidity);
    ps.rimAbsorption = P(kRimAbsorption);
    const PlateConstants pc = plateConstants(ps);
    bd.width = static_cast<float>(ps.width);
    bd.length = static_cast<float>(ps.length);

    // Every physical plate mode below the band limit (frequencies grow monotonically in m and n).
    struct PM
    {
        double f;
        int m, n;
    };
    std::vector<PM> plate;
    for (int m = 1; m <= kMaxPlateIndex; ++m)
    {
        if (plateModeFrequency(ps, pc, m, 1) >= 0.95 * fMax) break;
        for (int n = 1; n <= kMaxPlateIndex; ++n)
        {
            const double f = plateModeFrequency(ps, pc, m, n);
            if (f >= 0.95 * fMax) break;
            plate.push_back({f, m, n});
        }
    }
    std::sort(plate.begin(), plate.end(), [](const PM& a, const PM& b) { return a.f < b.f; });
    if (plate.size() > static_cast<size_t>(kMaxPhysModes)) plate.resize(static_cast<size_t>(kMaxPhysModes));
    if (plate.empty()) plate.push_back({std::min(40.0, 0.4 * fMax), 1, 1});
    const int J = static_cast<int>(plate.size());

    const double modalMass = pc.massPerArea * ps.width * ps.length * 0.25;
    const double Dmean = std::sqrt(pc.D1 * pc.D2) * 3.0;
    const double fc = kSpeedOfSound * kSpeedOfSound / (2.0 * kPi) * std::sqrt(pc.massPerArea / Dmean); // coincidence
    const double radDamp = kAirDensity * kSpeedOfSound / pc.massPerArea;
    // physical damping: wood loss, rim absorption at low frequency, radiation damping towards coincidence
    auto physSigma = [&](double f) {
        const double r2 = (f / fc) * (f / fc);
        return kPi * f * ps.loss + ps.rimAbsorption * 9.0 * std::exp(-f / 160.0) + 0.5 * radDamp * r2 / (1.0 + r2);
    };

    // Bridge geometry (normalized board coordinates, 0..1): bass bridge segments 0..2, treble 3..11.
    const int woundBreakKey = std::clamp(static_cast<int>(P(kWoundBreak)) - kLowestNote, 0, kNumKeys - 1);
    const double bassDec = P(kBassBridge);
    for (int g = 0; g < kNumSegments; ++g)
    {
        double x, y;
        if (g < 3)
        {
            const double t = (2.5 - g) / 3.0; // 0 = tenor end of the bass bridge, 1 = A0
            const double xc = 0.30 - 0.12 * t, yc = 0.66 + 0.12 * t;      // continuation of the treble line
            const double xd = 0.20 - 0.07 * t, yd = 0.82 + 0.07 * t;      // cantilevered near the rim
            x = lerp(xc, xd, bassDec);
            y = lerp(yc, yd, bassDec);
        }
        else
        {
            const double t = (g - 3 + 0.5) / 9.0; // 0 = tenor, 1 = treble end
            x = lerp(0.32, 0.84, t);
            y = lerp(0.60, 0.17, t);
        }
        bd.segX[g] = static_cast<float>(x);
        bd.segY[g] = static_cast<float>(y);
    }
    // ---- physical modes: damping, radiation, shapes at the bridge segments
    bd.physM.assign(static_cast<size_t>(J), 0);
    bd.physN.assign(static_cast<size_t>(J), 0);
    bd.physOmega.assign(static_cast<size_t>(J), 0.0f);
    bd.physSigma.assign(static_cast<size_t>(J), 0.0f);
    bd.physRad.assign(static_cast<size_t>(J), 0.0f);
    bd.physMono.assign(static_cast<size_t>(J), 0.0f);
    std::vector<double> sigJ(static_cast<size_t>(J)), volJ(static_cast<size_t>(J));
    // Outline irregularity: a grand's board is a bent, tapering outline with a cut-off bass corner, not a rectangle.
    // On the rectangle only odd-odd modes displace net volume; the dipole (odd-even) and quadrupole (even-even) modes
    // cancel themselves and radiate ~k^4 / k^6 - the reason the bass's second and third partials (55-150 Hz) radiated
    // ~10 dB under a real board's. An irregular outline leaves every mode a net volume of the order of an odd-odd mode
    // of the same indices, with a sign set by where the outline cuts it (fixed pseudo-random here): volume
    // eps (2 / m pi)(2 / n pi) A, i.e. a monopole of efficiency eps^2 sigma_11(f) / (m n)^2 (volume^2 scaling).
    const double outline = std::clamp(P(kBoardOutline), 0.0, 1.0);
    const double overlapScale = std::clamp(P(kBoardOverlap), 0.1, 10.0);
    std::vector<std::array<double, kNumSegments>> phiJ(static_cast<size_t>(J));
    for (int j = 0; j < J; ++j)
    {
        const PM& pm = plate[static_cast<size_t>(j)];
        const size_t u = static_cast<size_t>(j);
        sigJ[u] = physSigma(pm.f);
        bd.physSigma[u] = static_cast<float>(sigJ[u]);
        bd.physM[u] = static_cast<int16_t>(pm.m);
        bd.physN[u] = static_cast<int16_t>(pm.n);
        bd.physOmega[u] = static_cast<float>(2.0 * kPi * pm.f);
        const bool oddOdd = (pm.m & 1) && (pm.n & 1);
        const double vol11 = ps.width * ps.length * (2.0 / (pm.m * kPi)) * (2.0 / (pm.n * kPi));
        double effRect = radiationEfficiency(pm.m, pm.n, pm.f, ps.width, ps.length, fc);
        if (oddOdd)
            volJ[u] = vol11;
        else
        {
            // Only below ~500 Hz, where the rectangle's own efficiency is far below the added monopole's; above, the
            // band-average edge / corner radiation already holds every mode alike (and a monopole moment there would
            // only reshuffle the grid poles' directivity).
            const double fade = std::clamp((500.0 - pm.f) / 200.0, 0.0, 1.0);
            const double sgn = hashUnit(static_cast<uint32_t>(pm.m * 257 + pm.n), 4093u) >= 0.0 ? 1.0 : -1.0;
            const double eps = outline * fade;
            volJ[u] = eps * sgn * vol11;
            bd.physMono[u] = static_cast<float>(eps * sgn * (4.0 / (pm.m * kPi)) * (4.0 / (pm.n * kPi)));
            // the same field as a share of the odd-odd mode's: adds in power
            if (eps > 0.0)
                effRect += eps * eps * radiationEfficiency(1, 1, pm.f, ps.width, ps.length, fc) / (double(pm.m) * pm.m * pm.n * pm.n);
        }
        // radiation efficiency at the mode's own frequency (radiationEfficiency: Wallace's exact baffled-plate integral
        // for the low modes, the edge / corner average above), times the open underside's short circuit
        const double eff = std::min(effRect, 1.5) * shortCircuit(pm.f, ps.width, ps.length);
        bd.physRad[u] = static_cast<float>(std::sqrt(eff));
        for (int g = 0; g < kNumSegments; ++g) phiJ[u][static_cast<size_t>(g)] = std::sin(pm.m * kPi * bd.segX[g]) * std::sin(pm.n * kPi * bd.segY[g]);
    }
    // ---- body EQ bands: each octave region (centred 55 Hz .. 7 kHz) follows its most prominent physical mode,
    //      the one the bridge drives hardest and that radiates best: sum_g phi_g^2 x efficiency / damping
    for (int b = 0; b < kBodyEqBands; ++b)
    {
        const double centre = 55.0 * std::pow(2.0, b), lo = centre / std::sqrt(2.0), hi = centre * std::sqrt(2.0);
        double best = 0.0, bestF = std::min(centre, 0.45 * fMax);
        for (int j = 0; j < J; ++j)
        {
            const double f = plate[static_cast<size_t>(j)].f;
            if (f < lo || f >= hi) continue;
            double drive = 0.0;
            for (int g = 0; g < kNumSegments; ++g) drive += phiJ[static_cast<size_t>(j)][static_cast<size_t>(g)] * phiJ[static_cast<size_t>(j)][static_cast<size_t>(g)];
            const double rad = bd.physRad[static_cast<size_t>(j)];
            const double s = drive * rad * rad / std::max(sigJ[static_cast<size_t>(j)], 1e-3);
            if (s > best)
            {
                best = s;
                bestF = f;
            }
        }
        bd.eqHz[b] = static_cast<float>(bestF);
    }

    // ---- fixed poles (Bank: poles at the resolved low modes, a log-spaced grid where the modes are dense).
    //      Low region: the sparse physical modes are their own poles (exact shapes and radiation), damped to at least
    //      half-overlap with their neighbours so that no deep anti-resonance notches open between them. Above the
    //      crossover (local mode spacing below the grid spacing) the poles are log-spaced, damped as much as their
    //      spacing (neighbours cross at -3 dB), never less than the physical damping.
    const int polesSel = std::clamp(static_cast<int>(P(kSysBoardPoles)), 0, static_cast<int>(std::size(kBoardPoleChoices)) - 1);
    const int K = std::min(polesSel > 0 ? kBoardPoleChoices[polesSel] : kQualityBoard[quality], kMaxBoardModes);
    const double fTopGrid = std::max(std::min(0.92 * fMax, plate.back().f), 4.0 * plate.front().f);
    auto localSpacing = [&](int j) { // Hz, mean spacing of the physical modes around j
        const int ja = std::max(0, j - 2), jb = std::min(J - 1, j + 2);
        return jb > ja ? (plate[static_cast<size_t>(jb)].f - plate[static_cast<size_t>(ja)].f) / (jb - ja) : plate[static_cast<size_t>(j)].f;
    };
    int Klow = 0;
    {
        const double lr0 = std::log(fTopGrid / plate.front().f) / (K - 1);
        while (Klow < std::min(J - 1, K / 3) && localSpacing(Klow) / plate[static_cast<size_t>(Klow)].f > lr0) ++Klow;
    }
    const double fLo = Klow > 0 ? std::sqrt(plate[static_cast<size_t>(Klow - 1)].f * plate[static_cast<size_t>(Klow)].f) : 0.85 * plate.front().f;
    const double fHi = std::max(fTopGrid, 2.0 * fLo);
    const int Kg = K - Klow; // grid poles
    const double lr = std::log(fHi / fLo) / std::max(1, Kg - 1);
    bd.modes = K;
    bd.lowPoles = Klow;
    bd.gridHz = static_cast<float>(fLo);
    bd.massPerArea = static_cast<float>(pc.massPerArea);
    bd.stride = roundUp8(K);
    const size_t bs = static_cast<size_t>(bd.stride);
    for (auto* x : {&bd.cosw, &bd.sinw, &bd.omega, &bd.sigma, &bd.volume}) x->assign(bs, 0.0f);
    std::fill(bd.cosw.begin(), bd.cosw.end(), 1.0f);
    for (auto& s : bd.segIn) s.assign(bs, 0.0f);
    for (auto& s : bd.segPhi) s.assign(bs, 0.0f);
    std::vector<double> sigK(static_cast<size_t>(K));
    for (int k = 0; k < K; ++k)
    {
        double f, sig;
        if (k < Klow)
        {
            f = plate[static_cast<size_t>(k)].f;
            sig = std::max(sigJ[static_cast<size_t>(k)], overlapScale * kLowModeOverlap * kPi * localSpacing(k));
        }
        else
        {
            f = fLo * std::exp(lr * (k - Klow));
            sig = std::max(physSigma(f), kPi * f * (std::exp(lr) - 1.0));
        }
        const double w = 2.0 * kPi * f;
        sigK[static_cast<size_t>(k)] = sig;
        bd.cosw[static_cast<size_t>(k)] = static_cast<float>(std::cos(w * T));
        bd.sinw[static_cast<size_t>(k)] = static_cast<float>(std::sin(w * T));
        bd.omega[static_cast<size_t>(k)] = static_cast<float>(w);
        bd.sigma[static_cast<size_t>(k)] = static_cast<float>(sig);
    }

    // ---- projection: each physical mode spreads over the poles around it with a log-frequency kernel at least as
    //      wide as the local mode spacing (so sparse low modes leave no empty poles between them), weight kappa_kj.
    //      Power matching: the true band power of a transfer s -> m is sum_j kappa (phi_j(s) psi_j(m))^2 / sigma_j
    //      (incoherent modes), a pole gives (Phi(s) Psi(m))^2 / sigma_k with Phi = sum_j c_kj phi_j. With
    //      c_kj = sqrt(kappa_kj sigma_k / sigma_j) / A_k^(1/4), A_k = sum_j kappa_kj sigma_k / sigma_j, both the
    //      drive-point (s = m) and the transfer powers match in expectation (a single mode: A = 1, exact).
    std::vector<double> segAcc(static_cast<size_t>(kNumSegments) * bs, 0.0), volAcc(bs, 0.0), Ak(bs, 0.0);
    bd.physBegin.assign(static_cast<size_t>(J + 1), 0);
    bd.mapPole.clear();
    bd.mapCoef.clear();
    for (int j = 0; j < J; ++j)
    {
        bd.physBegin[static_cast<size_t>(j)] = static_cast<int>(bd.mapPole.size());
        if (j < Klow)
        {
            // A resolved low mode is its own pole with its exact shape: the extra damping lowers and widens the
            // peak but leaves the mass/stiffness-line response between modes as it is (no power rescaling, which
            // inflated the skirts below the first mode by ~20 dB). Coefficient 1 (power share 1, A = 1).
            bd.mapPole.push_back(static_cast<int16_t>(j));
            bd.mapCoef.push_back(1.0f);
            Ak[static_cast<size_t>(j)] += 1.0;
            continue;
        }
        const double lf = std::log(plate[static_cast<size_t>(j)].f);
        const double spacing = localSpacing(j) / plate[static_cast<size_t>(j)].f;
        const double wdt = std::max(0.6 * lr, 0.5 * spacing);
        const double kc = Klow + (lf - std::log(fLo)) / lr;
        const int span = static_cast<int>(std::ceil(3.0 * wdt / lr));
        const int k0 = std::clamp(static_cast<int>(std::lround(kc)) - span, Klow, K - 1);
        const int k1 = std::clamp(static_cast<int>(std::lround(kc)) + span, Klow, K - 1);
        double kap[2 * 64 + 1];
        const int nk = std::min(k1 - k0 + 1, 2 * 64 + 1);
        double sum = 0.0;
        for (int q = 0; q < nk; ++q)
        {
            const double d = (k0 + q - kc) * lr / wdt;
            kap[q] = std::exp(-0.5 * d * d);
            sum += kap[q];
        }
        for (int q = 0; q < nk; ++q)
        {
            const double kappa = kap[q] / sum;
            if (kappa < 1e-3) continue;
            const int k = k0 + q;
            const double p = kappa * sigK[static_cast<size_t>(k)] / sigJ[static_cast<size_t>(j)];
            bd.mapPole.push_back(static_cast<int16_t>(k));
            bd.mapCoef.push_back(static_cast<float>(p)); // power share for now, coefficient below
            Ak[static_cast<size_t>(k)] += p;
        }
    }
    bd.physBegin[static_cast<size_t>(J)] = static_cast<int>(bd.mapPole.size());
    for (int j = 0; j < J; ++j)
        for (int e = bd.physBegin[static_cast<size_t>(j)]; e < bd.physBegin[static_cast<size_t>(j) + 1]; ++e)
        {
            const size_t k = static_cast<size_t>(bd.mapPole[static_cast<size_t>(e)]);
            // Signs: a super-mode of many modes with positive coefficients is sum_m sin(m pi x) ~ cot(pi x / 2) / 2,
            // piled up towards the x = 0 / y = 0 corner (every grid pole was louder over the bass side: +6 dB mean
            // level difference of a symmetric pair, and a fixed dipole / monopole ratio in the multipoles). The power
            // matching holds for any signs; a fixed pseudo-random sign per (pole, mode) spreads the shapes evenly.
            // Resolved low modes keep their own shapes (+1).
            double sgn = 1.0;
            if (j >= Klow)
            {
                uint32_t hsh = static_cast<uint32_t>(j) * 0x9E3779B1u ^ static_cast<uint32_t>(k) * 0x85EBCA77u;
                hsh ^= hsh >> 15;
                hsh *= 0x2C1B3C6Du;
                hsh ^= hsh >> 12;
                sgn = (hsh & 0x10u) ? -1.0 : 1.0;
            }
            const double c = sgn * std::sqrt(bd.mapCoef[static_cast<size_t>(e)]) / std::sqrt(std::sqrt(std::max(Ak[k], 1e-12)));
            bd.mapCoef[static_cast<size_t>(e)] = static_cast<float>(c);
            for (int g = 0; g < kNumSegments; ++g) segAcc[static_cast<size_t>(g) * bs + k] += c * phiJ[static_cast<size_t>(j)][static_cast<size_t>(g)];
            volAcc[k] += c * volJ[static_cast<size_t>(j)];
        }
    // A grid pole stands for a band of modes: its drive from a bridge segment, sum_j c_kj phi_j(segment), is a sum of
    // many pseudo-random-signed terms, so its power scattered around the expected (incoherent) sum_j c_kj^2 phi_j^2
    // like noise: a quarter of the (segment, pole) pairs lay 10-50 dB low. One pole spans about a semitone, so a
    // segment had semitone-wide holes for every note on it (treble fundamentals at 1.7-2.5 kHz 15-24 dB under their
    // second partials at both mics: tinny notes in some registers, reshuffled whenever the board's size or density
    // moved the modes). The band's drive is its expected power: each sum keeps its sign (overlapping poles still
    // interfere, segments still differ in phase) and takes the expected magnitude. Single-mode poles are unchanged.
    {
        std::vector<double> expP(static_cast<size_t>(kNumSegments) * bs, 0.0);
        for (int j = Klow; j < J; ++j)
            for (int e = bd.physBegin[static_cast<size_t>(j)]; e < bd.physBegin[static_cast<size_t>(j) + 1]; ++e)
            {
                const size_t k = static_cast<size_t>(bd.mapPole[static_cast<size_t>(e)]);
                const double c = bd.mapCoef[static_cast<size_t>(e)];
                for (int g = 0; g < kNumSegments; ++g)
                    expP[static_cast<size_t>(g) * bs + k] += c * c * phiJ[static_cast<size_t>(j)][static_cast<size_t>(g)] * phiJ[static_cast<size_t>(j)][static_cast<size_t>(g)];
            }
        for (int g = 0; g < kNumSegments; ++g)
            for (int k = Klow; k < K; ++k)
            {
                double& a = segAcc[static_cast<size_t>(g) * bs + static_cast<size_t>(k)];
                a = (a < 0.0 ? -1.0 : 1.0) * std::sqrt(expP[static_cast<size_t>(g) * bs + static_cast<size_t>(k)]);
            }
    }
    // Calibration against the exact modal sum (Bank fits his fixed-pole numerators to the target response; here the
    // shapes are fixed and one gain per pole is fitted). The statistical matching above assumes incoherent modes,
    // but with growing modal overlap the true response is partly coherent (it tends to the infinite plate's), and
    // the poles fell short by up to ~20 dB at 10 kHz. Band power of bridge -> board-point transfers, a few
    // frequencies per pole, exact sum over the physical modes near each frequency; smoothed over neighbouring poles.
    {
        constexpr int kPts = 8, kFreq = 6;
        const double pts[kPts][2] = {{0.37, 0.71}, {0.62, 0.33}, {0.21, 0.45}, {0.81, 0.58}, {0.48, 0.24}, {0.33, 0.88}, {0.67, 0.67}, {0.13, 0.19}};
        const int segs[kPts] = {1, 5, 9, 2, 7, 11, 3, 6};
        std::vector<double> psiP(static_cast<size_t>(kPts) * bs, 0.0), psiE(static_cast<size_t>(kPts) * bs, 0.0);
        std::vector<std::array<double, kPts>> psiJ(static_cast<size_t>(J));
        for (int j = 0; j < J; ++j)
            for (int p = 0; p < kPts; ++p)
            {
                const double sh = std::sin(plate[static_cast<size_t>(j)].m * kPi * pts[p][0]) * std::sin(plate[static_cast<size_t>(j)].n * kPi * pts[p][1]);
                psiJ[static_cast<size_t>(j)][static_cast<size_t>(p)] = sh;
                for (int e = bd.physBegin[static_cast<size_t>(j)]; e < bd.physBegin[static_cast<size_t>(j) + 1]; ++e)
                {
                    const size_t q = static_cast<size_t>(p) * bs + static_cast<size_t>(bd.mapPole[static_cast<size_t>(e)]);
                    psiP[q] += bd.mapCoef[static_cast<size_t>(e)] * sh;
                    psiE[q] += bd.mapCoef[static_cast<size_t>(e)] * bd.mapCoef[static_cast<size_t>(e)] * sh * sh;
                }
            }
        // the board points as the engine's mic projections see them (band power, see the segment drives above)
        for (int p = 0; p < kPts; ++p)
            for (int k = Klow; k < K; ++k)
            {
                const size_t q = static_cast<size_t>(p) * bs + static_cast<size_t>(k);
                psiP[q] = (psiP[q] < 0.0 ? -1.0 : 1.0) * std::sqrt(psiE[q]);
            }
        // i w / (wm^2 - w^2 + 2 i sm w), written out (std::complex division dominated the solve time)
        auto resp = [](double wm, double sm, double w) {
            const double a = wm * wm - w * w, b = 2.0 * sm * w, d = w / (a * a + b * b);
            return std::complex<double>(b * d, a * d);
        };
        std::vector<std::complex<double>> rJ(static_cast<size_t>(J)), rK(static_cast<size_t>(K));
        // target: exact band power per pole band (computed once); pole responses per (band sample, pair, pole) are
        // linear in each pole's squared gain x_k, so the fit iterates x on the band-power ratios (damped, smoothed:
        // a pole's off-resonant tail reaches the neighbouring bands, so a one-shot local correction undershoots)
        const int NS = K * kFreq;
        std::vector<double> pTrue(static_cast<size_t>(K), 0.0);
        std::vector<std::complex<double>> A(static_cast<size_t>(NS) * kPts * static_cast<size_t>(K));
        // each pole's band: between the geometric midpoints to its neighbours
        auto poleF = [&](int k) { return bd.omega[static_cast<size_t>(std::clamp(k, 0, K - 1))] / (2.0 * kPi); };
        for (int s = 0; s < NS; ++s)
        {
            const int k = s / kFreq;
            const double lo = k > 0 ? std::sqrt(poleF(k - 1) * poleF(k)) : poleF(0) * poleF(0) / std::sqrt(poleF(0) * poleF(1));
            const double hi = k < K - 1 ? std::sqrt(poleF(k) * poleF(k + 1)) : poleF(K - 1) * poleF(K - 1) / std::sqrt(poleF(K - 2) * poleF(K - 1));
            const double w = 2.0 * kPi * lo * std::pow(hi / lo, (s % kFreq + 0.5) / kFreq);
            // the modal responses depend on the frequency only: once per sample, shared by all pairs
            for (int j = 0; j < J; ++j) rJ[static_cast<size_t>(j)] = resp(bd.physOmega[static_cast<size_t>(j)], sigJ[static_cast<size_t>(j)], w);
            for (int kk = 0; kk < K; ++kk) rK[static_cast<size_t>(kk)] = resp(bd.omega[static_cast<size_t>(kk)], sigK[static_cast<size_t>(kk)], w);
            for (int p = 0; p < kPts; ++p)
            {
                const size_t g = static_cast<size_t>(segs[p]);
                std::complex<double> Ht(0.0, 0.0);
                for (int j = 0; j < J; ++j)
                    Ht += phiJ[static_cast<size_t>(j)][g] * psiJ[static_cast<size_t>(j)][static_cast<size_t>(p)] * rJ[static_cast<size_t>(j)];
                pTrue[static_cast<size_t>(s / kFreq)] += std::norm(Ht);
                for (int kk = 0; kk < K; ++kk)
                    A[(static_cast<size_t>(s) * kPts + static_cast<size_t>(p)) * static_cast<size_t>(K) + static_cast<size_t>(kk)] =
                        segAcc[g * bs + static_cast<size_t>(kk)] * psiP[static_cast<size_t>(p) * bs + static_cast<size_t>(kk)] * rK[static_cast<size_t>(kk)];
            }
        }
        std::vector<double> x(static_cast<size_t>(K), 1.0), logRatio(static_cast<size_t>(K), 0.0);
        for (int it = 0; it < 24; ++it)
        {
            std::vector<double> pPole(static_cast<size_t>(K), 0.0);
            for (int s = 0; s < NS; ++s)
                for (int p = 0; p < kPts; ++p)
                {
                    const std::complex<double>* a = &A[(static_cast<size_t>(s) * kPts + static_cast<size_t>(p)) * static_cast<size_t>(K)];
                    std::complex<double> H(0.0, 0.0);
                    for (int kk = 0; kk < K; ++kk) H += x[static_cast<size_t>(kk)] * a[kk];
                    pPole[static_cast<size_t>(s / kFreq)] += std::norm(H);
                }
            for (int k = 0; k < K; ++k) logRatio[static_cast<size_t>(k)] = std::log(std::max(pTrue[static_cast<size_t>(k)], 1e-300) / std::max(pPole[static_cast<size_t>(k)], 1e-300));
            for (int k = 0; k < K; ++k)
            {
                double s = 0.0;
                int n = 0;
                for (int d = -1; d <= 1; ++d)
                    if (k + d >= 0 && k + d < K) s += logRatio[static_cast<size_t>(k + d)], ++n;
                // power ~ x^2: half the log ratio would be a full step; take a damped 0.35. The resolved low modes
                // keep their exact shapes (x = 1).
                if (k >= Klow) x[static_cast<size_t>(k)] = std::clamp(x[static_cast<size_t>(k)] * std::exp(0.35 * s / n), 1e-3, 1e3);
            }
        }
        for (int k = 0; k < K; ++k)
        {
            // x scales a transfer (two shapes): each shape carries sqrt(x)
            const double eta = std::sqrt(x[static_cast<size_t>(k)]);
            for (int g = 0; g < kNumSegments; ++g) segAcc[static_cast<size_t>(g) * bs + static_cast<size_t>(k)] *= eta;
            volAcc[static_cast<size_t>(k)] *= eta;
            Ak[static_cast<size_t>(k)] = eta; // reused: per-pole gain for the coefficients
        }
        for (size_t e = 0; e < bd.mapCoef.size(); ++e) bd.mapCoef[e] = static_cast<float>(bd.mapCoef[e] * Ak[static_cast<size_t>(bd.mapPole[e])]);
    }
    for (int k = 0; k < K; ++k)
    {
        const double w = bd.omega[static_cast<size_t>(k)];
        bd.volume[static_cast<size_t>(k)] = static_cast<float>(volAcc[static_cast<size_t>(k)]);
        for (int g = 0; g < kNumSegments; ++g)
        {
            const double phi = segAcc[static_cast<size_t>(g) * bs + static_cast<size_t>(k)];
            bd.segPhi[static_cast<size_t>(g)][static_cast<size_t>(k)] = static_cast<float>(phi);
            bd.segIn[static_cast<size_t>(g)][static_cast<size_t>(k)] = static_cast<float>(T * phi / (modalMass * w));
        }
    }
    bd.lowest = static_cast<float>(plate.front().f);
    const double bridgeMass = P(kBridgeMass) * 0.12;
    const double Yinf = pc.Yinf / std::sqrt(3.0);
    bd.yinf = static_cast<float>(Yinf);
    {
        // direct bridge field above coincidence (Engine: mass law below fc, this ratio above): at 2 fc the free wave's
        // radiation loss factor rho c / (w m'') / sqrt(1 - fc / f) against the wood loss
        bd.coincidenceHz = static_cast<float>(fc);
        const double w2 = 2.0 * kPi * 2.0 * fc;
        const double etaRad = kAirDensity * kSpeedOfSound / (w2 * pc.massPerArea) * std::sqrt(2.0);
        const double share = etaRad / (etaRad + std::max(ps.loss, 1e-4));
        const double ratio = Yinf * share * 12.0 * kPi * kSpeedOfSound * pc.massPerArea * pc.massPerArea / kAirDensity;
        bd.directShelf = static_cast<float>(std::clamp(std::sqrt(ratio), 1.0, 30.0));
    }

    // Driving-point admittance of a bridge segment (sets the strings' bridge losses): the exact sum over the
    // lowest physical modes + smooth infinite-plate tail above them, then the local bridge mass in series:
    // Y' = Y / (1 + i w m Y).
    const int Jadm = std::min(J, kAdmittanceModes);
    const double fTop = plate[static_cast<size_t>(Jadm - 1)].f;
    // per segment: phi^2 / M, wm^2 and 2 sm of the admittance modes, contiguous (this sum runs for every partial)
    std::vector<double> admC(static_cast<size_t>(kNumSegments * Jadm)), admW2(static_cast<size_t>(Jadm)), admS2(static_cast<size_t>(Jadm));
    // Modal overlap: the rectangular plate's modes are sparser and (at the default loss) sharper than a real board's,
    // whose outline, ribs, bridges and rim split and spread them (measured overlap rises to ~0.7 by ~500 Hz, Ege,
    // Boutillon & Rebillat 2013, at a ~2 % loss factor and a near-constant modal density, so it keeps growing ~f). With
    // the bare plate's Q ~100 peaks a partial that landed on one got a 5-10x bridge
    // loss (F5's fundamental: 1.9 /s against ~0.17 for its neighbours): that note plucked and died while the next rang
    // on - the register-dependent twang that moved when the board's size or density moved the modes. Each admittance
    // mode is therefore damped to at least that overlap (sigma >= overlap pi spacing); the low bass stays exact.
    for (int j = 0; j < Jadm; ++j)
    {
        const double fj = plate[static_cast<size_t>(j)].f;
        const double rf = fj / kAdmOverlapHz;
        const double overlap = overlapScale * kAdmOverlap * (rf < 1.0 ? rf * std::sqrt(rf) : rf);
        admW2[static_cast<size_t>(j)] = static_cast<double>(bd.physOmega[static_cast<size_t>(j)]) * bd.physOmega[static_cast<size_t>(j)];
        admS2[static_cast<size_t>(j)] = 2.0 * std::max(sigJ[static_cast<size_t>(j)], overlap * kPi * localSpacing(j));
        for (int g = 0; g < kNumSegments; ++g)
        {
            const double ph = phiJ[static_cast<size_t>(j)][static_cast<size_t>(g)];
            admC[static_cast<size_t>(g * Jadm + j)] = ph * ph / modalMass;
        }
    }
    auto plateAdmittance = [&](int g, double w) {
        // sum c_j i w / (wm^2 - w^2 + i 2 sm w), in real arithmetic
        double re = 0.0, im = 0.0;
        const double* c = &admC[static_cast<size_t>(g * Jadm)];
        const double w2 = w * w;
        for (int j = 0; j < Jadm; ++j)
        {
            const double a = admW2[static_cast<size_t>(j)] - w2, b = admS2[static_cast<size_t>(j)] * w, d = c[j] * w / (a * a + b * b);
            re += b * d;
            im += a * d;
        }
        const double f = w / (2.0 * kPi);
        return std::complex<double>(re + Yinf * (f * f / (f * f + fTop * fTop)), im);
    };
    // The bridge mass: the fraction of the bare-plate motion left at the bridge. It acts against the board's average
    // admittance (smoothed over the modes, below): a smooth mass-law factor |1 + i w m Y_smooth|^-2. A lumped mass in
    // series with the exact modal sum, Y / (1 + i w m Y), resonated with the plate's spring-like reactance below every
    // mode (w m Im Y -> 1): sharp 5-10x peaks of Re Y between modes (F5: 3.3e-3 against 6.6e-4 for the bare plate),
    // so single notes drew a large bridge loss, plucked and died fast (the register-dependent treble twang). The real
    // bridge is glued along the board; its mass is part of the board's modes, not a resonator on each of them.
    // The smooth admittance: the modal sum with every mode broadened to ~+-10 % (Q ~ 5), tabulated per segment on a
    // log grid. Its reactance is the board's average (spring-like low, mass-like high, where it adds to the bridge mass).
    constexpr int kSmoothPts = 192;
    constexpr double kSmoothLo = 15.0, kSmoothHi = 24000.0;
    const double smoothStep = std::log(kSmoothHi / kSmoothLo) / (kSmoothPts - 1);
    std::vector<std::complex<double>> smoothY(static_cast<size_t>(kNumSegments * kSmoothPts));
    for (int q = 0; q < kSmoothPts; ++q)
    {
        const double f = kSmoothLo * std::exp(smoothStep * q), w = 2.0 * kPi * f, w2 = w * w;
        for (int g = 0; g < kNumSegments; ++g)
        {
            double re = 0.0, im = 0.0;
            const double* c = &admC[static_cast<size_t>(g * Jadm)];
            for (int j = 0; j < Jadm; ++j)
            {
                const double sj = std::max(0.5 * admS2[static_cast<size_t>(j)], 0.1 * bd.physOmega[static_cast<size_t>(j)]);
                const double a = admW2[static_cast<size_t>(j)] - w2, b = 2.0 * sj * w, d = c[j] * w / (a * a + b * b);
                re += b * d;
                im += a * d;
            }
            smoothY[static_cast<size_t>(g * kSmoothPts + q)] = std::complex<double>(re + Yinf * (f * f / (f * f + fTop * fTop)), im);
        }
    }
    // (power factor: Re Y' = Re Y / |1 + i w m Y_smooth|^2 for the series mass)
    auto massFactor = [&](int g, double w) {
        const double u = std::clamp(std::log(w / (2.0 * kPi * kSmoothLo)) / smoothStep, 0.0, kSmoothPts - 1.001);
        const int q = static_cast<int>(u);
        const double fr = u - q;
        const std::complex<double> Ys = (1.0 - fr) * smoothY[static_cast<size_t>(g * kSmoothPts + q)] + fr * smoothY[static_cast<size_t>(g * kSmoothPts + q + 1)];
        return 1.0 / std::norm(1.0 + std::complex<double>(0.0, w * bridgeMass) * Ys);
    };
    auto admittance = [&](int g, double w) { return plateAdmittance(g, w) * massFactor(g, w); };
    // Effective resistive admittance for a string partial whose bridge loss is K Re Y (K = 2 f0 Z0 x coupling). The
    // bridge loss is a weak-coupling result: each board mode j adds s_j = K Re Y_j. Once s_j approaches the mode's own
    // damping, string partial and board mode are strongly coupled - they split into two normal modes that beat and
    // decay together, neither faster than (sigma_s + sigma_j) / 2 (the slower of two coupled resonators at equal
    // tuning: sigma_j / 2 (1 - sqrt(1 - 4 s / sigma_j))). Unsaturated, F#2's fundamental on the (2, 2) mode drew
    // 8.6 /s from a mode damped at 4.7 /s (a dead note).
    auto bridgeResistance = [&](int g, double w, double K) {
        const double mf = massFactor(g, w);
        if (K <= 0.0) return admittance(g, w).real();
        double sum = 0.0;
        const double* c = &admC[static_cast<size_t>(g * Jadm)];
        const double w2 = w * w;
        for (int j = 0; j < Jadm; ++j)
        {
            const double a = admW2[static_cast<size_t>(j)] - w2, b = admS2[static_cast<size_t>(j)] * w;
            const double s = K * mf * c[j] * w * b / (a * a + b * b), sj = 0.5 * admS2[static_cast<size_t>(j)];
            if (s < 0.01 * sj) sum += s * (1.0 + s / sj); // series of the exact form (the common case)
            else sum += s < 0.25 * sj ? 0.5 * sj * (1.0 - std::sqrt(1.0 - 4.0 * s / sj)) : 0.5 * sj;
        }
        const double f = w / (2.0 * kPi);
        return sum / K + Yinf * (f * f / (f * f + fTop * fTop)) * mf;
    };
    // the drive-point admittance of the pole board the engine runs (what the sympathetic strings are driven through)
    auto poleAdmittance = [&](int g, double w) {
        std::complex<double> Y(0.0, 0.0);
        for (int k = 0; k < bd.modes; ++k)
        {
            const double ph = bd.segPhi[static_cast<size_t>(g)][static_cast<size_t>(k)], wk = bd.omega[static_cast<size_t>(k)];
            Y += ph * ph / modalMass * std::complex<double>(0.0, w) / std::complex<double>(wk * wk - w * w, 2.0 * bd.sigma[static_cast<size_t>(k)] * w);
        }
        return Y;
    };

    // plate (iron frame) and air
    static const double kPlateBase[kNumPlateModes] = {212, 337, 521, 763, 1049, 1484, 2097, 2903};
    for (int i = 0; i < kNumPlateModes; ++i)
    {
        const double f = kPlateBase[i] * P(kPlateFreq);
        const double sigma = kPi * f / P(kPlateQ);
        const bool ok = f < fMax;
        bd.plateCos[i] = ok ? static_cast<float>(std::cos(2.0 * kPi * f * T)) : 1.0f;
        bd.plateSin[i] = ok ? static_cast<float>(std::sin(2.0 * kPi * f * T)) : 0.0f;
        bd.plateDecay[i] = static_cast<float>(std::exp(-sigma * T));
        bd.plateGain[i] = ok ? static_cast<float>(1.0 / std::sqrt(1.0 + i)) : 0.0f;
        // Physical frame modes (impact knock): the cast-iron plate (~160 kg on a concert grand, scaled with the
        // board) takes the hammer's reaction at the capo/agraffe line and the backcheck catch through the action.
        // Modal mass 1/4 of the plate, drive-point shape +-0.6 (heavy capo bar), radiation of an unbaffled,
        // perforated 15 mm cast-iron plate (coincidence ~1 kHz, half the baffled efficiency).
        const double plateMass = std::clamp(160.0 * area, 2.0, 800.0);
        const double shape = 0.6 * (hashUnit(static_cast<uint32_t>(i), 77u) >= 0.0 ? 1.0 : -1.0);
        const double r2 = (f / 1050.0) * (f / 1050.0);
        const double effF = 0.5 * r2 / (1.0 + r2);
        bd.frameIn[i] = ok ? static_cast<float>(T * shape / (0.25 * plateMass)) : 0.0f;
        bd.frameRad[i] = static_cast<float>(kAirDensity * kSpeedOfSound * std::sqrt(effF * 0.6 * ps.width * ps.length / (4.0 * kPi)));
    }
    bd.cavityVolume = static_cast<float>(P(kCavityVolume));

    // ----------------------------------------------------------------- strings
    WireSpec wire;
    wire.coreDensity = P(kCoreDensity);
    wire.wrapDensity = P(kWrapDensity);
    wire.youngs = P(kCoreYoungs) * 1e9;
    const double maxLen = P(kScaleLength);
    const double lenScale = P(kLengthScale);
    const double diaScale = P(kDiameterScale);
    const double wrapRatio = P(kWrapRatio);
    wire.wrapStiffness = P(kWrapStiffness) * 0.01;

    auto wireFor = [&](int k) {
        WireSpec w = wire;
        w.coreDiameter = defaultCoreDiameter(k) * diaScale;
        w.wrapDiameter = defaultWrapDiameter(k, woundBreakKey, w.coreDiameter, wrapRatio);
        return w;
    };
    auto lengthFor = [&](int k) {
        const double fet = 440.0 * std::pow(2.0, (k + kLowestNote - 69) / 12.0);
        return scaleLength(fet, maxLen) * lenScale;
    };

    // pass 1: inharmonicity at nominal pitch (for the stretch)
    std::array<double, 128> Bnote {};
    if (isString)
        for (int k = 0; k < kNumKeys; ++k)
        {
            const double fet = 440.0 * std::pow(2.0, (k + kLowestNote - 69) / 12.0);
            Bnote[static_cast<size_t>(k + kLowestNote)] = solveString(fet, lengthFor(k), wireFor(k)).B;
        }

    // tuning
    ScalaTuning scala;
    const bool useScala = static_cast<int>(P(kTuningSource)) == 1 && !in.scl.empty() && parseScl(in.scl, scala);
    if (useScala && !in.kbm.empty()) parseKbm(in.kbm, scala);
    std::array<float, 128> detune {};
    for (int n = 0; n < 128; ++n) detune[static_cast<size_t>(n)] = keymap(kMapDetune, n, 0.0f);
    TuningRequest tr;
    tr.a4 = P(kA4);
    tr.temperament = static_cast<Temperament>(std::clamp(static_cast<int>(P(kTemperament)), 0, static_cast<int>(Temperament::Count) - 1));
    tr.root = static_cast<int>(P(kTemperamentRoot));
    tr.stretch = isString ? P(kStretch) : 0.0;
    tr.octave = static_cast<OctaveType>(std::clamp(static_cast<int>(P(kOctaveType)), 0, 3));
    tr.scala = useScala ? &scala : nullptr;
    tr.detuneCents = detune.data();
    const auto tuning = computeTuning(tr, Bnote);

    const int unisonOverride = static_cast<int>(P(kUnisonCount));
    const int bichord = static_cast<int>(P(kBichordStart));
    const int trichord = static_cast<int>(P(kTrichordStart));
    const double unisonDetune = P(kUnisonDetune);
    const double polShare = P(kPolarization);
    const double polSplit = std::pow(2.0, P(kPolarizationDetune) / 1200.0);
    const double airDamp = P(kAirDamping);
    const double hf = P(kHfDamping) * kHfLoss;
    const double coreLoss = P(kCoreLoss);
    const double wrapFriction = P(kWrapFriction);
    const double coupling = P(kBridgeCoupling) * kBridgeLossScale;
    const double pinCoupling = std::sin(P(kPinAngle) * kPi / 180.0);
    const double strikeBase = P(kStrikePoint), strikeTilt = P(kStrikeTilt);
    const double contactW = P(kContactWidth) * 1e-3;
    const double flatten = P(kFlattening);
    const double damperPos = P(kDamperPosition), damperW = P(kDamperWidth) * 1e-3, damperWear = P(kDamperWear);
    const double damperStrength = P(kDamperStrength);
    const int damperGeom = static_cast<int>(P(kDamperGeometry));
    const int prepType = std::clamp(static_cast<int>(P(kPrepType)), 0, 6);
    const double prepPos = P(kPrepPosition), prepMass = P(kPrepMass) * 1e-3, prepDampScale = P(kPrepDamping), prepRattle = P(kPrepRattle);
    const double prepGlobal = P(kPrepAmount);
    const int sympModes = static_cast<int>(P(kSympModes));
    const double agraffe = P(kAgraffeFriction), play = P(kAgraffePlay);
    const double irregularity = isString ? P(kPartialIrregularity) : 0.0;
    const double duplexRatio = P(kDuplexRatio), duplexDamp = P(kDuplexDamping);

    for (int k = 0; k < kNumKeys; ++k)
    {
        KeyDesign& kd = D.keys[static_cast<size_t>(k)];
        const int note = k + kLowestNote;
        kd.note = note;
        int strings = note < bichord ? 1 : (note < trichord ? 2 : 3);
        if (unisonOverride > 0) strings = unisonOverride;
        kd.strings = strings;
        kd.segment = k < woundBreakKey ? std::min(2, static_cast<int>(3.0 * k / std::max(1, woundBreakKey)))
                                       : 3 + std::min(8, static_cast<int>(9.0 * (k - woundBreakKey) / std::max(1, kNumKeys - woundBreakKey)));
        kd.gain = static_cast<float>(dbToGain(keymap(kMapGain, note, 0.0f)));
        const double p1 = tuning[static_cast<size_t>(note)];
        const double L = lengthFor(k);
        const WireSpec w = wireFor(k);
        // Mersenne for the zero-stiffness f0 so that the first *partial* lands on the tuning target.
        StringPhysics sp = solveString(p1, L, w);
        double f0 = isString ? p1 / std::sqrt(1.0 + sp.B) : p1;
        sp = solveString(f0, L, w);
        if (isString) f0 = p1 / std::sqrt(1.0 + sp.B);
        kd.p1 = static_cast<float>(p1);
        kd.B = isString ? static_cast<float>(sp.B) : 0.0f;
        const double Z0 = sp.impedance;
        const double M = sp.modalMass;
        const double prepAmt = prepGlobal * keymap(kMapPrep, note, 0.0f);
        const PrepTraits& pt = kPrep[prepType];
        const double strikeXi = std::clamp(strikeBase + strikeTilt * (k - 44) / 44.0 + keymap(kMapStrike, note, 0.0f), 0.01, 0.99);
        const double wNarrow = contactW / L, wWide = (contactW + 0.015 * flatten) / L;
        const bool wound = w.wrapDiameter > 0.0;
        // Air (viscous) drag is a force per unit length ~ the outer diameter, so its decay rate goes as diameter / mass
        // per length. "Air damping" is the plain wires' value; a wound string gets it times (D / d_core) (mu_core / mu)
        // against its own bare core (continuous at the wound break; D1, 4.7 mm over a 1.54 mm core, 0.12 kg/m: ~0.36).
        // The same rate for every string gave the bass a ~10 s T60 ceiling (D1 partial 1: 0.5 of 0.7 /s), while
        // recorded low-bass fundamentals ring 20-30 s.
        double airDampKey = airDamp;
        if (isString && wound)
        {
            const double outerD = w.coreDiameter + 2.0 * w.wrapDiameter;
            const double muCore = w.coreDensity * kPi * 0.25 * w.coreDiameter * w.coreDiameter;
            airDampKey *= std::min(1.0, outerD / w.coreDiameter * muCore / sp.mu);
        }
        const double wrapFrac = wound ? std::min(1.0, w.wrapDiameter / (w.coreDiameter * std::max(wrapRatio, 0.05))) : 0.0;

        // damper geometry: wedge on multi-string bass/tenor, flat on the treble
        int geom = damperGeom;
        if (geom == 0) geom = (strings >= 2 && note < 72) ? 1 : (note < 72 ? 2 : 3);
        const double geomGain = geom == 1 ? 1.3 : (geom == 2 ? 1.0 : 0.7);
        const double geomWidth = geom == 3 ? 0.8 : 1.0;
        const double dampT60 = 0.08 + 0.45 * std::exp(-p1 / 180.0);
        const double sigmaDampBase = 6.91 / dampT60 * damperStrength * geomGain * std::pow(2.0, keymap(kMapDamper, note, 0.0f));
        const double dW = damperW * geomWidth / L;
        auto damperShape = [&](int n) {
            // spatial average of phi^2 over the felt: 1/2 - 1/2 cos(2 k xi) sinc(k w)
            const double kn = modeWavenumber(vib, n);
            if (isString) return 0.5 - 0.5 * std::cos(2.0 * kn * damperPos) * sinc(kn * dW);
            const double s = modeShapeAveraged(vib, n, damperPos, dW);
            return s * s;
        };
        const double S1 = std::max(damperShape(1), 0.05);

        // count modes below the band limit. The richness budget is per key (strings x partials): single and bichord
        // bass strings get the partials a trichord would use (up to kMaxModes), so the low bass is not cut off at
        // 64 x f1 (~2.4 kHz for D1: its partials reach the bridge almost undiminished far above that).
        const int keyModes = std::min(kMaxModes, maxModes * kMaxStrings / std::max(1, strings));
        int modes = 0;
        for (int n = 1; n <= keyModes; ++n)
        {
            if (p1 * modeRatio(vib, n, sp.B) * polSplit >= fMax) break;
            modes = n;
        }
        modes = std::max(modes, 1);

        for (int s = 0; s < kMaxStrings; ++s)
        {
            StringBank& b = kd.str[s];
            if (s >= strings)
            {
                sizeBank(b, 1);
                b.modes = 0;
                continue;
            }
            sizeBank(b, modes);
            double cents = 0.0;
            const double spread = unisonDetune * keymap(kMapUnison, note, 1.0f);
            if (strings == 2) cents = (s == 0 ? -0.5 : 0.5) * spread;
            if (strings == 3) cents = (s == 0 ? 0.0 : (s == 1 ? -0.5 : 0.5)) * spread;
            cents += 0.15 * spread * hashUnit(static_cast<uint32_t>(note), static_cast<uint32_t>(s + 11));
            const double ps1 = p1 * std::pow(2.0, cents / 1200.0);
            b.tension = static_cast<float>(sp.tension);
            b.length = static_cast<float>(L);
            b.mu = static_cast<float>(sp.mu);
            b.B = kd.B;
            b.p1 = static_cast<float>(ps1);
            const double eps = std::max(0.0, polShare + P(kHammerWear) * 0.08 * hashUnit(static_cast<uint32_t>(note), static_cast<uint32_t>(s + 3)));
            kd.hammer.horizontal[s] = static_cast<float>(eps);
            // String non-uniformity: every partial of every string and polarization is a little off the ideal series
            // (independently), which is what makes unisons and polarizations beat differently partial by partial
            // (false beats). Largest on wound bass strings and on the short, stiff top-octave strings.
            const double regWeight = 1.0 + 1.5 * clamp01(static_cast<double>(woundBreakKey - k) / std::max(1, woundBreakKey))
                                     + 1.5 * clamp01((k - 63) / 24.0);
            const double irrWeight = irregularity * regWeight;
            // axis tilt: small in the plain-wire mid register (whose unisons already beat), strong at the extremes
            const double tiltScale = 0.45 * irregularity * (regWeight - 0.7);
            for (int pol = 0; pol < 2; ++pol)
                for (int n = 1; n <= modes; ++n)
                {
                    const size_t i = static_cast<size_t>(pol * b.stride + n - 1);
                    double f = ps1 * modeRatio(vib, n, sp.B) * (pol ? polSplit : 1.0);
                    if (irrWeight > 0.0)
                    {
                        // the first partial stays close to the tuning (except at the extremes, where unisons are hard
                        // to set and rarely pure); higher partials wander more
                        const double c = irrWeight * (n == 1 ? 0.25 * regWeight : 0.5 * std::sqrt(static_cast<double>(n)))
                                         * hashUnit(static_cast<uint32_t>(note * 8 + s * 2 + pol), static_cast<uint32_t>(n + 1000));
                        f *= std::pow(2.0, c / 1200.0);
                    }
                    // preparation: Rayleigh point-mass shift
                    const double phiP = modeShape(vib, n, prepPos);
                    if (prepAmt > 0.0) f /= std::sqrt(1.0 + prepAmt * prepMass * pt.massScale / M * phiP * phiP);
                    const double om = 2.0 * kPi * f;
                    // Polarization axes: an irregular string (twisted pin, non-round core, uneven winding) does not
                    // vibrate in exactly vertical/horizontal eigen-planes, and the tilt differs from partial to partial.
                    // The hammer then excites both members of a tilted pair and both reach the bridge: the partial
                    // beats ("false beats") and decays unevenly - even on a single bass string. Mostly small, a few large.
                    double tilt = 0.0;
                    if (tiltScale > 0.0)
                    {
                        const double h = hashUnit(static_cast<uint32_t>(note * 8 + s), static_cast<uint32_t>(n + 5000));
                        tilt = std::clamp(tiltScale * h * std::abs(h), -0.8, 0.8); // rad (default: mid <= 12 deg, extremes <= 45 deg)
                    }
                    const double ct = std::cos(tilt), st = std::sin(tilt);
                    const double vert = pol == 0 ? ct : -st;  // vertical component of this eigen-mode
                    const double horiz = pol == 0 ? st : ct;  // horizontal component
                    // losses
                    // Bridge loss: each string's own share (load 1); the other unison strings' share is the explicit
                    // coupling below (bridgeW), so in-phase and out-of-phase unison motion decay differently.
                    const double loadV = 1.0, loadH = 0.05 + 0.5 * pinCoupling * pinCoupling;
                    const double unisonLoad = vert * vert * loadV + horiz * horiz * loadH;
                    const double Kb = 2.0 * f0 * Z0 * coupling;
                    const double sigmaBridge = Kb * std::max(bridgeResistance(kd.segment, om, Kb), 0.0);
                    double sigma = airDampKey + 0.5 * coreLoss * om + hf * om * om + wrapFriction * wrapFrac * kWrapLoss * om * om
                                   + sigmaBridge * unisonLoad + (1.0 - agraffe) * 0.15;
                    b.bridgeW[i] = strings > 1 ? static_cast<float>(std::sqrt(T * sigmaBridge) * vert) : 0.0f;
                    b.sigmaB[i] = static_cast<float>(sigmaBridge * unisonLoad);
                    if (prepAmt > 0.0) sigma += prepAmt * prepDampScale * pt.sigma * phiP * phiP;
                    double sd = sigmaDampBase * damperShape(n) / S1;
                    sd *= 1.0 - damperWear * (1.0 - std::exp(-f / 2500.0));
                    b.cosw[i] = static_cast<float>(std::cos(om * T));
                    b.sinw[i] = static_cast<float>(std::sin(om * T));
                    b.omega[i] = static_cast<float>(om);
                    b.sigma[i] = static_cast<float>(std::min(sigma, 0.25 * sr));
                    b.sigmaDamp[i] = static_cast<float>(std::min(sd, 0.25 * sr));
                    // excitation and coupling
                    const double phiN = modeShapeAveraged(vib, n, strikeXi, wNarrow);
                    const double phiW = modeShapeAveraged(vib, n, strikeXi, wWide);
                    const double g = T / (M * om);
                    const double polGain = vert + eps * horiz; // the hammer pushes vertically, with a small sideways share
                    b.in[i] = static_cast<float>(g * phiN * polGain);
                    b.inWide[i] = static_cast<float>(g * phiW * polGain);
                    if (pol == 0)
                    {
                        b.disp[i] = static_cast<float>(phiN * ct);
                        b.dispWide[i] = static_cast<float>(phiW * ct);
                        b.prep[i] = static_cast<float>(phiP);
                        b.prepIn[i] = static_cast<float>(g * phiP);
                    }
                    const double kn = modeWavenumber(vib, n);
                    const double sign = (n & 1) ? -1.0 : 1.0;
                    b.out[i] = static_cast<float>(sp.tension * kn / L * sign * (vert + pinCoupling * horiz));
                    b.nlw[i] = isString ? static_cast<float>(sp.EA / 8.0 * (kn / L) * (kn / L) / sp.tension) : 0.0f;
                }
            if (s == 0) kd.t60 = static_cast<float>(6.91 / std::max(1e-6f, b.sigma[0]));
        }

        // hammer / exciter
        HammerDesign& h = kd.hammer;
        h.type = exc;
        // Felt calibrated to Chaigne & Askenfelt (1994) / Stulov: ~1.1e5 N/m at 0.4 mm compression for C4,
        // softer in the bass, stiffer in the treble; the exponent grows towards the treble (2.2 .. 2.8).
        const double massBase = (0.011 - 0.006 * k / 87.0) * P(kHammerMass);
        const double pBase = P(kFeltExponent) + 0.6 * (k / 87.0 - 0.45);
        const double klin = 8.0e4 * std::pow(6.0, k / 87.0) * P(kHammerHardness) * std::pow(2.0, keymap(kMapHardness, note, 0.0f));
        double mass = massBase, p = pBase, kl = klin, alpha = P(kHysteresis) * 1e-6;
        switch (exc)
        {
            case Exciter::Mallet: mass *= 3.0; p = 1.5; kl *= 6.0; alpha *= 0.1; break;
            case Exciter::RubberHammer: mass *= 1.5; p = 1.3; kl *= 0.3; alpha *= 3.0; break;
            case Exciter::Plectrum: p = 1.0; kl = 2500.0 * P(kHammerHardness); break;
            case Exciter::EBow: p = 1.0; break;
            default: break;
        }
        h.mass = static_cast<float>(mass);
        h.p = static_cast<float>(p);
        h.K = static_cast<float>(kl / (p * std::pow(kDeltaRef, p - 1.0)));
        h.alphaOverT = static_cast<float>(alpha * sr);
        for (int s = 0; s < strings; ++s)
            h.offset[s] = static_cast<float>(P(kUnisonTilt) * (s - 0.5 * (strings - 1)) * 0.4e-3
                                             + P(kHammerWear) * 0.15e-3 * hashUnit(static_cast<uint32_t>(note), static_cast<uint32_t>(s + 7)));
        h.contactWidth = static_cast<float>(contactW);
        h.flatten = static_cast<float>(flatten);

        // sympathetic bank: string 0, vertical polarization, all unisons moving together
        SympBank& sb = kd.symp;
        sb.modes = std::min(sympModes, modes);
        sb.stride = roundUp8(std::max(sb.modes, 1));
        for (auto* x : {&sb.cosw, &sb.sinw, &sb.sigma, &sb.sigmaDamp, &sb.in, &sb.out, &sb.loadNum, &sb.restSigma})
            x->assign(static_cast<size_t>(sb.stride), 0.0f);
        std::fill(sb.cosw.begin(), sb.cosw.end(), 1.0f);
        for (int n = 1; n <= sb.modes; ++n)
        {
            const size_t i = static_cast<size_t>(n - 1);
            const StringBank& b = kd.str[0];
            sb.cosw[i] = b.cosw[i];
            sb.sinw[i] = b.sinw[i];
            // all unison strings moving together (in phase): each feels the bridge loss of the others too
            sb.sigma[i] = b.sigma[i] + static_cast<float>((strings - 1) * b.bridgeW[i] * b.bridgeW[i] / T);
            sb.sigmaDamp[i] = b.sigmaDamp[i];
            // moving-boundary drive: q_n'' = a_bridge * 2 (-1)^n / k_n.
            // The engine's bridge acceleration comes from the pole board (board A, bare plate, smoothed), but the
            // strings' own bridge losses see the exact resistive admittance of the stiffened, mass-loaded bridge,
            // c Re Y. Worked through, the feed-forward exchange rate between two strings at one frequency is
            // T out_i out_j |Y_drive| / (2 M omega), and the energy-consistent one (two strings on a shared resistive
            // bridge, the unison coupling) is the same with c Re Y. So the drive carries c Re Y / |Y_poles| at the
            // receiver's own segment and frequency: exactly the admittance its loss sees. (The former c x mass
            // loading^2 assumed board and loss admittance were equal; the pole board's smoothed |Y| over-drove low
            // partials 2.5-7x, and the halo grew ~coupling^2 instead of saturating.)
            const double kn = modeWavenumber(vib, n);
            const std::complex<double> Yl = admittance(kd.segment, b.omega[i]);
            const double Yp = std::max(std::abs(poleAdmittance(kd.segment, b.omega[i])), 0.05 * std::abs(Yl));
            const double bridgeScale = coupling * std::max(bridgeResistance(kd.segment, b.omega[i], 2.0 * f0 * Z0 * coupling), 0.0) / std::max(Yp, 1e-12);
            sb.in[i] = static_cast<float>(T * 2.0 * ((n & 1) ? -1.0 : 1.0) / (kn * b.omega[i]) * bridgeScale);
            sb.out[i] = b.out[i] * static_cast<float>(strings);
            sb.loadNum[i] = static_cast<float>(strings) * b.sigmaB[i];
            sb.restSigma[i] = std::max(b.sigma[i] - b.sigmaB[i], 0.02f);
        }

        // Impact transient: the modal sum is band-limited, so its static bridge reaction to a force at the strike
        // point, sum 2 (-1)^n phi_n / (n pi (1 + B n^2)), stops at the last computed partial; the continuum's
        // series (-> -xi for a flexible string) keeps going. The missing part reaches the bridge directly with the
        // contact force (the quasi-static "knock" pulse; largest in the treble, where only a few partials fit).
        kd.strikeResidual = 0.0f;
        if (isString)
        {
            double tail = 0.0;
            for (int n = modes + 1; n <= modes + 3000; ++n)
                tail += 2.0 * ((n & 1) ? -1.0 : 1.0) * modeShapeAveraged(vib, n, strikeXi, wNarrow) / (n * kPi * (1.0 + sp.B * n * n));
            kd.strikeResidual = static_cast<float>(tail);
        }
        kd.agraffeShare = static_cast<float>(1.0 - strikeXi);

        // Longitudinal modes (Bank & Sujbert): xi_k'' + 2 s xi_k' + w_k^2 xi_k = G_k / M_L, M_L = mu L / 2,
        // G_k = -(EA/2)(k pi/L) int cos(k pi x/L) y_x^2 dx = -EA k pi^3 / (4 L^2) sum_n n (n+k) q_n q_{n+k} + (sum-index
        // terms, far below resonance). Pairs (n, n+k) whose sum frequency f_n + f_{n+k} lies near f_k drive the mode
        // resonantly; the window around the best pair is all that matters (phantom partials near the longitudinal
        // resonances, the metallic bite of the bass).
        kd.longModes = 0;
        if (isString)
        {
            const StringBank& b0 = kd.str[0];
            const double fL = sp.longSpeed / (2.0 * L);
            const double ML = 0.5 * sp.mu * L;
            for (int lk = 1; lk <= kMaxLong && kd.longModes < kMaxLong; ++lk)
            {
                const double f = fL * lk;
                if (f >= fMax) break;
                int best = -1;
                double err = 1e30;
                for (int n = 1; n + lk <= modes; ++n)
                {
                    const double fs = (b0.omega[static_cast<size_t>(n - 1)] + b0.omega[static_cast<size_t>(n + lk - 1)]) / (2.0 * kPi);
                    if (std::abs(fs - f) < err) err = std::abs(fs - f), best = n;
                }
                if (best < 0 || err > 0.1 * f) continue; // no transverse pair reaches this mode within the band
                const int j = kd.longModes++;
                const int n0 = std::max(1, best - kLongPairs / 2);
                const int n1 = std::min(modes - lk, n0 + kLongPairs - 1);
                kd.longK[j] = lk;
                kd.longPair0[j] = n0 - 1;
                kd.longPairCount[j] = n1 - n0 + 1;
                for (int n = n0; n <= n1; ++n) kd.longPairW[j][n - n0] = static_cast<float>(n * (n + lk));
                const double wl = 2.0 * kPi * f;
                kd.longCos[j] = static_cast<float>(std::cos(wl * T));
                kd.longSin[j] = static_cast<float>(std::sin(wl * T));
                kd.longDecay[j] = static_cast<float>(std::exp(-kPi * f / 250.0 * T)); // Q ~ 125
                kd.longIn[j] = static_cast<float>(T * (-sp.EA * lk * kPi * kPi * kPi / (4.0 * L * L)) / (ML * wl));
                kd.longOut[j] = static_cast<float>(sp.EA * lk * kPi / L * ((lk & 1) ? -1.0 : 1.0));
            }
        }
        kd.longDrive = isString ? static_cast<float>(sp.EA / (2.0 * sp.tension * sp.tension)) : 0.0f;
        // duplex segment
        const double fd = p1 / duplexRatio;
        const bool dOk = isString && fd < fMax;
        const double dq = 20.0 + 600.0 * (1.0 - duplexDamp);
        kd.duplexCos = dOk ? static_cast<float>(std::cos(2.0 * kPi * fd * T)) : 1.0f;
        kd.duplexSin = dOk ? static_cast<float>(std::sin(2.0 * kPi * fd * T)) : 0.0f;
        kd.duplexDecay = dOk ? static_cast<float>(std::exp(-kPi * fd / dq * T)) : 0.0f;
        // tuned tube resonator (quarter-wave tube at the fundamental, Q ~ 30)
        kd.tubeCos = static_cast<float>(std::cos(2.0 * kPi * p1 * T));
        kd.tubeSin = static_cast<float>(std::sin(2.0 * kPi * p1 * T));
        kd.tubeDecay = static_cast<float>(std::exp(-kPi * p1 / 30.0 * T));
        // preparation rattle and termination play
        kd.prepAmount = static_cast<float>(prepAmt);
        kd.prepGap = static_cast<float>(pt.gapMm * 1e-3 * (0.3 + prepRattle));
        kd.prepStiff = static_cast<float>(prepAmt > 0.0 && prepRattle > 0.0 ? pt.stiff * prepRattle : 0.0);
        kd.playGap = play > 0.0 ? static_cast<float>((1.2 - play) * 0.05 * sp.tension) : 0.0f; // bridge force threshold (N)
        kd.playStiff = static_cast<float>(play * 0.6);
        kd.damperScale = 1.0f;
    }

    // Bridge loading of the sympathetic strings: for every mode, the modes of the other keys that overlap it in
    // frequency (Lorentzian half-widths add). Sorted sweep over all modes.
    {
        struct SM
        {
            double w, s;
            int16_t k, n;
        };
        std::vector<SM> all;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const SympBank& sb = D.keys[static_cast<size_t>(k)].symp;
            for (int n = 0; n < sb.modes; ++n)
                all.push_back({std::atan2(static_cast<double>(sb.sinw[static_cast<size_t>(n)]), static_cast<double>(sb.cosw[static_cast<size_t>(n)])) * sr,
                               static_cast<double>(sb.sigma[static_cast<size_t>(n)]), static_cast<int16_t>(k), static_cast<int16_t>(n)});
        }
        std::sort(all.begin(), all.end(), [](const SM& a, const SM& b) { return a.w < b.w; });
        for (auto& kd : D.keys)
        {
            SympBank& sb = kd.symp;
            sb.nbBegin.assign(static_cast<size_t>(sb.modes + 1), 0);
            sb.nbKey.clear();
            sb.nbMode.clear();
            sb.nbW.clear();
        }
        for (int k = 0; k < kNumKeys; ++k)
        {
            SympBank& sb = D.keys[static_cast<size_t>(k)].symp;
            for (int n = 0; n < sb.modes; ++n)
            {
                sb.nbBegin[static_cast<size_t>(n)] = static_cast<int>(sb.nbKey.size());
                const double w = std::atan2(static_cast<double>(sb.sinw[static_cast<size_t>(n)]), static_cast<double>(sb.cosw[static_cast<size_t>(n)])) * sr;
                const double s = sb.sigma[static_cast<size_t>(n)];
                // neighbours within a few widths (widths are a few 1/s: search a +-60 rad/s window)
                auto it = std::lower_bound(all.begin(), all.end(), w - 60.0, [](const SM& x, double v) { return x.w < v; });
                for (; it != all.end() && it->w < w + 60.0; ++it)
                {
                    if (it->k == k) continue;
                    const double dw = (it->w - w) / (s + it->s);
                    const double ov = 1.0 / (1.0 + dw * dw);
                    if (ov < 0.02) continue;
                    sb.nbKey.push_back(it->k);
                    sb.nbMode.push_back(it->n);
                    sb.nbW.push_back(static_cast<float>(ov));
                }
            }
            sb.nbBegin[static_cast<size_t>(sb.modes)] = static_cast<int>(sb.nbKey.size());
        }
    }
    D.solveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

} // namespace sim::dsp
