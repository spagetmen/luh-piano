// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/dsp/Tuning.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace sim::dsp {

namespace {
constexpr double kPureFifth = 701.9550008653874; // 1200 log2(3/2)
constexpr double kPythComma = 23.460010384649;   // 12 pure fifths - 7 octaves
constexpr double kSyntComma = 21.506289596715;   // 81/80
constexpr double kSchisma = 1.953720788;         // PC - SC

// circle of fifths from Eb to G#: pitch classes
constexpr int kChain[12] = {3, 10, 5, 0, 7, 2, 9, 4, 11, 6, 1, 8};

double wrapCents(double c)
{
    c = std::fmod(c, 1200.0);
    if (c < 0) c += 1200.0;
    return c;
}
} // namespace

std::array<double, 12> temperamentDeviation(Temperament t, int root)
{
    std::array<double, 12> dev {};
    root = ((root % 12) + 12) % 12;
    if (t == Temperament::Just)
    {
        static const double ratios[12] = {1.0, 16.0 / 15, 9.0 / 8, 6.0 / 5, 5.0 / 4, 4.0 / 3, 45.0 / 32, 3.0 / 2, 8.0 / 5, 5.0 / 3, 9.0 / 5, 15.0 / 8};
        for (int i = 0; i < 12; ++i) dev[static_cast<size_t>((i + root) % 12)] = 1200.0 * std::log2(ratios[i]) - 100.0 * i;
    }
    else
    {
        double narrow[11] {};
        switch (t)
        {
            case Temperament::Equal:
                for (double& n : narrow) n = kPureFifth - 700.0;
                break;
            case Temperament::WerckmeisterIII:
                for (int i : {3, 4, 5, 8}) narrow[i] = kPythComma / 4.0;
                break;
            case Temperament::KirnbergerIII:
                for (int i : {3, 4, 5, 6}) narrow[i] = kSyntComma / 4.0;
                narrow[9] = kSchisma;
                break;
            case Temperament::Vallotti:
                for (int i : {2, 3, 4, 5, 6, 7}) narrow[i] = kPythComma / 6.0;
                break;
            case Temperament::MeantoneQuarterComma:
                for (double& n : narrow) n = kSyntComma / 4.0;
                break;
            default: break; // Pythagorean: all pure
        }
        double pos[12] {};
        pos[0] = 0.0; // C
        for (int i = 3; i < 11; ++i) pos[kChain[i + 1]] = pos[kChain[i]] + kPureFifth - narrow[i];
        for (int i = 2; i >= 0; --i) pos[kChain[i]] = pos[kChain[i + 1]] - (kPureFifth - narrow[i]);
        std::array<double, 12> base {};
        for (int pc = 0; pc < 12; ++pc)
        {
            double d = wrapCents(pos[pc]) - 100.0 * pc;
            if (d > 600.0) d -= 1200.0;
            if (d <= -600.0) d += 1200.0;
            base[static_cast<size_t>(pc)] = d;
        }
        for (int pc = 0; pc < 12; ++pc) dev[static_cast<size_t>(pc)] = base[static_cast<size_t>((pc - root + 12) % 12)];
    }
    const double a = dev[9];
    for (double& d : dev) d -= a;
    return dev;
}

// ---------------------------------------------------------------------------------------------
namespace {

std::vector<std::string_view> scalaLines(std::string_view text)
{
    std::vector<std::string_view> out;
    size_t pos = 0;
    while (pos <= text.size())
    {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] != '!') out.push_back(line);
        if (end == text.size()) break;
        pos = end + 1;
    }
    return out;
}

std::string_view firstToken(std::string_view s)
{
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) ++b;
    size_t e = b;
    while (e < s.size() && s[e] != ' ' && s[e] != '\t') ++e;
    return s.substr(b, e - b);
}

bool toInt(std::string_view s, int& v)
{
    const std::string t(firstToken(s));
    if (t.empty()) return false;
    char* end = nullptr;
    const long x = std::strtol(t.c_str(), &end, 10);
    if (*end != '\0') return false;
    v = static_cast<int>(x);
    return true;
}

} // namespace

