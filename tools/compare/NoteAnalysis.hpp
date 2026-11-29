// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Per-note analysis of isolated notes (tool only): partial frequencies (-> tuning and inharmonicity B),
// partial levels at the attack, partial decay rates, onset level, brightness and the damper release.
#pragma once

#include "../common/MidiFile.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace sim::tools {

struct NoteFeatures
{
    bool ok = false;
    double onsetDb = -200.0;      // peak broadband level in the first 100 ms (mid channel, dB)
    double f1Cents = 0.0;         // first partial re equal temperament A440 (from the B fit)
    double B = 0.0;               // fitted inharmonicity
    std::vector<double> freq;     // Hz per partial (0 = not found)
    std::vector<double> early;    // dB per partial, attack (first ~150 ms)
    std::vector<double> decay;    // dB/s per partial (NAN when not measurable)
    std::vector<double> lateDecay; // dB/s per partial over the second half of long notes (NAN otherwise)
    double centroidSemi = 0.0;    // level-weighted mean partial pitch above f1 (semitones), attack
    double releaseDbPerS = 0.0;   // broadband slope over 0.4 s after the key release
    double releaseDrop = 0.0;     // dB drop between just before release and 0.5 s after
};

namespace detail {

inline double mono(const std::vector<float>& L, const std::vector<float>& R, long i)
{
    return (i >= 0 && i < long(L.size())) ? 0.5 * (double(L[size_t(i)]) + double(R[size_t(i)])) : 0.0;
}

inline void fftInPlace(std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    const double pi = 3.14159265358979323846;
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> wl(std::cos(-2 * pi / double(len)), std::sin(-2 * pi / double(len)));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w(1.0);
            for (size_t j = 0; j < len / 2; ++j, w *= wl)
            {
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
            }
        }
    }
}

// Hann-windowed single-frequency amplitude (dB) of a segment
inline double toneDb(const std::vector<float>& L, const std::vector<float>& R, long s0, int len, double f, double sr)
{
    const double pi = 3.14159265358979323846;
    std::complex<double> acc(0.0), rot(std::cos(-2 * pi * f / sr), std::sin(-2 * pi * f / sr)), ph(1.0);
    double wsum = 0.0;
    for (int i = 0; i < len; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2 * pi * i / len);
        acc += ph * (w * mono(L, R, s0 + i));
        wsum += w;
        ph *= rot;
        if ((i & 1023) == 1023) ph /= std::abs(ph);
    }
    return 20.0 * std::log10(std::max(1e-12, 2.0 * std::abs(acc) / wsum));
}

inline double fitSlope(const std::vector<double>& x, const std::vector<double>& y)
{
    const size_t n = x.size();
    if (n < 3) return NAN;
    double mx = 0, my = 0;
    for (size_t i = 0; i < n; ++i) mx += x[i], my += y[i];
    mx /= double(n), my /= double(n);
    double sxy = 0, sxx = 0;
    for (size_t i = 0; i < n; ++i) sxy += (x[i] - mx) * (y[i] - my), sxx += (x[i] - mx) * (x[i] - mx);
    return sxx > 0 ? sxy / sxx : NAN;
}

} // namespace detail

