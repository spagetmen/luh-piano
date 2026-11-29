// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// sim_compare - compares a render against a reference recording of the same MIDI performance.
// Tool only (no engine dependency): it reads two WAV files and the MIDI file and reports the differences that
// matter for matching a piano sound: level, tonal balance (attack vs decay), decay rates, velocity response,
// stereo width, tuning and the reverb tail, plus one scalar "distance" to minimise.
//
//   sim_compare --ref target.wav --test render.wav --midi target.mid [--notes] [--offset s]
#include "../common/MidiFile.hpp"
#include "NoteAnalysis.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <string>
#include <vector>

using namespace sim::tools;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Wav
{
    int sr = 0;
    std::vector<float> L, R;
};

bool readWav(const std::string& path, Wav& w)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) return false;
    auto u16 = [&](size_t p) { return uint32_t(b[p]) | (uint32_t(b[p + 1]) << 8); };
    auto u32 = [&](size_t p) { return u16(p) | (u16(p + 2) << 16); };
    int fmt = 0, ch = 0, bits = 0;
    size_t p = 12;
    while (p + 8 <= b.size())
    {
        const size_t len = u32(p + 4), d = p + 8;
        if (std::memcmp(&b[p], "fmt ", 4) == 0)
        {
            fmt = int(u16(d));
            ch = int(u16(d + 2));
            w.sr = int(u32(d + 4));
            bits = int(u16(d + 14));
            if (fmt == 0xfffe && len >= 26) fmt = int(u16(d + 24));
        }
        else if (std::memcmp(&b[p], "data", 4) == 0)
        {
            if (ch <= 0 || bits <= 0) return false;
            const size_t bps = size_t(bits / 8), frames = std::min(len, b.size() - d) / (bps * size_t(ch));
            w.L.resize(frames);
            w.R.resize(frames);
            for (size_t i = 0; i < frames; ++i)
                for (int c = 0; c < std::min(ch, 2); ++c)
                {
                    const uint8_t* s = &b[d + (i * size_t(ch) + size_t(c)) * bps];
                    float v = 0.0f;
                    if (fmt == 3 && bits == 32) std::memcpy(&v, s, 4);
                    else if (fmt == 1 && bits == 16) v = float(int16_t(s[0] | (s[1] << 8))) / 32768.0f;
                    else if (fmt == 1 && bits == 24) v = float(int32_t((uint32_t(s[0]) << 8) | (uint32_t(s[1]) << 16) | (uint32_t(s[2]) << 24)) >> 8) / 8388608.0f;
                    else if (fmt == 1 && bits == 32) v = float(int32_t(u32(size_t(s - b.data())))) / 2147483648.0f;
                    else return false;
                    (c == 0 ? w.L : w.R)[i] = v;
                    if (ch == 1) w.R[i] = v;
                }
            return true;
        }
        p = d + len + (len & 1);
    }
    return false;
}

void fft(std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> wl(std::cos(-2 * kPi / double(len)), std::sin(-2 * kPi / double(len)));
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

double db(double p) { return 10.0 * std::log10(std::max(p, 1e-20)); }

// Short-time band energies (mid and side), 1/3-octave bands 25 Hz .. 16 kHz.
struct Analysis
{
    double hopSec = 0.0;
    std::vector<double> centres;
    std::vector<std::vector<double>> mid, side; // [frame][band] power
    std::vector<double> total;                  // [frame] broadband mid power
};

Analysis analyse(const Wav& w, double offsetSec, int N = 4096, int hop = 1024)
{
    Analysis a;
    a.hopSec = double(hop) / w.sr;
    for (double c = 25.0; c < 17000.0; c *= std::pow(2.0, 1.0 / 3.0)) a.centres.push_back(c);
    const size_t nb = a.centres.size();
    std::vector<double> win(static_cast<size_t>(N));
    double wsum = 0.0;
    for (int i = 0; i < N; ++i) wsum += (win[size_t(i)] = 0.5 - 0.5 * std::cos(2 * kPi * i / N)) * win[size_t(i)];
    std::vector<int> binBand(static_cast<size_t>(N / 2), -1);
    for (int k = 1; k < N / 2; ++k)
    {
        const double f = double(k) * w.sr / N;
        for (size_t bi = 0; bi < nb; ++bi)
            if (f >= a.centres[bi] * std::pow(2.0, -1.0 / 6.0) && f < a.centres[bi] * std::pow(2.0, 1.0 / 6.0)) binBand[size_t(k)] = int(bi);
    }
    const long off = std::lround(offsetSec * w.sr);
    const long len = long(w.L.size());
    std::vector<std::complex<double>> M(static_cast<size_t>(N)), S(static_cast<size_t>(N));
    for (long start = 0;; start += hop)
    {
        const long s0 = start + off - N / 2; // frame centred on start (+ offset)
        if (start + off > len) break;
        for (int i = 0; i < N; ++i)
        {
            const long j = s0 + i;
            const double l = (j >= 0 && j < len) ? w.L[size_t(j)] : 0.0, r = (j >= 0 && j < len) ? w.R[size_t(j)] : 0.0;
            M[size_t(i)] = 0.5 * (l + r) * win[size_t(i)];
            S[size_t(i)] = 0.5 * (l - r) * win[size_t(i)];
        }
        fft(M);
        fft(S);
        std::vector<double> bm(nb, 0.0), bs(nb, 0.0);
        double tot = 0.0;
        for (int k = 1; k < N / 2; ++k)
        {
            const double pm = std::norm(M[size_t(k)]) * 2.0 / (wsum * N), ps = std::norm(S[size_t(k)]) * 2.0 / (wsum * N);
            tot += pm;
            if (binBand[size_t(k)] >= 0)
            {
                bm[size_t(binBand[size_t(k)])] += pm;
                bs[size_t(binBand[size_t(k)])] += ps;
            }
        }
        a.mid.push_back(bm);
        a.side.push_back(bs);
        a.total.push_back(tot);
    }
    return a;
}

// Onset-strength envelope used for alignment (positive broadband log-energy flux, 256-sample hop).
std::vector<double> flux(const Wav& w)
{
    const int N = 1024, hop = 256;
    std::vector<double> e;
    for (size_t s = 0; s + N < w.L.size(); s += hop)
    {
        double acc = 0.0;
        for (int i = 0; i < N; ++i)
        {
            const double m = w.L[s + size_t(i)] + w.R[s + size_t(i)];
            acc += m * m;
        }
        e.push_back(db(acc / N + 1e-12));
    }
    std::vector<double> f(e.size(), 0.0);
    for (size_t i = 1; i < e.size(); ++i) f[i] = std::max(0.0, e[i] - e[i - 1]);
    return f;
}

double findOffset(const Wav& ref, const Wav& test)
{
    // offset > 0: the render's events happen later than the reference's (render time = ref time + offset)
    const auto a = flux(ref), b = flux(test);
    const int maxLag = int(2.0 * ref.sr / 256);
    double best = -1e30;
    int bestLag = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag)
    {
        double acc = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            const long j = long(i) + lag;
            if (j >= 0 && j < long(b.size())) acc += a[i] * b[size_t(j)];
        }
        if (acc > best) best = acc, bestLag = lag;
    }
    return double(bestLag) * 256.0 / ref.sr;
}

struct Fit
{
    double slope = 0.0, icpt = 0.0;
    int n = 0;
};
Fit linfit(const std::vector<double>& x, const std::vector<double>& y)
{
    Fit f;
    f.n = int(x.size());
    if (f.n < 2) return f;
    const double mx = std::accumulate(x.begin(), x.end(), 0.0) / f.n, my = std::accumulate(y.begin(), y.end(), 0.0) / f.n;
    double sxy = 0.0, sxx = 0.0;
    for (size_t i = 0; i < x.size(); ++i) sxy += (x[i] - mx) * (y[i] - my), sxx += (x[i] - mx) * (x[i] - mx);
    f.slope = sxx > 0 ? sxy / sxx : 0.0;
    f.icpt = my - f.slope * mx;
    return f;
}

