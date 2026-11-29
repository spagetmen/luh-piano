// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/model/MidiMap.hpp"

#include <cstdlib>

namespace sim {

MidiMap defaultMidiMap(const PluginDescriptor& d)
{
    MidiMap m;
    m.fill(-1);
    for (size_t i = 0; i < d.params.size(); ++i)
    {
        const int cc = d.params.at(i).midiCC;
        if (cc >= 0 && cc < 128) m[static_cast<size_t>(cc)] = static_cast<int>(i);
    }
    return m;
}

MidiMap decodeMidiMap(const PluginDescriptor& d, std::string_view text)
{
    if (text.empty()) return defaultMidiMap(d);
    MidiMap m;
    m.fill(-1);
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = text.find(';', pos);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view entry = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t eq = entry.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string num(entry.substr(0, eq));
        char* e = nullptr;
        const long cc = std::strtol(num.c_str(), &e, 10);
        if (e == num.c_str() || cc < 0 || cc > 127) continue;
        const int idx = d.params.indexOfKey(entry.substr(eq + 1));
        if (idx >= 0) m[static_cast<size_t>(cc)] = idx;
    }
    return m;
}

std::string encodeMidiMap(const PluginDescriptor& d, const MidiMap& map)
{
    if (map == defaultMidiMap(d)) return {};
    std::string s;
    for (int cc = 0; cc < 128; ++cc)
    {
        const int idx = map[static_cast<size_t>(cc)];
        if (idx < 0 || idx >= static_cast<int>(d.params.size())) continue;
        if (!s.empty()) s += ';';
        s += std::to_string(cc) + "=" + d.params.at(static_cast<size_t>(idx)).key;
    }
    return s.empty() ? std::string("none") : s;
}

const char* midiControllerName(int cc)
{
    switch (cc)
    {
        case 1: return "Mod wheel";
        case 2: return "Breath";
        case 4: return "Foot controller";
        case 7: return "Volume";
        case 10: return "Pan";
        case 11: return "Expression";
        case 64: return "Sustain pedal";
        case 66: return "Sostenuto pedal";
        case 67: return "Soft pedal";
        case 71: return "Resonance";
        case 74: return "Brightness";
        default: return "";
    }
}

} // namespace sim
