// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "Engine.hpp"

#include "ModalKernels.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sim::dsp {

namespace {

constexpr float kPascalToFs = 0.012f;         // ~80 Pa at the close mics = 0 dBFS before the master volume
constexpr float kContactBoardScale = 400.0f;  // m/s of board velocity -> roughly the level of a close air mic
constexpr float kContactBridgeScale = 0.8f;   // N of bridge force -> same
constexpr float kContactPlateScale = 2.0f;
constexpr double kRimHeight = 0.12; // m, lid hinge height above the board
// The sympathetic banks' input gains already carry the physical bridge scaling (Design.cpp: stiffened bridge
// and bridge-mass loading, the same admittance the strings' own losses see). The external "drive strings"
// input keeps its former level at low frequencies with this factor.
constexpr float kExtStringScale = 1.2f;

inline float expNeg(float x) // exp(x) for x in [-0.3, 0]
{
    return 1.0f + x * (1.0f + x * (0.5f + x * (0.16666667f + x * 0.041666667f)));
}

/** Felt (or plectrum) contact force: solves F = K (1+a) (d0 - C F)^p - K a dpPrev, F >= 0, by Newton
 *  iteration. The residual is concave and increasing: from the left Newton converges monotonically; a warm
 *  start (the previous sample's force) at worst overshoots once to the left and then converges the same way,
 *  in 1-3 iterations instead of up to 8 (this loop runs per string and sample during every strike). */
inline float solveContact(float d0, float C, float K, float p, float a, float dpPrev, float Fguess)
{
    if (d0 <= 0.0f || K <= 0.0f) return 0.0f;
    const float Ka = K * (1.0f + a);
    const float h0 = K * a * dpPrev;
    const float Fmax = d0 / std::max(C, 1e-12f);
    float F = std::clamp(Fguess, 0.0f, Fmax);
    for (int it = 0; it < 8; ++it)
    {
        const float d = std::max(d0 - C * F, 0.0f);
        const float dp1 = d > 0.0f ? std::pow(d, p - 1.0f) : 0.0f;
        const float g = F - (Ka * dp1 * d - h0);
        const float dg = 1.0f + Ka * p * dp1 * C;
        const float step = g / dg;
        F = std::clamp(F - step, 0.0f, Fmax);
        if (std::abs(step) <= 1e-6f * (F + 1e-3f)) break;
    }
    const float d = std::max(d0 - C * F, 0.0f);
    if (Ka * std::pow(d, p) - h0 <= 0.0f) return 0.0f;
    return F;
}

struct FloorTraits
{
    float reflect, fc;
};
constexpr FloorTraits kFloors[] = {{0.0f, 1.0f}, {0.85f, 9000.0f}, {0.3f, 1500.0f}, {0.97f, 16000.0f}, {0.9f, 7000.0f}};

constexpr int kRoomBase[8] = {1031, 1327, 1523, 1801, 2029, 2297, 2539, 2843};
// Below c / (2 pi d) with d ~ 0.36 m (spacing of a typical pair) the mics hear one coherent field (stereo
// side/mid of recordings falls to -10..-15 dB below ~150 Hz)
constexpr double kMicCoherenceHz = 150.0;
constexpr float kDelaySlew = 0.005f; // max mic path delay change, samples per sample
constexpr float kCatchDistance = 0.02f; // m the rebounding hammer falls before the backcheck catches it
constexpr float kCatchRestitution = 1.2f; // backcheck impulse / rebound momentum (leather stops and slightly returns it)
constexpr float kCatchTime = 0.003f;    // s, duration of the catch (backcheck leather)
constexpr int kOutGlideSteps = 16;      // control periods (~10 ms) for string output weights to reach a new design

float onePoleCoef(double fc, double sr) { return static_cast<float>(std::exp(-2.0 * kPi * std::min(fc, 0.45 * sr) / sr)); }

// Air (modal) microphone (see updateMultipoles / updateMics)
constexpr double kModalMinDist = 0.08;    // m
// Higher-order (beyond quadrupole) share of a grid pole's far field: kHighOrderShare x^2 / (1 + x^2) d^4 / (1 + d^4),
// x = f / kHighOrderHz, d = distance / kHighOrderDist (at board scale 1), see highOrderShare / highOrderField. Close to the
// board (d << 1) the near and direct fields carry the geometry and a mic over the centre sees little of most poles'
// multipoles: there even a 2 % random share scattered the pair's level differences.
constexpr double kHighOrderShare = 0.5, kHighOrderHz = 300.0, kHighOrderReach = 1.5, kHighOrderDist = 1.5;
// sounding keys from which a chunk's struck strings are spread over the worker threads (fewer: not worth the hand-off)
constexpr int kParallelMinKeys = 4;
constexpr double kMonoRefHz = 100.0; // reference of the monopole's differentiation (gain 1 at this frequency)
// Far-field level: each mode's multipole power equals the image-path mic's radiated term averaged over directions.
constexpr double kModalLevel = 1.0;
constexpr double kModalNear = 1.0; // evanescent near field (both air types compute it the same way)
// Output trim of both air mic types: keeps the default close pair at the loudness it had before the near field was
// made physical (the former near term, the raw velocity of every mode under the mic, was ~4-5 dB hotter on average).
constexpr float kAirMicTrim = 1.7783f; // +5 dB
constexpr double kProxMaxDb = 12.0;       // proximity bass boost cap (capsules roll off below ~50 Hz)
constexpr double kModalOffMinHz = 3500.0, kModalOffMaxHz = 20000.0, kModalOffExp = 1.5;
constexpr double kModalAirDbPerM = 0.15;  // at 10 kHz, air absorption 1
constexpr double kModalLidHz = 1500.0, kModalLidDb = -6.0;

/** 1-pole low-pass y += (1-c)(x-y) whose attenuation at f is exactly `db` (<= 0) in the digital domain (c = 0: flat). */
float onePoleMatched(double f, double db, double sr)
{
    const double G = std::pow(10.0, std::min(db, 0.0) / 10.0); // |H|^2
    if (G > 1.0 - 1e-9) return 0.0f;
    const double cw = std::cos(2.0 * kPi * std::min(f, 0.49 * sr) / sr);
    // (1-c)^2 = G (1 - 2 c cos w + c^2)  ->  (1-G) c^2 - 2 (1 - G cos w) c + (1-G) = 0, smaller root
    const double B = 1.0 - G * cw, A = 1.0 - G;
    const double c = (B - std::sqrt(std::max(B * B - A * A, 0.0))) / A;
    return static_cast<float>(std::clamp(c, 0.0, 0.9999));
}

/** Plate wavenumber / acoustic wavenumber of physical mode j (> 1: subsonic, radiates from edges and corners only). */
double modeMach(const BoardDesign& bd, int j)
{
    const double km = bd.physM[static_cast<size_t>(j)] * kPi / bd.width, kn = bd.physN[static_cast<size_t>(j)] * kPi / bd.length;
    return std::sqrt(km * km + kn * kn) * kSpeedOfSound / std::max(static_cast<double>(bd.physOmega[static_cast<size_t>(j)]), 1e-9);
}

/** Share of mode j whose radiated field follows its shape (supersonic, above coincidence): 1 below kappa/k = 0.85, 0 above 1. */
double supersonicShare(const BoardDesign& bd, int j)
{
    const double t = std::clamp((1.0 - modeMach(bd, j)) / 0.15, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

/** Share of a grid pole's far-field power in the higher orders at a receiver d metres from the board centre (a far-field
 *  effect: ~1 % for the default close pair, ~70 % for a pair 2 m away). */
double highOrderShare(double f, double d, double ms)
{
    const double x = f * ms / kHighOrderHz, dn = d / (kHighOrderDist * ms);
    const double d4 = dn * dn * dn * dn;
    return kHighOrderShare * x * x / (1.0 + x * x) * d4 / (1.0 + d4);
}

/** Higher-order radiation of pole `pole` (acoustic wavenumber kap) at the receiver (x, y, z) relative to the board
 *  centre: a fixed pseudo-random field of unit mean square, the sum of 8 standing waves of random direction and phase,
 *  i.e. an isotropic field whose correlation between two points falls like sinc(kap distance). Its coordinate is the
 *  position up to `reach` (about the board's size) and the direction beyond, so the correlation of two close mics is
 *  the acoustic wavelength's and that of two far ones goes as lambda / board size (van Cittert-Zernike). */
double highOrderField(int pole, double kap, double x, double y, double z, double reach)
{
    const double r = std::sqrt(x * x + y * y + z * z), s = r > reach ? reach / r : 1.0;
    double sum = 0.0;
    for (uint32_t q = 0; q < 8; ++q)
    {
        uint32_t h = static_cast<uint32_t>(pole) * 0x9E3779B1u ^ (q + 0x51ED27u) * 0x85EBCA77u;
        auto next = [&h] {
            h ^= h >> 15;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12;
            h *= 0x297A2D39u;
            h ^= h >> 15;
            return (h & 0xFFFFFF) / 16777216.0;
        };
        const double cz = 2.0 * next() - 1.0, ph = 2.0 * kPi * next(), sz = std::sqrt(1.0 - cz * cz), az = 2.0 * kPi * next();
        sum += std::cos(kap * s * (x * sz * std::cos(az) + y * sz * std::sin(az) + z * cz) + ph);
    }
    return sum * 0.5; // sqrt(2 / 8): unit mean square
}

/** 4-point Lagrange read of a circular line at `delay` (>= 2) samples behind `pos` (the sample just written). */
inline float readLagrange(const float* L, int size, int pos, float delay)
{
    const float rp = static_cast<float>(pos) - delay;
    const float fp = rp < 0.0f ? rp + static_cast<float>(size) : rp;
    int i0 = static_cast<int>(fp);
    const float fr = fp - static_cast<float>(i0);
    if (i0 >= size) i0 -= size; // fp rounded up to size
    const int im = i0 == 0 ? size - 1 : i0 - 1;
    const int i1 = i0 + 1 >= size ? i0 + 1 - size : i0 + 1;
    const int i2 = i0 + 2 >= size ? i0 + 2 - size : i0 + 2;
    const float cm = -fr * (fr - 1.0f) * (fr - 2.0f) * (1.0f / 6.0f);
    const float c0 = (fr + 1.0f) * (fr - 1.0f) * (fr - 2.0f) * 0.5f;
    const float c1 = -(fr + 1.0f) * fr * (fr - 2.0f) * 0.5f;
    const float c2 = (fr + 1.0f) * fr * (fr - 1.0f) * (1.0f / 6.0f);
    return cm * L[im] + c0 * L[i0] + c1 * L[i1] + c2 * L[i2];
}

} // namespace

Engine::Engine() = default;

float Engine::directField(int m)
{
    float sum = 0.0f;
    if (directLive_)
    {
        const int size = static_cast<int>(segLine_[0].size());
        for (int g = 0; g < kNumSegments; ++g)
        {
            DirectTap& t = direct_[m][g];
            if (segQuiet_[g] >= size)
            {
                // silent line: nothing to glide through
                t.delay = t.target;
                t.gain = t.targetGain;
                continue;
            }
            t.delay += std::clamp((t.target - t.delay) * 0.0015f, -kDelaySlew, kDelaySlew);
            t.gain += (t.targetGain - t.gain) * 0.0015f;
            sum += t.gain * readLagrange(segLine_[g].data(), size, segLinePos_, t.delay);
        }
    }
    // 2nd-order high-pass at the grid crossover: below it the resolved modes already carry the field near the bridge
    float* lp = directLp_[m];
    lp[0] = sum + directHpCoef_ * (lp[0] - sum);
    const float h1 = sum - lp[0];
    lp[1] = h1 + directHpCoef_ * (lp[1] - h1);
    const float h2 = h1 - lp[1];
    // above coincidence the free bending wave around the drive radiates (BoardDesign::directShelf over the mass law)
    lp[2] = h2 + directShelfCoef_ * (lp[2] - h2);
    return h2 + directShelfG_ * (h2 - lp[2]);
}
Engine::~Engine() = default;

void Engine::prepare(double sampleRate, int /*maxBlock*/, const double* values, uint32_t seed)
{
    sr_ = sampleRate;
    T_ = static_cast<float>(1.0 / sampleRate);
    monoDiff_ = static_cast<float>(sampleRate / (2.0 * kPi * kMonoRefHz));
    values_ = values;
    index_ = paramIndexTable();
    rng_ = seed ? seed : 0x12345678u;
    if (!keys_) keys_ = std::make_unique<std::array<KeyState, kNumKeys>>();
    if (!symp_) symp_ = std::make_unique<SympSoA>();
    const double s = sampleRate / 48000.0;
    for (int i = 0; i < kFdn; ++i) roomBuf_[i].assign(static_cast<size_t>(kRoomBase[i] * (60.0 / 14.0) * s) + 16, 0.0f);
    preBuf_.assign(static_cast<size_t>(0.11 * sampleRate) + 8, 0.0f);
    // 0.25 s = 86 m of path: mic positions scale with the soundboard (up to ~4.5x), image paths are longer still
    for (auto& m : mics_) m.line.assign(static_cast<size_t>(0.25 * sampleRate) + 8, 0.0f);
    for (auto& l : segLine_) l.assign(static_cast<size_t>(0.25 * sampleRate) + 8, 0.0f);
    for (auto& m : mics_)
        for (auto& l : m.refl) l.assign(m.line.size(), 0.0f);
    reset();
}

void Engine::reset()
{
    if (keys_)
        for (auto& k : *keys_)
        {
            std::memset(k.zr, 0, sizeof k.zr);
            std::memset(k.zi, 0, sizeof k.zi);
            k.active = k.hammer = k.ebow = k.keyDown = k.sostenuto = k.sympActive = k.sympDriven = false;
            k.engageApplied = k.glideApplied = k.sympEngageApplied = -1.0f;
            k.engage = 1.0f;
            k.bleed = k.memory = k.glide = k.level = k.sympLevel = 0.0f;
            std::memset(k.lgr, 0, sizeof k.lgr);
            std::memset(k.lgi, 0, sizeof k.lgi);
            k.hpX = k.hpY = k.dr = k.di = k.tr = k.ti = 0.0f;
            k.knockIn = -1;
            k.steal = 0.0f;
            k.outGlide = 0;
            k.catchIn = k.catchT = -1;
            k.coupleCtr = 0;
            k.rng = 0x9E3779B9u * static_cast<uint32_t>(&k - keys_->data() + 1) | 1u;
            k.frameUsed = true; // clears frameOut at the next render
        }
    numActive_ = numSymp_ = 0;
    if (symp_)
    {
        std::memset(symp_->zr, 0, sizeof symp_->zr);
        std::memset(symp_->zi, 0, sizeof symp_->zi);
        std::memset(symp_->wr, 0, sizeof symp_->wr);
        std::memset(symp_->wi, 0, sizeof symp_->wi);
        std::memset(symp_->in, 0, sizeof symp_->in);
    }
    std::fill(std::begin(segLive_), std::end(segLive_), false);
    std::memset(bzr_, 0, sizeof bzr_);
    std::memset(bzi_, 0, sizeof bzi_);
    std::memset(bzr2_, 0, sizeof bzr2_);
    std::memset(bzi2_, 0, sizeof bzi2_);
    std::memset(plr_, 0, sizeof plr_);
    std::memset(pli_, 0, sizeof pli_);
    std::memset(segAcc_, 0, sizeof segAcc_);
    std::memset(segAccPeak_, 0, sizeof segAccPeak_);
    boardBLive_ = false;
    sumValid_ = false;
    sympWatch_ = false;
    cavR_ = cavI_ = 0.0f;
    std::memset(fzr_, 0, sizeof fzr_);
    std::memset(fzi_, 0, sizeof fzi_);
    frameLive_ = false;
    for (int i = 0; i < kFdn; ++i)
    {
        std::fill(roomBuf_[i].begin(), roomBuf_[i].end(), 0.0f);
        roomLp_[i] = 0.0f;
        roomPos_[i] = 0;
    }
    std::fill(preBuf_.begin(), preBuf_.end(), 0.0f);
    for (auto& m : mics_)
    {
        // prepare() may have resized the line for another sample rate: the write position and the (gliding)
        // delays must not point past it (they did: heap corruption when a host re-activated at a lower rate)
        std::fill(m.line.begin(), m.line.end(), 0.0f);
        m.pos = 0;
        for (auto& p : m.path)
        {
            p.lpState = p.proxLp = 0.0f;
            p.delay = p.target = 2.0f;
            p.gain = p.targetGain = 0.0f;
        }
        m.snap = true;
        m.dormant = true;
        m.cache[0] = -1.0; // force recompute
        m.cap.proxLp = m.cap.offLp = m.cap.airLp = m.cap.lidLp = 0.0f;
        for (auto& l : m.refl) std::fill(l.begin(), l.end(), 0.0f);
        m.gainL = m.gainR = 0.0f;
    }
    for (int g = 0; g < kNumSegments; ++g)
    {
        std::fill(segLine_[g].begin(), segLine_[g].end(), 0.0f);
        segQuiet_[g] = 1 << 30;
    }
    segLinePos_ = 0;
    for (auto& row : direct_)
        for (auto& t : row) t = DirectTap {};
    std::memset(directLp_, 0, sizeof directLp_);
    monoPrev_ = monoSubPrev_ = 0.0f;
    roomCache_[0] = -1.0;
    std::memset(eqZ_, 0, sizeof eqZ_);
    eqCache_[0] = -1.0; // force recompute (sample rate may have changed)
    for (auto& b : bursts_) b.active = false;
    sustain_ = soft_ = lastSustain_ = 0.0f;
    sostenutoDown_ = false;
    ctrlCountdown_ = 0;
    silentFrames_ = 0;
    peakL_ = peakR_ = roomPeak_ = 0.0f;
}

// ---------------------------------------------------------------------------------------------
void Engine::setDesign(const PianoDesign* d)
{
    const PianoDesign* old = design_;
    design_ = d;
    if (!d || !keys_) return;
    const BoardDesign& bd = d->board;
    for (int m = 0; m < kMaxBoardModes; ++m)
    {
        if (m >= bd.stride || m >= bd.modes)
        {
            bpr_[m] = bpi_[m] = bAccRe_[m] = bAccIm_[m] = bVelRe_[m] = bVelIm_[m] = 0.0f;
            bzr_[m] = bzi_[m] = bzr2_[m] = bzi2_[m] = 0.0f;
            continue;
        }
        const float sig = bd.sigma[static_cast<size_t>(m)], om = bd.omega[static_cast<size_t>(m)];
        const float mag = std::exp(-sig * T_);
        bpr_[m] = mag * bd.cosw[static_cast<size_t>(m)];
        bpi_[m] = mag * bd.sinw[static_cast<size_t>(m)];
        bAccRe_[m] = -2.0f * sig * om;
        bAccIm_[m] = sig * sig - om * om;
        bVelRe_[m] = om;
        bVelIm_[m] = -sig;
    }
    for (int m = 0; m < kMaxBoardModes; ++m)
    {
        const float vol = m < bd.modes ? bd.volume[static_cast<size_t>(m)] : 0.0f;
        volVelRe_[m] = vol * bVelRe_[m];
        volVelIm_[m] = vol * bVelIm_[m];
        for (int g = 0; g < kNumSegments; ++g)
        {
            const float phi = m < bd.modes ? bd.segPhi[static_cast<size_t>(g)][static_cast<size_t>(m)] : 0.0f;
            segAccRe_[g][m] = phi * bAccRe_[m];
            segAccIm_[g][m] = phi * bAccIm_[m];
        }
    }
    for (int k = 0; k < kNumKeys; ++k)
    {
        KeyState& ks = (*keys_)[static_cast<size_t>(k)];
        const KeyDesign& kd = d->keys[static_cast<size_t>(k)];
        for (int s = 0; s < kMaxStrings; ++s)
        {
            // states are indexed by (polarization, mode number): remap if the padded stride changed
            const int ns = kd.str[s].stride;
            const int nm = s < kd.strings ? kd.str[s].modes : 0;
            const int os = old ? old->keys[static_cast<size_t>(k)].str[s].stride : ns;
            const int om = old ? (s < old->keys[static_cast<size_t>(k)].strings ? old->keys[static_cast<size_t>(k)].str[s].modes : 0) : nm;
            float tr[2 * kMaxModes], ti[2 * kMaxModes];
            for (int i = 0; i < 2 * kMaxModes; ++i) tr[i] = ti[i] = 0.0f;
            if (ks.active)
                for (int pol = 0; pol < 2; ++pol)
                    for (int n = 0; n < std::min(nm, om); ++n)
                    {
                        tr[pol * ns + n] = ks.zr[s][pol * os + n];
                        ti[pol * ns + n] = ks.zi[s][pol * os + n];
                    }
            std::memcpy(ks.zr[s], tr, sizeof tr);
            std::memcpy(ks.zi[s], ti, sizeof ti);
            ks.liveV[s] = ks.liveH[s] = ns;
        }
        // ringing keys glide from the old bridge-force weights (incl. the key gain) to the new ones over a few ms
        const bool glide = old && ks.active;
        if (glide)
        {
            const KeyDesign& od = old->keys[static_cast<size_t>(k)];
            const float gainRatio = std::abs(kd.gain) > 1e-12f ? od.gain / kd.gain : 1.0f;
            for (int s = 0; s < kd.strings; ++s)
            {
                const int ns = kd.str[s].stride, os = od.str[s].stride;
                const int common = s < od.strings ? std::min(kd.str[s].modes, od.str[s].modes) : 0;
                float w[2 * kMaxModes];
                for (int i = 0; i < 2 * ns; ++i) w[i] = kd.str[s].out[static_cast<size_t>(i)];
                for (int pol = 0; pol < 2; ++pol)
                    for (int n = 0; n < common; ++n)
                    {
                        const float prev = ks.outGlide > 0 ? ks.outG[s][pol * os + n] : od.str[s].out[static_cast<size_t>(pol * os + n)];
                        w[pol * ns + n] = prev * gainRatio;
                    }
                std::memcpy(ks.outG[s], w, sizeof(float) * static_cast<size_t>(2 * ns));
            }
        }
        ks.outGlide = glide ? kOutGlideSteps : 0;
        ks.engageApplied = ks.glideApplied = ks.sympEngageApplied = -1.0f; // new coefficients: recompute poles
        updateKeyPoles(k, ks, kd);
    }
    layoutSymp(old);
    for (int j = 0; j < kNumPlateModes; ++j)
    {
        fpr_[j] = bd.plateDecay[j] * bd.plateCos[j];
        fpi_[j] = bd.plateDecay[j] * bd.plateSin[j];
    }
    for (auto& m : mics_) m.cache[0] = -1.0;
    mpDirty_ = true;
    eqCache_[0] = -1.0; // body EQ centres follow the new board
}

void Engine::layoutSymp(const PianoDesign* old)
{
    // Rebuild the segment-contiguous layout; carry each key's resonator state over by mode number.
    SympSoA& S = *symp_;
    static float tr[kSympCap], ti[kSympCap], twr[kSympCap], twi[kSympCap], to[kSympCap]; // audio thread only; avoids stack
    std::memcpy(tr, S.zr, sizeof tr);
    std::memcpy(ti, S.zi, sizeof ti);
    std::memcpy(twr, S.wr, sizeof twr);
    std::memcpy(twi, S.wi, sizeof twi);
    std::memcpy(to, S.out, sizeof to);
    int oldOff[kNumKeys], oldModes[kNumKeys];
    for (int k = 0; k < kNumKeys; ++k)
    {
        oldOff[k] = sOff_[k];
        oldModes[k] = old ? old->keys[static_cast<size_t>(k)].symp.modes : 0;
    }
    int pos = 0;
    for (int g = 0; g < kNumSegments; ++g)
    {
        segBegin_[g] = pos;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const KeyDesign& kd = design_->keys[static_cast<size_t>(k)];
            if (kd.segment != g) continue;
            sOff_[k] = pos;
            sLen_[k] = kd.symp.stride;
            for (int n = 0; n < kd.symp.stride; ++n)
            {
                const bool carry = n < kd.symp.modes && n < oldModes[k];
                S.zr[pos + n] = carry ? tr[oldOff[k] + n] : 0.0f;
                S.zi[pos + n] = carry ? ti[oldOff[k] + n] : 0.0f;
                S.wr[pos + n] = carry ? twr[oldOff[k] + n] : 0.0f;
                S.wi[pos + n] = carry ? twi[oldOff[k] + n] : 0.0f;
                // a ringing resonator glides from its old output weight (an instant switch is a step in board B)
                S.outTgt[pos + n] = kd.symp.out[static_cast<size_t>(n)];
                S.out[pos + n] = carry ? to[oldOff[k] + n] : S.outTgt[pos + n];
                S.in[pos + n] = 0.0f;
                S.pr[pos + n] = 0.0f;
                S.pi[pos + n] = 0.0f;
                // reference poles: the string with its damper fully down. A string without a damper has no
                // reference (q = 0, w stays 0): it always rings, its off-resonance reaction never switches.
                const float sigD = n < kd.symp.modes ? kd.symp.sigmaDamp[static_cast<size_t>(n)] : 0.0f;
                const float magD = sigD > 1.0f ? expNeg(-(kd.symp.sigma[static_cast<size_t>(n)] + sigD) * T_) : 0.0f;
                S.qr[pos + n] = magD * kd.symp.cosw[static_cast<size_t>(n)];
                S.qi[pos + n] = magD * kd.symp.sinw[static_cast<size_t>(n)];
            }
            pos += kd.symp.stride;
            KeyState& ks = (*keys_)[static_cast<size_t>(k)];
            ks.sympDriven = false; // input gains are re-applied by control()
            ks.sympEngageApplied = -1.0f;
            updateSympPoles(k, ks, kd);
        }
    }
    segBegin_[kNumSegments] = pos;
    loadDirty_ = true;
    sympGlide_ = old ? kOutGlideSteps : 0;
}

void Engine::updateSympPoles(int k, KeyState& ks, const KeyDesign& kd)
{
    if (std::abs(ks.engage - ks.sympEngageApplied) < 1e-5f) return;
    ks.sympEngageApplied = ks.engage;
    const SympBank& sb = kd.symp;
    float* pr = symp_->pr + sOff_[k];
    float* pi = symp_->pi + sOff_[k];
    for (int n = 0; n < sb.stride; ++n)
    {
        const float sig = sb.sigma[static_cast<size_t>(n)] + ks.engage * sb.sigmaDamp[static_cast<size_t>(n)];
        const float mag = expNeg(-sig * T_);
        pr[n] = mag * sb.cosw[static_cast<size_t>(n)];
        pi[n] = mag * sb.sinw[static_cast<size_t>(n)];
    }
}

void Engine::updateKeyPoles(int /*k*/, KeyState& ks, const KeyDesign& kd)
{
    const float e = ks.engage;
    if (!ks.active) return;
    // the poles only move with the damper and the tension-modulation glide: skip unchanged keys
    if (std::abs(e - ks.engageApplied) < 1e-5f && std::abs(ks.glide - ks.glideApplied) < 2e-7f) return;
    ks.engageApplied = e;
    ks.glideApplied = ks.glide;
    for (int s = 0; ks.active && s < kd.strings; ++s)
    {
        const StringBank& b = kd.str[s];
        const int N = 2 * b.stride;
        const float g = ks.glide * T_;
        float* pr = ks.pr[s];
        float* pi = ks.pi[s];
        for (int n = 0; n < N; ++n)
        {
            const float sig = b.sigma[static_cast<size_t>(n)] + e * b.sigmaDamp[static_cast<size_t>(n)] + ks.steal;
            const float mag = expNeg(-sig * T_);
            const float d = b.omega[static_cast<size_t>(n)] * g;
            const float cd = 1.0f - 0.5f * d * d;
            const float c = b.cosw[static_cast<size_t>(n)], sn = b.sinw[static_cast<size_t>(n)];
            pr[n] = mag * (c * cd - sn * d);
            pi[n] = mag * (sn * cd + c * d);
        }
    }
}

// ---------------------------------------------------------------------------------------------
void Engine::triggerNoise(float amp, float freq, float q, float decaySec, int segment, float attackSec)
{
    if (amp <= 1e-9f) return;
    NoiseBurst* slot = nullptr;
    for (auto& b : bursts_)
        if (!b.active)
        {
            slot = &b;
            break;
        }
    if (!slot)
    {
        slot = &bursts_[0];
        for (auto& b : bursts_)
            if (b.env < slot->env) slot = &b;
    }
    slot->active = true;
    slot->amp = amp;
    slot->env = 0.0f;
    slot->attack = 1.0f - std::exp(-T_ / std::max(attackSec, 1e-5f));
    slot->decay = std::exp(-T_ / std::max(decaySec, 1e-4f));
    slot->f = static_cast<float>(2.0 * std::sin(kPi * std::min(static_cast<double>(freq), 0.2 * sr_) / sr_));
    slot->q = 1.0f / std::max(q, 0.3f);
    slot->lp = slot->bp = 0.0f;
    slot->segment = segment;
    noise();
    slot->rng = rng_ | 1u;
}

void Engine::startExciter(int k, float vel)
{
    KeyState& ks = (*keys_)[static_cast<size_t>(k)];
    const KeyDesign& kd = design_->keys[static_cast<size_t>(k)];
    const HammerDesign& h = kd.hammer;
    const float vn = static_cast<float>(std::pow(std::clamp(static_cast<double>(vel), 0.0, 1.0), P(kVelocityCurve)));
    const double vmin = P(kVelocityMin), vmax = std::max(P(kVelocityMax), vmin);
    const float speed = static_cast<float>(vmin * std::pow(vmax / vmin, static_cast<double>(vn)));
    for (int s = 0; s < kMaxStrings; ++s)
    {
        ks.dpPrev[s] = 0.0f;
        ks.Fprev[s] = 0.0f;
        ks.delta[s] = 0.0f;
        ks.released[s] = false;
        ks.K[s] = 0.0f;
        ks.liveV[s] = ks.liveH[s] = kd.str[s].stride; // the exciter reaches every partial
    }
    ks.contactSamples = ks.noContactRun = ks.hammerAge = 0;
    ks.firstContact = ks.lastContact = -1;
    ks.driven = false;
    ks.ebow = false;
    switch (h.type)
    {
        case Exciter::FeltHammer:
        case Exciter::Mallet:
        case Exciter::RubberHammer:
        {
            const bool felt = h.type != Exciter::Mallet;
            const float pEff = h.p + (felt ? static_cast<float>(P(kExponentVelocity)) * 0.6f * vn : 0.0f);
            const double lpp = std::log2(P(kHardnessPP)), lmf = std::log2(P(kHardnessMF)), lff = std::log2(P(kHardnessFF));
            const double hm = vn < 0.55f ? lerp(lpp, lmf, clamp01((vn - 0.15) / 0.4)) : lerp(lmf, lff, clamp01((vn - 0.55) / 0.4));
            double kmul = std::pow(2.0, hm);
            kmul *= 1.0 + P(kFeltMemory) * ks.memory * 1.5;
            ks.memory = std::min(1.0f, ks.memory + 0.6f * vn);
            const double u = soft_ * P(kUnaCordaShift) / 2.5;
            kmul *= 1.0 - 0.3 * soft_;
            // keep the stiffness at the reference compression when the exponent changes with velocity
            const double Kbase = h.K * (h.p / pEff) * std::pow(4e-4, static_cast<double>(h.p - pEff));
            for (int s = 0; s < kd.strings; ++s)
            {
                double scale = 1.0;
                if (kd.strings == 3 && s == 2) scale = std::max(0.0, 1.0 - 1.1 * u);
                if (kd.strings == 2 && s == 1) scale = std::max(0.0, 1.0 - 0.5 * u);
                ks.K[s] = static_cast<float>(Kbase * kmul * scale);
            }
            ks.p = pEff;
            ks.mass = h.mass;
            ks.hv = speed;
            // Start just short of the nearest string at its *current* position: a re-struck string is still moving,
            // and a hammer placed at the rest line could begin embedded in it (an instant force step = a click).
            float nearest = 0.0f;
            if (ks.active)
                for (int s = 0; s < kd.strings; ++s)
                {
                    float y = h.offset[s];
                    for (int n = 0; n < kd.str[s].stride; ++n) y += kd.str[s].disp[static_cast<size_t>(n)] * ks.zi[s][n];
                    nearest = std::min(nearest, y);
                }
            ks.hx = nearest - speed * T_ * 1.5f;
            ks.hammer = true;
            break;
        }
        case Exciter::Plectrum:
            for (int s = 0; s < kd.strings; ++s) ks.K[s] = h.K;
            ks.p = 1.0f;
            ks.mass = 1.0f;
            ks.hv = 0.05f + 0.25f * vn;
            ks.hx = -ks.hv * T_ * 2.0f;
            ks.driven = true;
            ks.releaseForce = (0.3f + 2.5f * vn) * (h.K / 2500.0f);
            ks.hammer = true;
            break;
        case Exciter::EBow:
        {
            // Velocity-feedback driver with amplitude control (like the pickup/driver loop of an E-Bow):
            // force ~ 20x what is needed to sustain the target amplitude against the first partial's losses.
            const StringBank& b = kd.str[0];
            const float M = 0.5f * b.mu * b.length;
            const float w1 = std::max(b.omega[0], 1.0f), s1 = std::max(b.sigma[0], 0.2f);
            ks.ebow = true;
            ks.ebowTarget = static_cast<float>(P(kEbowDrive)) * (0.15f + 0.85f * vn) * 0.6e-3f;
            ks.ebowGain = 20.0f * s1 * M * w1 * ks.ebowTarget * 1.5708f;
            ks.ebowV0 = 0.2f * w1 * ks.ebowTarget + 1e-6f;
            for (int s = 0; s < kMaxStrings; ++s) ks.ebowY[s] = ks.ebowEnv[s] = 0.0f;
            // seed: the driver needs some initial motion to lock onto
            if (!ks.active)
                for (int s = 0; s < kd.strings; ++s)
                    for (int n = 0; n < kd.str[s].stride; ++n) ks.zr[s][n] += 2e-3f * ks.ebowTarget * kd.str[s].disp[static_cast<size_t>(n)];
            break;
        }
    }
    lastSpeed_ = h.type == Exciter::EBow ? 0.0f : ks.hv;
    // mechanical noises
    const float tone = static_cast<float>(P(kHammerNoiseTone) * (0.7 + 0.6 * k / 87.0));
    triggerNoise(static_cast<float>(dbToGain(P(kHammerNoise))) * speed * speed * 0.004f, tone, 1.2f, 0.004f, kd.segment);
    const double dip = P(kKeyDip) * 1e-3;
    const double keySpeed = std::max(0.05, speed / 5.0);
    ks.knockIn = static_cast<int>(std::min(0.3, dip / keySpeed) * sr_);
    ks.knockAmp = static_cast<float>(dbToGain(P(kKeybedKnock))) * vn * vn * 0.05f;
}

void Engine::noteOn(int note, float velocity)
{
    if (!design_ || !keys_) return;
    const int k = note - kLowestNote;
    if (k < 0 || k >= kNumKeys) return;
    KeyState& ks = (*keys_)[static_cast<size_t>(k)];
    ks.keyDown = true;
    ks.engage = 0.0f; // the damper leaves the string before the hammer arrives
    lastKey_ = k;
    if (ks.steal > 0.0f) // re-struck while fading out: it is a live key again
    {
        ks.steal = 0.0f;
        ks.engageApplied = -1.0f;
    }
    if (velocity >= P(kLetOff))
    {
        limitPolyphony(k);
        startExciter(k, velocity);
    }
    const float bleed = static_cast<float>(P(kCrossBleed)) * 0.15f * velocity;
    for (int d = -2; d <= 2; ++d)
        if (d != 0 && k + d >= 0 && k + d < kNumKeys)
        {
            auto& nb = (*keys_)[static_cast<size_t>(k + d)];
            nb.bleed = std::max(nb.bleed, bleed / std::abs(d));
        }
    if (!ks.active)
    {
        ks.active = true;
        ks.quiet = 0;
        ks.glide = 0.0f;
        ks.engageApplied = -1.0f;
        for (int s = 0; s < kMaxStrings; ++s) ks.liveV[s] = ks.liveH[s] = design_->keys[static_cast<size_t>(k)].str[s].stride;
    }
    updateKeyPoles(k, ks, design_->keys[static_cast<size_t>(k)]);
}

// Polyphony limit: when a strike would make more keys sound than allowed, the quietest key that is not held fades out
// (or the quietest held one if every key is held). Fading = an extra decay rate in its poles (-60 dB in ~20 ms), so
// it rings out smoothly instead of being cut; it then shuts down through the normal silence check.
void Engine::limitPolyphony(int incoming)
{
    if (polyphony_ >= kNumKeys) return;
    int sounding = 0;
    for (int k = 0; k < kNumKeys; ++k)
    {
        const KeyState& o = (*keys_)[static_cast<size_t>(k)];
        if (k != incoming && o.active && o.steal <= 0.0f) ++sounding;
    }
    constexpr float kStealRate = 350.0f; // 1/s
    while (sounding >= polyphony_)
    {
        int victim = -1;
        bool victimHeld = true;
        float victimLevel = 0.0f;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const KeyState& o = (*keys_)[static_cast<size_t>(k)];
            if (k == incoming || !o.active || o.steal > 0.0f) continue;
            const bool held = o.keyDown || o.hammer || o.ebow;
            if (victim < 0 || (victimHeld && !held) || (held == victimHeld && o.level < victimLevel))
            {
                victim = k;
                victimHeld = held;
                victimLevel = o.level;
            }
        }
        if (victim < 0) break;
        KeyState& v = (*keys_)[static_cast<size_t>(victim)];
        v.steal = kStealRate;
        v.hammer = v.ebow = false;
        v.engageApplied = -1.0f; // re-apply the poles with the extra decay
        --sounding;
    }
}

