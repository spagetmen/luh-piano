// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - small IBStream / attribute helpers.
#pragma once

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstattributes.h"

#include <string>
#include <string_view>

namespace sim::vst3 {

inline bool readStream(Steinberg::IBStream* s, std::string& out)
{
    out.clear();
    char buf[4096];
    for (;;)
    {
        Steinberg::int32 got = 0;
        if (s->read(buf, sizeof buf, &got) != Steinberg::kResultOk && got <= 0) break;
        if (got <= 0) break;
        out.append(buf, static_cast<size_t>(got));
        if (got < static_cast<Steinberg::int32>(sizeof buf)) break;
    }
    return !out.empty();
}

inline bool writeStream(Steinberg::IBStream* s, const std::string& text)
{
    Steinberg::int32 written = 0;
    return s->write(const_cast<char*>(text.data()), static_cast<Steinberg::int32>(text.size()), &written) == Steinberg::kResultOk
           && written == static_cast<Steinberg::int32>(text.size());
}

inline void setBinaryString(Steinberg::Vst::IAttributeList* a, const char* id, std::string_view v)
{
    a->setBinary(id, v.data(), static_cast<Steinberg::uint32>(v.size()));
}

inline bool getBinaryString(Steinberg::Vst::IAttributeList* a, const char* id, std::string& out)
{
    const void* data = nullptr;
    Steinberg::uint32 size = 0;
    if (a->getBinary(id, data, size) != Steinberg::kResultOk) return false;
    out.assign(static_cast<const char*>(data), size);
    return true;
}

} // namespace sim::vst3
