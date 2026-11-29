// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Minimal Standard MIDI File reader shared by the command-line tools (not part of the engine or any adapter).
// Format 0/1, PPQ time base, tempo map applied. Notes carry velocity 0..1; controllers value 0..1.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace sim::tools {

struct MidiNote
{
    double start, dur;
    int key;
    float vel;
};

struct MidiCc
{
    double t;
    int cc;
    float value;
};

inline bool readMidiFile(const std::string& path, std::vector<MidiNote>& notes, std::vector<MidiCc>& ccs)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto be32 = [&](size_t p) { return (uint32_t(b[p]) << 24) | (uint32_t(b[p + 1]) << 16) | (uint32_t(b[p + 2]) << 8) | b[p + 3]; };
    if (b.size() < 14 || std::memcmp(b.data(), "MThd", 4) != 0) return false;
    const int division = (b[12] << 8) | b[13];
    if (division & 0x8000) return false; // SMPTE time base not supported
    struct Raw
    {
        uint64_t tick;
        uint8_t status, d1, d2;
        uint32_t tempo;
    };
    std::vector<Raw> raw;
    size_t p = 8 + be32(4);
    while (p + 8 <= b.size())
    {
        const size_t len = be32(p + 4), start = p + 8, end = std::min(b.size(), start + len);
        if (std::memcmp(&b[p], "MTrk", 4) == 0)
        {
            size_t q = start;
            uint64_t tick = 0;
            uint8_t running = 0;
            auto vlq = [&]() {
                uint32_t v = 0;
                while (q < end)
                {
                    const uint8_t c = b[q++];
                    v = (v << 7) | (c & 0x7fu);
                    if (!(c & 0x80)) break;
                }
                return v;
            };
            while (q < end)
            {
                tick += vlq();
                if (q >= end) break;
                uint8_t st = b[q];
                if (st == 0xff)
                {
                    if (q + 2 > end) break;
                    const uint8_t type = b[q + 1];
                    q += 2;
                    const uint32_t l = vlq();
                    if (type == 0x51 && l == 3 && q + 3 <= end)
                        raw.push_back({tick, 0xff, 0, 0, (uint32_t(b[q]) << 16) | (uint32_t(b[q + 1]) << 8) | b[q + 2]});
                    q += l;
                    if (type == 0x2f) break;
                    continue;
                }
                if (st == 0xf0 || st == 0xf7)
                {
                    ++q;
                    q += vlq();
                    continue;
                }
                if (st & 0x80)
                {
                    ++q;
                    running = st;
                }
                else
                    st = running;
                const int hi = st & 0xf0;
                const size_t n = (hi == 0xc0 || hi == 0xd0) ? 1 : 2;
                if (q + n > end) break;
                const uint8_t d1 = b[q], d2 = n > 1 ? b[q + 1] : 0;
                q += n;
                raw.push_back({tick, st, d1, d2, 0});
            }
        }
        p = start + len;
    }
    std::stable_sort(raw.begin(), raw.end(), [](const Raw& a, const Raw& c) { return a.tick < c.tick; });
    double sec = 0.0, usPerQ = 500000.0;
    uint64_t lastTick = 0;
    std::vector<int> open(128, -1);
    auto close = [&](int key) {
        if (open[size_t(key)] < 0) return;
        MidiNote& n = notes[size_t(open[size_t(key)])];
        n.dur = std::max(0.0, sec - n.start);
        open[size_t(key)] = -1;
    };
    for (const auto& r : raw)
    {
        sec += double(r.tick - lastTick) * usPerQ * 1e-6 / division;
        lastTick = r.tick;
        const int hi = r.status & 0xf0;
        if (r.status == 0xff) usPerQ = r.tempo;
        else if (hi == 0x90 && r.d2 > 0)
        {
            close(r.d1 & 0x7f);
            open[r.d1 & 0x7f] = static_cast<int>(notes.size());
            notes.push_back({sec, 0.0, r.d1 & 0x7f, r.d2 / 127.0f});
        }
        else if (hi == 0x80 || hi == 0x90)
            close(r.d1 & 0x7f);
        else if (hi == 0xb0)
            ccs.push_back({sec, r.d1, r.d2 / 127.0f});
    }
    for (int k = 0; k < 128; ++k) close(k);
    std::stable_sort(notes.begin(), notes.end(), [](const MidiNote& a, const MidiNote& c) { return a.start < c.start; });
    return true;
}

} // namespace sim::tools