void Engine::noteOff(int note, float releaseVelocity)
{
    if (!keys_) return;
    const int k = note - kLowestNote;
    if (k < 0 || k >= kNumKeys) return;
    KeyState& ks = (*keys_)[static_cast<size_t>(k)];
    ks.keyDown = false;
    ks.ebow = false;
    ks.fallTau = static_cast<float>(P(kDamperTime) * 1e-3 * (1.25 - 0.5 * std::clamp(static_cast<double>(releaseVelocity), 0.0, 1.0)));
    const bool willDamp = sustain_ < 0.3f && !ks.sostenuto && note <= P(kDamperTopKey);
    if (willDamp && ks.active && design_)
        triggerNoise(static_cast<float>(dbToGain(P(kReleaseNoise))) * std::min(1.0f, ks.level * 2.0f) * 0.02f, 900.0f, 0.8f, 0.02f,
                     design_->keys[static_cast<size_t>(k)].segment, 0.002f);
}

void Engine::allNotesOff()
{
    if (!keys_) return;
    for (auto& k : *keys_)
    {
        k.keyDown = false;
        k.ebow = false;
        k.sostenuto = false;
    }
}

// ---------------------------------------------------------------------------------------------
void Engine::updateRoom()
{
    const double size = P(kRoomSize), decay = P(kRoomDecay), damp = P(kRoomDamping), pre = P(kRoomPredelay);
    roomMixTgt_ = static_cast<float>(P(kRoomMix));
    if (roomCache_[0] == size && roomCache_[1] == decay && roomCache_[2] == damp && roomCache_[3] == pre) return;
    roomCache_[0] = size;
    roomCache_[1] = decay;
    roomCache_[2] = damp;
    roomCache_[3] = pre;
    const double s = size / 14.0 * sr_ / 48000.0;
    for (int i = 0; i < kFdn; ++i)
    {
        roomLen_[i] = std::clamp(static_cast<int>(kRoomBase[i] * s), 16, static_cast<int>(roomBuf_[i].size()) - 1);
        roomPos_[i] %= roomLen_[i];
        roomGain_[i] = static_cast<float>(std::pow(10.0, -3.0 * roomLen_[i] / (decay * sr_)));
    }
    roomDamp_ = static_cast<float>(0.05 + 0.75 * damp);
    preLen_ = std::clamp(static_cast<int>(pre * 1e-3 * sr_), 1, static_cast<int>(preBuf_.size()) - 1);
    prePos_ %= preLen_;
}