// Octave groups of the 1/3-octave bands for compact printing.
const char* kOctNames[] = {"31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};
int octaveOf(double c) { return std::clamp(int(std::lround(std::log2(c / 31.5))), 0, 9); }

void printBands(const char* label, const std::vector<double>& centres, const std::vector<double>& v, const std::vector<double>* w = nullptr)
{
    // v: per 1/3-octave band value (dB); prints octave averages (weights w, e.g. energy, optional)
    double acc[10] = {}, ws[10] = {};
    for (size_t i = 0; i < centres.size(); ++i)
    {
        if (!std::isfinite(v[i])) continue;
        const double wt = w ? (*w)[i] : 1.0;
        acc[octaveOf(centres[i])] += v[i] * wt;
        ws[octaveOf(centres[i])] += wt;
    }
    std::printf("%-26s", label);
    for (int o = 0; o < 10; ++o)
        if (ws[o] > 0) std::printf(" %6.1f", acc[o] / ws[o]);
        else std::printf("      -");
    std::printf("\n");
}

void printHeader()
{
    std::printf("%-26s", "band (Hz)");
    for (auto n : kOctNames) std::printf(" %6s", n);
    std::printf("\n");
}

// Partial frequencies of an isolated note: peak search around n*f0 (cents re. equal temperament, A4=440).
std::vector<double> partialCents(const Wav& w, double t0, int key, double offsetSec, int maxN)
{
    const int N = 32768;
    std::vector<std::complex<double>> X(static_cast<size_t>(N));
    const long s0 = std::lround((t0 + offsetSec + 0.08) * w.sr);
    const int L = std::min(N, int(0.7 * w.sr));
    for (int i = 0; i < L; ++i)
    {
        const long j = s0 + i;
        const double v = (j >= 0 && j < long(w.L.size())) ? 0.5 * (w.L[size_t(j)] + w.R[size_t(j)]) : 0.0;
        X[size_t(i)] = v * (0.5 - 0.5 * std::cos(2 * kPi * i / L));
    }
    fft(X);
    const double f0 = 440.0 * std::pow(2.0, (key - 69) / 12.0);
    std::vector<double> out;
    for (int n = 1; n <= maxN; ++n)
    {
        const double fc = f0 * n;
        if (fc > 0.45 * w.sr) break;
        const int k0 = int(fc * std::pow(2.0, -0.6 / 12.0) * N / w.sr), k1 = int(fc * std::pow(2.0, 1.2 / 12.0) * N / w.sr) + 1;
        int bk = k0;
        double bm = -1.0;
        for (int k = std::max(1, k0); k < std::min(N / 2 - 1, k1); ++k)
            if (std::abs(X[size_t(k)]) > bm) bm = std::abs(X[size_t(k)]), bk = k;
        const double a = std::log(std::abs(X[size_t(bk - 1)]) + 1e-30), b = std::log(bm + 1e-30), c = std::log(std::abs(X[size_t(bk + 1)]) + 1e-30);
        const double d = (a - 2 * b + c) != 0.0 ? 0.5 * (a - c) / (a - 2 * b + c) : 0.0;
        const double f = (bk + d) * w.sr / N;
        out.push_back(1200.0 * std::log2(f / fc));
    }
    return out;
}

// Partial levels (dB) of one key in a time window: peak magnitude within -40..+120 cents of n*f0.
std::vector<double> partialLevels(const Wav& w, double t0, double t1, int key, double offsetSec, int maxN)
{
    const int N = 1 << 17;
    std::vector<std::complex<double>> X(static_cast<size_t>(N));
    const long s0 = std::lround((t0 + offsetSec) * w.sr);
    const int L = std::min(N, int((t1 - t0) * w.sr));
    double wsum = 0;
    for (int i = 0; i < L; ++i)
    {
        const long j = s0 + i;
        const double h = 0.5 - 0.5 * std::cos(2 * kPi * i / L);
        wsum += h;
        const double v = (j >= 0 && j < long(w.L.size())) ? 0.5 * (w.L[size_t(j)] + w.R[size_t(j)]) : 0.0;
        X[size_t(i)] = v * h;
    }
    fft(X);
    const double f0 = 440.0 * std::pow(2.0, (key - 69) / 12.0);
    std::vector<double> out;
    for (int n = 1; n <= maxN; ++n)
    {
        const double fc = f0 * n;
        if (fc > 0.45 * w.sr) break;
        const int k0 = int(fc * std::pow(2.0, -0.4 / 12.0) * N / w.sr), k1 = int(fc * std::pow(2.0, 1.2 / 12.0) * N / w.sr) + 1;
        double bm = 0.0;
        for (int k = std::max(1, k0); k < std::min(N / 2 - 1, k1); ++k) bm = std::max(bm, std::abs(X[size_t(k)]));
        out.push_back(20.0 * std::log10(std::max(1e-12, 2.0 * bm / wsum)));
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Self-floor mode: the per-note metrics between two takes of the same key and velocity inside ONE file
// (attack features only, the first 1.1 s). This is what the metric cannot go below for that instrument/take.
int runSelfFloor(const Wav& w, const std::vector<MidiNote>& notes, const std::vector<MidiCc>& ccs)
{
    auto pedalDownAt = [&](double t) {
        bool down = false;
        for (const auto& c : ccs)
            if (c.cc == 64 && c.t <= t) down = c.value >= 0.5f;
        return down;
    };
    std::vector<size_t> iso;
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const MidiNote& n = notes[i];
        if (n.dur < 1.15 || n.vel < 0.05f) continue;
        bool ok = !pedalDownAt(n.start) && !pedalDownAt(n.start + 1.2);
        for (size_t j = 0; j < notes.size(); ++j)
            if (j != i && notes[j].start > n.start - 0.3 && notes[j].start < n.start + 1.5) ok = false;
        if (ok) iso.push_back(i);
    }
    double sShape = 0, sOnset = 0, sTune = 0, sB = 0, sBright = 0;
    int nP = 0, nB = 0;
    for (size_t a = 0; a < iso.size(); ++a)
        for (size_t b = a + 1; b < iso.size(); ++b)
        {
            const MidiNote &x = notes[iso[a]], &y = notes[iso[b]];
            if (x.key != y.key || std::abs(x.vel - y.vel) > 0.004f) continue;
            const NoteFeatures A = analyseNote(w.L, w.R, w.sr, x.key, x.start, 1.15, x.start + 1.5);
            const NoteFeatures B = analyseNote(w.L, w.R, w.sr, y.key, y.start, 1.15, y.start + 1.5);
            if (!A.ok || !B.ok) continue;
            const size_t np = std::min(A.early.size(), B.early.size());
            const double top = *std::max_element(A.early.begin(), A.early.begin() + long(np));
            double md = 0, mw = 0, se = 0;
            for (size_t p = 0; p < np; ++p)
                if (A.early[p] > top - 40.0) md += B.early[p] - A.early[p], mw += 1;
            md = mw ? md / mw : 0;
            for (size_t p = 0; p < np; ++p)
                if (A.early[p] > top - 40.0) se += std::min(25.0, std::abs(B.early[p] - A.early[p] - md));
            se = mw ? se / mw : 0;
            std::printf("key %3d vel %3d  @%7.2f vs %7.2f: shape %.2f onset %+.2f tune %+.2f B %.2f/%.2f bright %+.2f\n", x.key,
                        int(std::lround(x.vel * 127)), x.start, y.start, se, B.onsetDb - A.onsetDb, B.f1Cents - A.f1Cents, A.B * 1e4, B.B * 1e4,
                        B.centroidSemi - A.centroidSemi);
            sShape += se, sOnset += std::abs(B.onsetDb - A.onsetDb), sTune += std::abs(B.f1Cents - A.f1Cents), sBright += std::abs(B.centroidSemi - A.centroidSemi);
            if (A.B > 0 && B.B > 0) sB += std::abs(std::log2(B.B / A.B)), ++nB;
            ++nP;
        }
    if (!nP)
    {
        std::printf("no repeated isolated notes\n");
        return 1;
    }
    std::printf("SELFFLOOR pairs %d  shape %.2f onset %.2f tune %.2f B %.2f bright %.2f\n", nP, sShape / nP, sOnset / nP, sTune / nP, nB ? sB / nB : 0,
                sBright / nP);
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Click mode: discontinuities in one file. The second difference of each channel is compared with its own
// recent level (RMS over the previous 20 ms); a jump far above it that is not explained by a note-on is a
// candidate pop. Drop-outs (sudden near-silence while the signal was loud) are reported too.
int runClicks(const Wav& w, const std::vector<MidiNote>& notes, const std::vector<MidiCc>& ccs, double ratio)
{
    const long n = long(w.L.size());
    const int win = int(0.02 * w.sr);
    int found = 0, onsetHits = 0;
    double lastReport = -1.0;
    for (int c = 0; c < 2; ++c)
    {
        const std::vector<float>& x = c ? w.R : w.L;
        double acc = 0.0;
        std::vector<double> d2(size_t(n), 0.0);
        for (long i = 2; i < n; ++i) d2[size_t(i)] = double(x[size_t(i)]) - 2.0 * x[size_t(i - 1)] + x[size_t(i - 2)];
        for (long i = 2; i < n; ++i)
        {
            const double v = d2[size_t(i)];
            if (i > 2 + win)
            {
                const double rms = std::sqrt(acc / win);
                if (std::abs(v) > ratio * rms && std::abs(v) > 3e-4)
                {
                    const double t = double(i) / w.sr;
                    double nearest = 1e9;
                    std::string what;
                    for (const auto& nt : notes)
                    {
                        if (std::abs(nt.start - t) < std::abs(nearest)) nearest = nt.start - t, what = "note-on " + std::to_string(nt.key);
                        if (std::abs(nt.start + nt.dur - t) < std::abs(nearest)) nearest = nt.start + nt.dur - t, what = "note-off " + std::to_string(nt.key);
                    }
                    for (const auto& cc : ccs)
                        if (std::abs(cc.t - t) < std::abs(nearest)) nearest = cc.t - t, what = "cc" + std::to_string(cc.cc);
                    const bool onset = what.rfind("note-on", 0) == 0 && nearest <= 0.0 && nearest > -0.03;
                    if (onset) ++onsetHits;
                    else if (t - lastReport > 0.05)
                    {
                        std::printf("click %s %9.4f s  jump %6.1fx local (2nd diff %.2e)  nearest event: %s at %+.3f s\n", c ? "R" : "L", t,
                                    std::abs(v) / std::max(rms, 1e-12), std::abs(v), what.c_str(), nearest);
                        lastReport = t;
                        ++found;
                    }
                }
            }
            acc += v * v;
            if (i - win >= 2) acc -= d2[size_t(i - win)] * d2[size_t(i - win)];
            acc = std::max(acc, 0.0);
        }
    }
    // drop-outs: 1 ms blocks
    const int blk = std::max(1, w.sr / 1000);
    double prev = 0.0;
    for (long s = 0; s + blk < n; s += blk)
    {
        double e = 0.0;
        for (long i = s; i < s + blk; ++i) e += double(w.L[size_t(i)]) * w.L[size_t(i)] + double(w.R[size_t(i)]) * w.R[size_t(i)];
        e /= 2.0 * blk;
        if (prev > 1e-8 && e < prev * 1e-4) std::printf("dropout at %9.4f s: %.1f dB -> %.1f dB within 1 ms\n", double(s) / w.sr, db(prev), db(e)), ++found;
        prev = e;
    }
    std::printf("CLICKS %d suspicious (plus %d at note onsets)\n", found, onsetHits);
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Interval mode: isolated two-note groups. For the lowest coinciding partial pair (octave 2:1, fifth 3:2,
// fourth 4:3, major third 5:4, minor third 6:5) follow the envelope of the band holding both partials:
// beat rate and depth (interference of the two partials plus each note's own unison beating).
struct BeatInfo
{
    bool ok = false;
    double beatHz = 0.0, depthDb = 0.0;
};

BeatInfo measureBeat(const Wav& w, double t0, double dur, int kLo, int kHi)
{
    BeatInfo bi;
    static const int ratio[13][2] = {{1, 1}, {1, 1}, {9, 8}, {6, 5}, {5, 4}, {4, 3}, {0, 0}, {3, 2}, {8, 5}, {5, 3}, {0, 0}, {0, 0}, {2, 1}};
    int iv = kHi - kLo, octs = 0;
    while (iv > 12) iv -= 12, ++octs;
    const int nLo = ratio[iv][0] << octs, nHi = ratio[iv][1];
    if (!nLo || !nHi) return bi;
    const double fLo = 440.0 * std::pow(2.0, (kLo - 69) / 12.0), fHi = 440.0 * std::pow(2.0, (kHi - 69) / 12.0);
    const double target = 0.5 * (nLo * fLo + nHi * fHi);
    // envelope of a narrow band around the coincidence (single-frequency DFT, 120 ms windows)
    const int len = int(0.12 * w.sr);
    std::vector<double> tx, ty;
    for (double t = t0 + 0.3; t + 0.12 < t0 + dur - 0.05; t += 0.02)
    {
        tx.push_back(t);
        ty.push_back(detail::toneDb(w.L, w.R, long(t * w.sr), len, target, w.sr));
    }
    if (tx.size() < 40) return bi;
    // detrend, then the strongest envelope component between 0.3 and 8 Hz
    double mx = 0, my = 0, sxx = 0, sxy = 0;
    for (size_t i = 0; i < tx.size(); ++i) mx += tx[i], my += ty[i];
    mx /= double(tx.size()), my /= double(tx.size());
    for (size_t i = 0; i < tx.size(); ++i) sxx += (tx[i] - mx) * (tx[i] - mx), sxy += (tx[i] - mx) * (ty[i] - my);
    const double sl = sxx > 0 ? sxy / sxx : 0.0;
    std::vector<double> r(tx.size());
    double var = 0;
    for (size_t i = 0; i < tx.size(); ++i) r[i] = ty[i] - my - sl * (tx[i] - mx), var += r[i] * r[i];
    bi.depthDb = std::sqrt(var / double(r.size())) * 2.0 * std::sqrt(2.0); // peak-to-peak of an equivalent sine
    double best = 0;
    for (double fb = 0.3; fb <= 8.0; fb += 0.02)
    {
        double re = 0, im = 0;
        for (size_t i = 0; i < r.size(); ++i) re += r[i] * std::cos(2 * kPi * fb * tx[i]), im += r[i] * std::sin(2 * kPi * fb * tx[i]);
        if (re * re + im * im > best) best = re * re + im * im, bi.beatHz = fb;
    }
    bi.ok = true;
    return bi;
}

int runIntervals(const Wav& ref, const Wav& test, double offset, const std::vector<MidiNote>& notes)
{
    std::printf("interval        t     | env beat Hz ref/test | depth dB ref/test\n");
    double sDepth = 0, sBeat = 0;
    int n = 0;
    for (size_t i = 0; i + 1 < notes.size(); ++i)
    {
        const MidiNote &a = notes[i], &b = notes[i + 1];
        if (std::abs(a.start - b.start) > 0.01 || a.dur < 2.0) continue;
        if ((i + 2 < notes.size() && notes[i + 2].start < a.start + a.dur) || (i > 0 && notes[i - 1].start > a.start - 0.5)) continue;
        const int lo = std::min(a.key, b.key), hi = std::max(a.key, b.key);
        const BeatInfo ra = measureBeat(ref, a.start, a.dur, lo, hi), rb = measureBeat(test, a.start + offset, a.dur, lo, hi);
        if (!ra.ok || !rb.ok) continue;
        std::printf("%3d-%-3d (%2d st) %6.1f | %5.2f %5.2f | %5.1f %5.1f\n", lo, hi, hi - lo, a.start, ra.beatHz, rb.beatHz, ra.depthDb, rb.depthDb);
        sDepth += std::abs(ra.depthDb - rb.depthDb), sBeat += std::abs(ra.beatHz - rb.beatHz), ++n;
    }
    std::printf("INTERVALSCORE depth %.2f beat %.2f n %d\n", n ? sDepth / n : 0, n ? sBeat / n : 0, n);
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Per-note mode: isolated notes (no other onset while they sound, pedal up) analysed one by one.
int runPerNote(const Wav& ref, const Wav& test, double offset, const std::vector<MidiNote>& notes, const std::vector<MidiCc>& ccs, bool table)
{
    auto pedalDownAt = [&](double t) {
        bool down = false;
        for (const auto& c : ccs)
            if (c.cc == 64 && c.t <= t) down = c.value >= 0.5f;
        return down;
    };
    struct Row
    {
        MidiNote n;
        NoteFeatures a, b;
    };
    std::vector<Row> rows;
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const MidiNote& n = notes[i];
        if (n.vel < 0.05f || n.dur < 0.4) continue;
        double next = 1e9;
        bool iso = true;
        for (size_t j = 0; j < notes.size(); ++j)
        {
            if (j == i) continue;
            if (notes[j].start > n.start - 0.3 && notes[j].start < n.start + n.dur + 0.3) iso = false;
            if (notes[j].start >= n.start + n.dur) next = std::min(next, notes[j].start);
            if (notes[j].start < n.start && notes[j].start + notes[j].dur > n.start - 0.3) iso = false; // still held
        }
        for (double tt = n.start - 0.3; tt < n.start + n.dur + 0.3; tt += 0.05) iso = iso && !pedalDownAt(tt);
        if (!iso) continue;
        const double tail = std::min(next, n.start + n.dur + 1.5);
        Row r {n, analyseNote(ref.L, ref.R, ref.sr, n.key, n.start, n.dur, tail),
               analyseNote(test.L, test.R, test.sr, n.key, n.start + offset, n.dur, tail + offset)};
        if (r.a.ok && r.b.ok) rows.push_back(std::move(r));
    }
    if (rows.empty())
    {
        std::printf("no isolated notes\n");
        return 1;
    }
    // global gain = median onset difference
    std::vector<double> d;
    for (const auto& r : rows) d.push_back(r.b.onsetDb - r.a.onsetDb);
    std::sort(d.begin(), d.end());
    const double gain = d[d.size() / 2];
    auto nm = [](int k) {
        static const char* s[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        char buf[8];
        std::snprintf(buf, sizeof buf, "%s%d", s[k % 12], k / 12 - 1);
        return std::string(buf);
    };
    double sShape = 0, sDecay = 0, sOnset = 0, sTune = 0, sB = 0, sBright = 0, sRel = 0, sLate = 0;
    int nShape = 0, nDecay = 0, nRel = 0, nB = 0, nLate = 0;
    // aggregates by partial frequency (octave bands from 31 Hz) and by register
    double fbE[10] = {}, fbEn[10] = {}, fbD[10] = {}, fbDn[10] = {};
    double rgE[10] = {}, rgEn[10] = {};
    double sxE[60] = {}, sxN[60] = {}; // 1/6-octave bins from 25 Hz: partial level error relative to each note's mean
    if (table)
        std::printf("isolated notes: %zu, level offset (median onset diff) %+.1f dB\n"
                    "note  vel  dur | onset | f1 cents ref/test | B ref/test (e-4) | bright | shape | decay p1 p2 p4 ref -> test (dB/s)    | rel.drop ref/test\n",
                    rows.size(), gain);
    for (const auto& r : rows)
    {
        const auto& A = r.a;
        const auto& B = r.b;
        const size_t np = std::min(A.early.size(), B.early.size());
        // shape: partial levels relative to the mean difference of this note (level-independent)
        double md = 0, mw = 0;
        const double top = *std::max_element(A.early.begin(), A.early.begin() + long(np));
        for (size_t p = 0; p < np; ++p)
            if (A.early[p] > top - 40.0) md += B.early[p] - A.early[p], mw += 1;
        md = mw > 0 ? md / mw : 0.0;
        double se = 0;
        for (size_t p = 0; p < np; ++p)
            if (A.early[p] > top - 40.0)
            {
                se += std::min(25.0, std::abs(B.early[p] - A.early[p] - md));
                const double f = A.freq[p] > 0 ? A.freq[p] : double(p + 1) * 440.0 * std::pow(2.0, (r.n.key - 69) / 12.0);
                const int ob = std::clamp(int(std::lround(std::log2(f / 31.5))), 0, 9);
                fbE[ob] += B.early[p] - A.early[p] - gain, fbEn[ob] += 1;
                const int sb = std::clamp(int(std::floor(6.0 * std::log2(f / 25.0))), 0, 59);
                sxE[sb] += B.early[p] - A.early[p] - md, sxN[sb] += 1;
                if (std::isfinite(A.decay[p]) && std::isfinite(B.decay[p]) && p < 12) fbD[ob] += B.decay[p] - A.decay[p], fbDn[ob] += 1;
            }
        se = mw > 0 ? se / mw : 0;
        const int rg = std::clamp(r.n.key / 12 - 1, 0, 9);
        rgE[rg] += B.onsetDb - A.onsetDb - gain, rgEn[rg] += 1;
        sShape += se, ++nShape;
        sOnset += std::min(20.0, std::abs(B.onsetDb - A.onsetDb - gain));
        sTune += std::min(30.0, std::abs(B.f1Cents - A.f1Cents));
        if (A.B > 0 && B.B > 0) sB += std::min(3.0, std::abs(std::log2(B.B / A.B))), ++nB;
        sBright += std::min(12.0, std::abs(B.centroidSemi - A.centroidSemi));
        for (size_t p = 0; p < std::min<size_t>(np, 8); ++p)
            if (std::isfinite(A.decay[p]) && std::isfinite(B.decay[p]) && A.early[p] > top - 40.0)
                sDecay += std::min(15.0, std::abs(B.decay[p] - A.decay[p])), ++nDecay;
        if (std::isfinite(A.releaseDrop) && std::isfinite(B.releaseDrop)) sRel += std::min(30.0, std::abs(B.releaseDrop - A.releaseDrop)), ++nRel;
        for (size_t p = 0; p < std::min<size_t>(np, 4); ++p)
            if (p < A.lateDecay.size() && p < B.lateDecay.size() && std::isfinite(A.lateDecay[p]) && std::isfinite(B.lateDecay[p]))
                sLate += std::min(15.0, std::abs(B.lateDecay[p] - A.lateDecay[p])), ++nLate;
        if (table)
        {
            auto dec = [](const NoteFeatures& f, size_t p) { return p < f.decay.size() && std::isfinite(f.decay[p]) ? f.decay[p] : 0.0; };
            std::printf("%-4s %4d %4.1f | %+5.1f | %+6.1f %+6.1f | %6.1f %6.1f | %+5.1f | %4.1f | %5.1f %5.1f %5.1f -> %5.1f %5.1f %5.1f | %5.1f %5.1f\n",
                        nm(r.n.key).c_str(), int(std::lround(r.n.vel * 127)), r.n.dur, B.onsetDb - A.onsetDb - gain, A.f1Cents, B.f1Cents, A.B * 1e4,
                        B.B * 1e4, B.centroidSemi - A.centroidSemi, se, dec(A, 0), dec(A, 1), dec(A, 3), dec(B, 0), dec(B, 1), dec(B, 3),
                        A.releaseDrop, B.releaseDrop);
        }
    }
    if (table)
    {
        std::printf("\npartial level diff (test - ref, dB, after offset) by partial frequency:\n ");
        for (int o = 0; o < 10; ++o) std::printf(" %6s", kOctNames[o]);
        std::printf("\n ");
        for (int o = 0; o < 10; ++o)
            if (fbEn[o] > 0) std::printf(" %+6.1f", fbE[o] / fbEn[o]);
            else std::printf("      -");
        std::printf("\npartial decay diff (test - ref, dB/s; negative = test decays faster) by partial frequency:\n ");
        for (int o = 0; o < 10; ++o)
            if (fbDn[o] > 0) std::printf(" %+6.1f", fbD[o] / fbDn[o]);
            else std::printf("      -");
        std::printf("\ntransfer error, 1/6 octave (Hz:dB, test - ref, per-note level removed):\n ");
        for (int b = 0; b < 60; ++b)
            if (sxN[b] >= 2) std::printf(" %.0f:%+.0f", 25.0 * std::pow(2.0, (b + 0.5) / 6.0), sxE[b] / sxN[b]);
        std::printf("\nonset level diff by register:");
        for (int o = 0; o < 10; ++o)
            if (rgEn[o] > 0) std::printf("  C%d %+.1f", o, rgE[o] / rgEn[o]);
        std::printf("\n\nlong notes, late decay (second half) of partials 1..6 (dB/s) ref | test:\n");
        for (const auto& r : rows)
            if (r.n.dur > 5.0)
            {
                std::printf("  %-4s", nm(r.n.key).c_str());
                for (size_t p = 0; p < 6 && p < r.a.lateDecay.size(); ++p) std::printf(" %6.1f", std::isfinite(r.a.lateDecay[p]) ? r.a.lateDecay[p] : 0.0);
                std::printf("  |");
                for (size_t p = 0; p < 6 && p < r.b.lateDecay.size(); ++p) std::printf(" %6.1f", std::isfinite(r.b.lateDecay[p]) ? r.b.lateDecay[p] : 0.0);
                std::printf("\n");
            }
        std::printf("\ntuning per key (f1 cents re ET, mean over takes) ref | test | ref-test, B ref | test (e-4):\n");
        for (int k = 0; k < 128; ++k)
        {
            double a = 0, b = 0, ba = 0, bb = 0;
            int n = 0;
            for (const auto& r : rows)
                if (r.n.key == k) a += r.a.f1Cents, b += r.b.f1Cents, ba += r.a.B, bb += r.b.B, ++n;
            if (n) std::printf("  %-4s %3d  %+6.1f | %+6.1f | %+6.1f    %6.2f | %6.2f\n", nm(k).c_str(), k, a / n, b / n, (a - b) / n, ba / n * 1e4, bb / n * 1e4);
        }
    }
    // Shape error decomposition: (1) as measured, (2) after removing the error common to all notes at each
    // frequency (1/6 octave: what an ideal body/radiation model would fix), (3) additionally after removing
    // each note's own smooth tilt over log partial number (hammer brightness), leaving the fine structure
    // (strike-point comb, string/termination details, unison effects).
    if (table)
    {
        double s1 = 0, s2 = 0, s3 = 0, s2r[10] = {}, s1r[10] = {}, nr[10] = {};
        int cnt = 0;
        for (const auto& r : rows)
        {
            const auto& A = r.a;
            const auto& B = r.b;
            const size_t np = std::min(A.early.size(), B.early.size());
            const double top = *std::max_element(A.early.begin(), A.early.begin() + long(np));
            std::vector<double> e, lp;
            for (size_t p = 0; p < np; ++p)
            {
                if (A.early[p] <= top - 40.0) continue;
                const double f = A.freq[p] > 0 ? A.freq[p] : double(p + 1) * 440.0 * std::pow(2.0, (r.n.key - 69) / 12.0);
                const int sb = std::clamp(int(std::floor(6.0 * std::log2(f / 25.0))), 0, 59);
                e.push_back(B.early[p] - A.early[p] - (sxN[sb] > 0 ? 0.0 : 0.0));
                lp.push_back(std::log2(double(p + 1)));
                e.back() = B.early[p] - A.early[p];
                e.push_back(sxN[sb] > 0 ? sxE[sb] / sxN[sb] : 0.0); // body curve stored after each error
            }
            if (e.size() < 4) continue;
            const size_t m = e.size() / 2;
            std::vector<double> raw(m), body(m);
            for (size_t i = 0; i < m; ++i) raw[i] = e[2 * i], body[i] = raw[i] - e[2 * i + 1];
            auto meanAbsDemeaned = [](const std::vector<double>& v) {
                double mu = 0;
                for (double x : v) mu += x;
                mu /= double(v.size());
                double s = 0;
                for (double x : v) s += std::min(25.0, std::abs(x - mu));
                return s / double(v.size());
            };
            const Fit ft = linfit(std::vector<double>(lp.begin(), lp.begin() + long(m)), body);
            std::vector<double> fine(m);
            for (size_t i = 0; i < m; ++i) fine[i] = body[i] - (ft.icpt + ft.slope * lp[i]);
            const double a1 = meanAbsDemeaned(raw), a2 = meanAbsDemeaned(body), a3 = meanAbsDemeaned(fine);
            s1 += a1, s2 += a2, s3 += a3, ++cnt;
            const int rg = std::clamp(r.n.key / 12 - 1, 0, 9);
            s1r[rg] += a1, s2r[rg] += a2, nr[rg] += 1;
        }
        // signed error by partial number (per-note mean removed), per register: the excitation envelope mismatch
        {
            double es[10][16] = {}, en[10][16] = {};
            for (const auto& r : rows)
            {
                const size_t np = std::min<size_t>(16, std::min(r.a.early.size(), r.b.early.size()));
                if (np < 3) continue;
                const double top = *std::max_element(r.a.early.begin(), r.a.early.begin() + long(np));
                double mu = 0, c = 0;
                for (size_t p = 0; p < np; ++p)
                    if (r.a.early[p] > top - 40.0) mu += r.b.early[p] - r.a.early[p], c += 1;
                mu /= std::max(1.0, c);
                const int rg = std::clamp(r.n.key / 12 - 1, 0, 9);
                for (size_t p = 0; p < np; ++p)
                    if (r.a.early[p] > top - 40.0) es[rg][p] += r.b.early[p] - r.a.early[p] - mu, en[rg][p] += 1;
            }
            std::printf("\nexcitation envelope error by partial n (test - ref, dB, per-note mean removed):\n  reg ");
            for (int p = 0; p < 16; ++p) std::printf(" %4d", p + 1);
            std::printf("\n");
            for (int o = 0; o < 10; ++o)
            {
                bool any = false;
                for (int p = 0; p < 16; ++p) any |= en[o][p] > 0;
                if (!any) continue;
                std::printf("  C%d  ", o);
                for (int p = 0; p < 16; ++p)
                    if (en[o][p] > 0) std::printf(" %+4.0f", es[o][p] / en[o][p]);
                    else std::printf("    .");
                std::printf("\n");
            }
        }
        // roughness: scatter of each note's partial levels around its own smooth envelope (quadratic in log n),
        // reference vs render, over the same partials. Larger = deeper comb nulls / more uneven partials.
        {
            double ra[10] = {}, rb[10] = {}, rn[10] = {}, ta = 0, tb = 0;
            int tn = 0;
            for (const auto& r : rows)
            {
                const size_t np = std::min<size_t>(24, std::min(r.a.early.size(), r.b.early.size()));
                if (np < 6) continue;
                const double top = *std::max_element(r.a.early.begin(), r.a.early.begin() + long(np));
                std::vector<double> x, ya, yb;
                for (size_t p = 0; p < np; ++p)
                    if (r.a.early[p] > top - 40.0) x.push_back(std::log2(double(p + 1))), ya.push_back(r.a.early[p]), yb.push_back(r.b.early[p]);
                if (x.size() < 6) continue;
                auto rough = [&](const std::vector<double>& y) {
                    // least-squares quadratic fit, mean |residual|
                    double S[5] = {}, T[3] = {};
                    for (size_t i = 0; i < x.size(); ++i)
                    {
                        double xp = 1;
                        for (int k = 0; k < 5; ++k) S[k] += xp, xp *= x[i];
                        T[0] += y[i], T[1] += y[i] * x[i], T[2] += y[i] * x[i] * x[i];
                    }
                    double M[3][4] = {{S[0], S[1], S[2], T[0]}, {S[1], S[2], S[3], T[1]}, {S[2], S[3], S[4], T[2]}};
                    for (int c = 0; c < 3; ++c)
                        for (int rr = c + 1; rr < 3; ++rr)
                        {
                            const double f = M[rr][c] / M[c][c];
                            for (int k = c; k < 4; ++k) M[rr][k] -= f * M[c][k];
                        }
                    double co[3];
                    for (int c = 2; c >= 0; --c)
                    {
                        co[c] = M[c][3];
                        for (int k = c + 1; k < 3; ++k) co[c] -= M[c][k] * co[k];
                        co[c] /= M[c][c];
                    }
                    double s = 0;
                    for (size_t i = 0; i < x.size(); ++i) s += std::abs(y[i] - (co[0] + co[1] * x[i] + co[2] * x[i] * x[i]));
                    return s / double(x.size());
                };
                const double a = rough(ya), b = rough(yb);
                const int rg = std::clamp(r.n.key / 12 - 1, 0, 9);
                ra[rg] += a, rb[rg] += b, rn[rg] += 1, ta += a, tb += b, ++tn;
            }
            std::printf("\nROUGHNESS partial scatter around a smooth envelope (dB) ref %.2f | test %.2f\n  by register:", ta / tn, tb / tn);
            for (int o = 0; o < 10; ++o)
                if (rn[o] > 0) std::printf("  C%d %.1f/%.1f", o, ra[o] / rn[o], rb[o] / rn[o]);
            std::printf("\n");
        }
        // attack anatomy: (a) share of attack energy (first 100 ms, 60 Hz..10 kHz) that is NOT at the partials
        // (hammer/board knock, noise, phantom/longitudinal components); (b) envelope: time to peak and the drop
        // from the peak to 100 ms / 400 ms (punch vs bloom).
        {
            auto anatomy = [&](const Wav& w, const NoteFeatures& f, double t0, double out[4]) {
                const int N = 4096;
                std::vector<std::complex<double>> X(static_cast<size_t>(N));
                const long s0 = long(t0 * w.sr);
                for (int i = 0; i < N; ++i) X[size_t(i)] = detail::mono(w.L, w.R, s0 + i) * (0.5 - 0.5 * std::cos(2 * kPi * i / N));
                fft(X);
                const double bin = double(w.sr) / N;
                std::vector<char> isPartial(size_t(N / 2), 0);
                for (double fp : f.freq)
                    if (fp > 0)
                        for (int k = int(fp / bin) - 2; k <= int(fp / bin) + 2; ++k)
                            if (k > 0 && k < N / 2) isPartial[size_t(k)] = 1;
                double tot = 0, non = 0;
                for (int k = int(60 / bin); k < int(10000 / bin); ++k)
                {
                    const double p = std::norm(X[size_t(k)]);
                    tot += p;
                    if (!isPartial[size_t(k)]) non += p;
                }
                out[0] = 10.0 * std::log10(std::max(non / std::max(tot, 1e-30), 1e-12));
                double pk = 0, tpk = 0;
                auto lvl = [&](double t) {
                    double e = 0;
                    for (long i = long(t * w.sr); i < long(t * w.sr) + 256; ++i) e += detail::mono(w.L, w.R, i) * detail::mono(w.L, w.R, i);
                    return e / 256;
                };
                for (double t = t0; t < t0 + 0.1; t += 0.001)
                    if (lvl(t) > pk) pk = lvl(t), tpk = t - t0;
                out[1] = tpk * 1000.0;
                out[2] = 10.0 * std::log10(std::max(lvl(t0 + 0.1), 1e-20) / std::max(pk, 1e-20));
                out[3] = 10.0 * std::log10(std::max(lvl(t0 + 0.4), 1e-20) / std::max(pk, 1e-20));
            };
            double sa[10][4] = {}, sb[10][4] = {}, sn[10] = {};
            for (const auto& r : rows)
            {
                if (r.n.key < 36) continue; // partial spacing too dense for the 100 ms split below C2
                double a[4], b[4];
                anatomy(ref, r.a, r.n.start, a);
                anatomy(test, r.b, r.n.start + offset, b);
                const int rg = std::clamp(r.n.key / 12 - 1, 0, 9);
                for (int i = 0; i < 4; ++i) sa[rg][i] += a[i], sb[rg][i] += b[i];
                sn[rg] += 1;
            }
            std::printf("\nATTACK ANATOMY ref | test: non-partial energy share (dB), time to peak (ms), level at 100 ms and 400 ms re peak (dB)\n");
            for (int o = 0; o < 10; ++o)
                if (sn[o] > 0)
                    std::printf("  C%d  non-partial %6.1f | %6.1f   peak %5.1f | %5.1f ms   100ms %6.1f | %6.1f   400ms %6.1f | %6.1f\n", o, sa[o][0] / sn[o],
                                sb[o][0] / sn[o], sa[o][1] / sn[o], sb[o][1] / sn[o], sa[o][2] / sn[o], sb[o][2] / sn[o], sa[o][3] / sn[o], sb[o][3] / sn[o]);
        }
        std::printf("\nSHAPESPLIT measured %.2f | after ideal body curve %.2f | after per-note tilt too %.2f (dB, %d notes)\n", s1 / cnt, s2 / cnt,
                    s3 / cnt, cnt);
        std::printf("  by register (measured -> after body):");
        for (int o = 0; o < 10; ++o)
            if (nr[o] > 0) std::printf("  C%d %.1f->%.1f", o, s1r[o] / nr[o], s2r[o] / nr[o]);
        std::printf("\n");
    }
    const double n = double(rows.size());
    const double score = sShape / nShape + 0.4 * (nDecay ? sDecay / nDecay : 0) + 0.5 * sOnset / n + 0.15 * sTune / n + 1.0 * (nB ? sB / nB : 0) +
                         0.5 * sBright / n + 0.1 * (nRel ? sRel / nRel : 0) + 0.5 * (nLate ? sLate / nLate : 0);
    std::printf("NOTESCORE %.3f  shape %.2f decay %.2f onset %.2f tune %.2f B %.2f bright %.2f release %.2f late %.2f gain %+.2f notes %zu\n", score,
                sShape / nShape, nDecay ? sDecay / nDecay : 0, sOnset / n, sTune / n, nB ? sB / nB : 0, sBright / n, nRel ? sRel / nRel : 0,
                nLate ? sLate / nLate : 0, gain, rows.size());
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    std::string refPath, testPath, midiPath;
    bool listNotes = false, haveOffset = false, perNote = false, perNoteTable = true, intervals = false;
    double clicks = 0.0;
    bool selfFloor = false;
    double offset = 0.0;
    struct PartialReq
    {
        double t0, t1;
        int key, n;
    };
    std::vector<PartialReq> partialsReq;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--ref") refPath = next();
        else if (a == "--test") testPath = next();
        else if (a == "--midi") midiPath = next();
        else if (a == "--notes") listNotes = true;
        else if (a == "--per-note") perNote = true;
        else if (a == "--per-note-quiet") perNote = true, perNoteTable = false;
        else if (a == "--intervals") intervals = true;
        else if (a == "--clicks") clicks = std::atof(next().c_str());
        else if (a == "--self-floor") selfFloor = true;
        else if (a == "--offset") offset = std::atof(next().c_str()), haveOffset = true;
        else if (a == "--partials")
        {
            // t0:t1:key[:n] - partial levels of one key in a window (both files), then exit
            const std::string s = next();
            double t0 = 0, t1 = 0;
            int key = 60, n = 16;
            std::sscanf(s.c_str(), "%lf:%lf:%d:%d", &t0, &t1, &key, &n);
            partialsReq.push_back({t0, t1, key, n});
        }
        else
        {
            std::printf("usage: sim_compare --ref ref.wav --test render.wav --midi perf.mid [--notes] [--offset s]\n");
            return 2;
        }
    }
    std::vector<MidiNote> notes;
    std::vector<MidiCc> ccs;
    if (!midiPath.empty() && !readMidiFile(midiPath, notes, ccs))
    {
        std::printf("cannot read %s\n", midiPath.c_str());
        return 1;
    }
    if (listNotes)
    {
        for (const auto& n : notes) std::printf("note %8.3f %3d vel %3d dur %6.3f\n", n.start, n.key, int(std::lround(n.vel * 127)), n.dur);
        for (const auto& c : ccs) std::printf("cc   %8.3f %3d = %3d\n", c.t, c.cc, int(std::lround(c.value * 127)));
    }
    Wav ref, test;
    if (!readWav(refPath, ref) || (!testPath.empty() && !readWav(testPath, test)))
    {
        std::printf("cannot read wav\n");
        return 1;
    }
    const bool haveTest = !testPath.empty();
    if (haveTest && ref.sr != test.sr)
    {
        std::printf("sample rates differ (%d vs %d): render with --sr %d\n", ref.sr, test.sr, ref.sr);
        return 1;
    }
    if (haveTest && !haveOffset) offset = findOffset(ref, test);
    if (selfFloor) return runSelfFloor(haveTest ? test : ref, notes, ccs);
    if (clicks > 0.0) return runClicks(haveTest ? test : ref, notes, ccs, clicks);
    if (intervals) return runIntervals(ref, haveTest ? test : ref, offset, notes);
    if (perNote) return runPerNote(ref, haveTest ? test : ref, offset, notes, ccs, perNoteTable);
    if (!partialsReq.empty())
    {
        for (const auto& r : partialsReq)
        {
            const auto a = partialLevels(ref, r.t0, r.t1, r.key, 0.0, r.n);
            const auto b = haveTest ? partialLevels(test, r.t0, r.t1, r.key, offset, r.n) : a;
            std::printf("key %d, %.2f..%.2f s, partial levels dB (ref / test / test-ref):\n", r.key, r.t0, r.t1);
            for (size_t i = 0; i < a.size(); ++i) std::printf("  n=%2zu %7.0f Hz  %6.1f  %6.1f  %+6.1f\n", i + 1, 440.0 * std::pow(2.0, (r.key - 69) / 12.0) * double(i + 1), a[i], b[i], b[i] - a[i]);
        }
        return 0;
    }
    std::printf("ref %s: %.2f s @ %d Hz; test %.2f s; alignment offset %+.3f s\n", refPath.c_str(), double(ref.L.size()) / ref.sr, ref.sr,
                double(test.L.size()) / std::max(1, test.sr), offset);

    const Analysis A = analyse(ref, 0.0);
    const Analysis B = haveTest ? analyse(test, offset) : A;
    const size_t nf = std::min(A.mid.size(), B.mid.size()), nb = A.centres.size();
    const double hop = A.hopSec;
    double scDecay = 0.0, scVel = 0.0, scCent = 0.0, scStereo = 0.0, scTail = 0.0, scVelErr = 0.0;

    // Frame classes from the MIDI: attack (0..70 ms after an onset), decay (>= 0.4 s after the last onset)
    std::vector<double> lastOnset(nf, -1e9);
    std::vector<char> attack(nf, 0), decay(nf, 0), active(nf, 0);
    double maxTot = 0.0;
    for (size_t i = 0; i < nf; ++i) maxTot = std::max(maxTot, A.total[i]);
    for (size_t i = 0; i < nf; ++i)
    {
        const double t = double(i) * hop;
        for (const auto& n : notes)
        {
            if (n.start <= t) lastOnset[i] = std::max(lastOnset[i], n.start);
            if (t >= n.start && t < n.start + 0.07) attack[i] = 1;
        }
        active[i] = A.total[i] > maxTot * 1e-6; // within 60 dB of the loudest frame
        decay[i] = active[i] && !attack[i] && t - lastOnset[i] >= 0.4;
    }

    // Overall level
    double ea = 0.0, eb = 0.0;
    int na = 0;
    for (size_t i = 0; i < nf; ++i)
        if (active[i]) ea += A.total[i], eb += B.total[i], ++na;
    const double gainDb = db(eb / std::max(1, na)) - db(ea / std::max(1, na));
    auto peak = [](const Wav& w) {
        float p = 0;
        for (size_t i = 0; i < w.L.size(); ++i) p = std::max(p, std::max(std::abs(w.L[i]), std::abs(w.R[i])));
        return 20.0 * std::log10(std::max(1e-9f, p));
    };
    std::printf("\nLEVEL  ref mean %.1f dB, peak %.1f dBFS | test mean %.1f dB, peak %.1f dBFS | test - ref %+.1f dB\n", db(ea / std::max(1, na)),
                peak(ref), db(eb / std::max(1, na)), haveTest ? peak(test) : 0.0, gainDb);

    // Tonal balance per class, level-normalised (test - ref, dB)
    auto classDiff = [&](const std::vector<char>& cls, std::vector<double>& refDb, std::vector<double>& diff, std::vector<double>& wts) {
        refDb.assign(nb, 0.0);
        diff.assign(nb, 0.0);
        wts.assign(nb, 0.0);
        std::vector<double> sa(nb, 0.0), sb(nb, 0.0);
        int n = 0;
        for (size_t i = 0; i < nf; ++i)
            if (cls[i])
            {
                ++n;
                for (size_t k = 0; k < nb; ++k) sa[k] += A.mid[i][k], sb[k] += B.mid[i][k];
            }
        for (size_t k = 0; k < nb; ++k)
        {
            refDb[k] = db(sa[k] / std::max(1, n));
            diff[k] = db(sb[k] / std::max(1, n)) - refDb[k] - gainDb;
            wts[k] = 1.0;
        }
        return n;
    };
    std::vector<double> rAll, dAll, wAll, rAtt, dAtt, wAtt, rDec, dDec, wDec;
    classDiff(active, rAll, dAll, wAll);
    const int nAtt = classDiff(attack, rAtt, dAtt, wAtt);
    const int nDec = classDiff(decay, rDec, dDec, wDec);
    std::printf("\nTONE (dB, test - ref, after the %+.1f dB level offset)\n", gainDb);
    printHeader();
    {
        std::vector<double> rel(nb);
        const double m = db(std::accumulate(A.mid.begin(), A.mid.end(), 0.0, [&](double s, const std::vector<double>& f) { return s + f[size_t(nb / 2)]; }));
        for (size_t k = 0; k < nb; ++k) rel[k] = rAll[k] - rAll[nb / 2] + 0 * m;
        printBands("ref spectrum (re 630 Hz)", A.centres, rel);
    }
    printBands("all active frames", A.centres, dAll);
    char lab[64];
    std::snprintf(lab, sizeof lab, "attack (%d frames)", nAtt);
    printBands(lab, A.centres, dAtt);
    std::snprintf(lab, sizeof lab, "decay (%d frames)", nDec);
    printBands(lab, A.centres, dDec);
    std::printf("1/3-oct all-frames diff:  ");
    for (size_t k = 0; k < nb; ++k) std::printf("%.0f:%+.1f ", A.centres[k], dAll[k]);
    std::printf("\n");

    // Attack-to-decay ratio per band: how much brighter/louder the strike is than the ring-out
    {
        std::vector<double> ra(nb), rb(nb);
        for (size_t k = 0; k < nb; ++k) ra[k] = rAtt[k] - rDec[k], rb[k] = (rAtt[k] + dAtt[k]) - (rDec[k] + dDec[k]);
        std::printf("\nATTACK minus DECAY level (dB): larger = more percussive / faster decay\n");
        printHeader();
        printBands("ref", A.centres, ra);
        printBands("test", A.centres, rb);
    }

    // Decay rates: per band slope over undisturbed stretches (>= 0.3 s after an onset, until the next one)
    {
        std::vector<std::vector<double>> slA(nb), slB(nb), wt(nb);
        std::vector<double> onsets;
        for (const auto& n : notes) onsets.push_back(n.start);
        std::sort(onsets.begin(), onsets.end());
        onsets.push_back(1e9);
        for (size_t o = 0; o + 1 < onsets.size(); ++o)
        {
            const double t0 = onsets[o] + 0.3, t1 = std::min(onsets[o + 1] - 0.03, onsets[o] + 4.0);
            if (t1 - t0 < 0.5) continue;
            const size_t i0 = size_t(t0 / hop), i1 = std::min(nf, size_t(t1 / hop));
            if (i1 <= i0 + 8) continue;
            for (size_t k = 0; k < nb; ++k)
            {
                std::vector<double> x, ya, yb;
                for (size_t i = i0; i < i1; ++i)
                {
                    if (A.mid[i][k] < maxTot * 1e-8) continue;
                    x.push_back(double(i) * hop);
                    ya.push_back(db(A.mid[i][k]));
                    yb.push_back(db(B.mid[i][k]));
                }
                if (x.size() < 8) continue;
                slA[k].push_back(linfit(x, ya).slope);
                slB[k].push_back(linfit(x, yb).slope);
                wt[k].push_back(x.size());
            }
        }
        std::vector<double> ma(nb, NAN), mb(nb, NAN);
        for (size_t k = 0; k < nb; ++k)
        {
            if (slA[k].empty()) continue;
            // median is robust to stretches where other notes are still ringing up
            auto med = [](std::vector<double> v) {
                std::sort(v.begin(), v.end());
                return v[v.size() / 2];
            };
            ma[k] = med(slA[k]);
            mb[k] = med(slB[k]);
        }
        {
            double s = 0.0;
            int n = 0;
            for (size_t k = 0; k < nb; ++k)
                if (A.centres[k] >= 60 && A.centres[k] <= 6000 && std::isfinite(ma[k]) && std::isfinite(mb[k]))
                    s += std::min(20.0, std::abs(ma[k] - mb[k])), ++n;
            scDecay = n ? s / n : 0.0;
        }
        std::printf("\nDECAY RATE (dB/s, median over undisturbed stretches)\n");
        printHeader();
        printBands("ref", A.centres, ma);
        printBands("test", A.centres, mb);
    }

    // Velocity response: onset energy increment vs MIDI velocity (onsets grouped within 30 ms)
    {
        struct G
        {
            double t;
            float vel;
            int count;
            double keySum;
        };
        std::vector<G> gs;
        for (const auto& n : notes)
            if (!gs.empty() && n.start - gs.back().t < 0.03) gs.back().vel = std::max(gs.back().vel, n.vel), ++gs.back().count, gs.back().keySum += n.key;
            else gs.push_back({n.start, n.vel, 1, double(n.key)});
        std::vector<double> v, la, lb, ca, cb, kk;
        for (const auto& g : gs)
        {
            const size_t i = size_t(g.t / hop);
            if (i < 2 || i + 4 >= nf) continue;
            const double preA = A.total[i - 1], preB = B.total[i - 1];
            double pa = 0, pb = 0;
            size_t ka = i, kb = i;
            for (size_t j = i; j < i + 4; ++j)
            {
                if (A.total[j] > pa) pa = A.total[j], ka = j;
                if (B.total[j] > pb) pb = B.total[j], kb = j;
            }
            if (pa < preA * 1.5) continue; // not a clear onset in the reference
            v.push_back(g.vel);
            kk.push_back(g.keySum / g.count);
            la.push_back(db(pa - preA));
            lb.push_back(db(std::max(pb - preB, pb * 0.05)));
            // spectral centroid of the onset frame
            double sa = 0, sw = 0, sb = 0, swb = 0;
            for (size_t k = 0; k < nb; ++k)
            {
                sa += A.mid[ka][k] * std::log2(A.centres[k]), sw += A.mid[ka][k];
                sb += B.mid[kb][k] * std::log2(A.centres[k]), swb += B.mid[kb][k];
            }
            ca.push_back(std::pow(2.0, sa / sw));
            cb.push_back(std::pow(2.0, sb / swb));
        }
        const Fit fa = linfit(v, la), fb = linfit(v, lb);
        std::vector<double> lca(ca.size()), lcb(cb.size());
        for (size_t i = 0; i < ca.size(); ++i) lca[i] = 12.0 * std::log2(ca[i]), lcb[i] = 12.0 * std::log2(cb[i]);
        const Fit ga = linfit(v, lca), gb = linfit(v, lcb);
        double mca = 0, mcb = 0;
        for (size_t i = 0; i < ca.size(); ++i) mca += lca[i] / double(ca.size()), mcb += lcb[i] / double(cb.size());
        std::printf("\nVELOCITY (%d onset groups, vel %.2f..%.2f)\n", fa.n, v.empty() ? 0 : *std::min_element(v.begin(), v.end()),
                    v.empty() ? 0 : *std::max_element(v.begin(), v.end()));
        std::printf("  onset level slope: ref %.1f dB per 0.1 vel, test %.1f   (offset at vel 0.6: ref %.1f, test %.1f dB)\n", fa.slope / 10,
                    fb.slope / 10, fa.icpt + 0.6 * fa.slope, fb.icpt + 0.6 * fb.slope - gainDb);
        std::printf("  onset centroid: ref mean %.0f Hz, test %.0f Hz; slope ref %.2f semitones per 0.1 vel, test %.2f\n", std::pow(2.0, mca / 12),
                    std::pow(2.0, mcb / 12), ga.slope / 10, gb.slope / 10);
        double err = 0;
        for (size_t i = 0; i < la.size(); ++i) err += std::abs((lb[i] - gainDb) - la[i]);
        scVel = std::abs(fa.slope - fb.slope) / 10.0;
        scCent = std::abs(ga.slope - gb.slope) / 10.0 + std::abs(mca - mcb) / 12.0;
        scVelErr = la.empty() ? 0.0 : err / double(la.size());
        std::printf("  mean |onset level error| %.1f dB\n", la.empty() ? 0.0 : err / double(la.size()));
        // residual (after the velocity fits) by register: positive = render too loud there
        double rs[11] = {}, rn[11] = {};
        for (size_t i = 0; i < la.size(); ++i)
        {
            const int o = std::clamp(int(kk[i] / 12.0) - 1, 0, 10); // MIDI octave (60 = C4)
            rs[o] += (lb[i] - gainDb - (fb.icpt + fb.slope * v[i] - gainDb)) - (la[i] - (fa.icpt + fa.slope * v[i]));
            rs[o] += 0.0;
            rn[o] += 1.0;
        }
        std::printf("  onset level residual by octave (test - ref, dB, n):");
        for (int o = 0; o < 11; ++o)
            if (rn[o] > 0) std::printf("  C%d %+.1f (%d)", o, rs[o] / rn[o], int(rn[o]));
        std::printf("\n");
    }

    // Stereo: side/mid ratio per band
    {
        std::vector<double> sa(nb), sb(nb);
        for (size_t k = 0; k < nb; ++k)
        {
            double ma = 0, ssa = 0, mb = 0, ssb = 0;
            for (size_t i = 0; i < nf; ++i)
                if (active[i]) ma += A.mid[i][k], ssa += A.side[i][k], mb += B.mid[i][k], ssb += B.side[i][k];
            sa[k] = db(ssa) - db(ma);
            sb[k] = db(ssb) - db(mb);
        }
        {
            double s = 0.0;
            int n = 0;
            for (size_t k = 0; k < nb; ++k)
                if (A.centres[k] >= 60 && A.centres[k] <= 10000) s += std::min(20.0, std::abs(sa[k] - sb[k])), ++n;
            scStereo = n ? s / n : 0.0;
        }
        std::printf("\nSTEREO side/mid (dB; -inf = mono, 0 = uncorrelated or wide)\n");
        printHeader();
        printBands("ref", A.centres, sa);
        printBands("test", A.centres, sb);
    }

    // Tail: after the last onset + its longest note, per-band decay until 50 dB down
    {
        double lastEnd = 0.0, lastOn = 0.0;
        for (const auto& n : notes) lastEnd = std::max(lastEnd, n.start + n.dur), lastOn = std::max(lastOn, n.start);
        for (const auto& c : ccs)
            if (c.cc == 64) lastEnd = std::max(lastEnd, c.t);
        const size_t i0 = std::max(size_t(lastOn / hop) + 4, size_t(lastEnd / hop) + 2);
        std::vector<double> ta(nb, NAN), tb(nb, NAN);
        for (size_t k = 0; k < nb; ++k)
        {
            auto t60 = [&](const Analysis& X) {
                std::vector<double> x, y;
                if (i0 >= std::min(nf, X.mid.size())) return double(NAN);
                const double start = db(X.mid[i0][k]);
                for (size_t i = i0; i < std::min(nf, X.mid.size()); ++i)
                {
                    const double l = db(X.mid[i][k]);
                    if (l < start - 40.0 || l < db(maxTot) - 90.0) break;
                    x.push_back(double(i) * hop);
                    y.push_back(l);
                }
                const Fit f = linfit(x, y);
                return f.n >= 6 && f.slope < 0 ? -60.0 / f.slope : double(NAN);
            };
            ta[k] = t60(A);
            tb[k] = t60(B);
        }
        {
            // tail error: broadband level difference over the 1 s after the release (dB, level-normalised)
            double s = 0.0;
            int n = 0;
            for (size_t i = i0; i < std::min(nf, i0 + size_t(1.0 / hop)); ++i)
                s += std::min(30.0, std::abs(db(A.total[i] + maxTot * 1e-9) - (db(B.total[i] + maxTot * 1e-9) - gainDb))), ++n;
            scTail = n ? s / n : 0.0;
        }
        std::printf("\nTAIL after %.2f s: T60 (s) of the ring-out per band\n", double(i0) * hop);
        printHeader();
        printBands("ref", A.centres, ta);
        printBands("test", A.centres, tb);
    }

    // Tuning: partial deviations of isolated notes (no other onset within 0.8 s after, 0.3 s before)
    {
        std::vector<std::vector<double>> ra(8), rb(8);
        int used = 0;
        std::printf("\nTUNING of isolated notes (cents re ET A440, partials 1..6: ref | test)\n");
        for (size_t i = 0; i < notes.size(); ++i)
        {
            bool iso = true;
            for (size_t j = 0; j < notes.size(); ++j)
                if (j != i && notes[j].start > notes[i].start - 0.3 && notes[j].start < notes[i].start + 0.8) iso = false;
            if (!iso) continue;
            const auto pa = partialCents(ref, notes[i].start, notes[i].key, 0.0, 6);
            const auto pb = haveTest ? partialCents(test, notes[i].start, notes[i].key, offset, 6) : pa;
            std::printf("  key %3d @%6.2f s:", notes[i].key, notes[i].start);
            for (double c : pa) std::printf(" %+5.1f", c);
            std::printf(" |");
            for (double c : pb) std::printf(" %+5.1f", c);
            std::printf("\n");
            ++used;
        }
        if (!used) std::printf("  (no isolated notes)\n");
    }

    // Distance: mean absolute per-band error over active frames (level-normalised), weighted to audible bands
    {
        double acc = 0.0, wsum = 0.0, env = 0.0;
        std::vector<double> ea2, eb2;
        for (size_t i = 0; i < nf; ++i)
        {
            if (!active[i]) continue;
            for (size_t k = 0; k < nb; ++k)
            {
                if (A.centres[k] < 40 || A.centres[k] > 12000) continue;
                const double la = db(A.mid[i][k] + maxTot * 1e-9), lb = db(B.mid[i][k] + maxTot * 1e-9) - gainDb;
                acc += std::min(30.0, std::abs(la - lb));
                wsum += 1.0;
            }
            ea2.push_back(db(A.total[i]));
            eb2.push_back(db(B.total[i]) - gainDb);
        }
        for (size_t i = 0; i < ea2.size(); ++i) env += std::abs(ea2[i] - eb2[i]);
        std::printf("\nDISTANCE  spectro-temporal %.2f dB (mean |band error|), envelope %.2f dB\n", acc / std::max(1.0, wsum),
                    env / std::max<double>(1.0, double(ea2.size())));
        // the same with the static per-band difference removed (what a fixed EQ cannot fix)
        double accEq = 0.0;
        for (size_t i = 0; i < nf; ++i)
        {
            if (!active[i]) continue;
            for (size_t k = 0; k < nb; ++k)
            {
                if (A.centres[k] < 40 || A.centres[k] > 12000) continue;
                const double la = db(A.mid[i][k] + maxTot * 1e-9), lb = db(B.mid[i][k] + maxTot * 1e-9) - gainDb - dAll[k];
                accEq += std::min(30.0, std::abs(la - lb));
            }
        }
        const double dEq = accEq / std::max(1.0, wsum);
        const double score = dEq + 0.3 * scDecay + 0.4 * scStereo + 1.0 * scVel + 1.0 * scCent + 0.15 * scTail + 0.2 * scVelErr;
        std::printf("SCORE %.3f  dist %.2f eqdist %.2f decay %.2f stereo %.2f velslope %.2f centroid %.2f tail %.2f velerr %.2f gain %+.2f\n", score, acc / std::max(1.0, wsum), dEq,
                    scDecay, scStereo, scVel, scCent, scTail, scVelErr, gainDb);
    }
    return 0;
}
