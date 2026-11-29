// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Closed-form physics, tuning and the model designer.
#include "TestFramework.hpp"

#include "sim/dsp/Design.hpp"
#include "sim/dsp/Factory.hpp"
#include "sim/dsp/PianoParams.hpp"
#include "sim/dsp/Physics.hpp"
#include "sim/dsp/Tuning.hpp"

#include <complex>
#include <memory>

using namespace sim;
using namespace sim::dsp;

static double tu_cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }

TEST(beam_frequency_ratios)
{
    // Free-free (marimba bar): 1 : 2.756 : 5.404 : 8.933 ; clamped-free (tine): 1 : 6.267 : 17.55 : 34.39
    CHECK_NEAR(modeRatio(Vibrator::Bar, 2, 0), 2.7565, 1e-3);
    CHECK_NEAR(modeRatio(Vibrator::Bar, 3, 0), 5.4039, 1e-3);
    CHECK_NEAR(modeRatio(Vibrator::Bar, 4, 0), 8.9330, 1e-3);
    CHECK_NEAR(modeRatio(Vibrator::Tine, 2, 0), 6.2669, 1e-3);
    CHECK_NEAR(modeRatio(Vibrator::Tine, 3, 0), 17.5475, 1e-3);
    CHECK_NEAR(modeRatio(Vibrator::Tine, 4, 0), 34.3861, 1e-3);
    // asymptotic roots continue smoothly
    CHECK(beamRoot(Vibrator::Bar, 6) > beamRoot(Vibrator::Bar, 5));
}

TEST(mode_shapes_orthonormal)
{
    // every vibrator: integral phi_m phi_n dx = delta_mn / 2 (modal mass mu L / 2)
    for (Vibrator v : {Vibrator::String, Vibrator::Bar, Vibrator::Tine})
        for (int m = 1; m <= 8; ++m)
            for (int n = m; n <= 8; ++n)
            {
                const int N = 20000;
                double acc = 0.0;
                for (int i = 0; i < N; ++i)
                {
                    const double x = (i + 0.5) / N;
                    acc += modeShape(v, m, x) * modeShape(v, n, x);
                }
                acc /= N;
                CHECK_MSG(std::abs(acc - (m == n ? 0.5 : 0.0)) < 2e-3, "vib %d m %d n %d -> %g", static_cast<int>(v), m, n, acc);
            }
    // beam shapes stay finite for high modes (overflow-free evaluation)
    CHECK(std::isfinite(modeShape(Vibrator::Bar, 90, 0.999)) && std::abs(modeShape(Vibrator::Bar, 90, 0.999)) < 2.0);
    CHECK(std::isfinite(modeShape(Vibrator::Tine, 90, 1.0)));
}

TEST(stiff_string_mersenne_and_inharmonicity)
{
    WireSpec w;
    w.coreDiameter = 1.0e-3;
    const auto s = solveString(440.0, 0.39, w);
    // Mersenne: f0 = sqrt(T/mu) / 2L
    CHECK_NEAR(std::sqrt(s.tension / s.mu) / (2.0 * 0.39), 440.0, 1e-9);
    CHECK_MSG(s.tension > 500 && s.tension < 1000, "A4 tension %g N", s.tension);
    // B = pi^3 E d^4 / (64 T L^2)
    const double B = std::pow(3.14159265358979, 3) * 2e11 * 1e-12 / (64.0 * s.tension * 0.39 * 0.39);
    CHECK_NEAR(s.B, B, 1e-12);
    // f_n / f_1 = n sqrt((1 + B n^2) / (1 + B))
    CHECK_NEAR(modeRatio(Vibrator::String, 10, s.B), 10.0 * std::sqrt((1 + 100 * s.B) / (1 + s.B)), 1e-12);
    // winding adds mass without stiffness: lower B than a plain wire at the same pitch
    WireSpec wound = w;
    wound.wrapDiameter = 1.0e-3;
    const auto sw = solveString(55.0, 1.6, wound);
    const auto sp = solveString(55.0, 1.6, w);
    CHECK(sw.mu > sp.mu * 3.0 && sw.B < sp.B);
    CHECK(sw.longSpeed < sp.longSpeed);
}

