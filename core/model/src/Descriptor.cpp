// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/model/Descriptor.hpp"
#include "sim/model/Telemetry.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace sim {

const PropertySpec* PluginDescriptor::findProperty(std::string_view key) const
{
    for (const auto& p : properties)
        if (p.key == key) return &p;
    return nullptr;
}

namespace {
void checkItem(const PluginDescriptor& d, const LayoutItem& it, const std::string& where, std::vector<std::string>& out)
{
    switch (it.kind)
    {
        case LayoutItem::Kind::Param:
            if (!d.params.find(it.param)) out.push_back(where + ": unknown param id " + std::to_string(it.param));
            break;
        case LayoutItem::Kind::Macro:
            for (const auto& c : it.macro.choices)
            {
                if (c.params.size() != c.values.size()) out.push_back(where + ": macro '" + c.name + "' size mismatch");
                for (size_t i = 0; i < c.params.size(); ++i)
                {
                    const ParamSpec* p = d.params.find(c.params[i]);
                    if (!p)
                        out.push_back(where + ": macro '" + c.name + "' unknown param");
                    else if (c.values[i] < p->minValue - 1e-9 || c.values[i] > p->maxValue + 1e-9)
                        out.push_back(where + ": macro '" + c.name + "' value out of range for " + p->key);
                }
            }
            break;
        case LayoutItem::Kind::Readout:
        case LayoutItem::Kind::Meter:
        {
            bool found = false;
            for (const auto& t : d.telemetry) found |= t.slot == it.telemetrySlot;
            if (!found) out.push_back(where + ": readout slot " + std::to_string(it.telemetrySlot) + " undeclared");
            break;
        }
        default: break;
    }
}
} // namespace

std::vector<std::string> validate(const PluginDescriptor& d)
{
    std::vector<std::string> out;
    for (size_t i = 0; i < d.params.size(); ++i)
    {
        const ParamSpec& p = d.params.at(i);
        if (p.key.empty() || p.name.empty()) out.push_back("param " + std::to_string(p.id) + " lacks key or name");
        if (p.curve == ParamCurve::Log && p.minValue <= 0.0) out.push_back(p.key + ": log curve needs min > 0");
        if (p.curve != ParamCurve::List && p.curve != ParamCurve::Toggle && !(p.maxValue > p.minValue))
            out.push_back(p.key + ": empty range");
        if (p.curve == ParamCurve::List && p.items.size() < 2) out.push_back(p.key + ": list needs >= 2 items");
        if (p.defaultValue < p.minValue - 1e-9 || p.defaultValue > p.maxValue + 1e-9) out.push_back(p.key + ": default out of range");
        const double rt = toPlain(p, toNormalized(p, p.defaultValue));
        if (std::abs(rt - p.defaultValue) > 1e-6 * std::max(1.0, std::abs(p.defaultValue)))
            out.push_back(p.key + ": default does not round-trip through normalized");
    }
    std::set<int> slots;
    for (const auto& t : d.telemetry)
    {
        if (t.slot < 0 || t.slot >= TelemetryFrame::kSlots) out.push_back("telemetry slot out of range: " + t.key);
        if (!slots.insert(t.slot).second) out.push_back("telemetry slot reused: " + t.key);
    }
    for (const auto& page : d.layout.pages)
        for (const auto& sec : page.sections)
            for (const auto& it : sec.items) checkItem(d, it, page.title + "/" + sec.title, out);
    for (const auto& page : d.layout.pages)
        for (const auto& sec : page.sections)
            if (sec.width < 0 || sec.width > kPageColumns) out.push_back(page.title + "/" + sec.title + ": width out of range");
    for (const auto& sec : d.layout.settings)
        for (const auto& it : sec.items) checkItem(d, it, "settings/" + sec.title, out);
    for (const auto& it : d.layout.header) checkItem(d, it, "header", out);
    if (!d.midiMapProperty.empty() && !d.findProperty(d.midiMapProperty)) out.push_back("midi map property undeclared: " + d.midiMapProperty);
    for (const auto& pr : d.presets)
    {
        for (const auto& v : pr.values)
        {
            const ParamSpec* p = d.params.findByKey(v.key);
            if (!p)
                out.push_back("preset '" + pr.name + "': unknown key " + v.key);
            else if (v.plain < p->minValue - 1e-9 || v.plain > p->maxValue + 1e-9)
                out.push_back("preset '" + pr.name + "': " + v.key + " out of range");
        }
        for (const auto& x : pr.properties)
            if (!d.findProperty(x.key)) out.push_back("preset '" + pr.name + "': unknown property " + x.key);
    }
    return out;
}

std::vector<double> presetValues(const PluginDescriptor& d, const PresetSpec& preset)
{
    std::vector<double> v = d.params.defaults();
    for (const auto& pv : preset.values)
    {
        const int i = d.params.indexOfKey(pv.key);
        if (i >= 0) v[static_cast<size_t>(i)] = clampPlain(d.params.at(static_cast<size_t>(i)), pv.plain);
    }
    return v;
}

std::vector<float> decodeKeyCurve(std::string_view text, float defaultValue)
{
    std::vector<float> v(TelemetryFrame::kKeys, defaultValue);
    size_t i = 0, pos = 0;
    while (pos < text.size() && i < v.size())
    {
        size_t end = text.find(',', pos);
        if (end == std::string_view::npos) end = text.size();
        const std::string tok(text.substr(pos, end - pos));
        if (!tok.empty())
        {
            char* e = nullptr;
            const double x = std::strtod(tok.c_str(), &e);
            if (e != tok.c_str() && std::isfinite(x)) v[i] = static_cast<float>(x);
        }
        ++i;
        pos = end + 1;
    }
    return v;
}

std::string encodeKeyCurve(const std::vector<float>& values, float defaultValue)
{
    bool allDefault = true;
    for (float x : values) allDefault &= std::abs(x - defaultValue) < 1e-7f;
    if (allDefault) return {};
    std::string s;
    char buf[32];
    for (size_t i = 0; i < values.size(); ++i)
    {
        if (i) s += ',';
        std::snprintf(buf, sizeof buf, "%.5g", static_cast<double>(values[i]));
        s += buf;
    }
    return s;
}

} // namespace sim