void Engine::updateEq()
{
    // body EQ: peaking bands at the design's mode frequencies (which change with the board), gains + one shared Q
    const BoardDesign* bd = design_ ? &design_->board : nullptr;
    double v[2 * kEqBands + 1];
    bool changed = eqCache_[0] < 0.0;
    for (int b = 0; b < kEqBands; ++b)
    {
        v[b] = P(kBodyEqGainBase + static_cast<ParamId>(b));
        v[kEqBands + b] = bd ? bd->eqHz[b] : 0.0;
    }
    v[2 * kEqBands] = P(kBodyEqQ);
    for (int i = 0; i <= 2 * kEqBands; ++i) changed |= v[i] != eqCache_[i];
    if (!changed) return;
    for (int i = 0; i <= 2 * kEqBands; ++i) eqCache_[i] = v[i];
    // RBJ cookbook peaking filter
    auto peak = [&](double f, double gainDb, double q) {
        const double A = std::pow(10.0, gainDb / 40.0), w = 2.0 * kPi * std::clamp(f, 10.0, 0.45 * sr_) / sr_;
        const double cw = std::cos(w), alpha = std::sin(w) / (2.0 * q);
        const double b0 = 1.0 + alpha * A, b1 = -2.0 * cw, b2 = 1.0 - alpha * A;
        const double a0 = 1.0 + alpha / A, a1 = -2.0 * cw, a2 = 1.0 - alpha / A;
        return Biquad {static_cast<float>(b0 / a0), static_cast<float>(b1 / a0), static_cast<float>(b2 / a0), static_cast<float>(a1 / a0),
                       static_cast<float>(a2 / a0), std::abs(gainDb) > 1e-6 && f > 0.0};
    };
    bool on = false;
    for (int s = 0; s < kEqBands; ++s)
    {
        const bool was = eqOn_ && eq_[s].on;
        eq_[s] = peak(v[kEqBands + s], v[s], std::clamp(v[2 * kEqBands], 0.3, 20.0));
        if (eq_[s].on && !was) // band switched in
            for (auto& bus : eqZ_)
                for (auto& ch : bus) ch[s][0] = ch[s][1] = 0.0f;
        on |= eq_[s].on;
    }
    eqOn_ = on;
}