TEST(temperaments_from_fifths)
{
    const auto et = temperamentDeviation(Temperament::Equal, 0);
    for (double d : et) CHECK_NEAR(d, 0.0, 1e-9);
    // Werckmeister III (relative to C): G -3.91, D -7.82, A -11.73 -> normalized to A = 0
    const auto w = temperamentDeviation(Temperament::WerckmeisterIII, 0);
    CHECK_NEAR(w[7] - w[0], -3.9100, 1e-3);
    CHECK_NEAR(w[2] - w[0], -7.8200, 1e-3);
    CHECK_NEAR(w[9], 0.0, 1e-12);
    CHECK_NEAR(w[5] - w[0], -1.955, 1e-3); // F is a pure fifth below C
    // quarter-comma meantone: pure major third C-E (386.31 cents)
    const auto m = temperamentDeviation(Temperament::MeantoneQuarterComma, 0);
    CHECK_NEAR(400.0 + m[4] - m[0], 386.3137, 1e-3);
    // just intonation on D: F# is a pure third above D
    const auto j = temperamentDeviation(Temperament::Just, 2);
    CHECK_NEAR(400.0 + j[6] - j[2], 386.3137, 1e-3);
}

TEST(stretch_tuning_from_inharmonicity)
{
    std::array<double, 128> B {};
    for (int n = 21; n <= 108; ++n) B[static_cast<size_t>(n)] = 1e-4 * std::pow(2.0, (n - 48) / 12.0 * 0.9);
    TuningRequest r;
    r.stretch = 0.0;
    const auto flat = computeTuning(r, B);
    CHECK_NEAR(flat[69], 440.0, 1e-9);
    CHECK_NEAR(flat[81], 880.0, 1e-9);
    r.stretch = 1.0;
    r.octave = OctaveType::Pure2to1;
    const auto st = computeTuning(r, B);
    CHECK_NEAR(st[69], 440.0, 1e-9);
    // 2:1 octave above the reference octave: partial 2 of the lower note equals partial 1 of the upper note
    for (int k = 72; k <= 108; ++k)
    {
        const double lo = st[static_cast<size_t>(k - 12)], hi = st[static_cast<size_t>(k)];
        const double Bl = B[static_cast<size_t>(k - 12)], Bh = B[static_cast<size_t>(k)];
        const double p2lo = 2.0 * (lo / std::sqrt(1 + Bl)) * std::sqrt(1 + 4 * Bl);
        CHECK_MSG(std::abs(tu_cents(p2lo, hi)) < 1e-6, "note %d", k);
    }
    // Railsback shape: treble sharp, bass flat, monotonic away from the middle
    CHECK(1200.0 * std::log2(st[108] / flat[108]) > 5.0);
    CHECK(1200.0 * std::log2(st[21] / flat[21]) < -0.3);
    for (int k = 33; k < 60; ++k) // each octave chain gets flatter towards the bass
        CHECK(st[static_cast<size_t>(k)] / flat[static_cast<size_t>(k)] >= st[static_cast<size_t>(k - 12)] / flat[static_cast<size_t>(k - 12)] - 1e-12);
    // wider octaves (aural blend, 6:3 in the bass) stretch the bass much further
    r.octave = OctaveType::Blend;
    const auto bl = computeTuning(r, B);
    NOTE("A0 stretch: 2:1 %.2f cents, blend %.2f cents; C8: %.2f cents", 1200.0 * std::log2(st[21] / flat[21]),
         1200.0 * std::log2(bl[21] / flat[21]), 1200.0 * std::log2(bl[108] / flat[108]));
    CHECK(bl[21] < st[21]);
}

