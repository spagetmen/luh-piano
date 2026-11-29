// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Tests of the format-neutral model layer (params, descriptor, state).
#include "TestFramework.hpp"

#include "sim/dsp/Factory.hpp"
#include "sim/model/StateCodec.hpp"

using namespace sim;

TEST(descriptor_is_consistent)
{
    const auto& d = dsp::pianoDescriptor();
    const auto problems = validate(d);
    for (const auto& p : problems) NOTE("%s", p.c_str());
    CHECK(problems.empty());
    CHECK(d.params.size() > 150);
    CHECK(!d.presets.empty());
    CHECK(d.layout.pages.size() >= 6);
}

TEST(param_normalized_roundtrip_all)
{
    const auto& reg = dsp::pianoDescriptor().params;
    for (size_t i = 0; i < reg.size(); ++i)
    {
        const ParamSpec& p = reg.at(i);
        for (double n : {0.0, 0.13, 0.5, 0.77, 1.0})
        {
            const double plain = toPlain(p, n);
            CHECK_MSG(plain >= p.minValue - 1e-9 && plain <= p.maxValue + 1e-9, "%s", p.key.c_str());
            const double back = toNormalized(p, plain);
            if (stepCount(p) == 0) CHECK_MSG(std::abs(back - n) < 1e-9, "%s n=%g back=%g", p.key.c_str(), n, back);
        }
        // every formatted value parses back to (nearly) itself
        const double v = p.defaultValue;
        double parsed = 0;
        const std::string s = formatValue(p, v);
        CHECK_MSG(parseValue(p, s, parsed), "%s '%s'", p.key.c_str(), s.c_str());
        if (stepCount(p) != 0) CHECK_MSG(parsed == v, "%s '%s'", p.key.c_str(), s.c_str());
    }
}

TEST(parse_units_and_names)
{
    ParamSpec len;
    len.minValue = 0.1;
    len.maxValue = 4.0;
    len.unit = "m";
    double v = 0;
    CHECK(parseValue(len, "35 cm", v) && std::abs(v - 0.35) < 1e-12);
    CHECK(parseValue(len, "1200mm", v) && std::abs(v - 1.2) < 1e-12);
    CHECK(!parseValue(len, "3 Hz", v));
    ParamSpec gpa;
    gpa.minValue = 0.1;
    gpa.maxValue = 300;
    gpa.unit = "GPa";
    CHECK(parseValue(gpa, "900 MPa", v) && std::abs(v - 0.9) < 1e-12 && v == clampPlain(gpa, 0.9));
    ParamSpec hz;
    hz.minValue = 10;
    hz.maxValue = 20000;
    hz.unit = "Hz";
    CHECK(parseValue(hz, "2 kHz", v) && std::abs(v - 2000) < 1e-9);
    ParamSpec note;
    note.minValue = 21;
    note.maxValue = 108;
    note.curve = ParamCurve::Integer;
    note.display = ParamDisplay::NoteName;
    CHECK(parseValue(note, "C#3", v) && v == 49);
    CHECK(formatValue(note, 69) == "A4");
    ParamSpec list;
    list.curve = ParamCurve::List;
    list.items = {"Equal", "Werckmeister III", "Kirnberger III"};
    list.maxValue = 2;
    CHECK(parseValue(list, "kirn", v) && v == 2);
    CHECK(parseValue(list, "werckmeister iii", v) && v == 1);
    ParamSpec pan;
    pan.minValue = -1;
    pan.maxValue = 1;
    pan.display = ParamDisplay::Pan;
    CHECK(formatValue(pan, -0.3) == "30L" && parseValue(pan, "30L", v) && std::abs(v + 0.3) < 1e-12);
    // continuous param with named points (polar pattern): labels on the points, numbers between them
    ParamSpec pat;
    pat.namedValues = {{1.0, "Omni"}, {0.5, "Cardioid"}, {0.25, "Hypercardioid"}, {0.0, "Figure-8"}};
    CHECK(formatValue(pat, 0.5) == "Cardioid" && formatValue(pat, static_cast<float>(0.25)) == "Hypercardioid");
    CHECK(formatValue(pat, 0.0) == "Figure-8" && formatValue(pat, 0.42) == "0.42");
    CHECK(parseValue(pat, "hyper", v) && v == 0.25 && parseValue(pat, "cardioid", v) && v == 0.5);
    CHECK(parseValue(pat, "0.3", v) && std::abs(v - 0.3) < 1e-12);
    CHECK(namedValueIndex(pat, 0.42) == -1 && namedValueIndex(pat, 1.0) == 0);
}

TEST(state_roundtrip_with_properties)
{
    const auto& d = dsp::pianoDescriptor();
    StateData s;
    s.values = d.params.defaults();
    s.values[3] = d.params.at(3).maxValue;
    s.presetName = "My \\ preset";
    s.properties.push_back({"tuning.scl", "! test\nline two\\with backslash\n"});
    s.properties.push_back({"keymap.detune", "1,2,3"});
    const std::string text = encodeState(d, s);
    StateData r;
    CHECK(decodeState(d, text, r));
    CHECK(r.values == s.values);
    CHECK(r.presetName == s.presetName);
    CHECK(r.properties.size() == 2 && r.properties[0].second == s.properties[0].second);
    // unknown keys are ignored, missing keys keep defaults
    StateData r2;
    CHECK(decodeState(d, "ase-state 1\np does.not.exist 5\np hammer.hardness 2.5\n", r2));
    CHECK(r2.values[static_cast<size_t>(d.params.indexOfKey("hammer.hardness"))] == 2.5);
    CHECK(!decodeState(d, "garbage", r2));
}

TEST(key_curve_codec)
{
    std::vector<float> v(128, 0.0f);
    CHECK(encodeKeyCurve(v, 0.0f).empty());
    v[60] = 12.5f;
    v[127] = -3.0f;
    const auto t = encodeKeyCurve(v, 0.0f);
    const auto back = decodeKeyCurve(t, 0.0f);
    CHECK(back.size() == 128 && back[60] == 12.5f && back[127] == -3.0f && back[0] == 0.0f);
    CHECK(decodeKeyCurve("", 1.0f)[5] == 1.0f);
}

TEST(latest_value_mailbox)
{
    LatestValue<int> lv;
    CHECK(!lv.fetch());
    lv.back() = 5;
    lv.publish();
    lv.back() = 6;
    lv.publish();
    CHECK(lv.fetch() && lv.front() == 6);
    CHECK(!lv.fetch());
}