// Air (modal): every physical plate mode phi_mn = sin(m pi xi) sin(n pi eta) is projected on the low-order moments
// of the board (normalized coordinates x, y in [-1, 1], centre = phase reference):
//   monopole 1, dipoles x / y, quadrupoles x^2 - 1/3, xy, y^2 - 1/3   (closed-form separable integrals).
// A mic mixes them with its direction u from the board centre (1, ux, uy, ux^2, 2 ux uy, uy^2), which is the
// far-field expansion of the baffled board's radiation. Six moments cannot carry the radiated *level* of the
// high-order modes (their moments fall like 1 / (m n)), so each mode's moment vector is rescaled to the same
// power the "Air" mic gives it: sqrt(radiation efficiency), averaged over directions. Mode families then keep
// their level and only their spatial character comes from the multipoles.
void Engine::updateMultipoles()
{
    mpDirty_ = false;
    for (int k = 0; k < kMultipoles; ++k)
        for (int i = 0; i < kMaxBoardModes; ++i) mpRe_[k][i] = mpIm_[k][i] = mpSubRe_[k][i] = mpSubIm_[k][i] = 0.0f;
    const BoardDesign& bd = design_->board;
    const double rhoC = kAirDensity * kSpeedOfSound * std::sqrt(bd.width * bd.length / (4.0 * kPi));
    // 1-D integrals over x in [-1, 1] of x^p sin(m pi (x + 1) / 2)
    auto moments = [](int m, double& i0, double& i1, double& i2) {
        const double k = m * kPi, odd = (m & 1) ? 1.0 : 0.0;
        i0 = odd * 4.0 / k;
        i1 = (1.0 - odd) * -4.0 / k;
        i2 = odd * 4.0 * (1.0 / k - 8.0 / (k * k * k));
    };
    double acc[kMultipoles][kMaxBoardModes] {}, accSub[kMultipoles][kMaxBoardModes] {}, expP[kMaxBoardModes] {}, expSub[kMaxBoardModes] {};
    const int J = static_cast<int>(bd.physM.size());
    for (int j = 0; j < J; ++j)
    {
        double a0, a1, a2, b0, b1, b2;
        moments(bd.physM[static_cast<size_t>(j)], a0, a1, a2);
        moments(bd.physN[static_cast<size_t>(j)], b0, b1, b2);
        double c[kMultipoles] = {a0 * b0, a1 * b0, a0 * b1, (a2 - a0 / 3.0) * b0, a1 * b1, a0 * (b2 - b0 / 3.0)};
        // the net volume an irregular outline gives the modes the rectangle leaves without one (Design.cpp)
        if (static_cast<size_t>(j) < bd.physMono.size()) c[0] += bd.physMono[static_cast<size_t>(j)];
        // mean square over the directions of a hemisphere of s = c0 + ux c1 + uy c2 + ux^2 c3 + 2 ux uy c4 + uy^2 c5
        const double e = c[0] * c[0] + (c[1] * c[1] + c[2] * c[2]) / 3.0 + (c[3] * c[3] + c[5] * c[5]) / 5.0 + 4.0 * c[4] * c[4] / 15.0 +
                         2.0 * c[3] * c[5] / 15.0 + 2.0 * c[0] * (c[3] + c[5]) / 3.0;
        if (e < 1e-30) continue;
        // "Air" gives a mode rho c sqrt(A / 4 pi) sqrt(2) sqrt(eff) * shape, rms of the shape over the board = 1/2
        const double s = kModalLevel * rhoC * 1.41421356 * 0.5 * bd.physRad[static_cast<size_t>(j)] / std::sqrt(e);
        const double sub = 1.0 - supersonicShare(bd, j);
        for (int e2 = bd.physBegin[static_cast<size_t>(j)]; e2 < bd.physBegin[static_cast<size_t>(j) + 1]; ++e2)
        {
            const int pole = bd.mapPole[static_cast<size_t>(e2)];
            const double w = bd.mapCoef[static_cast<size_t>(e2)] * s;
            for (int k = 0; k < kMultipoles; ++k)
            {
                acc[k][pole] += w * c[k];
                accSub[k][pole] += w * sub * c[k];
            }
            expP[pole] += w * w * e;
            expSub[pole] += w * w * sub * sub * e;
        }
    }
    // A grid pole's moments are random-signed sums over its modes: their power scattered like noise around the band's
    // expected (incoherent) power, i.e. random holes per pole for every mic. Each pole keeps its moment mix (its
    // directivity) and takes the expected power (see the segment drives in Design.cpp).
    auto msq = [](const double* c) {
        return c[0] * c[0] + (c[1] * c[1] + c[2] * c[2]) / 3.0 + (c[3] * c[3] + c[5] * c[5]) / 5.0 + 4.0 * c[4] * c[4] / 15.0 + 2.0 * c[3] * c[5] / 15.0 +
               2.0 * c[0] * (c[3] + c[5]) / 3.0;
    };
    for (int i = bd.lowPoles; i < std::min(bd.modes, kMaxBoardModes); ++i)
    {
        double v[kMultipoles], vs[kMultipoles];
        for (int k = 0; k < kMultipoles; ++k) v[k] = acc[k][i], vs[k] = accSub[k][i];
        const double r = msq(v), rs = msq(vs);
        const double g = r > 1e-30 ? std::min(std::sqrt(expP[i] / r), 100.0) : 0.0, gs = rs > 1e-30 ? std::min(std::sqrt(expSub[i] / rs), 100.0) : 0.0;
        for (int k = 0; k < kMultipoles; ++k) acc[k][i] *= g, accSub[k][i] *= gs;
    }
    // Higher orders: the expansion stops at the quadrupoles, whose pattern varies slowly with direction, but a ~1.5 m
    // board radiates with angular detail down to ~lambda / size, so spaced mics heard nearly one signal (coherence
    // 0.6-1.0 for a 2 m pair against 0.2-0.7 in recordings). A share of each grid pole's far-field power goes to a
    // per-mic field with the right spatial correlation instead (highOrderShare, highOrderField): it rises with
    // frequency and with the mic's distance (close to the board the near and direct fields carry the geometry). The
    // grid poles' far field is therefore evaluated per mic (mpVec_ -> mic weights); the shared multipole signals carry
    // the resolved low poles only, with the capsule's proximity shelf.
    for (int i = 0; i < std::min(bd.modes, kMaxBoardModes); ++i)
    {
        double v[kMultipoles], vs[kMultipoles];
        for (int k = 0; k < kMultipoles; ++k) v[k] = acc[k][i], vs[k] = accSub[k][i];
        mpRand_[i] = static_cast<float>(std::sqrt(msq(v)));
        mpRandSub_[i] = static_cast<float>(std::sqrt(msq(vs)));
        for (int k = 0; k < kMultipoles; ++k)
        {
            mpVec_[k][i] = static_cast<float>(acc[k][i]);
            mpVecSub_[k][i] = static_cast<float>(accSub[k][i]);
        }
        if (i >= bd.lowPoles)
        {
            for (int k = 0; k < kMultipoles; ++k) acc[k][i] = accSub[k][i] = 0.0;
            continue;
        }
        // Monopole of the resolved low poles: far-field pressure follows the volume *acceleration*. Each pole's level
        // was set at its own frequency; the engine differentiates the summed monopole (x sr / w_ref), so the weight is
        // divided by w_k / w_ref: unchanged at resonance, but a mode's mass-controlled tail above it radiates flat (it
        // fell 6 dB/oct) and its stiffness-controlled skirt below it falls 12 dB/oct. (Grid poles overlap: near their
        // own band the factor is ~1, so they stay undifferentiated in the mic weights.)
        const double wr = 2.0 * kPi * kMonoRefHz / std::max(static_cast<double>(bd.omega[static_cast<size_t>(i)]), 1.0);
        acc[0][i] *= wr;
        accSub[0][i] *= wr;
    }
    for (int k = 0; k < kMultipoles; ++k)
        for (int i = 0; i < std::min(bd.modes, kMaxBoardModes); ++i)
        {
            mpRe_[k][i] = static_cast<float>(acc[k][i] * bVelRe_[i]);
            mpIm_[k][i] = static_cast<float>(acc[k][i] * bVelIm_[i]);
            mpSubRe_[k][i] = static_cast<float>(accSub[k][i] * bVelRe_[i]);
            mpSubIm_[k][i] = static_cast<float>(accSub[k][i] * bVelIm_[i]);
        }
}
void Engine::updateMics()
{
    if (!design_) return;
    const BoardDesign& bd = design_->board;
    const double lid[4] = {P(kLidAngle), P(kLidRemoved), P(kLidReflect), P(kFloorMaterial) * 100.0 + P(kFloorHeight) + P(kMicAlign) * 1000.0};
    bool lidChanged = false;
    for (int i = 0; i < 4; ++i) lidChanged |= lid[i] != lidCache_[i];
    for (int i = 0; i < 4; ++i) lidCache_[i] = lid[i];
    const double a = bd.width, b = bd.length;
    // mic coordinates are board-relative (metres at scale 1x): positions, lid hinge height and distances follow the
    // instrument's size; the floor is where it is (its height is physical)
    const double ms = micScale(bd);
    directHpCoef_ = onePoleCoef(bd.gridHz, sr_);
    directShelfCoef_ = onePoleCoef(bd.coincidenceHz, sr_);
    directShelfG_ = bd.directShelf - 1.0f;
    const double rimHeight = kRimHeight * ms;
    const double lidAngle = lid[0] * kPi / 180.0;
    const bool noLid = lid[1] > 0.5;
    const FloorTraits floor = kFloors[std::clamp(static_cast<int>(P(kFloorMaterial)), 0, 4)];
    const double floorH = P(kFloorHeight);
    // the low-frequency coherent field (near field and shapes under the mics) is referred to the mean position of the
    // enabled air mics (shared by all of them; at the level of where the mics actually are). x / a is independent of
    // the board scale.
    double refX = 0.0, refY = 0.0;
    int nAir = 0;
    for (int m = 0; m < kNumMics; ++m)
        if (P(micParam(m, kMicEnabled)) > 0.5 && isAirMic(static_cast<int>(P(micParam(m, kMicType)))))
        {
            refX += std::clamp(P(micParam(m, kMicX)) * ms / a + 0.5, 0.02, 0.98);
            refY += std::clamp(P(micParam(m, kMicY)) * ms / b + 0.5, 0.02, 0.98);
            ++nAir;
        }
    refX = nAir ? refX / nAir : 0.5;
    refY = nAir ? refY / nAir : 0.5;
    const bool refChanged = refX != micRef_[0] || refY != micRef_[1];
    micRef_[0] = refX;
    micRef_[1] = refY;
    // Proximity effect of a first-order capsule's gradient part at distance d: (1 + 1/(jkd)), +3 dB at
    // fc = c / (2 pi d) and rising 6 dB/octave below. Modelled as a bass shelf 1 + (G-1) / (1 + jf/f1) with the DC gain G
    // of the physical boost at 50 Hz (capped, as real capsules roll off), f1 = fc / G puts the shelf's knee at fc.
    auto proximity = [&](double d, double amount, float& gainOut, float& coefOut) {
        const double fc = kSpeedOfSound / (2.0 * kPi * std::max(d, 0.03));
        const double G = std::min(std::sqrt(1.0 + (fc / 50.0) * (fc / 50.0)), std::pow(10.0, kProxMaxDb / 20.0));
        gainOut = static_cast<float>(std::clamp(amount, 0.0, 1.0) * (G - 1.0));
        coefOut = onePoleCoef(fc / std::max(G, 1.0), sr_);
    };
    bool anyChanged = false;
    for (int m = 0; m < kNumMics; ++m)
    {
        Mic& mic = mics_[static_cast<size_t>(m)];
        double v[kNumMicFields];
        for (int f = 0; f < kNumMicFields; ++f) v[f] = f == kMicOutput ? 0.0 : P(micParam(m, static_cast<MicField>(f)));
        bool changed = lidChanged || refChanged;
        for (int f = 0; f < kNumMicFields; ++f) changed |= v[f] != mic.cache[f];
        if (!changed) continue;
        anyChanged = true;
        // a new type starts from its own state (its delay line holds another kind of signal)
        if (static_cast<int>(v[kMicType]) != mic.type && mic.cache[0] >= 0.0) mic.snap = true;
        for (int f = 0; f < kNumMicFields; ++f) mic.cache[f] = v[f];
        mic.on = v[kMicEnabled] > 0.5;
        mic.type = static_cast<int>(v[kMicType]);
        const double g = dbToGain(v[kMicGain]);
        const double pan = std::clamp(v[kMicPan], -1.0, 1.0);
        mic.tgtL = static_cast<float>(mic.on ? g * std::cos((pan + 1.0) * kPi * 0.25) * 1.41421356 : 0.0);
        mic.tgtR = static_cast<float>(mic.on ? g * std::sin((pan + 1.0) * kPi * 0.25) * 1.41421356 : 0.0);
        const double x = v[kMicX] * ms, y = v[kMicY] * ms, z = v[kMicZ] * ms;
        const double xi = std::clamp(x / a + 0.5, 0.02, 0.98), yi = std::clamp(y / b + 0.5, 0.02, 0.98);
        // pattern: omni share alpha, gradient share 1 - alpha (first-order capsule)
        const double alpha = std::clamp(v[kMicPattern], 0.0, 1.0), grad = 1.0 - alpha;
        // room send: diffuse-field (random-incidence) energy of the pattern, alpha^2 + grad^2 / 3, relative to a
        // cardioid (1/3) so the calibrated room level of the default cardioid pair stays where it was
        mic.diffuse = isAirMic(mic.type) ? static_cast<float>(std::sqrt((alpha * alpha + grad * grad / 3.0) * 3.0)) : 1.0f;
        const double az = v[kMicAzimuth] * kPi / 180.0, el = v[kMicElevation] * kPi / 180.0;
        const double dir[3] = {std::sin(az) * std::cos(el), std::cos(az) * std::cos(el), std::sin(el)};
        // ---- direct bridge field: one tap per segment (distance, delay, board-normal directivity, pattern, lid)
        for (int sg = 0; sg < kNumSegments; ++sg)
        {
            DirectTap& t = direct_[m][sg];
            t.targetGain = 0.0f;
            if (!isAirMic(mic.type)) continue;
            const double gx = (bd.segX[sg] - 0.5) * a, gy = (bd.segY[sg] - 0.5) * b;
            const double dx = x - gx, dy = y - gy, dz = std::abs(z) < 0.02 * ms ? (z < 0.0 ? -0.02 : 0.02) * ms : z;
            const double R = std::sqrt(dx * dx + dy * dy + dz * dz);
            const double cosBoard = std::abs(dz) / R;
            const double cosAim = std::clamp(-(dir[0] * dx + dir[1] * dy + dir[2] * dz) / R, -1.0, 1.0);
            double occ = 1.0;
            if (!noLid && z > 0.0)
            {
                // the segment -> mic ray crosses the lid panel (x-z plane): mostly high frequencies, -9 dB broadband here
                const double hx = -0.5 * a, hz = rimHeight, lx = std::cos(lidAngle), lz = std::sin(lidAngle);
                const double den = dx * lz - dz * lx;
                if (std::abs(den) > 1e-9)
                {
                    const double tt = ((hx - gx) * lz - hz * lx) / den, s = ((hx - gx) * dz - hz * dx) / den;
                    if (tt > 0.0 && tt < 1.0 && s > 0.0 && s < a) occ = 1.0 - 0.65 * std::clamp(std::min(s, a - s) / (0.1 * ms), 0.0, 1.0);
                }
            }
            const double sign = z < 0.0 ? -1.0 : 1.0;
            t.targetGain = static_cast<float>(sign * kAirDensity / (2.0 * kPi * bd.massPerArea) * cosBoard / std::max(R, 0.05 * ms) *
                                              (alpha + grad * cosAim) * occ);
            t.raw = static_cast<float>(std::clamp(R / kSpeedOfSound * sr_, 2.0, static_cast<double>(segLine_[sg].size()) - 4.0));
        }
        // ---- evanescent near field of the plate modes at the mic (both air types): a mode of plate wavenumber kappa
        //      below coincidence (kappa > k) gives p = rho c k / sqrt(kappa^2 - k^2) v exp(-sqrt(kappa^2 - k^2) h) at
        //      height h above it (the infinite-plate field of its pattern), i.e. only the low-order modes reach a mic.
        //      Their radiated (far-field) part is the other term. Replaces the raw point velocity of every mode under
        //      the mic (rough: each pole a random sum of high-order shapes, 4-5 dB changes for a 5 mm move).
        const double hNear = std::max(std::sqrt(z * z + std::pow(std::max(std::abs(x) - 0.5 * a, 0.0), 2.0) + std::pow(std::max(std::abs(y) - 0.5 * b, 0.0), 2.0)),
                                      0.02 * ms);
        auto nearField = [&](int j) {
            const double km = bd.physM[static_cast<size_t>(j)] * kPi / a, kn = bd.physN[static_cast<size_t>(j)] * kPi / b;
            const double kap2 = km * km + kn * kn, k = bd.physOmega[static_cast<size_t>(j)] / kSpeedOfSound;
            const double r = std::sqrt(kap2) / std::max(k, 1e-9);
            if (r <= 1.0) return 0.0;
            const double gam = std::sqrt(kap2 - k * k);
            const double fade = std::clamp((r - 1.0) / 0.5, 0.0, 1.0);
            return std::min(1.0, k / gam) * std::exp(-gam * hNear) * fade * fade * (3.0 - 2.0 * fade);
        };
        // Pole weights from the physical modes: w_k = sum_j coef_kj phi_j(mic) r_j (r_j: radiation factor of mode j).
        // The plate shapes factor into sin(m pi xi) sin(n pi yi): tabulate the two sines once.
        // coherent: blend the shape under the mic with the shape at the mics' mean position at low frequencies, where
        // the radiated wavelength is long against the mic spacing and all mics hear the same field
        auto project = [&](auto radiation, bool coherent, double* acc, double pxi, double pyi) {
            double sx[kMaxPlateIndex + 1], sy[kMaxPlateIndex + 1], cx[kMaxPlateIndex + 1], cy[kMaxPlateIndex + 1];
            for (int q = 1; q <= kMaxPlateIndex; ++q)
            {
                sx[q] = std::sin(q * kPi * pxi);
                sy[q] = std::sin(q * kPi * pyi);
                cx[q] = std::sin(q * kPi * refX);
                cy[q] = std::sin(q * kPi * refY);
            }
            double accE[kMaxBoardModes];
            for (int k = 0; k < kMaxBoardModes; ++k) acc[k] = accE[k] = 0.0;
            const int J = static_cast<int>(bd.physM.size());
            for (int j = 0; j < J; ++j)
            {
                const int pm = std::min<int>(bd.physM[static_cast<size_t>(j)], kMaxPlateIndex), pn = std::min<int>(bd.physN[static_cast<size_t>(j)], kMaxPlateIndex);
                double shape = sx[pm] * sy[pn];
                if (coherent)
                {
                    const double fr = bd.physOmega[static_cast<size_t>(j)] / (2.0 * kPi * kMicCoherenceHz);
                    const double beta = 1.0 / (1.0 + fr * fr);
                    shape = (1.0 - beta) * shape + beta * cx[pm] * cy[pn];
                }
                const double val = shape * radiation(j);
                for (int e = bd.physBegin[static_cast<size_t>(j)]; e < bd.physBegin[static_cast<size_t>(j) + 1]; ++e)
                {
                    const double t = bd.mapCoef[static_cast<size_t>(e)] * val;
                    acc[bd.mapPole[static_cast<size_t>(e)]] += t;
                    accE[bd.mapPole[static_cast<size_t>(e)]] += t * t;
                }
            }
            // grid poles: towards the band's expected power (random holes per mic otherwise; Design.cpp), softly so
            // that a moving mic stays continuous through a sum's zero (a hard normalisation flipped whole poles:
            // 6 dB 1/3-octave changes for a 5 mm move): s -> s sqrt((1 + b) E / (s^2 + b E)); -10 dB -> -5.6 dB,
            // +5 dB -> +1.2 dB
            constexpr double b = 0.5;
            for (int k = bd.lowPoles; k < std::min(bd.modes, kMaxBoardModes); ++k)
                if (accE[k] > 1e-30) acc[k] *= std::sqrt((1.0 + b) * accE[k] / (acc[k] * acc[k] + b * accE[k]));
        };
        double acc[kMaxBoardModes];
        if (mic.type == static_cast<int>(MicType::ContactBoard))
        {
            project([](int) { return 1.0; }, false, acc, xi, yi);
            for (int i = 0; i < kMaxBoardModes; ++i)
            {
                const double w = i < bd.modes ? acc[i] * kContactBoardScale : 0.0;
                micWRe_[m][i] = static_cast<float>(w * bVelRe_[i]);
                micWIm_[m][i] = static_cast<float>(w * bVelIm_[i]);
            }
            continue;
        }
        if (mic.type != static_cast<int>(MicType::Air))
            for (int i = 0; i < kMaxBoardModes; ++i) micWRe_[m][i] = micWIm_[m][i] = 0.0f;
        if (mic.type == static_cast<int>(MicType::AirModal))
        {
            // near field: the mode shapes under the mic (pressure in Pa, polar pattern for the wave from straight
            // below, underside in anti-phase), added to the capsule input before its filters and the delay
            {
                project(nearField, true, acc, xi, yi);
                const double cosB = std::clamp(z >= 0.0 ? -dir[2] : dir[2], -1.0, 1.0);
                const double c = (z < 0.0 ? -1.0 : 1.0) * (alpha + grad * cosB) * kAirDensity * kSpeedOfSound * kModalNear;
                for (int i = 0; i < kMaxBoardModes; ++i)
                {
                    const double w = i < bd.modes ? c * acc[i] : 0.0;
                    micWRe_[m][i] = static_cast<float>(w * bVelRe_[i]);
                    micWIm_[m][i] = static_cast<float>(w * bVelIm_[i]);
                }
            }
            // ---- air (multipole): the pressure at the mic is mixed from the shared multipoles; the capsule then
            //      applies its pattern to the wave arriving from the board centre, the proximity shelf of its
            //      gradient part, off-axis darkening, air absorption and the lid shadow; one propagation path.
            //      All multipoles share the board centre as phase reference and are summed before the single delay,
            //      so moving the mic changes gains and one delay smoothly (no path-length combing).
            if (mpDirty_) updateMultipoles();
            ModalCapsule& cap = mic.cap;
            const double rn = std::sqrt(x * x + y * y + z * z);
            const double d = std::max(rn, kModalMinDist * ms);
            const double ux = x / d, uy = y / d; // shrinks smoothly inside d_min
            // aim vs the incoming wavefront (arriving from the board centre): +1 = the mic points at the board
            const double cosT = rn > 1e-6 ? std::clamp(-(dir[0] * x + dir[1] * y + dir[2] * z) / rn, -1.0, 1.0) : 1.0;
            const double sign = z < 0.0 ? -1.0 : 1.0; // underside radiates in anti-phase
            // near-field falloff of the higher orders (lengths relative to the board size)
            const double dn = d / ms;
            const double g0 = 1.0 / d, g1 = g0 * std::min(1.0, 0.5 / dn), g2 = g0 * std::min(1.0, 0.25 / (dn * dn));
            const double w[kMultipoles] = {g0, g1 * ux, g1 * uy, g2 * ux * ux, g2 * 2.0 * ux * uy, g2 * uy * uy};
            for (int k = 0; k < kMultipoles; ++k) cap.wTgt[k] = static_cast<float>(sign * w[k]);
            cap.patTgt = static_cast<float>(alpha + grad * cosT);
            // proximity: the gradient part (grad cosT of the pattern) gains the bass shelf
            float pg = 0.0f;
            proximity(d, v[kMicProximity], pg, cap.proxCoef);
            cap.proxTgt = static_cast<float>(grad * cosT) * pg;
            // grid poles: their far field per mic, joined to the near-field weights: the multipoles at this mic's
            // direction and the higher orders' share (highOrderShare), times the capsule's response for the wave from
            // the board centre at the pole's frequency - pattern + proximity shelf prox / (1 + j f / f1), applied as
            // w -> conj(H) w (the output is Re(conj(w) z))
            {
                const double pat = alpha + grad * cosT, prox = cap.proxTgt;
                const double fcP = kSpeedOfSound / (2.0 * kPi * std::max(d, 0.03));
                const double f1 = fcP / std::max(1.0, std::min(std::sqrt(1.0 + (fcP / 50.0) * (fcP / 50.0)), std::pow(10.0, kProxMaxDb / 20.0)));
                for (int i = bd.lowPoles; i < std::min(bd.modes, kMaxBoardModes); ++i)
                {
                    const double f = bd.omega[static_cast<size_t>(i)] / (2.0 * kPi);
                    const double rho = highOrderShare(f, rn, ms);
                    double mpw = 0.0;
                    for (int k = 0; k < kMultipoles; ++k) mpw += cap.wTgt[k] * mpVec_[k][i];
                    double hw = std::sqrt(1.0 - rho) * mpw;
                    if (rho > 0.0)
                        hw += std::sqrt(rho) * sign * g0 * mpRand_[i] * highOrderField(i, bd.omega[static_cast<size_t>(i)] / kSpeedOfSound, x, y, z, kHighOrderReach * ms);
                    const double u = f / f1, den = 1.0 + u * u;
                    const double hr = pat + prox / den, hi = -prox * u / den;
                    const double wr = hw * bVelRe_[i], wi = hw * bVelIm_[i];
                    micWRe_[m][i] += static_cast<float>(hr * wr + hi * wi);
                    micWIm_[m][i] += static_cast<float>(hr * wi - hi * wr);
                }
            }
            // off-axis darkening of a directional capsule (none for omni)
            const double fOff = kModalOffMinHz + (kModalOffMaxHz - kModalOffMinHz) * std::pow(0.5 * (1.0 + cosT), kModalOffExp);
            cap.offCoef = static_cast<float>(grad) * onePoleCoef(fOff, sr_);
            cap.airCoef = onePoleMatched(10000.0, -kModalAirDbPerM * rn * std::clamp(v[kMicAirAbsorb], 0.0, 2.0), sr_);
            // lid occlusion: does the ray board centre -> mic cross the lid panel (x-z plane)? Soft over the last
            // 10 cm towards the panel's edges so dragging a mic past the edge does not switch the tone.
            double occ = 0.0;
            if (!noLid && z > 0.0)
            {
                const double hx = -0.5 * a, hz = rimHeight, lx = std::cos(lidAngle), lz = std::sin(lidAngle);
                const double den = x * lz - z * lx;
                if (std::abs(den) > 1e-9)
                {
                    const double t = (hx * lz - hz * lx) / den, s = (hx * z - hz * x) / den;
                    if (t > 0.0 && t < 1.0 && s > 0.0 && s < a) occ = std::clamp(std::min(s, a - s) / (0.1 * ms), 0.0, 1.0);
                }
            }
            cap.lidGTgt = static_cast<float>(std::pow(10.0, kModalLidDb * occ / 20.0));
            cap.lidCoef = onePoleCoef(kModalLidHz, sr_);
            mic.lidLeakTgt = 1.0f;
            mic.path[0].raw = static_cast<float>(std::clamp(d / kSpeedOfSound * sr_, 2.0, static_cast<double>(mic.line.size()) - 4.0));
            mic.path[0].targetGain = 1.0f;
            for (int q = 1; q < 3; ++q)
            {
                mic.path[q].raw = mic.path[0].raw;
                mic.path[q].targetGain = 0.0f;
                mic.path[q].proxTgt = 0.0f;
            }
            continue;
        }
        if (mic.type != static_cast<int>(MicType::Air)) continue;
        // ---- air (image paths): direct, lid-image and floor-image paths, each with its own receiver, delay, pattern
        //      gain, proximity shelf and darkening (pressure at 1 m per receiver below; distance is in the path gains)
        const double h =std::max(std::abs(z), 0.02 * ms);
        const double hn = h / (0.35 * ms);
        const double nf = 1.0 / (1.0 + hn * hn);
        const double rhoC = kAirDensity * kSpeedOfSound * std::sqrt(a * b / (4.0 * kPi));
        // direct path source: from the board centre blended towards the point under the mic
        const double sx = nf * std::clamp(x, -0.5 * a, 0.5 * a);
        const double sy = nf * std::clamp(y, -0.5 * b, 0.5 * b);
        const double sz = z < 0.0 ? -0.03 * ms : 0.0;
        const double dD = std::sqrt((x - sx) * (x - sx) + (y - sy) * (y - sy) + (z - sz) * (z - sz));
        const double minD = 0.15 * ms;
        // Pressure at 1 m (the paths apply distance, pattern and delay):
        //  * supersonic modes (above coincidence): shape under the mic x radiation efficiency - the field just above
        //    the board follows the vibration pattern, spaced mics hear different shapes;
        //  * subsonic modes: they radiate from the edges and corners only, a spatially smooth field - the multipoles
        //    about the board centre (as the multipole mic; the raw shape under the mic made every pole a random sum
        //    of high-order shapes: per-note colour, harsh, 4-5 dB changes for a 5 mm move);
        //  * the evanescent near field of the low-order modes (undoing the direct path's 1 / distance).
        // Each path is heard by its own receiver: the mic itself, or its mirror image in the lid / the floor. A
        // reflection is then not a delayed copy of the direct sound - it sees the board from elsewhere (other shapes,
        // another direction): coherent with the direct sound at low frequencies, decorrelated where an extended
        // board's reflection no longer combs (one shared signal on three delays combed regularly).
        if (mpDirty_) updateMultipoles();
        auto receiver = [&](double px, double py, double pz, double back, bool withNear, float* wRe, float* wIm, float& mono) {
            const double pxi = std::clamp(px / a + 0.5, 0.02, 0.98), pyi = std::clamp(py / b + 0.5, 0.02, 0.98);
            const double nearScale = withNear ? kModalNear * kAirDensity * kSpeedOfSound * back / (rhoC * 1.41421356) : 0.0;
            project([&](int j) { return bd.physRad[static_cast<size_t>(j)] * supersonicShare(bd, j) + nearScale * nearField(j); }, true, acc, pxi, pyi);
            const double rn = std::sqrt(px * px + py * py + pz * pz), d = std::max(rn, kModalMinDist * ms), dn = d / ms;
            const double ux = px / d, uy = py / d;
            const double g0 = back / d, g1 = g0 * std::min(1.0, 0.5 / dn), g2 = g0 * std::min(1.0, 0.25 / (dn * dn));
            const double wm[kMultipoles] = {g0, g1 * ux, g1 * uy, g2 * ux * ux, g2 * 2.0 * ux * uy, g2 * uy * uy};
            const double sgn = pz < 0.0 ? -1.0 : 1.0; // underside radiates in anti-phase
            mono = static_cast<float>(sgn * wm[0]);
            for (int i = 0; i < kMaxBoardModes; ++i)
            {
                if (i >= bd.modes)
                {
                    wRe[i] = wIm[i] = 0.0f;
                    continue;
                }
                const double c = rhoC * 1.41421356 * acc[i];
                double wr = c * bVelRe_[i], wi = c * bVelIm_[i];
                // subsonic far field: multipoles (their low-frequency efficiency is in each mode's physRad: Wallace's
                // k^2 / k^4 / k^6). Resolved low poles: the monopole is the shared differentiated signal (mono); grid
                // poles: all moments here, plus the higher orders' share (as the multipole mic)
                const bool grid = i >= bd.lowPoles;
                const double rho = grid ? highOrderShare(bd.omega[static_cast<size_t>(i)] / (2.0 * kPi), rn, ms) : 0.0;
                double mpw = 0.0;
                for (int k = grid ? 0 : 1; k < kMultipoles; ++k) mpw += wm[k] * mpVecSub_[k][i];
                double hw = std::sqrt(1.0 - rho) * mpw;
                if (rho > 0.0)
                    hw += std::sqrt(rho) * wm[0] * mpRandSub_[i] * highOrderField(i, bd.omega[static_cast<size_t>(i)] / kSpeedOfSound, px, py, pz, kHighOrderReach * ms);
                wr += hw * bVelRe_[i];
                wi += hw * bVelIm_[i];
                wRe[i] = static_cast<float>(sgn * wr);
                wIm[i] = static_cast<float>(sgn * wi);
            }
        };
        receiver(x, y, z, std::max(dD, minD), true, micWRe_[m], micWIm_[m], mic.mono[0]);
        // aim and pattern: each path's gain is the pattern for its direction of arrival; its gradient part carries
        // the proximity shelf for that path's distance; off-axis arrivals are darkened by the directional share
        auto cosTo = [&](double px, double py, double pz, double d) {
            return std::clamp((dir[0] * (px - x) + dir[1] * (py - y) + dir[2] * (pz - z)) / std::max(d, 1e-6), -1.0, 1.0);
        };
        auto setPath = [&](Path& p, double d, double gainSign, double c, double fc) {
            p.raw = static_cast<float>(std::clamp(d / kSpeedOfSound * sr_, 2.0, static_cast<double>(mic.line.size()) - 4.0));
            p.targetGain = static_cast<float>(gainSign * (alpha + grad * c) / std::max(d, minD));
            float pg = 0.0f;
            proximity(d, v[kMicProximity], pg, p.proxCoef);
            p.proxTgt = static_cast<float>(gainSign * grad * c / std::max(d, minD)) * pg;
            // off-axis darkening: omni capsules a little, directional ones more (front 1 .. rear 1 - 0.15 - 0.3 grad)
            const double offAxis = 1.0 - (0.15 + 0.3 * grad) * 0.5 * (1.0 - c);
            p.lpCoef = onePoleCoef(fc * offAxis, sr_);
        };
        // direct path (source: see above)
        double fc =20000.0 / (1.0 + dD / 12.0);
        double occlusion = 1.0;
        // lid geometry in the x-z plane: hinge at x = -a/2, z = rim; direction (cos t, sin t), length a
        const double hx = -0.5 * a, hz = rimHeight, ux = std::cos(lidAngle), uz = std::sin(lidAngle);
        mic.lidLeakTgt = 1.0f;
        if (!noLid && z > 0.0)
        {
            // blocked if the segment source->mic crosses the lid panel
            const double dx = x - sx, dz = z - sz;
            const double den = dx * uz - dz * ux;
            if (std::abs(den) > 1e-9)
            {
                const double t = ((hx - sx) * uz - (hz - sz) * ux) / den;
                const double s = ((hx - sx) * dz - (hz - sz) * dx) / den;
                if (t > 0.0 && t < 1.0 && s > 0.0 && s < a)
                {
                    occlusion = 0.3;
                    fc = std::min(fc, 1100.0);
                    mic.lidLeakTgt = 0.5f;
                }
            }
        }
        setPath(mic.path[0], dD, occlusion, cosTo(sx, sy, sz, dD), fc);
        // lid reflection (image source mirrored across the lid plane)
        double gLid = 0.0, dL = dD, cL = 1.0;
        if (!noLid && lidAngle > 0.05)
        {
            const double rx = sx - hx, rz = sz - hz;
            const double proj = rx * ux + rz * uz;
            const double ix = hx + 2.0 * proj * ux - rx, iz = hz + 2.0 * proj * uz - rz; // mirror image
            const double crossS = rx * uz - rz * ux, crossM = (x - hx) * uz - (z - hz) * ux;
            if (crossS * crossM > 0.0)
            {
                const double dx = x - ix, dz = z - iz;
                const double den = dx * uz - dz * ux;
                if (std::abs(den) > 1e-9)
                {
                    const double s = ((hx - ix) * dz - (hz - iz) * dx) / den;
                    if (s > 0.0 && s < a)
                    {
                        dL = std::sqrt(dx * dx + (y - sy) * (y - sy) + dz * dz);
                        cL = cosTo(ix, sy, iz, dL);
                        gLid = lid[2];
                    }
                }
            }
        }
        setPath(mic.path[1], dL, gLid, cL, 9000.0 / (1.0 + dL / 12.0));
        if (gLid != 0.0)
        {
            // receiver: the mic mirrored in the lid plane
            const double rx = x - hx, rz = z - hz, pr = rx * ux + rz * uz;
            receiver(hx + 2.0 * pr * ux - rx, y, hz + 2.0 * pr * uz - rz, std::max(dL, minD), false, reflWRe_[m][0], reflWIm_[m][0], mic.mono[1]);
        }
        // floor reflection of the underside (the receiver below the floor sees the underside: anti-phase there)
        double gF = 0.0, dF = dD, cF = 1.0;
        if (floor.reflect > 0.0f && z > -floorH)
        {
            const double iz = -2.0 * floorH + 0.03;
            dF = std::sqrt(x * x + y * y + (z - iz) * (z - iz));
            cF = cosTo(0.0, 0.0, iz, dF);
            gF = floor.reflect * 0.8;
            receiver(x, y, -2.0 * floorH - z, std::max(dF, minD), false, reflWRe_[m][1], reflWIm_[m][1], mic.mono[2]);
        }
        setPath(mic.path[2], dF, gF, cF, std::min(static_cast<double>(floor.fc), 20000.0 / (1.0 + dF / 12.0)));
    }
    // Alignment: one common offset (the nearest enabled air mic's direct path) taken off every air mic's raw
    // geometric delays. It is always recomputed from the raw delays of all mics: aligning only the mics that
    // changed against already-aligned ones left a moved mic at its full unaligned delay (a jump of up to several
    // hundred samples -> audible glide / pop).
    if (anyChanged)
    {
        float offset = 0.0f;
        if (P(kMicAlign) > 0.5)
        {
            float minDelay = 1e9f;
            for (int m = 0; m < kNumMics; ++m)
                if (mics_[static_cast<size_t>(m)].on && isAirMic(mics_[static_cast<size_t>(m)].type))
                {
                    minDelay = std::min(minDelay, mics_[static_cast<size_t>(m)].path[0].raw);
                    for (const auto& t : direct_[m]) minDelay = std::min(minDelay, t.raw);
                }
            if (minDelay < 1e8f) offset = std::max(0.0f, minDelay - 2.0f);
        }
        for (int m = 0; m < kNumMics; ++m)
            if (isAirMic(mics_[static_cast<size_t>(m)].type))
            {
                for (auto& p : mics_[static_cast<size_t>(m)].path) p.target = std::max(2.0f, p.raw - offset);
                for (auto& t : direct_[m]) t.target = std::max(2.0f, t.raw - offset);
            }
    }
    // Snap (no glide) after a reset or a type change, and continuously while a mic is dormant: a mic that is switched
    // on starts at its current position and alignment instead of sweeping there from wherever it was switched off
    // (that sweep was an audible chirp, and it read stale audio from the line).
    for (int m = 0; m < kNumMics; ++m)
    {
        Mic& mic = mics_[static_cast<size_t>(m)];
        if (mic.snap || mic.dormant)
        {
            for (auto& t : direct_[m])
            {
                t.delay = t.target;
                t.gain = t.targetGain;
            }
            for (auto& p : mic.path)
            {
                p.delay = p.target;
                p.gain = p.targetGain;
                p.prox = p.proxTgt;
            }
            mic.lidLeak = mic.lidLeakTgt;
            for (int k = 0; k < kMultipoles; ++k) mic.cap.w[k] = mic.cap.wTgt[k];
            mic.cap.pat = mic.cap.patTgt;
            mic.cap.prox = mic.cap.proxTgt;
            mic.cap.lidG = mic.cap.lidGTgt;
            mic.snap = false;
        }
    }
}

