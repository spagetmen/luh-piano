// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "Widgets.hpp"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/events.h"

#include <algorithm>
#include <cmath>

namespace sim::gui {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

void roundRect(CDrawContext* c, const CRect& r, double radius, CDrawContext::PathDrawMode mode)
{
    if (auto path = owned(c->createGraphicsPath()))
    {
        path->addRoundRect(r, radius);
        c->drawGraphicsPath(path, mode);
    }
    else
        c->drawRect(r, mode == CDrawContext::kPathStroked ? kDrawStroked : kDrawFilled);
}

// ---------------------------------------------------------------------------------------------
ArcKnob::ArcKnob(const CRect& size, IControlListener* listener, int32_t tag, const CColor& color)
: CKnobBase(size, listener, tag, nullptr), color_(color)
{
    setStartAngle(static_cast<float>(3.0 * kPi / 4.0));
    setRangeAngle(static_cast<float>(3.0 * kPi / 2.0));
    setZoomFactor(10.0f); // Shift-drag = 10x finer
    setWantsFocus(true);
}

void ArcKnob::onMouseEnterEvent(MouseEnterEvent& e)
{
    hover_ = true;
    if (hoverCb_) hoverCb_(help_);
    invalid();
    CKnobBase::onMouseEnterEvent(e);
}

void ArcKnob::onMouseExitEvent(MouseExitEvent& e)
{
    hover_ = false;
    invalid();
    CKnobBase::onMouseExitEvent(e);
}

void ArcKnob::draw(CDrawContext* c)
{
    const CRect r = getViewSize();
    const double d = std::min(r.getWidth(), r.getHeight()) - 6.0;
    CRect arcRect(0, 0, d, d);
    arcRect.centerInside(r);
    c->setDrawMode(kAntiAliasing);
    const double v = std::clamp(static_cast<double>(getValueNormalized()), 0.0, 1.0);
    const double a0 = 135.0, sweep = 270.0;
    if (auto path = owned(c->createGraphicsPath()))
    {
        c->setLineWidth(4.0);
        c->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
        c->setFrameColor(theme::track);
        path->addArc(arcRect, a0, a0 + sweep, true);
        c->drawGraphicsPath(path, CDrawContext::kPathStroked);
    }
    if (auto path = owned(c->createGraphicsPath()))
    {
        const double from = bipolar_ ? a0 + 0.5 * sweep : a0;
        const double to = a0 + v * sweep;
        c->setFrameColor(getMouseEnabled() ? color_ : theme::textDim);
        if (std::abs(to - from) > 0.5)
        {
            path->addArc(arcRect, std::min(from, to), std::max(from, to), true);
            c->drawGraphicsPath(path, CDrawContext::kPathStroked);
        }
    }
    const double ang = (a0 + v * sweep) * kPi / 180.0;
    const CPoint ctr = r.getCenter();
    const double rad = d * 0.5;
    c->setLineWidth(2.0);
    c->setFrameColor(theme::text);
    c->drawLine(CPoint(ctr.x + std::cos(ang) * rad * 0.35, ctr.y + std::sin(ang) * rad * 0.35),
                CPoint(ctr.x + std::cos(ang) * rad * 0.8, ctr.y + std::sin(ang) * rad * 0.8));
    if ((hover_ || isEditing()) && formatter_)
    {
        c->setFont(theme::font(8.5));
        c->setFontColor(theme::text);
        CRect tr = r;
        tr.inset(1, 0);
        c->drawString(formatter_(getValueNormalized()).c_str(), tr, kCenterText);
    }
    if (getFrame() && getFrame()->getFocusView() == this)
    {
        c->setFrameColor(color_);
        c->setLineWidth(1.0);
        c->drawEllipse(arcRect.extend(4, 4), kDrawStroked);
    }
    setDirty(false);
}

CMouseEventResult ArcKnob::onMouseDown(CPoint& where, const CButtonState& buttons)
{
    if (buttons.isLeftButton() && buttons.isDoubleClick())
    {
        beginEdit();
        setValue(getDefaultValue());
        valueChanged();
        endEdit();
        invalid();
        return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
    }
    return CKnobBase::onMouseDown(where, buttons);
}

// ---------------------------------------------------------------------------------------------
ValueField::ValueField(const CRect& size, IControlListener* listener, int32_t tag, ValueFormatter fmt, ValueParser parse)
: CTextEdit(size, listener, tag), fmt_(std::move(fmt)), parse_(std::move(parse))
{
    setFont(theme::font(9.5));
    setFontColor(theme::textDim);
    setBackColor(CColor(0, 0, 0, 0));
    setFrameColor(CColor(0, 0, 0, 0));
    // double-click style: a single click (plain or with Shift) never takes keyboard focus or opens the text entry; the
    // container would otherwise focus the field on any handled click and the platform text editor would grab the cursor
    setStyle(kNoFrame | kDoubleClickStyle);
    setHoriAlign(kCenterText);
    setTextTruncateMode(kTruncateTail);
    setTooltipText("Drag left/right (Ctrl = fine), double-click to type ('35 cm', '2 kHz', 'C#3', '-6 dB'), Shift-click = default");
    setStringToValueFunction([this](UTF8StringPtr txt, float& result, CTextEdit*) {
        float n;
        if (txt && parse_ && parse_(txt, n))
        {
            result = n;
            return true;
        }
        result = getValueNormalized();
        return true; // keep the old value on bad input
    });
    setValueToStringFunction2([this](float value, std::string& result, CParamDisplay*) {
        result = fmt_ ? fmt_(value) : std::to_string(value);
        return true;
    });
}

void ValueField::refresh() { setText(fmt_ ? fmt_(getValueNormalized()).c_str() : ""); }

void ValueField::setValue(float val)
{
    CTextEdit::setValue(val);
    refresh();
}

void ValueField::draw(CDrawContext* c)
{
    if (boxed_ && !(getFrame() && getFrame()->getFocusView() == this))
    {
        CRect r = getViewSize();
        r.inset(0.5, 0.5);
        c->setDrawMode(kAntiAliasing);
        c->setFillColor(theme::track);
        roundRect(c, r, theme::radius * 0.5, CDrawContext::kPathFilled);
        // value bar along the bottom edge
        const double v = std::clamp(static_cast<double>(getValueNormalized()), 0.0, 1.0);
        const double from = bipolar_ ? 0.5 : 0.0;
        const double x0 = r.left + 3 + std::min(from, v) * (r.getWidth() - 6), x1 = r.left + 3 + std::max(from, v) * (r.getWidth() - 6);
        c->setFillColor(getMouseEnabled() ? accent_ : theme::textDim);
        c->drawRect(CRect(x0, r.bottom - 3, std::max(x1, x0 + 1.5), r.bottom - 1), kDrawFilled);
        if (hover_ || dragging_)
        {
            c->setFrameColor(accent_);
            c->setLineWidth(1.0);
            roundRect(c, r, theme::radius * 0.5, CDrawContext::kPathStroked);
        }
        c->setFont(getFont());
        c->setFontColor(hover_ || dragging_ ? theme::text : getFontColor());
        c->drawString(getText().getString().c_str(), CRect(r.left + 2, r.top, r.right - 2, r.bottom - 2), kCenterText);
        setDirty(false);
        return;
    }
    CTextEdit::draw(c);
}

CMouseEventResult ValueField::onMouseDown(CPoint& where, const CButtonState& buttons)
{
    if (!buttons.isLeftButton()) return CTextEdit::onMouseDown(where, buttons);
    if (getFrame() && getFrame()->getFocusView() == this) return CTextEdit::onMouseDown(where, buttons); // typing
    if (buttons.getModifierState() & kShift) // reset (also when the second click of a Shift-click pair counts as a double click)
    {
        beginEdit();
        setValue(getDefaultValue());
        valueChanged();
        endEdit();
        invalid();
        return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
    }
    if (buttons.isDoubleClick())
    {
        dragging_ = false;
        return CTextEdit::onMouseDown(where, buttons); // starts the text editor
    }
    dragging_ = true;
    moved_ = false;
    lastX_ = where.x;
    dragValue_ = getValueNormalized();
    beginEdit();
    invalid();
    return kMouseEventHandled;
}

CMouseEventResult ValueField::onMouseMoved(CPoint& where, const CButtonState& buttons)
{
    if (!dragging_) return kMouseEventNotHandled;
    const double dx = where.x - lastX_;
    lastX_ = where.x;
    if (dx == 0.0) return kMouseEventHandled;
    moved_ = true;
    // full range over ~250 px; Ctrl: 10x finer. Incremental, so switching precision mid-drag does not jump.
    const double perPx = (buttons.getModifierState() & kControl) ? 1.0 / 2500.0 : 1.0 / 250.0;
    dragValue_ = std::clamp(dragValue_ + dx * perPx, 0.0, 1.0);
    if (std::abs(dragValue_ - getValueNormalized()) > 1e-7)
    {
        setValueNormalized(static_cast<float>(dragValue_));
        valueChanged();
        refresh();
        invalid();
    }
    return kMouseEventHandled;
}

CMouseEventResult ValueField::onMouseUp(CPoint&, const CButtonState&)
{
    if (!dragging_) return kMouseEventNotHandled;
    dragging_ = false;
    endEdit();
    invalid();
    return kMouseEventHandled;
}

CMouseEventResult ValueField::onMouseCancel()
{
    if (dragging_)
    {
        dragging_ = false;
        endEdit();
        invalid();
    }
    return kMouseEventHandled;
}

void ValueField::onMouseEnterEvent(MouseEnterEvent& e)
{
    hover_ = true;
    if (auto* f = getFrame()) f->setCursor(kCursorHSize);
    if (hoverCb_) hoverCb_({});
    invalid();
    CTextEdit::onMouseEnterEvent(e);
}

void ValueField::onMouseExitEvent(MouseExitEvent& e)
{
    hover_ = false;
    if (auto* f = getFrame()) f->setCursor(kCursorDefault);
    invalid();
    CTextEdit::onMouseExitEvent(e);
}

// ---------------------------------------------------------------------------------------------
ToggleButton::ToggleButton(const CRect& size, IControlListener* listener, int32_t tag, const std::string& label, const CColor& color)
: CControl(size, listener, tag), label_(label), color_(color)
{
    setWantsFocus(true);
}

void ToggleButton::onMouseEnterEvent(MouseEnterEvent& e)
{
    if (hoverCb_) hoverCb_(help_);
    CControl::onMouseEnterEvent(e);
}

void ToggleButton::draw(CDrawContext* c)
{
    const bool on = getValueNormalized() >= 0.5f;
    CRect r = getViewSize();
    r.inset(1, 1);
    c->setDrawMode(kAntiAliasing);
    c->setFillColor(on ? color_ : theme::track);
    roundRect(c, r, theme::radius * 0.67, CDrawContext::kPathFilled);
    c->setFont(theme::font(9.5, true));
    c->setFontColor(on ? theme::onAccent(color_) : theme::textDim);
    c->drawString(label_.c_str(), r, kCenterText);
    setDirty(false);
}

CMouseEventResult ToggleButton::onMouseDown(CPoint&, const CButtonState& buttons)
{
    if (!buttons.isLeftButton()) return kMouseEventNotHandled;
    beginEdit();
    setValueNormalized(getValueNormalized() >= 0.5f ? 0.0f : 1.0f);
    valueChanged();
    endEdit();
    invalid();
    return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
}

// ---------------------------------------------------------------------------------------------
ActionButton::ActionButton(const CRect& size, const std::string& label, std::function<void()> action)
: CControl(size, nullptr, -1), label_(label), action_(std::move(action))
{
}

void ActionButton::draw(CDrawContext* c)
{
    CRect r = getViewSize();
    r.inset(1, 1);
    c->setDrawMode(kAntiAliasing);
    const CColor fill = pressed_ || highlighted_ ? theme::accent(Accent::Default) : (hover_ ? theme::panelEdge : theme::track);
    c->setFillColor(fill);
    roundRect(c, r, theme::radius * 0.67, CDrawContext::kPathFilled);
    c->setFont(theme::font(9.5, true));
    c->setFontColor(pressed_ || highlighted_ ? theme::onAccent(fill) : theme::text);
    c->drawString(label_.c_str(), r, kCenterText);
    setDirty(false);
}

void ActionButton::onMouseEnterEvent(MouseEnterEvent& e)
{
    hover_ = true;
    if (!help_.empty() && hoverCb_) hoverCb_(help_);
    invalid();
    CControl::onMouseEnterEvent(e);
}

void ActionButton::onMouseExitEvent(MouseExitEvent& e)
{
    hover_ = false;
    invalid();
    CControl::onMouseExitEvent(e);
}

CMouseEventResult ActionButton::onMouseDown(CPoint&, const CButtonState& buttons)
{
    if (!buttons.isLeftButton()) return kMouseEventNotHandled;
    pressed_ = true;
    invalid();
    return kMouseEventHandled;
}

CMouseEventResult ActionButton::onMouseUp(CPoint& where, const CButtonState&)
{
    const bool inside = getViewSize().pointInside(where);
    pressed_ = false;
    invalid();
    if (inside && action_) action_();
    return kMouseEventHandled;
}

// ---------------------------------------------------------------------------------------------
LinkButton::LinkButton(const CRect& size, const std::string& label, std::function<void()> action, bool heart, CHoriTxtAlign align)
: CControl(size, nullptr, -1), label_(label), action_(std::move(action)), heart_(heart), align_(align)
{
}

void LinkButton::draw(CDrawContext* c)
{
    const CRect r = getViewSize();
    c->setDrawMode(kAntiAliasing);
    c->setFont(theme::font(9.5, hover_));
    const CColor col = hover_ ? theme::accent(Accent::Hybrid) : theme::textDim;
    const double tw = c->getStringWidth(label_.c_str());
    const double hw = heart_ ? 13.0 : 0.0;
    double x = align_ == kLeftText ? r.left : align_ == kCenterText ? r.getCenter().x - 0.5 * (tw + hw) : r.right - tw - hw;
    const double cy = r.getCenter().y;
    if (heart_)
        if (auto path = owned(c->createGraphicsPath()))
        {
            // two lobes and a point, 9 px wide
            const double s = 4.5, hx = x + s;
            path->beginSubpath(CPoint(hx, cy + s));
            path->addBezierCurve(CPoint(hx - 2.2 * s, cy - 0.2 * s), CPoint(hx - 0.9 * s, cy - 1.6 * s), CPoint(hx, cy - 0.5 * s));
            path->addBezierCurve(CPoint(hx + 0.9 * s, cy - 1.6 * s), CPoint(hx + 2.2 * s, cy - 0.2 * s), CPoint(hx, cy + s));
            path->closeSubpath();
            c->setFillColor(hover_ ? col : theme::accent(Accent::Hybrid));
            c->drawGraphicsPath(path, CDrawContext::kPathFilled);
            x += hw;
        }
    c->setFontColor(col);
    c->drawString(label_.c_str(), CRect(x, r.top, x + tw + 2, r.bottom), kLeftText);
    if (hover_)
    {
        c->setFrameColor(col);
        c->setLineWidth(1.0);
        c->drawLine(CPoint(x, cy + 6.5), CPoint(x + tw, cy + 6.5));
    }
    setDirty(false);
}

CMouseEventResult LinkButton::onMouseDown(CPoint&, const CButtonState& buttons)
{
    return buttons.isLeftButton() ? kMouseEventHandled : kMouseEventNotHandled;
}

CMouseEventResult LinkButton::onMouseUp(CPoint& where, const CButtonState&)
{
    if (getViewSize().pointInside(where) && action_) action_();
    return kMouseEventHandled;
}

void LinkButton::onMouseEnterEvent(MouseEnterEvent& e)
{
    hover_ = true;
    if (auto* f = getFrame()) f->setCursor(kCursorHand);
    if (hoverCb_) hoverCb_(help_);
    invalid();
    CControl::onMouseEnterEvent(e);
}

void LinkButton::onMouseExitEvent(MouseExitEvent& e)
{
    hover_ = false;
    if (auto* f = getFrame()) f->setCursor(kCursorDefault);
    invalid();
    CControl::onMouseExitEvent(e);
}

// ---------------------------------------------------------------------------------------------
FlatMenu::FlatMenu(const CRect& size, IControlListener* listener, int32_t tag, bool macro)
: COptionMenu(size, listener, tag), macro_(macro)
{
    setFont(theme::font(9.5));
    setFontColor(macro ? theme::textDim : theme::text);
    setBackColor(macro ? theme::panel : theme::track);
    setFrameColor(theme::panelEdge);
    setStyle(kRoundRectStyle);
    setRoundRectRadius(4.0);
    setHoriAlign(kLeftText);
    setTextInset(CPoint(macro ? 16 : 6, 0));
    setWantsFocus(true);
}

void FlatMenu::onMouseEnterEvent(MouseEnterEvent& e)
{
    if (hoverCb_) hoverCb_(help_);
    COptionMenu::onMouseEnterEvent(e);
}

void FlatMenu::draw(CDrawContext* c)
{
    setFontColor(macro_ ? theme::textDim : theme::text);
    setBackColor(macro_ ? theme::panel : theme::track);
    setFrameColor(theme::panelEdge);
    setRoundRectRadius(theme::radius * 0.67);
    COptionMenu::draw(c);
    const CRect r = getViewSize();
    c->setDrawMode(kAntiAliasing);
    const CPoint p(r.right - 10, r.getCenter().y);
    c->setFillColor(theme::textDim);
    if (auto path = owned(c->createGraphicsPath()))
    {
        path->beginSubpath(CPoint(p.x - 4, p.y - 2));
        path->addLine(CPoint(p.x + 4, p.y - 2));
        path->addLine(CPoint(p.x, p.y + 3));
        path->closeSubpath();
        c->drawGraphicsPath(path, CDrawContext::kPathFilled);
    }
    if (macro_)
        if (auto path = owned(c->createGraphicsPath()))
        {
            const CPoint q(r.left + 8, r.getCenter().y);
            path->beginSubpath(CPoint(q.x, q.y - 4));
            path->addLine(CPoint(q.x + 4, q.y));
            path->addLine(CPoint(q.x, q.y + 4));
            path->addLine(CPoint(q.x - 4, q.y));
            path->closeSubpath();
            c->setFillColor(theme::accent(Accent::Default));
            c->drawGraphicsPath(path, CDrawContext::kPathFilled);
        }
}

// ---------------------------------------------------------------------------------------------
SectionPanel::SectionPanel(const CRect& size, const std::string& title, const CColor& titleColor)
: CView(size), title_(title), titleColor_(titleColor)
{
    setMouseEnabled(false);
}

void SectionPanel::draw(CDrawContext* c)
{
    CRect r = getViewSize();
    r.inset(0.5, 0.5);
    c->setDrawMode(kAntiAliasing);
    c->setFillColor(theme::panel);
    roundRect(c, r, theme::radius, CDrawContext::kPathFilled);
    c->setFrameColor(theme::panelEdge);
    c->setLineWidth(1.0);
    roundRect(c, r, theme::radius, CDrawContext::kPathStroked);
    // title row: accent tick, title, hairline under it (every panel the same)
    c->setFillColor(titleColor_);
    c->drawRect(CRect(r.left + 10, r.top + 8, r.left + 13, r.top + 17), kDrawFilled);
    c->setFont(theme::font(10.5, true));
    c->setFontColor(theme::text);
    c->drawString(title_.c_str(), CRect(r.left + 19, r.top + 3, r.right - 8, r.top + 22), kLeftText);
    c->setFrameColor(theme::panelEdge);
    c->drawLine(CPoint(r.left + 10, r.top + 24.5), CPoint(r.right - 10, r.top + 24.5));
    setDirty(false);
}

// ---------------------------------------------------------------------------------------------
Label::Label(const CRect& size, const std::string& text, const CColor& color, CHoriTxtAlign align, bool bold, double fontSize)
: CView(size), text_(text), color_(color), align_(align), bold_(bold), size_(fontSize)
{
    setMouseEnabled(false);
}

void Label::draw(CDrawContext* c)
{
    c->setFont(theme::font(size_, bold_));
    c->setFontColor(color_);
    c->drawString(text_.c_str(), getViewSize(), align_);
    setDirty(false);
}

// ---------------------------------------------------------------------------------------------
Readout::Readout(const CRect& size, const std::string& caption, const CColor& color) : CView(size), caption_(caption), color_(color)
{
    setMouseEnabled(false);
}

void Readout::draw(CDrawContext* c)
{
    const CRect r = getViewSize();
    c->setFont(theme::font(9.0));
    c->setFontColor(theme::textDim);
    c->drawString(caption_.c_str(), CRect(r.left, r.top, r.right, r.top + 14), kCenterText);
    c->setFont(theme::font(12.0, true));
    c->setFontColor(value_.empty() ? theme::textDim : color_);
    c->drawString(value_.empty() ? "-" : value_.c_str(), CRect(r.left, r.top + 14, r.right, r.bottom), kCenterText);
    setDirty(false);
}

// ---------------------------------------------------------------------------------------------
PeakMeter::PeakMeter(const CRect& size) : CView(size) { setMouseEnabled(false); }

void PeakMeter::push(float peak)
{
    level_ = std::max(peak, level_ * 0.8f);
    if (peak >= hold_)
    {
        hold_ = peak;
        holdTicks_ = 45;
    }
    else if (--holdTicks_ < 0)
        hold_ *= 0.9f;
    invalid();
}

void PeakMeter::draw(CDrawContext* c)
{
    const CRect r = getViewSize();
    c->setFillColor(theme::bg);
    c->drawRect(r, kDrawFilled);
    auto toX = [&](float lin) {
        const double db = 20.0 * std::log10(std::max(lin, 1e-6f));
        return r.left + std::clamp((db + 60.0) / 60.0, 0.0, 1.0) * r.getWidth();
    };
    const double x = toX(level_);
    c->setFillColor(level_ > 0.89f ? theme::bad : level_ > 0.5f ? theme::warn : theme::good);
    c->drawRect(CRect(r.left, r.top, x, r.bottom), kDrawFilled);
    c->setFrameColor(hold_ > 0.99f ? theme::bad : theme::text);
    c->setLineWidth(1.0);
    const double hx = toX(hold_);
    c->drawLine(CPoint(hx, r.top), CPoint(hx, r.bottom));
    setDirty(false);
}

// ---------------------------------------------------------------------------------------------
TabBar::TabBar(const CRect& size, std::vector<std::string> titles, std::function<void(int)> onSelect)
: CView(size), titles_(std::move(titles)), onSelect_(std::move(onSelect))
{
}

void TabBar::draw(CDrawContext* c)
{
    const CRect r = getViewSize();
    c->setDrawMode(kAntiAliasing);
    c->setFillColor(theme::bgHeader);
    c->drawRect(r, kDrawFilled);
    c->setFont(theme::font(11.0, true));
    edges_.clear();
    double x = r.left + 10;
    for (size_t i = 0; i < titles_.size(); ++i)
    {
        const double w = c->getStringWidth(titles_[i].c_str()) + 28.0;
        const CRect t(x, r.top + 4, x + w, r.bottom);
        if (static_cast<int>(i) == current_)
        {
            c->setFillColor(theme::bg);
            roundRect(c, CRect(t.left, t.top, t.right, t.bottom + 6), 6.0, CDrawContext::kPathFilled);
            c->setFillColor(theme::accent(Accent::Default));
            c->drawRect(CRect(t.left + 10, t.bottom - 3, t.right - 10, t.bottom - 1), kDrawFilled);
        }
        c->setFontColor(static_cast<int>(i) == current_ ? theme::text : theme::textDim);
        c->drawString(titles_[i].c_str(), t, kCenterText);
        edges_.push_back(t.right);
        x += w + 4;
    }
    setDirty(false);
}

int TabBar::hit(const CPoint& p) const
{
    for (size_t i = 0; i < edges_.size(); ++i)
        if (p.x < edges_[i]) return static_cast<int>(i);
    return -1;
}

CMouseEventResult TabBar::onMouseDown(CPoint& where, const CButtonState& buttons)
{
    if (!buttons.isLeftButton()) return kMouseEventNotHandled;
    const int i = hit(where);
    if (i >= 0 && i != current_)
    {
        current_ = i;
        invalid();
        if (onSelect_) onSelect_(i);
    }
    return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
}

// ---------------------------------------------------------------------------------------------
HelpOverlay::HelpOverlay(const CRect& r, std::vector<std::string> lines) : CView(r), lines_(std::move(lines)) {}

void HelpOverlay::draw(CDrawContext* c)
{
    const CRect r = getViewSize();
    CColor shade = theme::bg;
    shade.alpha = 244;
    c->setFillColor(shade);
    c->drawRect(r, kDrawFilled);
    double y = r.top + 70;
    for (const auto& line : lines_)
    {
        const bool heading = !line.empty() && line[0] != ' ';
        c->setFont(theme::font(heading ? 13.0 : 12.0, heading));
        c->setFontColor(heading ? theme::accent(Accent::Default) : theme::text);
        c->drawString(line.c_str(), CRect(r.left + 70, y, r.right - 40, y + 18), kLeftText);
        y += line.empty() ? 10 : 20;
    }
    setDirty(false);
}

CMouseEventResult HelpOverlay::onMouseDown(CPoint&, const CButtonState&)
{
    setVisible(false);
    return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
}

} // namespace sim::gui