TEST(scala_parsing_and_mapping)
{
    ScalaTuning s;
    const char* et12 = "! 12tet.scl\n!\n12-tone equal temperament\n 12\n!\n100.0\n200.\n300.0\n400.0\n500.0\n600.0\n700.0\n800.0\n900.0\n1000.0\n1100.0\n2/1\n";
    CHECK(parseScl(et12, s));
    CHECK(s.cents.size() == 12 && std::abs(s.cents.back() - 1200.0) < 1e-9);
    CHECK_NEAR(s.frequency(69, 440.0), 440.0, 1e-9);
    CHECK_NEAR(s.frequency(60, 440.0), 261.6255653, 1e-6);
    // 19-EDO: 19 steps per octave
    std::string edo = "19 edo\n19\n";
    for (int i = 1; i <= 19; ++i) edo += std::to_string(1200.0 * i / 19) + "\n";
    ScalaTuning e;
    CHECK(parseScl(edo, e));
    CHECK_NEAR(e.frequency(60 + 19, 440.0) / e.frequency(60, 440.0), 2.0, 1e-9);
    // kbm: white keys only mapping of a 7-note scale, reference A=432 on note 69
    ScalaTuning maj;
    CHECK(parseScl("major\n7\n9/8\n5/4\n4/3\n3/2\n5/3\n15/8\n2/1\n", maj));
    CHECK(parseKbm("! kbm\n12\n0\n127\n60\n69\n432.0\n7\n0\nx\n1\nx\n2\n3\nx\n4\nx\n5\nx\n6\n", maj));
    CHECK_NEAR(maj.frequency(69, 0), 432.0, 1e-9);
    CHECK(maj.frequency(61, 0) <= 0.0); // unmapped black key
    CHECK_NEAR(maj.frequency(72, 0) / maj.frequency(60, 0), 2.0, 1e-9);
    CHECK_NEAR(maj.frequency(67, 0) / maj.frequency(60, 0), 1.5, 1e-9);
    ScalaTuning bad;
    CHECK(!parseScl("x\nnot a number\n", bad));
}

namespace {
DesignInput defaultInput()
{
    DesignInput in;
    in.values = pianoDescriptor().params.defaults();
    in.sampleRate = 48000.0;
    return in;
}
} // namespace

TEST(design_is_sane)
{
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    NOTE("solve time %.1f ms, board poles %d (lowest mode %.1f Hz), physical modes %zu up to %.0f Hz", d->solveMs, d->board.modes,
         d->board.lowest, d->board.physOmega.size(), d->board.physOmega.back() / (2 * 3.14159265));
    CHECK(d->board.modes >= 32);
    // the physical modes projected onto the poles must reach (close to) the band limit, or the treble loses its body
    CHECK(d->board.physOmega.back() / (2 * 3.14159265) > 0.6 * 0.45 * 48000.0);
    CHECK(d->board.lowest > 20.0f && d->board.lowest < 120.0f);
    for (const auto& k : d->keys)
    {
        for (int s = 0; s < k.strings; ++s)
        {
            const auto& b = k.str[s];
            for (int n = 0; n < 2 * b.stride; ++n)
            {
                const float mag2 = b.cosw[static_cast<size_t>(n)] * b.cosw[static_cast<size_t>(n)] + b.sinw[static_cast<size_t>(n)] * b.sinw[static_cast<size_t>(n)];
                CHECK(std::abs(mag2 - 1.0f) < 1e-4f);
                CHECK(std::isfinite(b.in[static_cast<size_t>(n)]) && std::isfinite(b.out[static_cast<size_t>(n)]));
                CHECK(b.sigma[static_cast<size_t>(n)] >= 0.0f);
                CHECK(b.omega[static_cast<size_t>(n)] < 2.0f * 3.1416f * 0.45f * 48000.0f);
            }
        }
        CHECK(k.hammer.K > 0 && k.hammer.mass > 0);
    }
    // the first partial of A4 equals the tuning target (440 Hz in the reference octave)
    const KeyDesign& a4 = d->keys[69 - kLowestNote];
    CHECK_NEAR(a4.p1, 440.0, 1e-3);
    CHECK_NEAR(a4.str[0].omega[0] / (2 * 3.14159265), 440.0, 0.3); // first unison string (detuned by ~0)
    // realistic decay times: long bass, short treble
    const float t60c2 = d->keys[36 - kLowestNote].t60, t60a4 = a4.t60, t60c7 = d->keys[96 - kLowestNote].t60;
    NOTE("T60 first partial: C2 %.1f s, A4 %.1f s, C7 %.1f s", t60c2, t60a4, t60c7);
    CHECK(t60a4 > 5.0f && t60a4 < 60.0f);
    CHECK(t60c2 > t60a4 && t60a4 > t60c7);
    NOTE("Tension C2 %.0f N, A4 %.0f N, C8 %.0f N ; B C2 %.2e A4 %.2e C8 %.2e", d->keys[36 - 21].str[0].tension, a4.str[0].tension,
         d->keys[87].str[0].tension, d->keys[36 - 21].B, a4.B, d->keys[87].B);
}