// ---------------------------------------------------------------------------------------------
void Engine::control()
{
    if (!design_ || !keys_) return;
    const float dt = kControlPeriod * T_;
    polyphony_ = std::clamp(static_cast<int>(P(kSysPolyphony)), 1, kNumKeys);
    {
        const DetailLevel& dl = kDetailLevels[std::clamp(static_cast<int>(P(kSysDetail)), 0, 3)];
        cullForce_ = dl.cullForce;
        silentLevel_ = dl.silentLevel;
    }
    const float sustainTgt = static_cast<float>(P(kSustainPedal));
    sustain_ += (sustainTgt - sustain_) * 0.5f;
    soft_ += (static_cast<float>(P(kSoftPedal)) - soft_) * 0.5f;
    const bool sost = P(kSostenutoPedal) > 0.5;
    const int sostMode = static_cast<int>(P(kSostenutoMode));
    const float pedalNoise = static_cast<float>(dbToGain(P(kPedalNoise)));
    if (sustain_ > 0.5f && lastSustain_ <= 0.5f)
    {
        triggerNoise(pedalNoise * 0.08f, 110.0f, 0.7f, 0.07f, 6, 0.004f);
        triggerNoise(pedalNoise * 0.02f, 2600.0f, 0.5f, 0.03f, -1, 0.002f);
    }
    else if (sustain_ < 0.5f && lastSustain_ >= 0.5f)
        triggerNoise(pedalNoise * 0.03f, 650.0f, 0.6f, 0.09f, -1, 0.01f);
    lastSustain_ = sustain_;
    if (sost && !sostenutoDown_ && sostMode == 0)
        for (auto& k : *keys_) k.sostenuto = k.keyDown || k.engage < 0.5f;
    if (!sost && sostenutoDown_)
        for (auto& k : *keys_) k.sostenuto = false;
    sostenutoDown_ = sost;

    const float sustainLift = std::pow(std::clamp(sustain_, 0.0f, 1.0f), static_cast<float>(P(kHalfPedalCurve)));
    const int topKey = static_cast<int>(P(kDamperTopKey));
    const float recovery = std::exp(-dt / static_cast<float>(P(kFeltRecovery) * 1e-3));
    const float bleedDecay = std::exp(-dt / 0.06f);
    const float lift5ms = 1.0f - std::exp(-dt / 0.004f);
    const float nonlin = static_cast<float>(P(kNonlinearity));
    const float sympAmt = static_cast<float>(P(kSympathetic));
    const float knockHard = static_cast<float>(P(kKeybedHardness));

    numActive_ = numSymp_ = 0;
    activeModes_ = 0;
    sympWatch_ = false;
    if (sympGlide_ > 0)
    {
        SympSoA& S = *symp_;
        const float f = 1.0f / static_cast<float>(sympGlide_);
        for (int i = 0; i < segBegin_[kNumSegments]; ++i) S.out[i] += (S.outTgt[i] - S.out[i]) * f;
        --sympGlide_;
    }
    std::fill(std::begin(segNeedAcc_), std::end(segNeedAcc_), false);
    const bool extDrivesStrings = P(kExtGain) > -59.0 && static_cast<int>(P(kExtRoute)) != 0;
    for (int k = 0; k < kNumKeys; ++k)
    {
        KeyState& ks = (*keys_)[static_cast<size_t>(k)];
        const KeyDesign& kd = design_->keys[static_cast<size_t>(k)];
        const int note = k + kLowestNote;
        float lift = ks.keyDown ? 1.0f : 0.0f;
        lift = std::max(lift, sustainLift);
        if (ks.sostenuto) lift = 1.0f;
        if (sost && sostMode == 1) lift = std::max(lift, 0.4f);
        if (sost && sostMode == 2 && note < 60) lift = 1.0f;
        if (note > topKey) lift = 1.0f;
        lift = std::max(lift, ks.bleed);
        ks.bleed *= bleedDecay;
        const float target = 1.0f - lift;
        if (target > ks.engage)
            ks.engage += (target - ks.engage) * (1.0f - std::exp(-dt / std::max(ks.fallTau, 0.002f)));
        else
            ks.engage += (target - ks.engage) * lift5ms;
        ks.memory *= recovery;
        if (ks.knockIn >= 0)
        {
            ks.knockIn -= kControlPeriod;
            if (ks.knockIn <= 0)
            {
                const float f = 150.0f + 1800.0f * knockHard;
                triggerNoise(ks.knockAmp, f, 1.0f, 0.006f + 0.02f * (1.0f - knockHard), kd.segment);
                triggerNoise(ks.knockAmp * 0.4f, f * 1.5f, 0.8f, 0.01f, -1);
                ks.knockIn = -1;
            }
        }
        // struck banks
        if (ks.active && ks.outGlide > 0)
        {
            const float f = 1.0f / static_cast<float>(ks.outGlide);
            for (int s = 0; s < kd.strings; ++s)
            {
                const float* tgt = kd.str[s].out.data();
                float* w = ks.outG[s];
                for (int i = 0; i < 2 * kd.str[s].stride; ++i) w[i] += (tgt[i] - w[i]) * f;
            }
            --ks.outGlide;
        }
        if (ks.active)
        {
            float E = 0.0f, L2 = 0.0f;
            for (int s = 0; s < kd.strings; ++s)
            {
                const StringBank& b = kd.str[s];
                const int N = 2 * b.stride;
                E += simd::energy(b.nlw.data(), ks.zr[s], ks.zi[s], N);
                L2 += simd::energySq(b.out.data(), ks.zr[s], ks.zi[s], N);
                activeModes_ += 2 * b.modes;
            }
            ks.glide = std::min(0.5f * nonlin * E, 0.03f);
            ks.level = std::sqrt(0.5f * L2);
            // Partial culling: once nothing excites the string, the upper partials only decay (tension modulation
            // rotates phases, it moves no energy between modes). Drop trailing 8-mode blocks whose bridge force
            // has fallen far below audibility (40 dB under the whole-key release threshold). Sustained notes
            // (pedal down) otherwise keep computing hundreds of silent modes each.
            if (!ks.hammer && !ks.ebow && kd.prepStiff <= 0.0f)
                for (int s = 0; s < kd.strings; ++s)
                {
                    const StringBank& b = kd.str[s];
                    int* live[2] = {&ks.liveV[s], &ks.liveH[s]};
                    for (int pol = 0; pol < 2; ++pol)
                    {
                        const int base = pol * b.stride;
                        int& n = *live[pol];
                        while (n > 0)
                        {
                            const int j = base + n - 8;
                            if (simd::energySq(b.out.data() + j, ks.zr[s] + j, ks.zi[s] + j, 8) > cullForce_ * cullForce_) break;
                            std::memset(ks.zr[s] + j, 0, 8 * sizeof(float));
                            std::memset(ks.zi[s] + j, 0, 8 * sizeof(float));
                            n -= 8;
                        }
                    }
                }
            if (!ks.hammer && !ks.ebow && ks.level < silentLevel_)
            {
                if (++ks.quiet > 6)
                {
                    ks.active = false;
                    ks.engageApplied = -1.0f;
                    ks.steal = 0.0f;
                    for (int s = 0; s < kMaxStrings; ++s)
                    {
                        std::memset(ks.zr[s], 0, sizeof ks.zr[s]);
                        std::memset(ks.zi[s], 0, sizeof ks.zi[s]);
                    }
                    std::memset(ks.lgr, 0, sizeof ks.lgr);
                    std::memset(ks.lgi, 0, sizeof ks.lgi);
                    ks.dr = ks.di = ks.tr = ks.ti = ks.hpX = ks.hpY = 0.0f;
                    ks.catchIn = ks.catchT = -1;
                }
            }
            else
                ks.quiet = 0;
        }
        updateKeyPoles(k, ks, kd);
        if (ks.active) activeList_[static_cast<size_t>(numActive_++)] = k;

        // sympathetic resonator of this key (state in the segment SoA)
        const bool undamped = ks.engage < 0.98f && sympAmt > 0.0f;
        float* szr = symp_->zr + sOff_[k];
        float* szi = symp_->zi + sOff_[k];
        if (undamped && !ks.sympActive)
        {
            ks.sympActive = true;
            ks.sympQuiet = 0;
        }
        if (ks.sympActive)
        {
            ks.sympLevel = std::sqrt(0.5f * simd::energySq(kd.symp.out.data(), szr, szi, sLen_[k]));
            if (!undamped && ks.sympLevel < silentLevel_ && ++ks.sympQuiet > 6)
            {
                ks.sympActive = false;
                ks.sympLevel = 0.0f;
                std::memset(szr, 0, sizeof(float) * static_cast<size_t>(sLen_[k]));
                std::memset(szi, 0, sizeof(float) * static_cast<size_t>(sLen_[k]));
                std::memset(symp_->wr + sOff_[k], 0, sizeof(float) * static_cast<size_t>(sLen_[k]));
                std::memset(symp_->wi + sOff_[k], 0, sizeof(float) * static_cast<size_t>(sLen_[k]));
            }
            else if (undamped || ks.sympLevel >= silentLevel_)
                ks.sympQuiet = 0;
            updateSympPoles(k, ks, kd);
            segNeedAcc_[kd.segment] = true;
            sympWatch_ = true;
        }
        // input gain: only undamped strings that are not already vibrating as a struck string are driven
        const bool drive = ks.sympActive && undamped && !ks.active;
        if (drive != ks.sympDriven)
        {
            ks.sympDriven = drive;
            loadDirty_ = true;
            if (!drive)
            {
                float* in = symp_->in + sOff_[k];
                for (int n = 0; n < sLen_[k]; ++n) in[n] = 0.0f;
            }
        }
        // The damper loss is hundreds per second, so the loading must follow the engagement closely: at a 0.005 step
        // the last refresh landed while the dampers were still lifting (0.005 x ~300 /s >> the strings' ~0.3 /s) and the
        // open strings stayed over-driven until a model swap refreshed it (an audible jump at every rebuild).
        if (std::abs(ks.engage - loadEngage_[k]) > 1e-4f)
        {
            loadEngage_[k] = ks.engage;
            loadDirty_ = true;
        }
    }
    // bridge loading: each driven open string's drive shares the bridge motion with the other strings resonating at
    // its frequencies (see SympBank). Recomputed when dampers or the driven set change (fixed control grid).
    if (loadDirty_)
    {
        loadDirty_ = false;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const KeyState& ks = (*keys_)[static_cast<size_t>(k)];
            if (!ks.sympDriven) continue;
            const SympBank& sb = design_->keys[static_cast<size_t>(k)].symp;
            float* in = symp_->in + sOff_[k];
            for (int n = 0; n < sLen_[k]; ++n)
            {
                float load = 0.0f;
                if (n < sb.modes)
                    for (int e = sb.nbBegin[static_cast<size_t>(n)]; e < sb.nbBegin[static_cast<size_t>(n) + 1]; ++e)
                    {
                        const int r = sb.nbKey[static_cast<size_t>(e)], m = sb.nbMode[static_cast<size_t>(e)];
                        const SympBank& rb = design_->keys[static_cast<size_t>(r)].symp;
                        const float eng = (*keys_)[static_cast<size_t>(r)].engage;
                        load += sb.nbW[static_cast<size_t>(e)] * rb.loadNum[static_cast<size_t>(m)]
                                / (rb.restSigma[static_cast<size_t>(m)] + eng * rb.sigmaDamp[static_cast<size_t>(m)]);
                    }
                in[n] = sb.in[static_cast<size_t>(n)] / (1.0f + load);
            }
        }
    }
    // sparse sympathetic solver: a segment's resonators are computed only while one of them rings or the bridge
    // there moves enough to start them (an undamped but silent segment costs one comparison per period)
    for (int g = 0; g < kNumSegments; ++g)
    {
        bool live = false, any = false;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const KeyState& ks = (*keys_)[static_cast<size_t>(k)];
            if (!ks.sympActive || design_->keys[static_cast<size_t>(k)].segment != g) continue;
            any = true;
            live |= ks.sympLevel > 1e-9f || (ks.sympDriven && (segAccPeak_[g] * sympAmt > 1e-5f || extDrivesStrings));
        }
        segLive_[g] = live;
        if (live)
            for (int k = 0; k < kNumKeys; ++k)
                if ((*keys_)[static_cast<size_t>(k)].sympActive && design_->keys[static_cast<size_t>(k)].segment == g)
                {
                    ++numSymp_;
                    activeModes_ += design_->keys[static_cast<size_t>(k)].symp.modes;
                }
        (void)any;
    }
    std::fill(std::begin(segAccPeak_), std::end(segAccPeak_), 0.0f);
    // board B only runs while something radiates through it
    if (numSymp_ > 0)
        boardBLive_ = true;
    else if (boardBLive_)
    {
        // B = (A + B) - A: once it has rung out, A alone radiates again
        float e = 0.0f;
        for (int m = 0; m < kMaxBoardModes; ++m)
        {
            const float dr = bzr2_[m] - bzr_[m], di = bzi2_[m] - bzi_[m];
            e += dr * dr + di * di;
        }
        if (e < 1e-24f)
        {
            boardBLive_ = false;
            sumValid_ = false;
        }
    }

    if (frameLive_)
    {
        float e = 0.0f;
        for (int j = 0; j < kNumPlateModes; ++j) e += fzr_[j] * fzr_[j] + fzi_[j] * fzi_[j];
        if (e < 1e-18f) // ~1e-9 m/s: far below audibility
        {
            frameLive_ = false;
            std::memset(fzr_, 0, sizeof fzr_);
            std::memset(fzi_, 0, sizeof fzi_);
        }
    }
    // cavity (Helmholtz) with the lid opening as the neck
    {
        const BoardDesign& bd = design_->board;
        const double ab = static_cast<double>(bd.width) * bd.length;
        const double openA = P(kLidRemoved) > 0.5 ? 0.8 * ab : 0.02 + 0.9 * ab * std::sin(P(kLidAngle) * kPi / 180.0) * 0.5;
        const double fH = kSpeedOfSound / (2.0 * kPi) * std::sqrt(openA / (std::max(0.02f, bd.cavityVolume) * 0.08));
        const double f = std::min(fH, 0.4 * sr_);
        cavCos_ = static_cast<float>(std::cos(2.0 * kPi * f * T_));
        cavSin_ = static_cast<float>(std::sin(2.0 * kPi * f * T_));
        cavDecay_ = static_cast<float>(std::exp(-kPi * f / bd.cavityQ * T_));
    }
    updateMics();
    updateRoom();
    updateEq();
    masterTgt_ =static_cast<float>(dbToGain(P(kMasterVolume))) * kPascalToFs;
    width_ = static_cast<float>(P(kMicWidth));
    // output routing: a bus the host has not connected falls back to the main output
    auto route = [&](double v) {
        const int b = std::clamp(static_cast<int>(std::lround(v)), 0, kNumOutputBuses - 1);
        return busAvail_[b] ? b : 0;
    };
    for (int b = 1; b < kNumOutputBuses; ++b) busUsed_[b] = false;
    busUsed_[0] = true;
    for (int m = 0; m < kNumMics; ++m)
    {
        micRoute_[m] = route(P(micParam(m, kMicOutput)));
        busUsed_[micRoute_[m]] = true;
    }
    roomRoute_ = route(P(kRoomOutput));
    busUsed_[roomRoute_] = true;
    // Per-sample ramps over exactly one control period: independent of how the host splits blocks.
    constexpr float inv = 1.0f / kControlPeriod;
    masterStep_ = (masterTgt_ - masterGain_) * inv;
    roomMixStep_ = (roomMixTgt_ - roomMix_) * inv;
    modalLive_ = false;
    imageLive_ = false;
    for (int m = 0; m < kNumMics; ++m)
    {
        const Mic& mic = mics_[static_cast<size_t>(m)];
        micStepL_[m] = (mic.tgtL - mic.gainL) * inv;
        micStepR_[m] = (mic.tgtR - mic.gainR) * inv;
        const bool live = mic.on || std::abs(mic.gainL) + std::abs(mic.gainR) >= 1e-6f;
        if (mic.type == static_cast<int>(MicType::AirModal) && live) modalLive_ = true;
        if (mic.type == static_cast<int>(MicType::Air) && live) imageLive_ = true;
    }
    // the shared monopole differentiators only run while a mic of their type plays: forget their state when none
    // does, or switching one on later starts with a step from the frozen sample
    if (!modalLive_) monoPrev_ = 0.0f;
    if (!imageLive_) monoSubPrev_ = 0.0f;
}

