// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/model/Param.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace sim {

namespace {

std::string lower(std::string_view s)
{
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::string fmtNumber(double v, int precision)
{
    char buf[64];
    if (std::abs(v) < 1e-9 || (precision >= 0 && std::abs(v) < 0.5 * std::pow(10.0, -precision))) v = 0.0; // no "-0.0"
    if (precision >= 0)
        std::snprintf(buf, sizeof buf, "%.*f", precision, v);
    else
    {
        const double a = std::abs(v);
        if (a == 0.0)
            std::snprintf(buf, sizeof buf, "0");
        else if (a >= 1000.0)
            std::snprintf(buf, sizeof buf, "%.0f", v);
        else if (a >= 100.0)
            std::snprintf(buf, sizeof buf, "%.1f", v);
        else if (a >= 10.0)
            std::snprintf(buf, sizeof buf, "%.2f", v);
        else if (a >= 0.01)
            std::snprintf(buf, sizeof buf, "%.3f", v);
        else
            std::snprintf(buf, sizeof buf, "%.3g", v);
        // strip trailing zeros of a decimal fraction ("1.500" -> "1.5")
        std::string s(buf);
        if (s.find('.') != std::string::npos && s.find('e') == std::string::npos)
        {
            while (!s.empty() && s.back() == '0') s.pop_back();
            if (!s.empty() && s.back() == '.') s.pop_back();
        }
        return s;
    }
    return buf;
}

struct UnitScale
{
    const char* prefix;
    double factor;
};
constexpr UnitScale kPrefixes[] = {{"G", 1e9}, {"M", 1e6}, {"k", 1e3}, {"c", 1e-2}, {"m", 1e-3}, {"u", 1e-6}, {"\xC2\xB5", 1e-6}};
// Base units that may carry an SI prefix. Compound units are listed so "kg/m3" is never read as k + "g/m3".
constexpr const char* kBases[] = {"kg/m3", "N/m", "Pa", "Hz", "m", "s", "g", "N"};

/** Splits a unit into (base, factor-to-base). Returns false if it is not a known base/prefix combination. */
bool splitUnit(std::string_view unit, std::string& base, double& factor)
{
    for (const char* b : kBases)
        if (unit == b)
        {
            base = b;
            factor = 1.0;
            return true;
        }
    for (const auto& p : kPrefixes)
    {
        const size_t pl = std::char_traits<char>::length(p.prefix);
        if (unit.size() > pl && unit.substr(0, pl) == p.prefix)
            for (const char* b : kBases)
                if (unit.substr(pl) == b)
                {
                    base = b;
                    factor = p.factor;
                    return true;
                }
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------------------------
std::string noteName(int midiNote)
{
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int n = ((midiNote % 12) + 12) % 12;
    const int octave = midiNote / 12 - 1 - (midiNote < 0 && midiNote % 12 ? 1 : 0);
    return std::string(names[n]) + std::to_string(octave);
}

bool parseNoteName(std::string_view text, int& midiNote)
{
    text = trim(text);
    if (text.empty()) return false;
    static const int base[] = {9, 11, 0, 2, 4, 5, 7}; // A B C D E F G
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    if (c < 'A' || c > 'G') return false;
    int n = base[c - 'A'];
    size_t i = 1;
    if (i < text.size() && (text[i] == '#' || text[i] == 's'))
    {
        ++n;
        ++i;
    }
    else if (i < text.size() && text[i] == 'b')
    {
        --n;
        ++i;
    }
    if (i >= text.size()) return false;
    const std::string rest(text.substr(i));
    char* end = nullptr;
    const long oct = std::strtol(rest.c_str(), &end, 10);
    if (end == rest.c_str() || *end != '\0') return false;
    midiNote = static_cast<int>((oct + 1) * 12 + n);
    return true;
}

// ---------------------------------------------------------------------------------------------
int stepCount(const ParamSpec& p)
{
    switch (p.curve)
    {
        case ParamCurve::Toggle: return 1;
        case ParamCurve::List: return std::max(0, static_cast<int>(p.items.size()) - 1);
        case ParamCurve::Integer: return static_cast<int>(std::lround(p.maxValue - p.minValue));
        default: return 0;
    }
}

double clampPlain(const ParamSpec& p, double plain)
{
    if (!std::isfinite(plain)) plain = p.defaultValue;
    double lo = p.minValue, hi = p.maxValue;
    if (p.curve == ParamCurve::List)
    {
        lo = 0.0;
        hi = std::max(0.0, static_cast<double>(p.items.size()) - 1.0);
    }
    else if (p.curve == ParamCurve::Toggle)
    {
        lo = 0.0;
        hi = 1.0;
    }
    plain = std::clamp(plain, lo, hi);
    if (p.curve == ParamCurve::List || p.curve == ParamCurve::Toggle || p.curve == ParamCurve::Integer) plain = std::round(plain);
    return plain;
}

double toNormalized(const ParamSpec& p, double plain)
{
    plain = clampPlain(p, plain);
    switch (p.curve)
    {
        case ParamCurve::Linear:
        case ParamCurve::Integer:
            return p.maxValue > p.minValue ? (plain - p.minValue) / (p.maxValue - p.minValue) : 0.0;
        case ParamCurve::Log:
            return std::log(plain / p.minValue) / std::log(p.maxValue / p.minValue);
        case ParamCurve::Power:
        {
            const double t = (plain - p.minValue) / (p.maxValue - p.minValue);
            return std::pow(std::max(t, 0.0), 1.0 / p.shape);
        }
        case ParamCurve::List:
        {
            const int steps = stepCount(p);
            return steps > 0 ? plain / steps : 0.0;
        }
        case ParamCurve::Toggle: return plain;
    }
    return 0.0;
}

double toPlain(const ParamSpec& p, double n)
{
    n = std::clamp(std::isfinite(n) ? n : 0.0, 0.0, 1.0);
    switch (p.curve)
    {
        case ParamCurve::Linear: return p.minValue + n * (p.maxValue - p.minValue);
        case ParamCurve::Integer: return std::round(p.minValue + n * (p.maxValue - p.minValue));
        case ParamCurve::Log: return p.minValue * std::pow(p.maxValue / p.minValue, n);
        case ParamCurve::Power: return p.minValue + std::pow(n, p.shape) * (p.maxValue - p.minValue);
        case ParamCurve::List: return std::round(n * stepCount(p));
        case ParamCurve::Toggle: return n >= 0.5 ? 1.0 : 0.0;
    }
    return p.minValue;
}

std::string formatValue(const ParamSpec& p, double plain, bool withUnit)
{
    plain = clampPlain(p, plain);
    // a value that is zero up to float round-off of the normalized value (e.g. 2.98e-08 m) displays as 0
    if (std::abs(plain) < 1e-6 * (p.maxValue - p.minValue)) plain = 0.0;
    const auto withU = [&](std::string s) {
        if (withUnit && !p.unit.empty()) s += " " + p.unit;
        return s;
    };
    switch (p.curve)
    {
        case ParamCurve::List:
        {
            const size_t i = static_cast<size_t>(plain);
            return i < p.items.size() ? p.items[i] : std::to_string(i);
        }
        case ParamCurve::Toggle:
            if (p.items.size() == 2) return p.items[plain >= 0.5 ? 1 : 0];
            return plain >= 0.5 ? "On" : "Off";
        default: break;
    }
    if (const int ni = namedValueIndex(p, plain); ni >= 0) return p.namedValues[static_cast<size_t>(ni)].second;
    switch (p.display)
    {
        case ParamDisplay::NoteName: return noteName(static_cast<int>(std::lround(plain)));
        case ParamDisplay::Percent: return fmtNumber(plain * 100.0, p.precision < 0 ? 0 : p.precision) + (withUnit ? " %" : "");
        case ParamDisplay::Decibel:
            if (plain <= p.minValue + 1e-9 && p.minValue <= -60.0) return "-inf dB";
            return fmtNumber(plain, p.precision < 0 ? 1 : p.precision) + (withUnit ? " dB" : "");
        case ParamDisplay::Pan:
        {
            const int pct = static_cast<int>(std::lround(plain * 100.0));
            if (pct == 0) return "C";
            return std::to_string(std::abs(pct)) + (pct < 0 ? "L" : "R");
        }
        case ParamDisplay::Number: break;
    }
    return withU(fmtNumber(plain, p.precision));
}

bool parseValue(const ParamSpec& p, std::string_view textIn, double& out)
{
    const std::string_view text = trim(textIn);
    if (text.empty()) return false;
    const std::string low = lower(text);

    if (p.curve == ParamCurve::List)
    {
        for (size_t i = 0; i < p.items.size(); ++i)
            if (lower(p.items[i]) == low)
            {
                out = static_cast<double>(i);
                return true;
            }
        for (size_t i = 0; i < p.items.size(); ++i)
            if (lower(p.items[i]).rfind(low, 0) == 0)
            {
                out = static_cast<double>(i);
                return true;
            }
        char* end = nullptr;
        const long idx = std::strtol(low.c_str(), &end, 10);
        if (end != low.c_str() && *end == '\0' && idx >= 0 && idx < static_cast<long>(p.items.size()))
        {
            out = static_cast<double>(idx);
            return true;
        }
        return false;
    }
    if (p.curve == ParamCurve::Toggle)
    {
        if (p.items.size() == 2)
            for (int i = 0; i < 2; ++i)
                if (lower(p.items[static_cast<size_t>(i)]) == low)
                {
                    out = i;
                    return true;
                }
        if (low == "on" || low == "true" || low == "yes" || low == "1") { out = 1.0; return true; }
        if (low == "off" || low == "false" || low == "no" || low == "0") { out = 0.0; return true; }
        return false;
    }
    if (!p.namedValues.empty())
    {
        for (int pass = 0; pass < 2; ++pass) // exact label first, then prefix
            for (const auto& [v, name] : p.namedValues)
                if (pass == 0 ? lower(name) == low : lower(name).rfind(low, 0) == 0)
                {
                    out = clampPlain(p, v);
                    return true;
                }
    }
    if (p.display == ParamDisplay::NoteName)
    {
        int note = 0;
        if (parseNoteName(text, note))
        {
            out = clampPlain(p, note);
            return true;
        }
    }
    if (p.display == ParamDisplay::Pan)
    {
        if (low == "c" || low == "center" || low == "centre") { out = 0.0; return true; }
        const char last = low.back();
        if (last == 'l' || last == 'r')
        {
            const double v = std::atof(low.substr(0, low.size() - 1).c_str()) / 100.0;
            out = clampPlain(p, last == 'l' ? -v : v);
            return true;
        }
    }
    if (p.display == ParamDisplay::Decibel && (low == "-inf" || low == "-inf db"))
    {
        out = p.minValue;
        return true;
    }

    // number + optional unit
    const std::string s(text);
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return false;
    std::string_view unit = trim(std::string_view(end));
    if (p.display == ParamDisplay::Percent)
    {
        if (unit == "%" || (unit.empty() && std::abs(v) > 1.0)) v /= 100.0;
        out = clampPlain(p, v);
        return true;
    }
    if (!unit.empty() && unit != p.unit && !(p.display == ParamDisplay::Decibel && lower(unit) == "db"))
    {
        std::string baseIn, baseSpec;
        double fIn = 1.0, fSpec = 1.0;
        if (!splitUnit(unit, baseIn, fIn) || !splitUnit(p.unit, baseSpec, fSpec) || baseIn != baseSpec) return false;
        v = v * fIn / fSpec;
    }
    out = clampPlain(p, v);
    return true;
}

int namedValueIndex(const ParamSpec& p, double plain)
{
    if (p.curve == ParamCurve::List || p.curve == ParamCurve::Toggle) return -1;
    // tolerance: float round-off of the normalized value hosts store
    const double tol = 1e-5 * std::max(p.maxValue - p.minValue, 1e-12);
    for (size_t i = 0; i < p.namedValues.size(); ++i)
        if (std::abs(plain - p.namedValues[i].first) <= tol) return static_cast<int>(i);
    return -1;
}

// ---------------------------------------------------------------------------------------------
int ParamRegistry::add(ParamSpec spec)
{
    if (byId_.count(spec.id) || byKey_.count(spec.key)) throw std::logic_error("duplicate parameter id/key: " + spec.key);
    if (spec.shortName.empty()) spec.shortName = spec.name;
    if (spec.curve == ParamCurve::List)
    {
        spec.minValue = 0.0;
        spec.maxValue = static_cast<double>(spec.items.size()) - 1.0;
    }
    if (spec.curve == ParamCurve::Toggle)
    {
        spec.minValue = 0.0;
        spec.maxValue = 1.0;
    }
    spec.defaultValue = clampPlain(spec, spec.defaultValue);
    const int index = static_cast<int>(specs_.size());
    byId_[spec.id] = index;
    byKey_[spec.key] = index;
    specs_.push_back(std::move(spec));
    return index;
}

const ParamSpec* ParamRegistry::find(ParamId id) const
{
    const auto it = byId_.find(id);
    return it == byId_.end() ? nullptr : &specs_[static_cast<size_t>(it->second)];
}

int ParamRegistry::indexOf(ParamId id) const
{
    const auto it = byId_.find(id);
    return it == byId_.end() ? -1 : it->second;
}

const ParamSpec* ParamRegistry::findByKey(std::string_view key) const
{
    const int i = indexOfKey(key);
    return i < 0 ? nullptr : &specs_[static_cast<size_t>(i)];
}

int ParamRegistry::indexOfKey(std::string_view key) const
{
    const auto it = byKey_.find(std::string(key));
    return it == byKey_.end() ? -1 : it->second;
}

std::vector<double> ParamRegistry::defaults() const
{
    std::vector<double> v(specs_.size());
    for (size_t i = 0; i < specs_.size(); ++i) v[i] = specs_[i].defaultValue;
    return v;
}

} // namespace sim