TEST(dense_board_matches_the_modal_transfer_power)
{
    // The fixed-pole board must carry the same band power as the full physical modal sum, for the drive point
    // (bridge segment -> bridge) and for a transfer to a point elsewhere on the board (-> radiation), and be smoother.
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    const BoardDesign& bd = d->board;
    const int J = static_cast<int>(bd.physM.size());
    // averaged over several bridge segments and board points (a single pair scatters by several dB)
    const int segsT[4] = {0, 4, 8, 10};
    const double ptsT[4][2] = {{0.29, 0.52}, {0.55, 0.81}, {0.74, 0.27}, {0.43, 0.16}};
    int g = 0;
    double xm = 0, ym = 0;
    std::vector<double> psiK(static_cast<size_t>(bd.modes), 0.0);
    auto setPair = [&](int pi) {
        g = segsT[pi];
        xm = ptsT[pi][0];
        ym = ptsT[pi][1];
        std::fill(psiK.begin(), psiK.end(), 0.0);
        for (int j = 0; j < J; ++j)
        {
            const double psi = std::sin(bd.physM[static_cast<size_t>(j)] * 3.14159265 * xm) * std::sin(bd.physN[static_cast<size_t>(j)] * 3.14159265 * ym);
            for (int e = bd.physBegin[static_cast<size_t>(j)]; e < bd.physBegin[static_cast<size_t>(j) + 1]; ++e)
                psiK[static_cast<size_t>(bd.mapPole[static_cast<size_t>(e)])] += bd.mapCoef[static_cast<size_t>(e)] * psi;
        }
    };
    auto bandPower1 = [&](double f0, double f1, bool drive, bool poles, double* rough) {
        double sum = 0.0, prevDb = 0.0, dsum = 0.0;
        int n = 0;
        for (double f = f0; f < f1; f *= 1.004, ++n)
        {
            const double w = 2 * 3.14159265 * f;
            std::complex<double> H(0, 0);
            if (poles)
                for (int k = 0; k < bd.modes; ++k)
                {
                    const double a = bd.segPhi[static_cast<size_t>(g)][static_cast<size_t>(k)], b = drive ? a : psiK[static_cast<size_t>(k)];
                    const double wk = bd.omega[static_cast<size_t>(k)], sk = bd.sigma[static_cast<size_t>(k)];
                    H += a * b * std::complex<double>(0, w) / std::complex<double>(wk * wk - w * w, 2 * sk * w);
                }
            else
                for (int j = 0; j < J; ++j)
                {
                    const double pm = bd.physM[static_cast<size_t>(j)], pn = bd.physN[static_cast<size_t>(j)];
                    const double a = std::sin(pm * 3.14159265 * bd.segX[g]) * std::sin(pn * 3.14159265 * bd.segY[g]);
                    const double b = drive ? a : std::sin(pm * 3.14159265 * xm) * std::sin(pn * 3.14159265 * ym);
                    const double wk = bd.physOmega[static_cast<size_t>(j)], sk = bd.physSigma[static_cast<size_t>(j)];
                    H += a * b * std::complex<double>(0, w) / std::complex<double>(wk * wk - w * w, 2 * sk * w);
                }
            const double p = std::norm(H);
            sum += p;
            const double db = 10 * std::log10(p + 1e-30);
            if (n > 0) dsum += std::abs(db - prevDb);
            prevDb = db;
        }
        if (rough) *rough = dsum / std::max(1, n - 1);
        return sum / std::max(1, n);
    };
    auto bandPower = [&](double f0, double f1, bool drive, bool poles, double* rough) {
        double s = 0.0, r = 0.0;
        for (int pi = 0; pi < 4; ++pi)
        {
            setPair(pi);
            double r1 = 0.0;
            s += bandPower1(f0, f1, drive, poles, &r1);
            r += r1;
        }
        if (rough) *rough = r / 4;
        return s / 4;
    };
    // Pairs not used by the design's calibration. The radiated transfer must match in every octave; the drive point
    // only at low and mid frequencies (one gain per pole cannot also follow the drive point's coherent real part at
    // high modal overlap; it only sets how hard the board drives the sympathetic strings up there).
    const double bands[] = {50, 100, 200, 400, 800, 1600, 3200, 6400, 12800};
    double worstT = 0.0, worstD = 0.0;
    for (int bi = 0; bi + 1 < 9; ++bi)
        for (int drive = 1; drive >= 0; --drive)
        {
            double rp = 0, rk = 0;
            const double pp = bandPower(bands[bi], bands[bi + 1], drive, false, &rp);
            const double pk = bandPower(bands[bi], bands[bi + 1], drive, true, &rk);
            const double diff = 10 * std::log10(pk / pp);
            NOTE("%5.0f-%5.0f Hz %s: poles - modes %+5.1f dB (ripple per step modes %.2f / poles %.2f dB)", bands[bi], bands[bi + 1],
                 drive ? "drive   " : "transfer", diff, rp, rk);
            // below ~100 Hz the resolved low modes keep their shapes but get extra damping (notch filling): their peaks
            // are lower by design, so the band power there is allowed to fall a little further
            const double allow = bands[bi] < 100 ? 2.0 : 0.0;
            if (drive && bands[bi] < 3000) worstD = std::max(worstD, std::abs(diff) - allow);
            if (!drive) worstT = std::max(worstT, std::abs(diff) - allow);
            CHECK(rk < 0.5 * rp); // overlapping poles: much smoother than the sparse modes (no deep notches)
        }
    CHECK(worstT < 6.0);
    CHECK(worstD < 8.0);
}