// ---------------------------------------------------------------------------------------------
void Engine::renderKey(int k, int len)
{
    KeyState& ks = (*keys_)[static_cast<size_t>(k)];
    const KeyDesign& kd = design_->keys[static_cast<size_t>(k)];
    const HammerDesign& h = kd.hammer;
    const int strings = kd.strings;
    const float T = T_;
    const float longGain = static_cast<float>(dbToGain(P(kLongitudinal)));
    const float duplexLevel = static_cast<float>(P(kDuplexLevel));
    const float knock = static_cast<float>(dbToGain(P(kImpactKnock)));
    const bool rattle = kd.prepStiff > 0.0f;
    const float invStrings = 1.0f / static_cast<float>(strings);
    // runs on any thread (WorkerPool): writes only this key's state and its output buffers (mixed in mixKey)
    float* __restrict frameF = ks.frameOut;
    if (ks.frameUsed) std::memset(frameF, 0, sizeof ks.frameOut);
    ks.frameUsed = false;
    auto keyNoise = [&ks] {
        ks.rng ^= ks.rng << 13;
        ks.rng ^= ks.rng >> 17;
        ks.rng ^= ks.rng << 5;
        return static_cast<float>(static_cast<int32_t>(ks.rng)) * (1.0f / 2147483648.0f);
    };

    for (int i = 0; i < len; ++i)
    {
        float Fs[kMaxStrings] = {0.0f, 0.0f, 0.0f};
        float ff[kMaxStrings] = {0.0f, 0.0f, 0.0f};
        float Ftot = 0.0f; // hammer contact force on all strings
        // ---- exciter contact (implicit in the force, see solveContact)
        if (ks.hammer)
        {
            int nC = 0;
            for (int s = 0; s < strings; ++s) nC += (ks.K[s] > 0.0f && !ks.released[s]) ? 1 : 0;
            for (int s = 0; s < strings; ++s)
            {
                if (ks.K[s] <= 0.0f || ks.released[s]) continue;
                const StringBank& b = kd.str[s];
                const float f = std::clamp(ks.delta[s] * 1000.0f, 0.0f, 1.0f) * h.flatten;
                ff[s] = f;
                float yfree = 0.0f, G = 0.0f;
                simd::contactProbe(ks.zr[s], ks.zi[s], ks.pr[s], ks.pi[s], b.disp.data(), b.dispWide.data(), b.in.data(), b.inWide.data(), f,
                                   b.stride, yfree, G);
                const float dlt0 = ks.hx + T * ks.hv - yfree - h.offset[s];
                float F;
                if (ks.driven)
                {
                    F = dlt0 > 0.0f ? ks.K[s] * dlt0 / (1.0f + ks.K[s] * G) : 0.0f;
                    if (F > ks.releaseForce)
                    {
                        ks.released[s] = true;
                        F = 0.0f;
                    }
                }
                else
                {
                    const float C = T * T * static_cast<float>(nC) / ks.mass + G;
                    F = solveContact(dlt0, C, ks.K[s], ks.p, h.alphaOverT, ks.dpPrev[s], ks.Fprev[s]);
                    ks.Fprev[s] = F;
                    const float dl = std::max(dlt0 - C * F, 0.0f);
                    ks.delta[s] = dl;
                    ks.dpPrev[s] = dl > 0.0f ? std::pow(dl, ks.p) : 0.0f;
                }
                Fs[s] = F;
                Ftot += F;
            }
            if (ks.driven)
                ks.hx += T * ks.hv;
            else
            {
                ks.hv -= T * Ftot / ks.mass;
                ks.hx += T * ks.hv;
            }
            if (Ftot > 0.0f)
            {
                if (ks.firstContact < 0) ks.firstContact = ks.hammerAge;
                ks.lastContact = ks.hammerAge;
                ks.noContactRun = 0;
            }
            else if (ks.firstContact >= 0)
                ++ks.noContactRun;
            ++ks.hammerAge;
            bool done = ks.hammerAge > static_cast<int>(0.15 * sr_);
            if (ks.driven)
            {
                bool all = true;
                for (int s = 0; s < strings; ++s) all &= ks.released[s] || ks.K[s] <= 0.0f;
                done |= all;
            }
            else
                done |= ks.firstContact >= 0 && ks.noContactRun > 24 && ks.hv < 0.0f;
            if (done)
            {
                ks.hammer = false;
                if (k == lastKey_ && ks.firstContact >= 0) lastContactMs_ = (ks.lastContact - ks.firstContact + 1) * T * 1000.0f;
                // the rebounding hammer falls onto the backcheck: its momentum goes into the key, action and frame
                if (!ks.driven && ks.hv < 0.0f && ks.firstContact >= 0)
                {
                    const float v = -ks.hv;
                    ks.catchIn = static_cast<int>(std::min(0.2f, kCatchDistance / std::max(v, 0.05f)) * static_cast<float>(sr_));
                    ks.catchLen = std::max(2, static_cast<int>(kCatchTime * static_cast<float>(sr_)));
                    ks.catchJ = kCatchRestitution * ks.mass * v;
                    ks.catchT = -1;
                }
            }
        }
        // ---- backcheck catch: half-sine force pulse of area catchJ into the frame
        if (ks.catchIn >= 0 && --ks.catchIn < 0) ks.catchT = 0;
        if (ks.catchT >= 0)
        {
            const float tau = static_cast<float>(ks.catchLen);
            frameF[i] += knock * ks.catchJ * static_cast<float>(sr_) * 1.5707963f / tau * std::sin(3.14159265f * (ks.catchT + 0.5f) / tau);
            ks.frameUsed = true;
            if (++ks.catchT >= ks.catchLen) ks.catchT = -1;
        }
        // ---- E-Bow: velocity feedback, saturating force
        if (ks.ebow)
            for (int s = 0; s < strings; ++s)
            {
                const StringBank& b = kd.str[s];
                float y = 0.0f;
                for (int n = 0; n < b.stride; ++n) y += b.disp[static_cast<size_t>(n)] * ks.zi[s][n];
                const float vel = (y - ks.ebowY[s]) * static_cast<float>(sr_);
                ks.ebowY[s] = y;
                ks.ebowEnv[s] = std::max(std::abs(y), ks.ebowEnv[s] * 0.9995f);
                const float agc = std::clamp(1.0f - ks.ebowEnv[s] / std::max(ks.ebowTarget, 1e-9f), 0.0f, 1.0f);
                Fs[s] += ks.ebowGain * agc * std::tanh(vel / ks.ebowV0);
            }
        // ---- preparation rattle: unilateral spring beyond the gap, applied at the object
        if (rattle)
        {
            // predicted displacement at the object and the string's one-sample compliance there, so the
            // penalty force is solved implicitly (stable for any stiffness)
            const StringBank& b = kd.str[0];
            const float* pr = ks.pr[0];
            const float* pi = ks.pi[0];
            float yp = 0.0f, Gp = 0.0f;
            for (int n = 0; n < b.stride; ++n)
            {
                yp += b.prep[static_cast<size_t>(n)] * (pi[n] * ks.zr[0][n] + pr[n] * ks.zi[0][n]);
                Gp += b.prep[static_cast<size_t>(n)] * b.prepIn[static_cast<size_t>(n)] * pi[n];
            }
            const float ex = std::abs(yp) - kd.prepGap;
            if (ex > 0.0f)
            {
                const float Fr = -kd.prepStiff * ex / (1.0f + kd.prepStiff * std::max(Gp, 0.0f)) * (yp > 0.0f ? 1.0f : -1.0f);
                for (int n = 0; n < b.stride; ++n) ks.zr[0][n] += Fr * b.prepIn[static_cast<size_t>(n)];
            }
        }
        // ---- modal update of every string, bridge force output
        float Fb = 0.0f;
        for (int s = 0; s < strings; ++s)
        {
            const StringBank& b = kd.str[s];
            const int N = 2 * b.stride;
            float* __restrict zr = ks.zr[s];
            float* __restrict zi = ks.zi[s];
            const float* __restrict pr = ks.pr[s];
            const float* __restrict pi = ks.pi[s];
            const float* __restrict out = ks.outGlide > 0 ? ks.outG[s] : b.out.data();
            float acc = 0.0f;
            const float F = Fs[s];
            if (F != 0.0f && ff[s] != 0.0f)
                acc = simd::rotate2(zr, zi, pr, pi, b.in.data(), F * (1.0f - ff[s]), b.inWide.data(), F * ff[s], out, N);
            else if (F != 0.0f || ks.liveV[s] == b.stride && ks.liveH[s] == b.stride)
                acc = simd::rotate(zr, zi, pr, pi, b.in.data(), F, out, N);
            else
            {
                // free vibration: only the partials that are still audible (see control())
                acc = simd::rotate(zr, zi, pr, pi, nullptr, 0.0f, out, ks.liveV[s]);
                const int hs = b.stride;
                acc += simd::rotate(zr + hs, zi + hs, pr + hs, pi + hs, nullptr, 0.0f, out + hs, ks.liveH[s]);
            }
            Fb += acc;
        }
        // ---- impact: the quasi-static bridge reaction the band-limited partials miss (direct contact pulse), and the
        //      reaction at the agraffe / capo into the frame
        if (Ftot != 0.0f)
        {
            Fb += knock * kd.strikeResidual * Ftot;
            frameF[i] += knock * kd.agraffeShare * Ftot;
            ks.frameUsed = true;
        }
        // ---- unison coupling through the bridge (Weinreich): each string's modes feel the bridge motion caused by
        //      the same partial of the other strings, z_i -= w_i sum_{j != i} w_j z_j. In-phase motion decays N-fold
        //      (prompt sound), out-of-phase motion keeps only its own losses (aftersound); detuning mixes the two.
        //      The coupling rates are slow (< ~100/s), so it is applied every kCoupleEvery samples with that many
        //      times the weight (a per-key sample counter: independent of how the host splits blocks).
        constexpr int kCoupleEvery = 8;
        if (strings > 1 && ++ks.coupleCtr >= kCoupleEvery)
        {
            ks.coupleCtr = 0;
            const int hs = kd.str[0].stride;
            int lv = hs, lh = hs;
            for (int s = 0; s < strings; ++s)
            {
                lv = std::min(lv, ks.liveV[s]);
                lh = std::min(lh, ks.liveH[s]);
            }
            alignas(32) float cSr[2 * kMaxModes], cSi[2 * kMaxModes];
            for (int half = 0; half < 2; ++half)
            {
                const int m0 = half * hs, m1 = m0 + (half ? lh : lv);
                for (int m = m0; m < m1; ++m) cSr[m] = cSi[m] = 0.0f;
                for (int s = 0; s < strings; ++s)
                {
                    const float* w = kd.str[s].bridgeW.data();
                    const float* zr = ks.zr[s];
                    const float* zi = ks.zi[s];
                    for (int m = m0; m < m1; ++m)
                    {
                        cSr[m] += w[m] * zr[m];
                        cSi[m] += w[m] * zi[m];
                    }
                }
                for (int s = 0; s < strings; ++s)
                {
                    const float* w = kd.str[s].bridgeW.data();
                    float* zr = ks.zr[s];
                    float* zi = ks.zi[s];
                    for (int m = m0; m < m1; ++m)
                    {
                        const float ww = w[m], g = static_cast<float>(kCoupleEvery) * ww;
                        zr[m] -= g * (cSr[m] - ww * zr[m]);
                        zi[m] -= g * (cSi[m] - ww * zi[m]);
                    }
                }
            }
        }
        // ---- longitudinal motion (in-plane force at the bridge, coupled into the board by the bridge's rocking):
        //      the direct squared-slope tension force at the bridge (phantom partials at f_m + f_n), and the
        //      longitudinal modes driven by the resonant transverse pairs (Bank-Sujbert, see KeyDesign)
        if (kd.longDrive > 0.0f && longGain > 0.0f)
        {
            const float ld = kd.longDrive * Fb * Fb * invStrings;
            ks.hpY = ld - ks.hpX + 0.995f * ks.hpY;
            ks.hpX = ld;
            float lo = 0.0f;
            const int nl = kd.longModes;
            for (int s = 0; s < strings; ++s)
            {
                const float* q = ks.zi[s]; // vertical polarization, modal displacement
                const int live = ks.liveV[s];
                float* lgr = ks.lgr[s];
                float* lgi = ks.lgi[s];
                for (int j = 0; j < nl; ++j)
                {
                    const int n0 = kd.longPair0[j], kk = kd.longK[j];
                    float S = 0.0f;
                    if (n0 + kk < live)
                        for (int p = 0; p < kd.longPairCount[j]; ++p) S += kd.longPairW[j][p] * q[n0 + p] * q[n0 + p + kk];
                    const float r = lgr[j] + S * kd.longIn[j];
                    const float nr = kd.longDecay[j] * (kd.longCos[j] * r - kd.longSin[j] * lgi[j]);
                    const float ni = kd.longDecay[j] * (kd.longSin[j] * r + kd.longCos[j] * lgi[j]);
                    lgr[j] = nr;
                    lgi[j] = ni;
                    lo += kd.longOut[j] * ni;
                }
            }
            Fb += longGain * (ks.hpY + lo);
        }
        // ---- duplex segment
        if (duplexLevel > 0.0f && kd.duplexDecay > 0.0f)
        {
            const float r = ks.dr + Fb * (1.0f - kd.duplexDecay);
            const float nr = kd.duplexDecay * (kd.duplexCos * r - kd.duplexSin * ks.di);
            const float ni = kd.duplexDecay * (kd.duplexSin * r + kd.duplexCos * ks.di);
            ks.dr = nr;
            ks.di = ni;
            Fb += duplexLevel * 1.5f * ni;
        }
        // ---- termination play (buzz on loud notes)
        if (kd.playStiff > 0.0f)
        {
            const float ex = std::abs(Fb) - kd.playGap;
            if (ex > 0.0f) Fb += kd.playStiff * ex * (Fb > 0.0f ? 1.0f : -1.0f) * (0.6f + 0.4f * keyNoise());
        }
        ks.keyOut[i] = Fb * kd.gain;
    }
}