// t: note-on time in the file's own timeline (offset already applied by the caller), dur: key held (s),
// tailEnd: time until which nothing else sounds (analysis of the release stops there).
inline NoteFeatures analyseNote(const std::vector<float>& L, const std::vector<float>& R, double sr, int key, double t, double dur, double tailEnd,
                                int maxPartials = 24, double fMax = 9000.0)
{
    using namespace detail;
    NoteFeatures nf;
    const double pi = 3.14159265358979323846;
    const double fET = 440.0 * std::pow(2.0, (key - 69) / 12.0);
    // ---- onset level
    {
        double best = 0.0;
        for (long s = long(t * sr); s < long((t + 0.1) * sr); s += 256)
        {
            double e = 0.0;
            for (long i = s; i < s + 1024; ++i)
            {
                const double v = mono(L, R, i);
                e += v * v;
            }
            best = std::max(best, e / 1024.0);
        }
        nf.onsetDb = 10.0 * std::log10(std::max(best, 1e-20));
    }
    // ---- partial frequencies from one long, zero-padded spectrum
    const double tA = t + 0.05, tB = t + std::min(dur, 2.5);
    if (tB - tA < 0.2) return nf;
    const int N = 1 << 18;
    const int len = std::min(N, int((tB - tA) * sr));
    std::vector<std::complex<double>> X(static_cast<size_t>(N));
    for (int i = 0; i < len; ++i) X[size_t(i)] = mono(L, R, long(tA * sr) + i) * (0.5 - 0.5 * std::cos(2 * pi * i / len));
    fftInPlace(X);
    std::vector<double> mag(size_t(N / 2));
    double mmax = 0.0;
    for (int k = 0; k < N / 2; ++k) mmax = std::max(mmax, mag[size_t(k)] = std::abs(X[size_t(k)]));
    const double binHz = sr / N;
    double F = fET, Bfit = 2e-4;
    std::vector<double> nsq, y, wt;
    for (int n = 1; n <= maxPartials; ++n)
    {
        const double pred = n * F * std::sqrt(1.0 + Bfit * n * n);
        if (pred > fMax || pred > 0.45 * sr) break;
        const double tol = (n <= 3 ? 70.0 : 30.0 + 2.0 * n); // cents
        const int k0 = std::max(2, int(pred * std::pow(2.0, -tol / 1200.0) / binHz)), k1 = std::min(N / 2 - 2, int(pred * std::pow(2.0, tol / 1200.0) / binHz) + 1);
        int bk = -1;
        double bm = 0.0;
        for (int k = k0; k <= k1; ++k)
            if (mag[size_t(k)] > bm && mag[size_t(k)] >= mag[size_t(k - 1)] && mag[size_t(k)] >= mag[size_t(k + 1)]) bm = mag[size_t(k)], bk = k;
        double f = 0.0;
        if (bk > 0 && bm > mmax * 3e-4)
        {
            const double a = std::log(mag[size_t(bk - 1)] + 1e-30), b = std::log(bm), c = std::log(mag[size_t(bk + 1)] + 1e-30);
            const double d = (a - 2 * b + c) != 0.0 ? 0.5 * (a - c) / (a - 2 * b + c) : 0.0;
            f = (bk + d) * binHz;
            nsq.push_back(double(n) * n);
            y.push_back(f * f / (double(n) * n));
            wt.push_back(std::sqrt(bm / mmax));
            if (nsq.size() >= 3)
            {
                // weighted linear fit y = F^2 + F^2 B n^2
                double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
                for (size_t i = 0; i < nsq.size(); ++i)
                    sw += wt[i], sx += wt[i] * nsq[i], sy += wt[i] * y[i], sxx += wt[i] * nsq[i] * nsq[i], sxy += wt[i] * nsq[i] * y[i];
                const double den = sw * sxx - sx * sx;
                if (den > 0)
                {
                    const double bb = (sw * sxy - sx * sy) / den, aa = (sy - bb * sx) / sw;
                    if (aa > 0)
                    {
                        F = std::sqrt(aa);
                        Bfit = std::clamp(bb / aa, 0.0, 0.05);
                    }
                }
            }
            else if (n == 1 || nsq.size() == 1)
                F = f / (n * std::sqrt(1.0 + Bfit * n * n));
        }
        nf.freq.push_back(f);
    }
    if (nsq.size() < 2) return nf;
    nf.B = Bfit;
    nf.f1Cents = 1200.0 * std::log2(F * std::sqrt(1.0 + Bfit) / fET);
    // ---- partial envelopes
    const double Lw = std::clamp(6.0 / fET, 0.06, 0.35);
    const int lenW = int(Lw * sr);
    const double tEnd = t + dur;
    const size_t np = nf.freq.size();
    nf.early.assign(np, -200.0);
    nf.decay.assign(np, NAN);
    nf.lateDecay.assign(np, NAN);
    double cw = 0.0, cs = 0.0;
    for (size_t p = 0; p < np; ++p)
    {
        double f = nf.freq[p];
        if (f <= 0.0) f = (p + 1) * F * std::sqrt(1.0 + Bfit * (p + 1) * (p + 1));
        std::vector<double> tx, ty;
        double e0 = -200.0;
        for (double tf = t + 0.005; tf + Lw < tEnd - 0.01; tf += Lw * 0.5)
        {
            const double lv = toneDb(L, R, long(tf * sr), lenW, f, sr);
            if (tf < t + 0.15) e0 = std::max(e0, lv);
            tx.push_back(tf + 0.5 * Lw);
            ty.push_back(lv);
        }
        nf.early[p] = e0;
        // decay: from 0.25 s, frames still 50 dB above the floor of -120
        std::vector<double> dx, dy, lx, ly;
        for (size_t i = 0; i < tx.size(); ++i)
        {
            if (tx[i] < t + 0.25 || ty[i] < e0 - 60.0) continue;
            dx.push_back(tx[i]);
            dy.push_back(ty[i]);
            if (dur > 5.0 && tx[i] > t + 0.5 * dur) lx.push_back(tx[i]), ly.push_back(ty[i]);
        }
        if (dx.size() >= 4) nf.decay[p] = fitSlope(dx, dy);
        if (lx.size() >= 4) nf.lateDecay[p] = fitSlope(lx, ly);
        if (nf.freq[p] > 0.0)
        {
            const double pw = std::pow(10.0, e0 / 10.0);
            cw += pw;
            cs += pw * 12.0 * std::log2(double(p + 1));
        }
    }
    nf.centroidSemi = cw > 0 ? cs / cw : 0.0;
    // ---- release
    {
        auto lvl = [&](double tt) {
            double e = 0.0;
            const long s0 = long(tt * sr);
            for (long i = s0; i < s0 + 2048; ++i)
            {
                const double v = mono(L, R, i);
                e += v * v;
            }
            return 10.0 * std::log10(std::max(e / 2048.0, 1e-20));
        };
        const double before = lvl(tEnd - 0.06);
        std::vector<double> rx, ry;
        for (double tt = tEnd + 0.02; tt < std::min(tEnd + 0.4, tailEnd - 0.05); tt += 0.02) rx.push_back(tt), ry.push_back(lvl(tt));
        nf.releaseDbPerS = rx.size() >= 4 ? fitSlope(rx, ry) : NAN;
        nf.releaseDrop = tEnd + 0.55 < tailEnd ? before - lvl(tEnd + 0.5) : NAN;
    }
    nf.ok = true;
    return nf;
}

} // namespace sim::tools