TEST(sympathetic_exchange_matches_the_bridge_network)
{
    // Energy consistency: the feed-forward drive of an open string (through the pole board) must exchange energy with a
    // string at the same frequency on the same segment at the rate of two strings on a shared resistive bridge,
    // T sqrt(sigma_b,i sigma_b,j) per sample, i.e. through the admittance the losses see (it was 0.17-7x off).
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    const BoardDesign& bd = d->board;
    const double T = 1.0 / 48000.0;
    for (int note : {36, 48, 60, 72, 84})
    {
        const KeyDesign& kd = d->keys[static_cast<size_t>(note - 21)];
        const int g = kd.segment;
        for (int n : {0, 1, 3, 7})
        {
            if (n >= kd.symp.modes) continue;
            const double w = kd.str[0].omega[static_cast<size_t>(n)];
            std::complex<double> Yp(0, 0);
            for (int k = 0; k < bd.modes; ++k)
            {
                const double phi = bd.segPhi[static_cast<size_t>(g)][static_cast<size_t>(k)];
                const double wk = bd.omega[static_cast<size_t>(k)], sk = bd.sigma[static_cast<size_t>(k)];
                Yp += phi * phi / (0.25 * 1.0) * std::complex<double>(0, w) / std::complex<double>(wk * wk - w * w, 2 * sk * w);
            }
            // feed-forward per-sample coupling at resonance: receiver in x (i w Y_poles) x source out, /2 for the resonant part
            const double modalMass = bd.segIn[static_cast<size_t>(g)][0] != 0 ? T * bd.segPhi[static_cast<size_t>(g)][0] / (bd.segIn[static_cast<size_t>(g)][0] * bd.omega[0]) : 1.0;
            const double Gff = std::abs(kd.symp.in[static_cast<size_t>(n)]) * w * std::abs(Yp) / modalMass * 0.25 * std::abs(kd.str[0].out[static_cast<size_t>(n)]) * 0.5;
            const double sb = kd.str[0].bridgeW[static_cast<size_t>(n)] * kd.str[0].bridgeW[static_cast<size_t>(n)] / T;
            const double Gnet = T * (kd.strings > 1 ? sb : 0.0);
            NOTE("note %d n=%d f %6.0f: feed-forward / network exchange %.2f", note, n + 1, w / 6.2832, Gff / Gnet);
            CHECK(Gff / Gnet > 0.75 && Gff / Gnet < 1.35);
        }
    }
}