void Engine::renderKeyJob(void* self, int item)
{
    auto* e = static_cast<Engine*>(self);
    e->renderKey(e->activeList_[static_cast<size_t>(item)], e->chunkLen_);
}

void Engine::setThreads(int threads) { pool_.start(std::clamp(threads, 1, 8) - 1); }

void Engine::mixKey(int k, int len)
{
    // route into the body (on the audio thread, in key order)
    KeyState& ks = (*keys_)[static_cast<size_t>(k)];
    const KeyDesign& kd = design_->keys[static_cast<size_t>(k)];
    const float* keyF = ks.keyOut;
    if (ks.frameUsed)
    {
        for (int i = 0; i < len; ++i) frameF_[i] += ks.frameOut[i];
        frameUsed_ = true;
    }
    const int body = static_cast<int>(P(kBodyType));
    const float feed = body == 0 ? 1.0f : (body == 1 ? 0.3f : 0.05f);
    float* seg = segF_[kd.segment];
    for (int i = 0; i < len; ++i) seg[i] += keyF[i] * feed;
    segUsed_[kd.segment] = true;
    if (body == 1)
        for (int i = 0; i < len; ++i)
        {
            const float r = ks.tr + keyF[i] * (1.0f - kd.tubeDecay);
            const float nr = kd.tubeDecay * (kd.tubeCos * r - kd.tubeSin * ks.ti);
            const float ni = kd.tubeDecay * (kd.tubeSin * r + kd.tubeCos * ks.ti);
            ks.tr = nr;
            ks.ti = ni;
            tubeBuf_[i] += ni;
        }
    else if (body == 2)
        for (int i = 0; i < len; ++i) directBuf_[i] += keyF[i];
}

// ---------------------------------------------------------------------------------------------
void Engine::render(float* const* out, const float* const* ext, int numExt, int n)
{
    busAvail_[0] = true;
    for (int b = 1; b < kNumOutputBuses; ++b) busAvail_[b] = out[2 * b] && out[2 * b + 1];
    int pos = 0;
    while (pos < n)
    {
        if (ctrlCountdown_ <= 0)
        {
            control();
            ctrlCountdown_ = kControlPeriod;
        }
        const int len = std::min(n - pos, ctrlCountdown_);
        if (design_)
        {
            const float* extOff[2] = {nullptr, nullptr};
            for (int c = 0; c < std::min(numExt, 2); ++c) extOff[c] = ext[c] ? ext[c] + pos : nullptr;
            renderChunk(0, len, numExt > 0 ? extOff : nullptr, std::min(numExt, 2));
            // renderChunk leaves the result of every bus in busBuf_ (unused buses zeroed)
            for (int b = 0; b < kNumOutputBuses; ++b)
                if (busAvail_[b])
                    for (int c = 0; c < 2; ++c) std::memcpy(out[2 * b + c] + pos, busBuf_[b][c], sizeof(float) * static_cast<size_t>(len));
        }
        else
        {
            for (int b = 0; b < kNumOutputBuses; ++b)
                if (busAvail_[b])
                    for (int c = 0; c < 2; ++c) std::memset(out[2 * b + c] + pos, 0, sizeof(float) * static_cast<size_t>(len));
        }
        pos += len;
        ctrlCountdown_ -= len;
        sampleClock_ += static_cast<uint64_t>(len);
    }
}