bool parseScl(std::string_view text, ScalaTuning& out, std::string* error)
{
    const auto lines = scalaLines(text);
    auto fail = [&](const char* m) {
        if (error) *error = m;
        return false;
    };
    if (lines.size() < 2) return fail("scl: missing description or count");
    int count = 0;
    if (!toInt(lines[1], count) || count < 1 || count > 1024) return fail("scl: bad note count");
    std::vector<double> cents;
    for (size_t i = 2; i < lines.size() && static_cast<int>(cents.size()) < count; ++i)
    {
        const std::string tok(firstToken(lines[i]));
        if (tok.empty()) continue;
        double c = 0.0;
        if (tok.find('.') != std::string::npos)
        {
            char* end = nullptr;
            c = std::strtod(tok.c_str(), &end);
            if (end == tok.c_str()) return fail("scl: bad cents value");
        }
        else
        {
            const size_t slash = tok.find('/');
            char* end = nullptr;
            const double num = std::strtod(tok.c_str(), &end);
            double den = 1.0;
            if (slash != std::string::npos) den = std::strtod(tok.c_str() + slash + 1, nullptr);
            if (!(num > 0.0) || !(den > 0.0)) return fail("scl: bad ratio");
            c = 1200.0 * std::log2(num / den);
        }
        cents.push_back(c);
    }
    if (static_cast<int>(cents.size()) != count) return fail("scl: fewer pitches than declared");
    ScalaTuning t = out;
    t.description = std::string(lines[0]);
    t.cents = std::move(cents);
    out = std::move(t);
    return true;
}

bool parseKbm(std::string_view text, ScalaTuning& out, std::string* error)
{
    auto lines = scalaLines(text);
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](std::string_view l) { return firstToken(l).empty(); }), lines.end());
    auto fail = [&](const char* m) {
        if (error) *error = m;
        return false;
    };
    if (lines.size() < 7) return fail("kbm: header incomplete");
    ScalaTuning t = out;
    if (!toInt(lines[0], t.mapSize) || !toInt(lines[1], t.firstNote) || !toInt(lines[2], t.lastNote) || !toInt(lines[3], t.middleNote)
        || !toInt(lines[4], t.referenceNote))
        return fail("kbm: bad header integer");
    t.referenceFreq = std::strtod(std::string(firstToken(lines[5])).c_str(), nullptr);
    if (!(t.referenceFreq > 0.0)) return fail("kbm: bad reference frequency");
    if (!toInt(lines[6], t.octaveDegree)) return fail("kbm: bad octave degree");
    t.mapping.clear();
    for (size_t i = 7; i < lines.size() && static_cast<int>(t.mapping.size()) < t.mapSize; ++i)
    {
        const std::string_view tok = firstToken(lines[i]);
        int deg = -1;
        if (tok != "x" && tok != "X" && !toInt(tok, deg)) return fail("kbm: bad mapping entry");
        t.mapping.push_back(deg);
    }
    while (static_cast<int>(t.mapping.size()) < t.mapSize) t.mapping.push_back(-1);
    t.hasKbm = true;
    out = std::move(t);
    return true;
}

double ScalaTuning::frequency(int note, double refOverride) const
{
    if (cents.empty()) return 0.0;
    const int n = static_cast<int>(cents.size());
    const double period = cents.back();
    auto degreeCents = [&](int deg) {
        const int o = deg >= 0 ? deg / n : -((-deg + n - 1) / n);
        const int i = deg - o * n;
        return o * period + (i == 0 ? 0.0 : cents[static_cast<size_t>(i - 1)]);
    };
    auto noteCents = [&](int k, bool& ok) -> double {
        ok = true;
        const int d = k - middleNote;
        if (mapSize <= 0) return degreeCents(d);
        if (hasKbm && (k < firstNote || k > lastNote))
        {
            ok = false;
            return 0.0;
        }
        const int o = d >= 0 ? d / mapSize : -((-d + mapSize - 1) / mapSize);
        const int idx = d - o * mapSize;
        const int deg = mapping[static_cast<size_t>(idx)];
        if (deg < 0)
        {
            ok = false;
            return 0.0;
        }
        const double octCents = octaveDegree > 0 ? degreeCents(octaveDegree) : period;
        return o * octCents + degreeCents(deg);
    };
    bool ok = false, refOk = false;
    const double c = noteCents(note, ok);
    const double cr = noteCents(referenceNote, refOk);
    if (!ok) return 0.0;
    const double ref = (!hasKbm && refOverride > 0.0) ? refOverride : referenceFreq;
    return ref * std::pow(2.0, (c - (refOk ? cr : 0.0)) / 1200.0);
}

