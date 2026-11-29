// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "sim/model/StateCodec.hpp"

#include <cstdio>
#include <cstdlib>

namespace sim {

namespace {

std::string escape(std::string_view s)
{
    std::string r;
    r.reserve(s.size());
    for (char c : s)
    {
        if (c == '\\') r += "\\\\";
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else r += c;
    }
    return r;
}

std::string unescape(std::string_view s)
{
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            const char n = s[++i];
            r += n == 'n' ? '\n' : n == 'r' ? '\r' : n;
        }
        else
            r += s[i];
    }
    return r;
}

} // namespace

std::string encodeState(const PluginDescriptor& d, const StateData& s)
{
    std::string out = "sim-state 1\n";
    out += "engine " + escape(d.name) + "\n";
    out += "preset " + escape(s.presetName) + "\n";
    char buf[64];
    for (size_t i = 0; i < d.params.size() && i < s.values.size(); ++i)
    {
        // shortest text that round-trips exactly ("1.9", not "1.8999999999999999")
        for (int prec = 15; prec <= 17; ++prec)
        {
            std::snprintf(buf, sizeof buf, "%.*g", prec, s.values[i]);
            if (std::strtod(buf, nullptr) == s.values[i]) break;
        }
        out += "p " + d.params.at(i).key + " " + buf + "\n";
    }
    for (const auto& [k, v] : s.properties)
        if (!v.empty()) out += "x " + k + " " + escape(v) + "\n";
    return out;
}

bool decodeState(const PluginDescriptor& d, std::string_view text, StateData& out)
{
    out.values = d.params.defaults();
    out.properties.clear();
    out.presetName.clear();
    // "ase-state" is the header written by builds from before the project was renamed: still read
    if (text.substr(0, 10) != "sim-state " && text.substr(0, 10) != "ase-state ") return false;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.size() < 2) continue;
        if (line.substr(0, 7) == "preset ")
        {
            out.presetName = unescape(line.substr(7));
            continue;
        }
        const char tag = line[0];
        if ((tag != 'p' && tag != 'x') || line[1] != ' ') continue;
        line.remove_prefix(2);
        const size_t sp = line.find(' ');
        const std::string_view key = line.substr(0, sp);
        const std::string_view val = sp == std::string_view::npos ? std::string_view() : line.substr(sp + 1);
        if (tag == 'p')
        {
            const int i = d.params.indexOfKey(key);
            if (i < 0) continue;
            const std::string v(val);
            char* e = nullptr;
            const double x = std::strtod(v.c_str(), &e);
            if (e != v.c_str()) out.values[static_cast<size_t>(i)] = clampPlain(d.params.at(static_cast<size_t>(i)), x);
        }
        else if (d.findProperty(key))
            out.properties.emplace_back(std::string(key), unescape(val));
    }
    return true;
}

} // namespace sim