TEST(design_is_deterministic)
{
    // Rebuilding from the same input must give the same instrument (a swap to an equal design must be inaudible)
    auto a = std::make_unique<PianoDesign>(), b = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *a);
    buildDesign(defaultInput(), *b);
    int diffs = 0;
    auto cmp = [&](const std::vector<float>& x, const std::vector<float>& y, const char* what) {
        if (x != y)
        {
            if (diffs < 8) NOTE("differs: %s", what);
            ++diffs;
        }
    };
    cmp(a->board.sigma, b->board.sigma, "board sigma");
    cmp(a->board.mapCoef, b->board.mapCoef, "board mapCoef");
    cmp(a->board.volume, b->board.volume, "board volume");
    for (int g = 0; g < kNumSegments; ++g) cmp(a->board.segIn[static_cast<size_t>(g)], b->board.segIn[static_cast<size_t>(g)], "board segIn");
    for (int k = 0; k < kNumKeys; ++k)
    {
        const KeyDesign &x = a->keys[static_cast<size_t>(k)], &y = b->keys[static_cast<size_t>(k)];
        for (int s = 0; s < kMaxStrings; ++s)
        {
            cmp(x.str[s].sigma, y.str[s].sigma, "string sigma");
            cmp(x.str[s].cosw, y.str[s].cosw, "string cosw");
            cmp(x.str[s].in, y.str[s].in, "string in");
            cmp(x.str[s].out, y.str[s].out, "string out");
        }
        cmp(x.symp.in, y.symp.in, "symp in");
        cmp(x.symp.nbW, y.symp.nbW, "symp nbW");
        if (std::memcmp(x.longIn, y.longIn, sizeof x.longIn) != 0 || x.strikeResidual != y.strikeResidual) cmp({1.0f}, {0.0f}, "long / residual");
    }
    NOTE("%d differing arrays", diffs);
    CHECK(diffs == 0);
}

