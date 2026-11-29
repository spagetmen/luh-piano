// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Model - declarative editor layout.
//
// The DSP emits a UiLayout describing *what* to show (pages -> sections -> items) and with which
// intent (knob / menu / toggle / custom view). The GUI decides *how* (geometry, styling, widgets).
// A GUI toolkit swap or a new plugin format never touches this description.
#pragma once

#include "sim/model/Param.hpp"

#include <string>
#include <vector>

namespace sim {

/** Preferred widget. Auto picks from the ParamCurve (List -> menu, Toggle -> switch, else knob). */
enum class Widget : uint8_t
{
    Auto,
    Knob,
    Slider,
    Menu,
    Toggle,
    Value, ///< compact text field only
};

/** Colour role; the GUI maps roles to its theme. */
enum class Accent : uint8_t
{
    Default,
    Hammer,
    String,
    Damper,
    Body,
    Air,
    Tuning,
    Hybrid,
};

/** A GUI-side helper that writes several parameters at once (e.g. "Sitka spruce" sets E_L, E_R, G, rho, eta).
 *  Macros are not parameters: hosts only ever automate the raw physical values. */
struct MacroChoice
{
    std::string name;
    std::string help;
    std::vector<ParamId> params;
    std::vector<double> values; ///< plain values, parallel to params
};

struct MacroSpec
{
    std::string name;
    std::vector<MacroChoice> choices;
};

struct LayoutItem
{
    enum class Kind : uint8_t
    {
        Param,   ///< a parameter control
        Custom,  ///< a custom view identified by `custom` (GUI registry); unknown ids are skipped
        Macro,   ///< macro menu (see MacroSpec)
        Readout, ///< live telemetry value (TelemetrySpec slot)
        Break,   ///< force a new row inside the section
        Meter,   ///< level meter fed by a telemetry slot (linear peak, 1 = full scale)
    };
    Kind kind = Kind::Param;
    ParamId param = 0;
    Widget widget = Widget::Auto;
    std::string label; ///< overrides ParamSpec::shortName when not empty
    std::string custom;
    MacroSpec macro;
    int telemetrySlot = -1;
    int span = 1; ///< width in grid cells
    int rows = 1; ///< height in grid rows (custom views)
    bool caption = true; ///< show the label next to / above the control
};

/** How a section arranges its items. */
enum class SectionStyle : uint8_t
{
    Grid,  ///< cells of knobs / menus / custom views
    Strip, ///< mixer channel: compact rows of caption + value field (drag to change), stretched to the section width
};

/// Pages are laid out on a grid of kPageColumns equal columns; a row of sections always spans the full width.
inline constexpr int kPageColumns = 12;

struct LayoutSection
{
    std::string title;
    Accent accent = Accent::Default;
    int columns = 4; ///< cells of the section's own item grid
    int width = 0;   ///< width in page columns (of kPageColumns); 0 = `columns`
    std::vector<LayoutItem> items;
    std::string help;
    SectionStyle style = SectionStyle::Grid;
    bool newRow = false; ///< start a new row of sections
    int stretch = 0;     ///< unused since the 12-column grid (kept for source compatibility of descriptors)
};

struct LayoutPage
{
    std::string title;
    std::vector<LayoutSection> sections;
};

struct UiLayout
{
    std::vector<LayoutPage> pages;
    /// System settings (performance, resolution, MIDI): shown in the editor's settings panel next to its own
    /// interface preferences and the About page.
    std::vector<LayoutSection> settings;
    std::vector<LayoutItem> header; ///< always visible strip (global controls, readouts)
    LayoutItem footer;              ///< always visible bottom item, typically a custom keyboard view
    std::vector<std::string> helpLines;
};

// --- small builders used by descriptor code ------------------------------------------------------
inline LayoutItem item(ParamId id, Widget w = Widget::Auto, std::string label = {})
{
    LayoutItem i;
    i.kind = LayoutItem::Kind::Param;
    i.param = id;
    i.widget = w;
    i.label = std::move(label);
    if (w == Widget::Menu) i.span = 2;
    return i;
}

inline LayoutItem customItem(std::string id, int span, int rows)
{
    LayoutItem i;
    i.kind = LayoutItem::Kind::Custom;
    i.custom = std::move(id);
    i.span = span;
    i.rows = rows;
    return i;
}

inline LayoutItem macroItem(MacroSpec m, int span = 2)
{
    LayoutItem i;
    i.kind = LayoutItem::Kind::Macro;
    i.macro = std::move(m);
    i.span = span;
    return i;
}

inline LayoutItem readoutItem(int slot, std::string label, int span = 1)
{
    LayoutItem i;
    i.kind = LayoutItem::Kind::Readout;
    i.telemetrySlot = slot;
    i.label = std::move(label);
    i.span = span;
    return i;
}

inline LayoutItem meterItem(int slot, int span = 1)
{
    LayoutItem i;
    i.kind = LayoutItem::Kind::Meter;
    i.telemetrySlot = slot;
    i.span = span;
    return i;
}

inline LayoutItem rowBreak()
{
    LayoutItem i;
    i.kind = LayoutItem::Kind::Break;
    i.span = 0;
    return i;
}

} // namespace sim
