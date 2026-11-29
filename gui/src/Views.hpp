// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// GUI - custom views referenced by id from the descriptor layout.
//
// Each view binds to parameters by their stable *keys* (e.g. "mic1.x") or to descriptor properties,
// never to engine headers. Missing keys simply disable the corresponding interaction, so a different
// engine can reuse a view as long as it follows the same key convention.
#pragma once

#include "Widgets.hpp"

#include "sim/model/Descriptor.hpp"
#include "sim/model/Telemetry.hpp"

#include <string>
#include <string_view>

namespace VSTGUI {
class CFrame;
}

namespace sim::gui {

/** What a custom view may do; implemented by the editor. */
class ViewContext
{
public:
    virtual ~ViewContext() = default;
    virtual const PluginDescriptor& descriptor() const = 0;
    virtual const ParamSpec* spec(std::string_view key) const = 0;
    virtual double plain(std::string_view key, double fallback) const = 0;
    virtual void begin(std::string_view key) = 0;
    virtual void perform(std::string_view key, double plain) = 0;
    virtual void end(std::string_view key) = 0;
    virtual std::string property(std::string_view key) const = 0;
    virtual void setProperty(std::string_view key, std::string_view value) = 0;
    virtual void playNote(int note, float velocity, bool on) = 0;
    virtual const TelemetryFrame* telemetry() const = 0;
    virtual void status(const std::string& text) = 0;
    virtual VSTGUI::CFrame* hostFrame() const = 0;
};

/** Base for custom views: refreshed by the editor when parameters, properties or telemetry change. */
class CustomView : public CView
{
public:
    CustomView(const CRect& r, ViewContext& ctx) : CView(r), ctx_(ctx) {}
    virtual void refresh() { invalid(); }
    virtual void onTelemetry() {}
    virtual bool wantsTelemetry() const { return false; }

protected:
    ViewContext& ctx_;
};

/** Factory: returns nullptr for unknown ids (the layout item is then skipped). */
CustomView* createCustomView(const std::string& id, const CRect& r, ViewContext& ctx);

} // namespace sim::gui