void Engine::renderChunk(int /*off*/, int len, const float* const* ext, int numExt)
{
    const BoardDesign& bd = design_->board;
    for (int g = 0; g < kNumSegments; ++g)
    {
        std::memset(segF_[g], 0, sizeof(float) * static_cast<size_t>(len));
        segUsed_[g] = false;
    }
    std::memset(airBuf_, 0, sizeof airBuf_);
    std::memset(tubeBuf_, 0, sizeof tubeBuf_);
    std::memset(directBuf_, 0, sizeof directBuf_);
    std::memset(extStr_, 0, sizeof extStr_);
    std::memset(frameF_, 0, sizeof frameF_);
    frameUsed_ = false;

    // struck strings: independent per key, so they may run on the worker threads; summed in key order below
    chunkLen_ = len;
    if (numActive_ >= kParallelMinKeys)
        pool_.run(numActive_, &Engine::renderKeyJob, this);
    else
        for (int a = 0; a < numActive_; ++a) renderKey(activeList_[static_cast<size_t>(a)], len);
    for (int a = 0; a < numActive_; ++a) mixKey(activeList_[static_cast<size_t>(a)], len);
    frameLive_ |= frameUsed_;

    // mechanical noise bursts
    for (auto& b : bursts_)
    {
        if (!b.active) continue;
        float* dst = b.segment >= 0 ? segF_[b.segment] : airBuf_;
        if (b.segment >= 0) segUsed_[b.segment] = true;
        for (int i = 0; i < len; ++i)
        {
            b.env += (1.0f - b.env) * b.attack;
            b.attack *= 0.999f;
            b.rng ^= b.rng << 13;
            b.rng ^= b.rng >> 17;
            b.rng ^= b.rng << 5;
            const float x = static_cast<float>(static_cast<int32_t>(b.rng)) * (1.0f / 2147483648.0f);
            b.lp += b.f * b.bp;
            const float hp = x - b.lp - b.q * b.bp;
            b.bp += b.f * hp;
            dst[i] += b.bp * b.env * b.amp;
            b.amp *= b.decay;
            if (b.amp < 1e-7f) // per-sample so the result does not depend on the host's block size
            {
                b.active = false;
                break;
            }
        }
    }

    // external excitation
    const double extDb = P(kExtGain);
    if (ext && numExt > 0 && extDb > -59.0)
    {
        const float g = static_cast<float>(dbToGain(extDb)) * 0.05f;
        const int route = static_cast<int>(P(kExtRoute));
        for (int i = 0; i < len; ++i)
        {
            float x = 0.0f;
            for (int c = 0; c < numExt; ++c)
                if (ext[c]) x += ext[c][i];
            x *= g / static_cast<float>(numExt);
            if (route != 1)
            {
                segF_[4][i] += x;
                segF_[8][i] += x;
            }
            if (route != 0) extStr_[i] = x * 2e3f;
        }
        if (route != 1) segUsed_[4] = segUsed_[8] = true;
    }

    const float sympAmt = static_cast<float>(P(kSympathetic));
    const float plateLevel = static_cast<float>(dbToGain(P(kPlateRing)));
    const float cavLevel = static_cast<float>(dbToGain(P(kCavityLevel)));
    const int stride = bd.stride;

    for (int i = 0; i < len; ++i)
    {
        // ---- sympathetic strings driven by the bridge acceleration (board A) of the previous sample.
        //      A key whose struck bank is ringing is that string already: its resonator is not driven again.
        std::fill(std::begin(sympF_), std::end(sympF_), 0.0f);
        bool anySymp = false;
        if (numSymp_ > 0)
        {
            SympSoA& S = *symp_;
            for (int g = 0; g < kNumSegments; ++g)
            {
                if (!segLive_[g]) continue;
                const int b0 = segBegin_[g], n = segBegin_[g + 1] - b0;
                const float drive = segAcc_[g] * sympAmt + extStr_[i] * kExtStringScale;
                sympF_[g] = simd::rotateRel(S.zr + b0, S.zi + b0, S.wr + b0, S.wi + b0, S.pr + b0, S.pi + b0, S.qr + b0,
                                            S.qi + b0, S.in + b0, drive, S.out + b0, n);
                anySymp = true;
            }
        }
        // ---- soundboard A (struck strings, noises, external drive)
        float totF = 0.0f;
        const bool sumLive = anySymp || boardBLive_;
        if (sumLive && !sumValid_)
        {
            // B starts from rest: the sum A + B starts as A
            std::memcpy(bzr2_, bzr_, sizeof(float) * static_cast<size_t>(stride));
            std::memcpy(bzi2_, bzi_, sizeof(float) * static_cast<size_t>(stride));
            sumValid_ = true;
        }
        std::memset(bU_, 0, sizeof(float) * static_cast<size_t>(stride));
        for (int g = 0; g < kNumSegments; ++g)
        {
            if (!segUsed_[g]) continue;
            const float f = segF_[g][i];
            totF += f;
            if (f != 0.0f) simd::axpy(bU_, bd.segIn[static_cast<size_t>(g)].data(), f, stride);
        }
        // ---- the radiating sum A + B (sympathetic strings feed forward into it; idle when nothing resonates)
        if (sumLive)
        {
            std::memcpy(bU2_, bU_, sizeof(float) * static_cast<size_t>(stride));
            for (int g = 0; g < kNumSegments; ++g)
            {
                const float f = sympF_[g];
                if (f == 0.0f) continue;
                totF += f;
                simd::axpy(bU2_, bd.segIn[static_cast<size_t>(g)].data(), f, stride);
            }
            simd::rotateIn(bzr2_, bzi2_, bpr_, bpi_, bU2_, stride);
        }
        simd::rotateIn(bzr_, bzi_, bpr_, bpi_, bU_, stride);
        // bridge force history per segment (struck + sympathetic strings, noises): the direct field of the air mics
        {
            const int size = static_cast<int>(segLine_[0].size());
            for (int g = 0; g < kNumSegments; ++g)
            {
                const float f = (segUsed_[g] ? segF_[g][i] : 0.0f) + sympF_[g];
                segLine_[g][static_cast<size_t>(segLinePos_)] = f;
                segQuiet_[g] = f != 0.0f ? 0 : std::min(segQuiet_[g] + 1, 1 << 30);
            }
            directLive_ = false;
            for (int g = 0; g < kNumSegments; ++g) directLive_ |= segQuiet_[g] < size;
        }
        // what the air and the contact mics see: the sum while B is live, A alone otherwise
        const float* radR = sumValid_ ? bzr2_ : bzr_;
        const float* radI = sumValid_ ? bzi2_ : bzi_;
        const float vv = simd::dot2(volVelRe_, radR, volVelIm_, radI, stride);
        if (sympWatch_)
            for (int g = 0; g < kNumSegments; ++g)
            {
                if (!segNeedAcc_[g]) continue;
                segAcc_[g] = simd::dot2(segAccRe_[g], bzr_, segAccIm_[g], bzi_, stride);
                segAccPeak_[g] = std::max(segAccPeak_[g], std::abs(segAcc_[g]));
            }
        // ---- iron plate (driven harder at forte: |F| F)
        float plate = 0.0f;
        if (plateLevel > 0.0f)
        {
            const float drive = totF * std::abs(totF) * 0.05f;
            for (int j = 0; j < kNumPlateModes; ++j)
            {
                const float r = plr_[j] + drive * bd.plateGain[j] * (1.0f - bd.plateDecay[j]);
                const float nr = bd.plateDecay[j] * (bd.plateCos[j] * r - bd.plateSin[j] * pli_[j]);
                const float ni = bd.plateDecay[j] * (bd.plateSin[j] * r + bd.plateCos[j] * pli_[j]);
                plr_[j] = nr;
                pli_[j] = ni;
                plate += ni;
            }
            plate *= plateLevel;
        }
        // ---- air cavity
        {
            const float r = cavR_ + vv * (1.0f - cavDecay_) * 40.0f;
            const float nr = cavDecay_ * (cavCos_ * r - cavSin_ * cavI_);
            const float ni = cavDecay_ * (cavSin_ * r + cavCos_ * cavI_);
            cavR_ = nr;
            cavI_ = ni;
        }
        const float cavity = cavI_ * cavLevel;
        // ---- frame modes (impact knock): velocity phasors driven by the hammer reaction and the backcheck catch,
        //      radiated at their physical level (Pa at 1 m)
        float frameP = 0.0f, frameV = 0.0f;
        if (frameLive_)
        {
            const float f = frameF_[i];
            for (int j = 0; j < kNumPlateModes; ++j)
            {
                const float r = fzr_[j] + f * bd.frameIn[j];
                const float nr = fpr_[j] * r - fpi_[j] * fzi_[j];
                const float ni = fpi_[j] * r + fpr_[j] * fzi_[j];
                fzr_[j] = nr;
                fzi_[j] = ni;
                frameP += bd.frameRad[j] * nr;
                frameV += nr;
            }
        }
        const float airSources = cavity + plate * 0.3f + frameP + airBuf_[i] * 0.02f + tubeBuf_[i] * 0.05f + directBuf_[i] * 0.004f;
        // ---- Air (modal): the board's multipoles (Pa at 1 m), shared by every modal mic (each mode's low-frequency
        //      efficiency is in its level); the other airborne sources (cavity, plate, frame, noises, tubes) radiate
        //      as part of the monopole.
        float mp[kMultipoles] {};
        if (modalLive_)
        {
            for (int k = 0; k < kMultipoles; ++k) mp[k] = simd::dot2(mpRe_[k], radR, mpIm_[k], radI, stride);
            const float m0 = mp[0];
            mp[0] = (m0 - monoPrev_) * monoDiff_ + airSources; // pressure ~ volume acceleration
            monoPrev_ = m0;
        }
        // ---- image-path mics: the shared monopole of the subsonic modes (differentiated; each receiver weights it)
        float monoSub = 0.0f;
        if (imageLive_)
        {
            const float m0 = simd::dot2(mpSubRe_[0], radR, mpSubIm_[0], radI, stride);
            monoSub = (m0 - monoSubPrev_) * monoDiff_;
            monoSubPrev_ = m0;
        }
        // ---- microphones -> output buses
        float busL[kNumOutputBuses] {}, busR[kNumOutputBuses] {};
        float roomIn = 0.0f;
        for (int m = 0; m < kNumMics; ++m)
        {
            Mic& mic = mics_[static_cast<size_t>(m)];
            mic.gainL += micStepL_[m];
            mic.gainR += micStepR_[m];
            if (!mic.on && std::abs(mic.gainL) + std::abs(mic.gainR) < 1e-6f)
            {
                if (!mic.dormant)
                {
                    // faded out: forget its audio and filter states, so switching it on later does not replay
                    // stale signal through the delay line (updateMics keeps a dormant mic snapped to its targets)
                    mic.dormant = true;
                    std::fill(mic.line.begin(), mic.line.end(), 0.0f);
                    for (auto& p : mic.path) p.lpState = p.proxLp = 0.0f;
                    mic.cap.proxLp = mic.cap.offLp = mic.cap.airLp = mic.cap.lidLp = 0.0f;
                    directLp_[m][0] = directLp_[m][1] = directLp_[m][2] = 0.0f;
                    for (auto& l : mic.refl) std::fill(l.begin(), l.end(), 0.0f);
                    mic.gainL = mic.gainR = 0.0f;
                }
                continue;
            }
            mic.dormant = false;
            float sig = 0.0f;
            switch (mic.type)
            {
                case 0: // air (image paths)
                {
                    mic.lidLeak += (mic.lidLeakTgt - mic.lidLeak) * 0.002f;
                    const float air = airSources * mic.lidLeak;
                    const int size = static_cast<int>(mic.line.size());
                    mic.line[static_cast<size_t>(mic.pos)] = simd::dot2(micWRe_[m], radR, micWIm_[m], radI, stride) + mic.mono[0] * monoSub + air;
                    // reflections: their own receivers (computed while the path is audible; else the line keeps silence)
                    for (int q = 1; q < 3; ++q)
                    {
                        const Path& p = mic.path[q];
                        const bool live = std::abs(p.gain) + std::abs(p.prox) + std::abs(p.targetGain) > 1e-7f;
                        mic.refl[q - 1][static_cast<size_t>(mic.pos)] =
                            live ? simd::dot2(reflWRe_[m][q - 1], radR, reflWIm_[m][q - 1], radI, stride) + mic.mono[q] * monoSub + air : 0.0f;
                    }
                    for (int q = 0; q < 3; ++q)
                    {
                        Path& p = mic.path[q];
                        const float* line = q == 0 ? mic.line.data() : mic.refl[q - 1].data();
                        // exponential glide with a slew limit: large delay changes (alignment shifts, big mic
                        // moves) sweep at <= kDelaySlew samples/sample (~9 cents of Doppler) instead of chirping
                        p.delay += std::clamp((p.target - p.delay) * 0.0015f, -kDelaySlew, kDelaySlew);
                        p.gain += (p.targetGain - p.gain) * 0.0015f;
                        p.prox += (p.proxTgt - p.prox) * 0.0015f;
                        if (std::abs(p.gain) + std::abs(p.prox) < 1e-7f) continue;
                        // cubic (Lagrange) read: a linear one is a delay-dependent low-pass, and a gliding delay
                        // modulates it (the lid and floor images moved against the direct path: "crunchy")
                        const float x = readLagrange(line, size, mic.pos, p.delay);
                        p.lpState = x + p.lpCoef * (p.lpState - x);
                        p.proxLp = p.lpState + p.proxCoef * (p.proxLp - p.lpState);
                        sig += p.gain * p.lpState + p.prox * p.proxLp;
                    }
                    if (++mic.pos >= size) mic.pos = 0;
                    sig += directField(m);
                    break;
                }
                case 1: // contact on the soundboard (velocity)
                    sig = simd::dot2(micWRe_[m], radR, micWIm_[m], radI, stride);
                    break;
                case 4: // air (multipole): pressure from the multipoles -> capsule (pattern, proximity, filters) -> one delay
                {
                    ModalCapsule& c = mic.cap;
                    for (int k = 0; k < kMultipoles; ++k) c.w[k] += (c.wTgt[k] - c.w[k]) * 0.0015f;
                    c.pat += (c.patTgt - c.pat) * 0.0015f;
                    c.prox += (c.proxTgt - c.prox) * 0.0015f;
                    c.lidG += (c.lidGTgt - c.lidG) * 0.002f;
                    const float pr = c.w[0] * mp[0] + c.w[1] * mp[1] + c.w[2] * mp[2] + c.w[3] * mp[3] + c.w[4] * mp[4] + c.w[5] * mp[5];
                    c.proxLp = pr + c.proxCoef * (c.proxLp - pr);
                    float s = c.pat * pr + c.prox * c.proxLp + simd::dot2(micWRe_[m], radR, micWIm_[m], radI, stride);
                    c.offLp = s + c.offCoef * (c.offLp - s);
                    c.airLp = c.offLp + c.airCoef * (c.airLp - c.offLp);
                    c.lidLp = c.airLp + c.lidCoef * (c.lidLp - c.airLp);
                    s = c.lidLp + c.lidG * (c.airLp - c.lidLp); // high shelf: lows pass, highs scaled by lidG
                    const int size = static_cast<int>(mic.line.size());
                    mic.line[static_cast<size_t>(mic.pos)] = s;
                    Path& p = mic.path[0];
                    p.delay += std::clamp((p.target - p.delay) * 0.0015f, -kDelaySlew, kDelaySlew);
                    // 4-point Lagrange interpolation (delay >= 2: the newest tap is the sample just written)
                    sig = readLagrange(mic.line.data(), size, mic.pos, p.delay);
                    if (++mic.pos >= size) mic.pos = 0;
                    sig += directField(m);
                    break;
                }
                case 2: sig = (totF + directBuf_[i]) * kContactBridgeScale; break;
                default: sig = (plateLevel > 0.0f ? plate / plateLevel : 0.0f) * kContactPlateScale + totF * 0.05f + frameV * kContactBoardScale; break;
            }
            if (isAirMic(mic.type)) sig *= kAirMicTrim;
            micPeak_[m] = std::max(micPeak_[m], std::abs(sig * kPascalToFs));
            const float l = sig * mic.gainL, r = sig * mic.gainR;
            busL[micRoute_[m]] += l;
            busR[micRoute_[m]] += r;
            roomIn += (l + r) * mic.diffuse; // directional patterns hear less of the diffuse room field
        }
        if (++segLinePos_ >= static_cast<int>(segLine_[0].size())) segLinePos_ = 0;
        // width (mid/side of each bus's mic mix; the sum over buses is the width of the whole mix)
        for (int b = 0; b < kNumOutputBuses; ++b)
        {
            if (!busUsed_[b]) continue;
            const float mid = 0.5f * (busL[b] + busR[b]), side = 0.5f * (busL[b] - busR[b]) * width_;
            busL[b] = mid + side;
            busR[b] = mid - side;
        }
        // room: fed by every mic whatever its output, returned on its own bus
        roomMix_ += roomMixStep_;
        float wetL = 0.0f, wetR = 0.0f;
        if (roomMix_ > 1e-5f || roomMixTgt_ > 1e-5f)
        {
            const float in = preBuf_[static_cast<size_t>(prePos_)];
            preBuf_[static_cast<size_t>(prePos_)] = 0.5f * roomIn;
            if (++prePos_ >= preLen_) prePos_ = 0;
            float o[kFdn], sum = 0.0f;
            for (int j = 0; j < kFdn; ++j)
            {
                o[j] = roomBuf_[j][static_cast<size_t>(roomPos_[j])];
                sum += o[j];
            }
            sum *= 2.0f / kFdn;
            for (int j = 0; j < kFdn; ++j)
            {
                float y = o[j] - sum;
                roomLp_[j] += (1.0f - roomDamp_) * (y - roomLp_[j]);
                y = roomLp_[j] * roomGain_[j] + in * ((j & 2) ? 0.35f : -0.35f);
                roomBuf_[j][static_cast<size_t>(roomPos_[j])] = y;
                if (++roomPos_[j] >= roomLen_[j]) roomPos_[j] = 0;
            }
            wetL = (o[0] + o[2] + o[4] + o[6]) * 0.5f;
            wetR = (o[1] + o[3] + o[5] + o[7]) * 0.5f;
        }
        masterGain_ += masterStep_;
        busL[roomRoute_] += roomMix_ * wetL;
        busR[roomRoute_] += roomMix_ * wetR;
        roomPeak_ = std::max(roomPeak_, (std::abs(wetL) + std::abs(wetR)) * 0.5f * roomMix_ * masterGain_);
        for (int b = 0; b < kNumOutputBuses; ++b)
        {
            if (!busUsed_[b]) continue;
            float oL = busL[b], oR = busR[b];
            if (eqOn_)
            {
                float* io[2] = {&oL, &oR};
                for (int c = 0; c < 2; ++c)
                    for (int s = 0; s < kEqBands; ++s)
                    {
                        const Biquad& q = eq_[s];
                        if (!q.on) continue;
                        float* z = eqZ_[b][c][s];
                        const float x = *io[c], y = q.b0 * x + z[0];
                        z[0] = q.b1 * x - q.a1 * y + z[1];
                        z[1] = q.b2 * x - q.a2 * y;
                        *io[c] = y;
                    }
            }
            busBuf_[b][0][i] = oL * masterGain_;
            busBuf_[b][1][i] = oR * masterGain_;
        }
    }

    float peak = 0.0f;
    bool finite = true;
    for (int b = 0; b < kNumOutputBuses; ++b)
    {
        if (!busUsed_[b])
        {
            std::memset(busBuf_[b][0], 0, sizeof(float) * static_cast<size_t>(len));
            std::memset(busBuf_[b][1], 0, sizeof(float) * static_cast<size_t>(len));
            continue;
        }
        for (int i = 0; i < len; ++i)
        {
            const float a = std::abs(busBuf_[b][0][i]), c = std::abs(busBuf_[b][1][i]);
            finite &= std::isfinite(a) && std::isfinite(c);
            if (b == 0)
            {
                peakL_ = std::max(peakL_, a);
                peakR_ = std::max(peakR_, c);
            }
            peak = std::max(peak, std::max(a, c));
        }
    }
    if (!finite)
    {
        // numerical blow-up guard: never emit NaN/Inf; restart the physics
        reset();
        std::memset(busBuf_, 0, sizeof busBuf_);
        peak = 0.0f;
    }
    bool busy = numActive_ > 0 || numSymp_ > 0;
    for (const auto& b : bursts_) busy |= b.active;
    silentFrames_ = (!busy && peak < 1e-7f) ? silentFrames_ + 1 : 0;
}

// ---------------------------------------------------------------------------------------------
void Engine::fillTelemetry(TelemetryFrame& f)
{
    f.values[kTelActiveKeys] = static_cast<float>(numActive_);
    f.values[kTelActiveModes] = static_cast<float>(activeModes_);
    f.values[kTelSustain] = sustain_;
    f.values[kTelSoft] = soft_;
    f.values[kTelPeakL] = peakL_;
    f.values[kTelPeakR] = peakR_;
    f.values[kTelSostenuto] = sostenutoDown_ ? 1.0f : 0.0f;
    peakL_ = peakR_ = 0.0f;
    for (int m = 0; m < kNumMics; ++m)
    {
        f.values[kTelMicPeak0 + m] = micPeak_[m];
        micPeak_[m] = 0.0f;
    }
    f.values[kTelRoomPeak] = roomPeak_;
    roomPeak_ = 0.0f;
    std::memset(f.keyLevel, 0, sizeof f.keyLevel);
    std::memset(f.keyFlags, 0, sizeof f.keyFlags);
    if (!design_ || !keys_) return;
    f.values[kTelBoardModes] = static_cast<float>(design_->board.modes);
    f.values[kTelLowestBoardMode] = design_->board.lowest;
    f.values[kTelGeneration] = static_cast<float>(design_->generation % 100000);
    f.values[kTelDesignMs] = static_cast<float>(design_->solveMs);
    for (int b = 0; b < kBodyEqBands; ++b) f.values[kTelBodyEqHz0 + b] = design_->board.eqHz[b];
    if (lastKey_ >= 0)
    {
        const KeyDesign& kd = design_->keys[static_cast<size_t>(lastKey_)];
        f.values[kTelLastNote] = static_cast<float>(kd.note);
        f.values[kTelLastFreq] = kd.p1;
        f.values[kTelLastB] = kd.B * 1e4f;
        f.values[kTelLastTension] = kd.str[0].tension;
        f.values[kTelLastLength] = kd.str[0].length;
        f.values[kTelLastT60] = kd.t60;
        f.values[kTelHammerSpeed] = lastSpeed_;
        f.values[kTelContactMs] = lastContactMs_;
    }
    for (int k = 0; k < kNumKeys; ++k)
    {
        const KeyState& ks = (*keys_)[static_cast<size_t>(k)];
        const int note = k + kLowestNote;
        const float lvl = (ks.active ? ks.level : 0.0f) + (ks.sympActive ? ks.sympLevel * 4.0f : 0.0f);
        f.keyLevel[note] = lvl > 0.0f ? std::clamp((20.0f * std::log10(lvl) + 110.0f) / 110.0f, 0.0f, 1.0f) : 0.0f;
        uint8_t flags = 0;
        if (ks.keyDown) flags |= TelemetryFrame::kKeyDown;
        if (ks.engage < 0.5f) flags |= TelemetryFrame::kKeyUndamped;
        if (design_->keys[static_cast<size_t>(k)].prepAmount > 0.0f) flags |= TelemetryFrame::kKeyPrepared;
        if (ks.hammer) flags |= TelemetryFrame::kKeyStruck;
        f.keyFlags[note] = flags;
    }
}

} // namespace sim::dsp