TEST(impact_and_longitudinal_design)
{
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    const KeyDesign &c3 = d->keys[48 - 21], &c8 = d->keys[108 - 21], &a0 = d->keys[0];
    // the contact pulse the band-limited modal sum misses: large where only a few partials fit (treble)
    NOTE("strike residual per newton: C3 %.4f, C8 %.4f; agraffe share C3 %.2f", c3.strikeResidual, c8.strikeResidual, c3.agraffeShare);
    CHECK(std::abs(c8.strikeResidual) > 5.0 * std::abs(c3.strikeResidual));
    CHECK(std::abs(c8.strikeResidual) < 0.2);
    CHECK(c3.agraffeShare > 0.5f && c3.agraffeShare < 1.0f);
    // Bank-Sujbert: the bass has many longitudinal modes in band, each read from a window of resonant pairs (n, n+k)
    NOTE("longitudinal modes: A0 %d, C3 %d, C8 %d", a0.longModes, c3.longModes, c8.longModes);
    CHECK(a0.longModes >= 8 && a0.longModes >= c3.longModes && c8.longModes == 0);
    for (int j = 0; j < a0.longModes; ++j)
    {
        const int k = a0.longK[j], n0 = a0.longPair0[j], cnt = a0.longPairCount[j];
        CHECK(cnt >= 1 && cnt <= kLongPairs && n0 + cnt - 1 + k < a0.str[0].modes);
        // the window's middle pair sums (near) to the longitudinal frequency
        const int nm = n0 + cnt / 2;
        const double fs = (a0.str[0].omega[static_cast<size_t>(nm)] + a0.str[0].omega[static_cast<size_t>(nm + k)]) / (2 * 3.14159265);
        const double fL = std::atan2(a0.longSin[j], a0.longCos[j]) * 48000.0 / (2 * 3.14159265);
        CHECK(std::abs(fs - fL) < 0.15 * fL);
    }
    for (int i = 0; i < kNumPlateModes; ++i) CHECK(std::isfinite(d->board.frameIn[i]) && d->board.frameRad[i] >= 0.0f);
}

TEST(damper_at_half_length_spares_even_partials)
{
    auto in = defaultInput();
    in.values[static_cast<size_t>(paramIndexTable()[kDamperPosition])] = 0.5;
    in.values[static_cast<size_t>(paramIndexTable()[kDamperWidth])] = 2.0;
    auto d = std::make_unique<PianoDesign>();
    buildDesign(in, *d);
    const StringBank& b = d->keys[48 - 21].str[0];
    CHECK(b.sigmaDamp[1] < 0.02f * b.sigmaDamp[0]); // partial 2 has a node at 1/2
    CHECK(b.sigmaDamp[3] < 0.02f * b.sigmaDamp[2]);
    CHECK(b.sigmaDamp[2] > 0.5f * b.sigmaDamp[0]);
}

TEST(strike_point_nodes)
{
    auto in = defaultInput();
    in.values[static_cast<size_t>(paramIndexTable()[kStrikePoint])] = 0.25;
    in.values[static_cast<size_t>(paramIndexTable()[kStrikeTilt])] = 0.0;
    in.values[static_cast<size_t>(paramIndexTable()[kContactWidth])] = 0.0;
    in.values[static_cast<size_t>(paramIndexTable()[kFlattening])] = 0.0;
    auto d = std::make_unique<PianoDesign>();
    buildDesign(in, *d);
    const StringBank& b = d->keys[44].str[0]; // strike tilt is centred on key 44
    CHECK(std::abs(b.in[3]) < 1e-3f * std::abs(b.in[0])); // partial 4 has a node at 1/4
    CHECK(std::abs(b.in[7]) < 1e-3f * std::abs(b.in[0]));
}

TEST(prepared_mass_detunes_partials)
{
    auto in = defaultInput();
    in.keymaps[kMapPrep].assign(128, 0.0f);
    in.keymaps[kMapPrep][60] = 1.0f;
    auto d = std::make_unique<PianoDesign>();
    buildDesign(in, *d);
    auto ref = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *ref);
    const auto& p = d->keys[60 - 21].str[0];
    const auto& r = ref->keys[60 - 21].str[0];
    CHECK(p.omega[0] < r.omega[0] * 0.999f);
    CHECK(d->keys[60 - 21].prepAmount > 0.0f && ref->keys[60 - 21].prepAmount == 0.0f);
    CHECK(d->keys[62 - 21].str[0].omega[0] == ref->keys[62 - 21].str[0].omega[0]);
}

TEST(bass_inharmonicity_rises_below_the_minimum)
{
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    const double bA0 = d->keys[0].B, bC2 = d->keys[36 - 21].B;
    NOTE("B A0 %.2e, C2 %.2e", bA0, bC2);
    // measured on concert grands: ~2e-4 at A0, a minimum of ~5e-5..1e-4 around C2..F2 (the winding's own stiffness)
    CHECK(bA0 > 1.2e-4 && bA0 < 4e-4);
    CHECK(bA0 > 2.0 * bC2);
    auto in = defaultInput();
    in.values[static_cast<size_t>(paramIndexTable()[kWrapStiffness])] = 0.0;
    auto ideal = std::make_unique<PianoDesign>();
    buildDesign(in, *ideal);
    CHECK(ideal->keys[0].B < 0.6 * bA0); // core-only stiffness: the old, too harmonic bass
}