// ---------------------------------------------------------------------------------------------
std::array<double, 128> computeTuning(const TuningRequest& r, const std::array<double, 128>& Bin)
{
    std::array<double, 128> base {};
    const bool scala = r.scala && r.scala->valid();
    const auto dev = temperamentDeviation(r.temperament, r.root);
    for (int k = 0; k < 128; ++k)
    {
        if (scala)
            base[static_cast<size_t>(k)] = r.scala->frequency(k, r.a4);
        else
            base[static_cast<size_t>(k)] = r.a4 * std::pow(2.0, ((k - 69) + dev[static_cast<size_t>(k % 12)] / 100.0) / 12.0);
    }

    // Inharmonicity per note (extend the edges with the nearest known value).
    std::array<double, 128> B = Bin;
    int firstKnown = -1, lastKnown = -1;
    for (int k = 0; k < 128; ++k)
        if (B[static_cast<size_t>(k)] > 0.0)
        {
            if (firstKnown < 0) firstKnown = k;
            lastKnown = k;
        }
    if (firstKnown >= 0)
        for (int k = 0; k < 128; ++k)
        {
            if (k < firstKnown) B[static_cast<size_t>(k)] = B[static_cast<size_t>(firstKnown)];
            if (k > lastKnown) B[static_cast<size_t>(k)] = B[static_cast<size_t>(lastKnown)];
        }

    // Aural octave stretch: the reference octave C4..B4 keeps the temperament; every other note is tuned
    // so that partial 2q of the lower note beats zero with partial q of the upper note. The resulting
    // ratio between first partials of an octave is
    //   r = 2 sqrt(1 + 4 q^2 B_lo) / sqrt(1 + B_lo) * sqrt(1 + B_hi) / sqrt(1 + q^2 B_hi).
    auto qFor = [&](int lowNote) {
        switch (r.octave)
        {
            case OctaveType::Pure2to1: return 1.0;
            case OctaveType::Wide4to2: return 2.0;
            case OctaveType::Wide6to3: return 3.0;
            case OctaveType::Blend: return lowNote < 48 ? 3.0 : (lowNote < 60 ? 2.0 : 1.0);
        }
        return 1.0;
    };
    auto octaveRatio = [&](int lo) {
        const double q = qFor(lo);
        const double bl = B[static_cast<size_t>(lo)], bh = B[static_cast<size_t>(lo + 12)];
        return 2.0 * std::sqrt(1.0 + 4.0 * q * q * bl) / std::sqrt(1.0 + bl) * std::sqrt(1.0 + bh) / std::sqrt(1.0 + q * q * bh);
    };
    std::array<double, 128> matched = base;
    if (!scala || (r.scala && r.scala->cents.size() == 12 && std::abs(r.scala->cents.back() - 1200.0) < 1e-6))
    {
        for (int k = 72; k < 128; ++k)
            if (base[static_cast<size_t>(k - 12)] > 0 && base[static_cast<size_t>(k)] > 0)
                matched[static_cast<size_t>(k)] = matched[static_cast<size_t>(k - 12)] * octaveRatio(k - 12)
                                                  * (base[static_cast<size_t>(k)] / (2.0 * base[static_cast<size_t>(k - 12)]));
        for (int k = 59; k >= 0; --k)
            if (base[static_cast<size_t>(k + 12)] > 0 && base[static_cast<size_t>(k)] > 0)
                matched[static_cast<size_t>(k)] = matched[static_cast<size_t>(k + 12)] / octaveRatio(k)
                                                  * (2.0 * base[static_cast<size_t>(k)] / base[static_cast<size_t>(k + 12)]);
    }
    std::array<double, 128> out {};
    for (int k = 0; k < 128; ++k)
    {
        const double b = base[static_cast<size_t>(k)];
        if (b <= 0.0) continue;
        const double stretchCents = 1200.0 * std::log2(matched[static_cast<size_t>(k)] / b) * r.stretch;
        const double user = r.detuneCents ? r.detuneCents[k] : 0.0;
        out[static_cast<size_t>(k)] = b * std::pow(2.0, (stretchCents + user) / 1200.0);
    }
    return out;
}

} // namespace sim::dsp
