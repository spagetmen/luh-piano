// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// GUI - vector-drawn widgets (no bitmaps, zoom independent).
#pragma once

#include "Theme.hpp"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/controls/ccontrol.h"
#include "vstgui/lib/controls/cknob.h"
#include "vstgui/lib/controls/coptionmenu.h"
#include "vstgui/lib/controls/ctextedit.h"
#include "vstgui/lib/cview.h"

#include <functional>
#include <string>
#include <vector>

namespace sim::gui {

using namespace VSTGUI;

using ValueFormatter = std::function<std::string(float normalized)>;
using ValueParser = std::function<bool(const std::string& text, float& normalized)>;
using HoverCallback = std::function<void(const std::string& text)>;

void roundRect(CDrawContext* c, const CRect& r, double radius, CDrawContext::PathDrawMode mode);

/** Rotary knob drawn as an arc; vertical drag (Shift = fine), wheel, double-click = default. */
class ArcKnob : public CKnobBase
{
public:
    ArcKnob(const CRect& size, IControlListener* listener, int32_t tag, const CColor& color);
    void draw(CDrawContext* context) override;
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override;
    void onMouseEnterEvent(MouseEnterEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;
    void setFormatter(ValueFormatter f) { formatter_ = std::move(f); }
    void setBipolar(bool b) { bipolar_ = b; }
    void setHover(HoverCallback cb, std::string help) { hoverCb_ = std::move(cb); help_ = std::move(help); }
    CLASS_METHODS(ArcKnob, CKnobBase)

private:
    CColor color_;
    ValueFormatter formatter_;
    HoverCallback hoverCb_;
    std::string help_;
    bool hover_ = false;
    bool bipolar_ = false;
};

/** Value field in physical units that is also a horizontal slider: drag left/right to change the value
 *  (Ctrl = precision), double-click to type a value, Shift-click to reset to the default. `boxed` draws it as
 *  a filled field with a value bar (mixer-strip style). */
class ValueField : public CTextEdit
{
public:
    ValueField(const CRect& size, IControlListener* listener, int32_t tag, ValueFormatter fmt, ValueParser parse);
    void refresh();
    void setValue(float val) override;
    void draw(CDrawContext* context) override;
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override;
    CMouseEventResult onMouseMoved(CPoint& where, const CButtonState& buttons) override;
    CMouseEventResult onMouseUp(CPoint& where, const CButtonState& buttons) override;
    CMouseEventResult onMouseCancel() override;
    void onMouseEnterEvent(MouseEnterEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;
    void setBoxed(bool b, const CColor& accent, bool bipolar)
    {
        boxed_ = b;
        accent_ = accent;
        bipolar_ = bipolar;
        setHoriAlign(b ? kCenterText : getHoriAlign());
        invalid();
    }
    void setHover(HoverCallback cb) { hoverCb_ = std::move(cb); }
    CLASS_METHODS(ValueField, CTextEdit)

private:
    ValueFormatter fmt_;
    ValueParser parse_;
    HoverCallback hoverCb_;
    bool dragging_ = false, moved_ = false, hover_ = false;
    bool boxed_ = false, bipolar_ = false;
    CColor accent_ {};
    double lastX_ = 0.0, dragValue_ = 0.0;
};

/** Two-state pill button. */
class ToggleButton : public CControl
{
public:
    ToggleButton(const CRect& size, IControlListener* listener, int32_t tag, const std::string& label, const CColor& color);
    void draw(CDrawContext* context) override;
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override;
    void onMouseEnterEvent(MouseEnterEvent& e) override;
    void setHover(HoverCallback cb, std::string help) { hoverCb_ = std::move(cb); help_ = std::move(help); }
    CLASS_METHODS(ToggleButton, CControl)

private:
    std::string label_;
    CColor color_;
    HoverCallback hoverCb_;
    std::string help_;
};

/** Momentary push button invoking a callback. */
class ActionButton : public CControl
{
public:
    ActionButton(const CRect& size, const std::string& label, std::function<void()> action);
    void draw(CDrawContext* context) override;
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override;
    CMouseEventResult onMouseUp(CPoint& where, const CButtonState& buttons) override;
    void onMouseEnterEvent(MouseEnterEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;
    void setHover(HoverCallback cb, std::string help)
    {
        hoverCb_ = std::move(cb);
        help_ = std::move(help);
    }
    void setLabel(const std::string& l)
    {
        label_ = l;
        invalid();
    }
    void setHighlighted(bool h)
    {
        highlighted_ = h;
        invalid();
    }
    CLASS_METHODS(ActionButton, CControl)

private:
    std::string label_;
    std::function<void()> action_;
    HoverCallback hoverCb_;
    std::string help_;
    bool pressed_ = false;
    bool highlighted_ = false;
    bool hover_ = false;
};

/** Text link (optionally led by a small heart): dim until hovered, then accent-coloured and underlined. */
class LinkButton : public CControl
{
public:
    LinkButton(const CRect& size, const std::string& label, std::function<void()> action, bool heart = false, CHoriTxtAlign align = kRightText);
    void draw(CDrawContext* context) override;
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override;
    CMouseEventResult onMouseUp(CPoint& where, const CButtonState& buttons) override;
    void onMouseEnterEvent(MouseEnterEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;
    void setHover(HoverCallback cb, std::string help)
    {
        hoverCb_ = std::move(cb);
        help_ = std::move(help);
    }
    CLASS_METHODS(LinkButton, CControl)

private:
    std::string label_;
    std::function<void()> action_;
    HoverCallback hoverCb_;
    std::string help_;
    bool heart_, hover_ = false;
    CHoriTxtAlign align_;
};

/** Flat drop-down. `macro` draws a diamond marker (menus that set several parameters). */
class FlatMenu : public COptionMenu
{
public:
    FlatMenu(const CRect& size, IControlListener* listener, int32_t tag, bool macro = false);
    void draw(CDrawContext* context) override;
    void onMouseEnterEvent(MouseEnterEvent& e) override;
    void setHover(HoverCallback cb, std::string help) { hoverCb_ = std::move(cb); help_ = std::move(help); }
    CLASS_METHODS(FlatMenu, COptionMenu)

private:
    bool macro_;
    HoverCallback hoverCb_;
    std::string help_;
};

/** Rounded section panel with a title. */
class SectionPanel : public CView
{
public:
    SectionPanel(const CRect& size, const std::string& title, const CColor& titleColor);
    void draw(CDrawContext* context) override;

private:
    std::string title_;
    CColor titleColor_;
};

/** Static text. */
class Label : public CView
{
public:
    Label(const CRect& size, const std::string& text, const CColor& color = theme::textDim, CHoriTxtAlign align = kCenterText, bool bold = false,
          double fontSize = 10.0);
    void draw(CDrawContext* context) override;
    void setText(const std::string& t)
    {
        if (t != text_)
        {
            text_ = t;
            invalid();
        }
    }
    void setColor(const CColor& c)
    {
        color_ = c;
        invalid();
    }

private:
    std::string text_;
    CColor color_;
    CHoriTxtAlign align_;
    bool bold_;
    double size_;
};

/** Telemetry read-out: caption + value. */
class Readout : public CView
{
public:
    Readout(const CRect& size, const std::string& caption, const CColor& color);
    void draw(CDrawContext* context) override;
    void setValue(const std::string& v)
    {
        if (v != value_)
        {
            value_ = v;
            invalid();
        }
    }

private:
    std::string caption_, value_;
    CColor color_;
};

/** Horizontal peak meter fed with linear amplitude at UI rate. */
class PeakMeter : public CView
{
public:
    explicit PeakMeter(const CRect& size);
    void draw(CDrawContext* context) override;
    void push(float peak);

private:
    float level_ = 0.0f, hold_ = 0.0f;
    int holdTicks_ = 0;
};

/** Page tabs. */
class TabBar : public CView
{
public:
    TabBar(const CRect& size, std::vector<std::string> titles, std::function<void(int)> onSelect);
    void draw(CDrawContext* context) override;
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override;
    void setCurrent(int i)
    {
        current_ = i;
        invalid();
    }

private:
    int hit(const CPoint& p) const;
    std::vector<std::string> titles_;
    std::vector<double> edges_;
    std::function<void(int)> onSelect_;
    int current_ = 0;
};

/** Full-window help card; click to dismiss. */
class HelpOverlay : public CView
{
public:
    HelpOverlay(const CRect& r, std::vector<std::string> lines);
    void draw(CDrawContext* c) override;
    CMouseEventResult onMouseDown(CPoint&, const CButtonState&) override;

private:
    std::vector<std::string> lines_;
};

} // namespace sim::gui