TEST(partial_irregularity_tilts_and_scatters_partials)
{
    auto in = defaultInput();
    in.values[static_cast<size_t>(paramIndexTable()[kPartialIrregularity])] = 0.0;
    auto plain = std::make_unique<PianoDesign>();
    buildDesign(in, *plain);
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    // off: the horizontal polarization is the vertical series times a constant split and radiates through the pin only
    const StringBank& p = plain->keys[0].str[0];
    const double split = p.omega[static_cast<size_t>(p.stride)] / p.omega[0];
    int tilted = 0, scattered = 0;
    for (int n = 1; n < 30; ++n)
    {
        CHECK_NEAR(p.omega[static_cast<size_t>(p.stride + n)] / p.omega[static_cast<size_t>(n)], split, 1e-6);
        const StringBank& b = d->keys[0].str[0];
        // on: a single A0 string's polarization pairs are tilted (both reach the bridge) and off the ideal series
        const double r = std::abs(b.out[static_cast<size_t>(b.stride + n)] / b.out[static_cast<size_t>(n)]);
        const double r0 = std::abs(p.out[static_cast<size_t>(p.stride + n)] / p.out[static_cast<size_t>(n)]);
        tilted += std::abs(r - r0) > 0.1 ? 1 : 0;
        scattered += std::abs(tu_cents(b.omega[static_cast<size_t>(n)], p.omega[static_cast<size_t>(n)])) > 0.5 ? 1 : 0;
    }
    NOTE("A0 partials 2-30: %d with a tilted polarization pair, %d detuned by > 0.5 cent", tilted, scattered);
    CHECK(tilted >= 5 && scattered >= 10);
    // the first partial of a mid-register key stays on its tuning target
    CHECK(std::abs(tu_cents(d->keys[69 - 21].str[0].omega[0], plain->keys[69 - 21].str[0].omega[0])) < 0.4);
}

TEST(sympathetic_drive_sees_the_loaded_bridge)
{
    // By reciprocity the open strings must be driven through the same (stiffened, mass-loaded) bridge admittance
    // their own losses see: well below the bare moving-boundary gain, and falling with frequency.
    auto d = std::make_unique<PianoDesign>();
    buildDesign(defaultInput(), *d);
    const KeyDesign& k = d->keys[60 - 21];
    auto rel = [&](int n) {
        const double kn = (n + 1) * 3.14159265358979;
        const double bare = 2.0 / (kn * k.str[0].omega[static_cast<size_t>(n)] * 48000.0);
        return std::abs(k.symp.in[static_cast<size_t>(n)]) / bare;
    };
    NOTE("C4 sympathetic drive vs bare plate: partial 1 %.3f, 4 %.3f, 12 %.3f", rel(0), rel(3), rel(11));
    CHECK(rel(0) < 0.3 && rel(0) > 0.01); // kBridgeLossScale (0.25) x mass loading^2

    CHECK(rel(11) < rel(0));
}

TEST(longer_strings_are_more_harmonic)
{
    auto in = defaultInput();
    auto d1 = std::make_unique<PianoDesign>();
    buildDesign(in, *d1);
    in.values[static_cast<size_t>(paramIndexTable()[kLengthScale])] = 4.0;
    auto d4 = std::make_unique<PianoDesign>();
    buildDesign(in, *d4);
    // B ~ 1/L^4 at constant pitch and gauge
    const double ratio = d1->keys[60].B / d4->keys[60].B;
    CHECK_MSG(std::abs(ratio - 256.0) / 256.0 < 0.05, "B ratio %g", ratio);
}
