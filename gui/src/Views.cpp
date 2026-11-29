// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "Views.hpp"

#include "sim/model/MidiMap.hpp"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfileselector.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/events.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

namespace sim::gui {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool isBlackKey(int note)
{
    const int n = ((note % 12) + 12) % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

CColor mix(const CColor& a, const CColor& b, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    auto m = [&](uint8_t x, uint8_t y) { return static_cast<uint8_t>(std::lround(x + (y - x) * t)); };
    return CColor(m(a.red, b.red), m(a.green, b.green), m(a.blue, b.blue), 255);
}

std::string fmt(const char* f, double v)
{
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

void setParam(ViewContext& ctx, std::string_view key, double v)
{
    ctx.begin(key);
    ctx.perform(key, v);
    ctx.end(key);
}

// =============================================================================================
// Keyboard: plays notes, shows each string's live energy, damper state and preparation
// =============================================================================================
class KeyboardView final : public CustomView
{
public:
    KeyboardView(const CRect& r, ViewContext& ctx) : CustomView(r, ctx)
    {
        lo_ = std::max(0, ctx.descriptor().keyLow);
        hi_ = std::min(127, ctx.descriptor().keyHigh);
        whites_ = 0;
        for (int n = lo_; n <= hi_; ++n) whites_ += isBlackKey(n) ? 0 : 1;
    }
    bool wantsTelemetry() const override { return true; }
    void onTelemetry() override { invalid(); }

    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        c->setFillColor(theme::bg);
        c->drawRect(r, kDrawFilled);
        const TelemetryFrame* t = ctx_.telemetry();
        const CColor hot = theme::accent(Accent::Default);
        for (int pass = 0; pass < 2; ++pass)
            for (int n = lo_; n <= hi_; ++n)
            {
                if (isBlackKey(n) != (pass == 1)) continue;
                const CRect k = keyRect(n);
                const double lvl = t ? t->keyLevel[n] : 0.0;
                const uint8_t flags = t ? t->keyFlags[n] : 0;
                const bool down = (flags & TelemetryFrame::kKeyDown) || n == held_;
                CColor base = pass ? theme::ebony : theme::ivory;
                if (down) base = mix(base, CColor(120, 120, 130, 255), 0.45);
                c->setFillColor(mix(base, hot, lvl * 0.85));
                CRect body = k;
                body.inset(pass ? 0.0 : 0.5, 0.0);
                roundRect(c, body, 2.0, CDrawContext::kPathFilled);
                if (flags & TelemetryFrame::kKeyUndamped)
                {
                    c->setFillColor(theme::accent(Accent::Damper));
                    c->drawRect(CRect(k.left + 1, k.top, k.right - 1, k.top + 3), kDrawFilled);
                }
                if (flags & TelemetryFrame::kKeyPrepared)
                {
                    c->setFillColor(theme::accent(Accent::Hybrid));
                    const double cx = k.getCenter().x, cy = k.bottom - (pass ? 8 : 10);
                    c->drawEllipse(CRect(cx - 2.5, cy - 2.5, cx + 2.5, cy + 2.5), kDrawFilled);
                }
                if (n % 12 == 0 && !pass)
                {
                    c->setFont(theme::font(8.0));
                    c->setFontColor(theme::textDim);
                    c->drawString(noteName(n).c_str(), CRect(k.left, k.bottom - 14, k.right, k.bottom - 2), kCenterText);
                }
            }
        setDirty(false);
    }

    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (!buttons.isLeftButton()) return kMouseEventNotHandled;
        press(where);
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseMoved(CPoint& where, const CButtonState& buttons) override
    {
        const int n = hit(where);
        if (buttons.isLeftButton() && held_ >= 0)
        {
            if (n >= 0 && n != held_)
            {
                ctx_.playNote(held_, 0.0f, false);
                press(where);
            }
            return kMouseEventHandled;
        }
        if (n >= 0) ctx_.status(noteName(n) + "  -  click to play (lower on the key = louder), drag for glissando");
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseUp(CPoint&, const CButtonState&) override
    {
        if (held_ >= 0) ctx_.playNote(held_, 0.0f, false);
        held_ = -1;
        invalid();
        return kMouseEventHandled;
    }
    void onMouseExitEvent(MouseExitEvent& e) override
    {
        ctx_.status("");
        CustomView::onMouseExitEvent(e);
    }

private:
    CRect keyRect(int note) const
    {
        const CRect r = getViewSize();
        const double ww = r.getWidth() / std::max(1, whites_);
        int wi = 0;
        for (int n = lo_; n < note; ++n) wi += isBlackKey(n) ? 0 : 1;
        if (!isBlackKey(note)) return CRect(r.left + wi * ww, r.top, r.left + (wi + 1) * ww, r.bottom);
        const double x = r.left + wi * ww;
        return CRect(x - 0.32 * ww, r.top, x + 0.32 * ww, r.top + 0.62 * r.getHeight());
    }
    int hit(const CPoint& p) const
    {
        for (int n = lo_; n <= hi_; ++n)
            if (isBlackKey(n) && keyRect(n).pointInside(p)) return n;
        for (int n = lo_; n <= hi_; ++n)
            if (!isBlackKey(n) && keyRect(n).pointInside(p)) return n;
        return -1;
    }
    void press(const CPoint& p)
    {
        const int n = hit(p);
        if (n < 0) return;
        const CRect k = keyRect(n);
        const float vel = static_cast<float>(std::clamp(0.15 + 0.85 * (p.y - k.top) / std::max(1.0, k.getHeight()), 0.05, 1.0));
        held_ = n;
        ctx_.playNote(n, vel, true);
        ctx_.status(noteName(n) + fmt("  velocity %.0f", vel * 127.0));
        invalid();
    }

    int lo_ = 21, hi_ = 108, whites_ = 52;
    int held_ = -1;
};

// =============================================================================================
// String diagram: strike point, contact patch, damper and preparation along the string,
// with the hammer's excitation of each partial (nodes at the strike point vanish)
// =============================================================================================
class StringDiagramView final : public CustomView
{
public:
    using CustomView::CustomView;

    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        c->setFillColor(theme::bg);
        roundRect(c, r, theme::radius * 0.67, CDrawContext::kPathFilled);
        const CRect s = stringRect();
        const double yMid = s.getCenter().y;
        // mode shapes (first 6) faintly
        for (int n = 1; n <= 6; ++n)
            if (auto path = owned(c->createGraphicsPath()))
            {
                const double amp = s.getHeight() * 0.42 / n;
                path->beginSubpath(CPoint(s.left, yMid));
                for (int i = 1; i <= 120; ++i)
                {
                    const double xi = i / 120.0;
                    path->addLine(CPoint(s.left + xi * s.getWidth(), yMid - amp * std::sin(n * kPi * xi)));
                }
                c->setFrameColor(CColor(120, 130, 150, static_cast<uint8_t>(110 - n * 12)));
                c->setLineWidth(1.0);
                c->drawGraphicsPath(path, CDrawContext::kPathStroked);
            }
        c->setFrameColor(theme::text);
        c->setLineWidth(1.5);
        c->drawLine(CPoint(s.left, yMid), CPoint(s.right, yMid));
        c->setFont(theme::font(8.5));
        c->setFontColor(theme::textDim);
        c->drawString("agraffe", CRect(s.left - 2, s.bottom - 2, s.left + 60, s.bottom + 10), kLeftText);
        c->drawString("bridge", CRect(s.right - 60, s.bottom - 2, s.right + 2, s.bottom + 10), kRightText);
        // markers (labels on three levels so close markers stay readable)
        marker(c, "damper.position", "damper.width", theme::accent(Accent::Damper), "damper", 2);
        marker(c, "prep.position", nullptr, theme::accent(Accent::Hybrid), "object", 1);
        marker(c, "hammer.strike_point", "hammer.width", theme::accent(Accent::Hammer), "hammer", 0);
        // excitation spectrum: |phi_n(x_h)| for n = 1..24, and what the damper leaves (sin^2 at x_d)
        const CRect b = barRect();
        const double xh = ctx_.plain("hammer.strike_point", 0.12), xd = ctx_.plain("damper.position", 0.11);
        const double bw = b.getWidth() / 24.0;
        for (int n = 1; n <= 24; ++n)
        {
            const double e = std::abs(std::sin(n * kPi * xh));
            const double d = std::pow(std::sin(n * kPi * xd), 2.0);
            const double x0 = b.left + (n - 1) * bw;
            c->setFillColor(theme::accent(Accent::Hammer));
            c->drawRect(CRect(x0 + 1, b.bottom - e * b.getHeight(), x0 + bw * 0.55, b.bottom), kDrawFilled);
            c->setFillColor(theme::accent(Accent::Damper));
            c->drawRect(CRect(x0 + bw * 0.58, b.bottom - d * b.getHeight(), x0 + bw - 1, b.bottom), kDrawFilled);
        }
        c->setFontColor(theme::textDim);
        c->drawString("partials 1-24: hammer excitation | damper grip", CRect(b.left, b.top - 13, b.right, b.top - 1), kLeftText);
        setDirty(false);
    }

    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (!buttons.isLeftButton()) return kMouseEventNotHandled;
        drag_ = nearest(where);
        if (!drag_) return kMouseEventNotHandled;
        if (buttons.isDoubleClick())
        {
            const ParamSpec* p = ctx_.spec(drag_);
            if (p) setParam(ctx_, drag_, p->defaultValue);
            drag_ = nullptr;
            invalid();
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        ctx_.begin(drag_);
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseMoved(CPoint& where, const CButtonState& buttons) override
    {
        const CRect s = stringRect();
        const double xi = std::clamp((where.x - s.left) / s.getWidth(), 0.0, 1.0);
        if (drag_ && buttons.isLeftButton())
        {
            double v = xi;
            if (!buttons.isShiftSet())
                for (int d = 2; d <= 12; ++d) // snap to simple fractions (nodes)
                    for (int k = 1; k < d; ++k)
                        if (std::abs(xi - static_cast<double>(k) / d) < 0.006) v = static_cast<double>(k) / d;
            if (const ParamSpec* p = ctx_.spec(drag_)) v = clampPlain(*p, v);
            ctx_.perform(drag_, v);
            ctx_.status(std::string(drag_) + fmt(" = %.4f of L", v) + "  (snaps to 1/2, 1/3 ... ; Shift = free)");
            invalid();
            return kMouseEventHandled;
        }
        const char* n = nearest(where);
        ctx_.status(n ? std::string("Drag to move the ") + n + " (double-click = default)"
                      : fmt("x/L = %.3f  -  partials with a node here are not excited / not damped", xi));
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseUp(CPoint&, const CButtonState&) override
    {
        if (drag_) ctx_.end(drag_);
        drag_ = nullptr;
        return kMouseEventHandled;
    }

private:
    CRect stringRect() const
    {
        CRect r = getViewSize();
        return CRect(r.left + 16, r.top + 10, r.right - 16, r.top + r.getHeight() * 0.55);
    }
    CRect barRect() const
    {
        CRect r = getViewSize();
        return CRect(r.left + 16, r.top + r.getHeight() * 0.74, r.right - 16, r.bottom - 8);
    }
    double xOf(const char* key) const
    {
        const CRect s = stringRect();
        return s.left + ctx_.plain(key, 0.0) * s.getWidth();
    }
    void marker(CDrawContext* c, const char* key, const char* widthKey, const CColor& col, const char* label, int level)
    {
        if (!ctx_.spec(key)) return;
        const CRect s = stringRect();
        const double x = xOf(key);
        if (widthKey && ctx_.spec(widthKey))
        {
            const double w = std::max(2.0, ctx_.plain(widthKey, 0.0) * 1e-3 / 0.62 * s.getWidth()); // on a C4-length string
            CColor a = col;
            a.alpha = 70;
            c->setFillColor(a);
            c->drawRect(CRect(x - w * 0.5, s.top, x + w * 0.5, s.bottom), kDrawFilled);
        }
        c->setFrameColor(col);
        c->setLineWidth(2.0);
        c->drawLine(CPoint(x, s.top), CPoint(x, s.bottom));
        c->setFont(theme::font(8.5, true));
        c->setFontColor(col);
        const double ly = level == 2 ? s.bottom - 12 : s.top - 1 + level * 12;
        c->drawString(label, CRect(x + 4, ly, x + 84, ly + 12), kLeftText);
    }
    const char* nearest(const CPoint& p) const
    {
        static const char* keys[] = {"hammer.strike_point", "damper.position", "prep.position"};
        const char* best = nullptr;
        double bd = 8.0;
        if (!stringRect().extend(0, 8).pointInside(p)) return nullptr;
        for (const char* k : keys)
            if (ctx_.spec(k))
            {
                const double d = std::abs(p.x - xOf(k));
                if (d < bd)
                {
                    bd = d;
                    best = k;
                }
            }
        return best;
    }
    const char* drag_ = nullptr;
};

// =============================================================================================
// Microphone placement: top view (x, y) and side view (x, z) with lid, board and floor.
// Mic coordinates are relative to the instrument (metres at soundboard scale 1x, scaled with the board by the engine),
// so the board is always drawn at the same size and the mics keep their places when the instrument is resized.
// Wheel zooms around the cursor, dragging empty space pans; "Reset view" appears once the view was changed.
// =============================================================================================
class MicPlacementView final : public CustomView
{
public:
    MicPlacementView(const CRect& r, ViewContext& ctx) : CustomView(r, ctx)
    {
        for (int m = 0; m < 8; ++m)
            if (ctx.spec(key(m, "x"))) count_ = m + 1;
        for (int m = 0; m < 4; ++m)
            for (const auto& t : ctx.descriptor().telemetry)
                if (t.key == "mic_peak" + std::to_string(m + 1)) peakSlot_[m] = t.slot;
    }
    bool wantsTelemetry() const override { return true; }
    void onTelemetry() override
    {
        if (const TelemetryFrame* t = ctx_.telemetry())
            for (int m = 0; m < std::min(count_, 4); ++m)
                if (peakSlot_[m] >= 0) peak_[m] = std::max(t->values[peakSlot_[m]], peak_[m] * 0.85f);
        invalid();
    }

    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        c->setFillColor(theme::bg);
        roundRect(c, r, theme::radius * 0.67, CDrawContext::kPathFilled);
        constexpr double a = kBoardW, b = kBoardL; // drawn at the reference size whatever the soundboard scale
        const double scale = std::sqrt(std::max(ctx_.plain("board.scale", 1.0), 1e-3));
        // ---- top view
        const Map tm = topMap();
        {
            ConcatClip clip(*c, tm.area);
            auto P = [&](double x, double y) { return CPoint(tm.ox + x * tm.s, tm.oy - y * tm.s); };
            grid(c, tm);
            if (auto path = owned(c->createGraphicsPath()))
            {
                const double x0 = -0.5 * a, x1 = 0.5 * a, y0 = -0.5 * b, y1 = 0.5 * b;
                path->beginSubpath(P(x0, y0));
                path->addLine(P(x1, y0));
                path->addLine(P(x1, y0 + 0.35 * b));
                path->addBezierCurve(P(x1, y0 + 0.75 * b), P(0.1 * a, y1 + 0.05 * b), P(x0 + 0.15 * a, y1));
                path->addLine(P(x0, y1));
                path->closeSubpath();
                c->setFillColor(theme::boardWood);
                c->drawGraphicsPath(path, CDrawContext::kPathFilled);
                c->setFrameColor(theme::accent(Accent::Body));
                c->setLineWidth(1.5);
                c->drawGraphicsPath(path, CDrawContext::kPathStroked);
            }
            // keyboard strip
            c->setFillColor(theme::ivory);
            const CPoint k0 = P(-0.5 * a, -0.5 * b), k1 = P(0.5 * a, -0.5 * b - 0.18);
            c->drawRect(CRect(k0.x, k0.y, k1.x, k1.y), kDrawFilled);
            c->setFont(theme::font(8.5));
            c->setFontColor(theme::textDim);
            c->drawString("player", CRect(k0.x, k1.y + 2, k1.x, k1.y + 14), kCenterText);
            drawMics(c, tm, false);
        }
        c->setFont(theme::font(8.5, true));
        c->setFontColor(theme::textDim);
        c->drawString("TOP", CRect(tm.area.left + 6, tm.area.top + 3, tm.area.left + 60, tm.area.top + 15), kLeftText);
        c->setFont(theme::font(8.5));
        char sz[64];
        std::snprintf(sz, sizeof sz, "board %.2f x %.2f m (scale %.2gx)", a * scale, b * scale, scale * scale);
        c->drawString(sz, CRect(tm.area.left + 6, tm.area.bottom - 15, tm.area.right - 6, tm.area.bottom - 3), kLeftText);
        c->drawString("audience (lid side) >", CRect(tm.area.right - 150, tm.area.top + 3, tm.area.right - 6, tm.area.top + 15), kRightText);
        // ---- side view
        const Map sm = sideMap();
        {
            ConcatClip clip(*c, sm.area);
            auto Q = [&](double x, double z) { return CPoint(sm.ox + x * sm.s, sm.oy - z * sm.s); };
            grid(c, sm);
            // the floor is physical: in board-relative units it sits lower under a smaller instrument
            const double fh = ctx_.plain("floor.height", 0.72) / scale;
            c->setFrameColor(theme::panelEdge);
            c->setLineWidth(1.0);
            c->drawLine(Q(-30.0, -fh), Q(30.0, -fh));
            c->setFontColor(theme::textDim);
            c->drawString("floor", CRect(Q(-0.5 * a, -fh).x, Q(0, -fh).y - 12, Q(-0.5 * a, -fh).x + 60, Q(0, -fh).y), kLeftText);
            c->setFrameColor(theme::accent(Accent::Body));
            c->setLineWidth(3.0);
            c->drawLine(Q(-0.5 * a, 0.0), Q(0.5 * a, 0.0));
            if (ctx_.plain("lid.removed", 0.0) < 0.5)
            {
                const double ang = ctx_.plain("lid.angle", 40.0) * kPi / 180.0;
                c->setFrameColor(CColor(150, 110, 80, 255));
                c->drawLine(Q(-0.5 * a, 0.12), Q(-0.5 * a + a * std::cos(ang), 0.12 + a * std::sin(ang)));
            }
            drawMics(c, sm, true);
        }
        c->setFont(theme::font(8.5, true));
        c->setFontColor(theme::textDim);
        c->drawString("SIDE (from the player)", CRect(sm.area.left + 6, sm.area.top + 3, sm.area.right, sm.area.top + 15), kLeftText);
        // divider and the reset button
        c->setFrameColor(theme::panelEdge);
        c->setLineWidth(1.0);
        c->drawLine(CPoint(sm.area.left - 0.5, r.top + 4), CPoint(sm.area.left - 0.5, r.bottom - 4));
        if (dirty())
        {
            const CRect br = resetRect();
            c->setFillColor(hoverReset_ ? theme::accent(Accent::Air) : theme::track);
            roundRect(c, br, theme::radius * 0.67, CDrawContext::kPathFilled);
            c->setFont(theme::font(9.0, true));
            c->setFontColor(hoverReset_ ? theme::onAccent(theme::accent(Accent::Air)) : theme::text);
            c->drawString("Reset view", br, kCenterText);
        }
        setDirty(false);
    }

    void onMouseWheelEvent(MouseWheelEvent& e) override
    {
        const CPoint p = e.mousePosition;
        ViewXform* v = viewAt(p);
        if (!v)
        {
            CustomView::onMouseWheelEvent(e);
            return;
        }
        const Map m = mapOf(*v);
        const double wx = (p.x - m.ox) / m.s, wy = (m.oy - p.y) / m.s; // world point under the cursor stays put
        v->zoom = std::clamp(v->zoom * std::pow(1.15, e.deltaY), 0.4, 12.0);
        const Map n = mapOf(*v);
        v->pan.x += (p.x - wx * n.s) - n.ox;
        v->pan.y += (p.y + wy * n.s) - n.oy;
        e.consumed = true;
        invalid();
    }

    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (!buttons.isLeftButton()) return kMouseEventNotHandled;
        if (dirty() && resetRect().pointInside(where))
        {
            top_ = side_ = ViewXform {};
            invalid();
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        hitMic(where, dragMic_, dragSide_);
        if (dragMic_ < 0)
        {
            // empty space: pan the view under the cursor
            panning_ = viewAt(where);
            lastPan_ = where;
            return panning_ ? kMouseEventHandled : kMouseEventNotHandled;
        }
        if (buttons.isDoubleClick())
        {
            setParam(ctx_, key(dragMic_, "on"), ctx_.plain(key(dragMic_, "on"), 0.0) > 0.5 ? 0.0 : 1.0);
            dragMic_ = -1;
            invalid();
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        ctx_.begin(key(dragMic_, "x"));
        ctx_.begin(key(dragMic_, dragSide_ ? "z" : "y"));
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseMoved(CPoint& where, const CButtonState& buttons) override
    {
        const bool overReset = dirty() && resetRect().pointInside(where);
        if (overReset != hoverReset_)
        {
            hoverReset_ = overReset;
            invalid();
        }
        if (panning_ && buttons.isLeftButton())
        {
            panning_->pan.x += where.x - lastPan_.x;
            panning_->pan.y += where.y - lastPan_.y;
            lastPan_ = where;
            invalid();
            return kMouseEventHandled;
        }
        if (dragMic_ >= 0 && buttons.isLeftButton())
        {
            const Map m = dragSide_ ? sideMap() : topMap();
            double x = (where.x - m.ox) / m.s, v = (m.oy - where.y) / m.s;
            if (!buttons.isShiftSet())
            {
                x = std::round(x * 100.0) / 100.0;
                v = std::round(v * 100.0) / 100.0;
            }
            auto clampTo = [&](const char* f, double val) {
                const ParamSpec* p = ctx_.spec(key(dragMic_, f));
                return p ? clampPlain(*p, val) : val;
            };
            ctx_.perform(key(dragMic_, "x"), clampTo("x", x));
            ctx_.perform(key(dragMic_, dragSide_ ? "z" : "y"), clampTo(dragSide_ ? "z" : "y", v));
            ctx_.status("Mic " + std::to_string(dragMic_ + 1) + fmt("  x %.2f", x) + fmt(dragSide_ ? "  height %.2f" : "  y %.2f", v) +
                        "  (board-relative metres; 1 cm snap, Shift = free)");
            invalid();
            return kMouseEventHandled;
        }
        int mic;
        bool side;
        hitMic(where, mic, side);
        ctx_.status(overReset ? "Back to the whole instrument"
                    : mic >= 0 ? "Mic " + std::to_string(mic + 1) + ": drag to move (top view: x/y, side view: x/height), double-click = on/off"
                               : "Microphone placement - wheel zooms, drag empty space to pan; squares are contact transducers");
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseUp(CPoint&, const CButtonState&) override
    {
        if (dragMic_ >= 0)
        {
            ctx_.end(key(dragMic_, "x"));
            ctx_.end(key(dragMic_, dragSide_ ? "z" : "y"));
        }
        dragMic_ = -1;
        panning_ = nullptr;
        return kMouseEventHandled;
    }
    void onMouseExitEvent(MouseExitEvent& e) override
    {
        hoverReset_ = false;
        invalid();
        CustomView::onMouseExitEvent(e);
    }

private:
    static constexpr double kBoardW = 1.45, kBoardL = 1.80; ///< reference (scale 1x) board, metres
    struct ViewXform
    {
        double zoom = 1.0;
        CPoint pan {0.0, 0.0};
    };
    struct Map
    {
        CRect area;
        double ox, oy, s;
    };
    static std::string key(int m, const char* f) { return "mic" + std::to_string(m + 1) + "." + f; }
    bool dirty() const
    {
        auto d = [](const ViewXform& v) { return std::abs(v.zoom - 1.0) > 1e-9 || std::abs(v.pan.x) > 0.5 || std::abs(v.pan.y) > 0.5; };
        return d(top_) || d(side_);
    }
    CRect resetRect() const
    {
        const CRect r = getViewSize();
        return CRect(r.right - 78, r.bottom - 22, r.right - 6, r.bottom - 5);
    }
    /** Air microphone (drawn with height and aim) vs contact transducer: by the type's label ("Air ..."). */
    bool isAir(int m) const
    {
        const ParamSpec* p = ctx_.spec(key(m, "type"));
        if (!p) return true;
        const size_t t = static_cast<size_t>(std::max(0.0, ctx_.plain(key(m, "type"), 0.0)));
        return t < p->items.size() && p->items[t].rfind("Air", 0) == 0;
    }
    CRect topArea() const
    {
        const CRect r = getViewSize();
        return CRect(r.left, r.top, r.left + r.getWidth() * 0.58, r.bottom);
    }
    CRect sideArea() const
    {
        const CRect r = getViewSize();
        return CRect(r.left + r.getWidth() * 0.58 + 1, r.top, r.right, r.bottom);
    }
    Map topMap() const { return mapOf(const_cast<ViewXform&>(top_), false); }
    Map sideMap() const { return mapOf(const_cast<ViewXform&>(side_), true); }
    Map mapOf(ViewXform& v) const { return mapOf(v, &v == &side_); }
    Map mapOf(const ViewXform& v, bool side) const
    {
        if (!side)
        {
            const CRect a = topArea();
            const double s = std::min(a.getWidth() / 5.4, a.getHeight() / 4.0);
            return {a, a.left + 1.9 * s + v.pan.x, a.top + 0.5 * a.getHeight() + 0.25 * s + v.pan.y, s * v.zoom};
        }
        const CRect a = sideArea();
        const double s = std::min(a.getWidth() / 6.5, a.getHeight() / 4.5);
        return {a, a.left + 2.6 * s + v.pan.x, a.top + 0.62 * a.getHeight() + v.pan.y, s * v.zoom};
    }
    ViewXform* viewAt(const CPoint& p)
    {
        if (topArea().pointInside(p)) return &top_;
        if (sideArea().pointInside(p)) return &side_;
        return nullptr;
    }
    /** Faint 1 m grid (0.25 m when zoomed in) so the scale stays readable while zooming. */
    void grid(CDrawContext* c, const Map& m) const
    {
        const double step = m.s > 220.0 ? 0.25 : 1.0;
        CColor g = theme::panelEdge;
        g.alpha = 90;
        c->setFrameColor(g);
        c->setLineWidth(1.0);
        const double x0 = std::floor((m.area.left - m.ox) / m.s / step) * step, x1 = (m.area.right - m.ox) / m.s;
        for (double x = x0; x <= x1; x += step) c->drawLine(CPoint(m.ox + x * m.s, m.area.top), CPoint(m.ox + x * m.s, m.area.bottom));
        const double y0 = std::floor((m.oy - m.area.bottom) / m.s / step) * step, y1 = (m.oy - m.area.top) / m.s;
        for (double y = y0; y <= y1; y += step) c->drawLine(CPoint(m.area.left, m.oy - y * m.s), CPoint(m.area.right, m.oy - y * m.s));
    }
    void drawMics(CDrawContext* c, const Map& map, bool side)
    {
        for (int m = 0; m < count_; ++m)
        {
            const bool on = ctx_.plain(key(m, "on"), 0.0) > 0.5;
            const bool air = isAir(m);
            if (side && !air) continue;
            const double x = ctx_.plain(key(m, "x"), 0.0), y = ctx_.plain(key(m, "y"), 0.0), z = ctx_.plain(key(m, "z"), 0.0);
            CColor col = theme::mic[m % 4];
            if (!on) col.alpha = 70;
            const double az = ctx_.plain(key(m, "azimuth"), 0.0) * kPi / 180.0, el = ctx_.plain(key(m, "elevation"), 0.0) * kPi / 180.0;
            const CPoint pt(map.ox + x * map.s, map.oy - (side ? z : y) * map.s);
            c->setFillColor(col);
            c->setFrameColor(col);
            c->setLineWidth(1.5);
            const double rad = 6.0 + std::clamp(peak_[m % 4] * 60.0, 0.0, 6.0) * (side ? 0.0 : 1.0);
            if (air)
            {
                c->drawEllipse(CRect(pt.x - rad, pt.y - rad, pt.x + rad, pt.y + rad), kDrawFilled);
                if (!side)
                    c->drawLine(pt, CPoint(pt.x + std::sin(az) * 18.0 * std::cos(el), pt.y - std::cos(az) * 18.0 * std::cos(el)));
                else
                    c->drawLine(pt, CPoint(pt.x + std::sin(az) * 18.0 * std::cos(el), pt.y - std::sin(el) * 18.0));
            }
            else
                c->drawRect(CRect(pt.x - 5, pt.y - 5, pt.x + 5, pt.y + 5), kDrawFilled);
            c->setFont(theme::font(8.5, true));
            c->setFontColor(theme::onAccent(theme::mic[m % 4]));
            c->drawString(std::to_string(m + 1).c_str(), CRect(pt.x - 6, pt.y - 6, pt.x + 6, pt.y + 6), kCenterText);
        }
    }
    void hitMic(const CPoint& p, int& mic, bool& side) const
    {
        mic = -1;
        side = false;
        double best = 10.0;
        const Map t = topMap(), s = sideMap();
        for (int m = 0; m < count_; ++m)
        {
            const double x = ctx_.plain(key(m, "x"), 0.0), y = ctx_.plain(key(m, "y"), 0.0), z = ctx_.plain(key(m, "z"), 0.0);
            if (t.area.pointInside(p))
            {
                const double dt = std::hypot(p.x - (t.ox + x * t.s), p.y - (t.oy - y * t.s));
                if (dt < best)
                {
                    best = dt;
                    mic = m;
                    side = false;
                }
            }
            if (s.area.pointInside(p) && isAir(m))
            {
                const double ds = std::hypot(p.x - (s.ox + x * s.s), p.y - (s.oy - z * s.s));
                if (ds < best)
                {
                    best = ds;
                    mic = m;
                    side = true;
                }
            }
        }
    }
    int count_ = 0;
    int dragMic_ = -1;
    bool dragSide_ = false;
    ViewXform top_, side_;
    ViewXform* panning_ = nullptr;
    CPoint lastPan_;
    bool hoverReset_ = false;
    float peak_[4] {};
    int peakSlot_[4] = {-1, -1, -1, -1};
};

// =============================================================================================
// Body EQ: one small vertical fader per band (keys "<prefix>N_gain"), labelled with the mode frequency the engine
// reports for it (telemetry key "<prefix>N_hz"). Drag = gain, double-click or Shift-click = 0 dB, wheel = 0.5 dB.
// =============================================================================================
class ModeEqView final : public CustomView
{
public:
    ModeEqView(const CRect& r, ViewContext& ctx) : CustomView(r, ctx)
    {
        for (int b = 1; b <= 16; ++b)
        {
            const std::string k = "body_eq.band" + std::to_string(b) + "_gain";
            if (!ctx.spec(k)) break;
            keys_.push_back(k);
            int slot = -1;
            for (const auto& t : ctx.descriptor().telemetry)
                if (t.key == "body_eq.band" + std::to_string(b) + "_hz") slot = t.slot;
            slots_.push_back(slot);
        }
        hz_.assign(keys_.size(), 0.0f);
    }
    bool wantsTelemetry() const override { return true; }
    void onTelemetry() override
    {
        bool changed = false;
        if (const TelemetryFrame* t = ctx_.telemetry())
            for (size_t i = 0; i < slots_.size(); ++i)
                if (slots_[i] >= 0 && t->values[slots_[i]] != hz_[i])
                {
                    hz_[i] = t->values[slots_[i]];
                    changed = true;
                }
        if (changed) invalid();
    }
    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        c->setFillColor(theme::bg);
        roundRect(c, r, theme::radius * 0.67, CDrawContext::kPathFilled);
        const CColor acc = theme::accent(Accent::Air);
        for (size_t i = 0; i < keys_.size(); ++i)
        {
            const CRect col = column(static_cast<int>(i)), tr = track(static_cast<int>(i));
            const ParamSpec* p = ctx_.spec(keys_[i]);
            const double v = ctx_.plain(keys_[i], 0.0), lo = p ? p->minValue : -18.0, hi = p ? p->maxValue : 18.0;
            const double y0 = yOf(tr, 0.0, lo, hi), y = yOf(tr, v, lo, hi);
            c->setFillColor(theme::track);
            roundRect(c, CRect(tr.getCenter().x - 2, tr.top, tr.getCenter().x + 2, tr.bottom), 2.0, CDrawContext::kPathFilled);
            c->setFillColor(static_cast<int>(i) == drag_ || static_cast<int>(i) == hover_ ? acc : theme::textDim);
            c->drawRect(CRect(tr.getCenter().x - 3, std::min(y, y0), tr.getCenter().x + 3, std::max(y, y0) + 1), kDrawFilled);
            c->setFillColor(theme::text);
            c->drawEllipse(CRect(tr.getCenter().x - 4.5, y - 4.5, tr.getCenter().x + 4.5, y + 4.5), kDrawFilled);
            c->setFont(theme::font(8.5, true));
            c->setFontColor(std::abs(v) > 0.05 ? theme::text : theme::textDim);
            c->drawString(fmt("%+.1f", v).c_str(), CRect(col.left, col.top, col.right, col.top + 12), kCenterText);
            c->setFont(theme::font(8.5));
            c->setFontColor(theme::textDim);
            const double f = hz_[i];
            const std::string fl = f <= 0.0 ? "-" : f < 1000.0 ? fmt("%.0f", f) : fmt("%.2gk", f / 1000.0);
            c->drawString(fl.c_str(), CRect(col.left, col.bottom - 12, col.right, col.bottom), kCenterText);
        }
        // 0 dB guide
        if (!keys_.empty())
        {
            const CRect t0 = track(0);
            const ParamSpec* p = ctx_.spec(keys_[0]);
            const double y0 = yOf(t0, 0.0, p ? p->minValue : -18.0, p ? p->maxValue : 18.0);
            CColor g = theme::panelEdge;
            g.alpha = 160;
            c->setFrameColor(g);
            c->setLineWidth(1.0);
            c->drawLine(CPoint(r.left + 4, y0), CPoint(r.right - 4, y0));
        }
        setDirty(false);
    }
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (!buttons.isLeftButton()) return kMouseEventNotHandled;
        const int i = hit(where);
        if (i < 0) return kMouseEventNotHandled;
        if (buttons.isDoubleClick() || buttons.isShiftSet())
        {
            setParam(ctx_, keys_[static_cast<size_t>(i)], 0.0);
            invalid();
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        drag_ = i;
        lastY_ = where.y;
        dragValue_ = ctx_.plain(keys_[static_cast<size_t>(i)], 0.0);
        ctx_.begin(keys_[static_cast<size_t>(i)]);
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseMoved(CPoint& where, const CButtonState& buttons) override
    {
        if (drag_ >= 0 && buttons.isLeftButton())
        {
            const ParamSpec* p = ctx_.spec(keys_[static_cast<size_t>(drag_)]);
            const double perPx = (buttons.getModifierState() & kControl) ? 0.02 : 0.15;
            dragValue_ -= (where.y - lastY_) * perPx;
            lastY_ = where.y;
            const double v = p ? clampPlain(*p, dragValue_) : dragValue_;
            ctx_.perform(keys_[static_cast<size_t>(drag_)], v);
            describe(drag_);
            invalid();
            return kMouseEventHandled;
        }
        const int h = hit(where);
        if (h != hover_)
        {
            hover_ = h;
            invalid();
        }
        if (h >= 0) describe(h);
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseUp(CPoint&, const CButtonState&) override
    {
        if (drag_ >= 0) ctx_.end(keys_[static_cast<size_t>(drag_)]);
        drag_ = -1;
        invalid();
        return kMouseEventHandled;
    }
    void onMouseWheelEvent(MouseWheelEvent& e) override
    {
        const int i = hit(e.mousePosition);
        if (i < 0) return CustomView::onMouseWheelEvent(e);
        const ParamSpec* p = ctx_.spec(keys_[static_cast<size_t>(i)]);
        const double v = ctx_.plain(keys_[static_cast<size_t>(i)], 0.0) + (e.deltaY > 0 ? 0.5 : -0.5);
        setParam(ctx_, keys_[static_cast<size_t>(i)], p ? clampPlain(*p, v) : v);
        describe(i);
        e.consumed = true;
        invalid();
    }
    void onMouseExitEvent(MouseExitEvent& e) override
    {
        hover_ = -1;
        invalid();
        CustomView::onMouseExitEvent(e);
    }

private:
    CRect column(int i) const
    {
        const CRect r = getViewSize();
        const double w = (r.getWidth() - 8.0) / std::max<size_t>(1, keys_.size());
        return CRect(r.left + 4 + i * w, r.top + 3, r.left + 4 + (i + 1) * w, r.bottom - 3);
    }
    CRect track(int i) const
    {
        const CRect c = column(i);
        return CRect(c.left, c.top + 16, c.right, c.bottom - 16);
    }
    static double yOf(const CRect& t, double v, double lo, double hi) { return t.bottom - (std::clamp(v, lo, hi) - lo) / (hi - lo) * t.getHeight(); }
    int hit(const CPoint& p) const
    {
        for (size_t i = 0; i < keys_.size(); ++i)
            if (column(static_cast<int>(i)).pointInside(p)) return static_cast<int>(i);
        return -1;
    }
    void describe(int i)
    {
        const double f = hz_[static_cast<size_t>(i)];
        ctx_.status(fmt("Body EQ band %.0f", i + 1.0) + (f > 0.0 ? fmt(" at the mode %.0f Hz", f) : std::string()) +
                    fmt(": %+.1f dB", ctx_.plain(keys_[static_cast<size_t>(i)], 0.0)) +
                    "  -  follows the body's strongest mode in its octave; drag, wheel, double-click = 0 dB");
    }
    std::vector<std::string> keys_;
    std::vector<int> slots_;
    std::vector<float> hz_;
    int drag_ = -1, hover_ = -1;
    double lastY_ = 0.0, dragValue_ = 0.0;
};

// =============================================================================================
// MIDI controller map (descriptor.midiMapProperty): list of mappings with remove buttons, Learn (pick a parameter,
// then move a controller: the engine reports the last controller as telemetry "last_cc"), defaults and clear.
// =============================================================================================
class MidiMapView final : public CustomView
{
public:
    MidiMapView(const CRect& r, ViewContext& ctx) : CustomView(r, ctx)
    {
        for (const auto& t : ctx.descriptor().telemetry)
        {
            if (t.key == "last_cc") ccSlot_ = t.slot;
            if (t.key == "last_cc_value") valSlot_ = t.slot;
        }
    }
    bool wantsTelemetry() const override { return true; }
    void onTelemetry() override
    {
        const TelemetryFrame* t = ctx_.telemetry();
        if (!t || ccSlot_ < 0) return;
        const int cc = static_cast<int>(std::lround(t->values[ccSlot_]));
        const float val = valSlot_ >= 0 ? t->values[valSlot_] : 0.0f;
        if (learn_ >= 0 && cc >= 0 && cc < 128 && (cc != baseCC_ || val != baseVal_))
        {
            MidiMap m = map();
            for (auto& x : m)
                if (x == learn_) x = -1; // one controller per parameter
            m[static_cast<size_t>(cc)] = learn_;
            commit(m);
            ctx_.status("CC " + std::to_string(cc) + " now moves " + ctx_.descriptor().params.at(static_cast<size_t>(learn_)).name);
            learn_ = -1;
        }
        if (cc != shownCC_)
        {
            shownCC_ = cc;
            invalid();
        }
    }
    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        static const char* names[3] = {"Learn...", "Defaults", "Clear all"};
        for (int b = 0; b < 3; ++b)
        {
            const CRect br = button(b);
            const bool active = b == 0 && learn_ >= 0;
            c->setFillColor(active ? theme::accent(Accent::Default) : theme::track);
            roundRect(c, br, theme::radius * 0.67, CDrawContext::kPathFilled);
            c->setFont(theme::font(9.5, true));
            c->setFontColor(active ? theme::onAccent(theme::accent(Accent::Default)) : theme::text);
            c->drawString(active ? "Cancel" : names[b], br, kCenterText);
        }
        c->setFont(theme::font(9.5));
        c->setFontColor(learn_ >= 0 ? theme::accent(Accent::Default) : theme::textDim);
        const std::string info = learn_ >= 0 ? "Move a knob, fader or pedal for: " + ctx_.descriptor().params.at(static_cast<size_t>(learn_)).name
                                 : shownCC_ >= 0 ? "Last controller received: CC " + std::to_string(shownCC_)
                                                 : "No controller received yet";
        c->drawString(info.c_str(), CRect(button(2).right + 12, button(2).top, r.right - 4, button(2).bottom), kLeftText);
        // mappings
        const MidiMap m = map();
        int row = 0;
        for (int cc = 0; cc < 128; ++cc)
        {
            const int idx = m[static_cast<size_t>(cc)];
            if (idx < 0) continue;
            const CRect rr = rowRect(row);
            if (rr.bottom > r.bottom) break;
            if (row % 2 == 0)
            {
                c->setFillColor(theme::bg);
                c->drawRect(rr, kDrawFilled);
            }
            const ParamSpec& p = ctx_.descriptor().params.at(static_cast<size_t>(idx));
            const std::string ccName = midiControllerName(cc);
            c->setFont(theme::font(9.5, true));
            c->setFontColor(theme::text);
            c->drawString(("CC " + std::to_string(cc)).c_str(), CRect(rr.left + 8, rr.top, rr.left + 60, rr.bottom), kLeftText);
            c->setFont(theme::font(9.5));
            c->setFontColor(theme::textDim);
            c->drawString(ccName.c_str(), CRect(rr.left + 60, rr.top, rr.left + 190, rr.bottom), kLeftText);
            c->setFontColor(theme::text);
            c->drawString((p.name + (p.group.empty() ? "" : "   (" + p.group + ")")).c_str(), CRect(rr.left + 190, rr.top, rr.right - 30, rr.bottom),
                          kLeftText);
            const CRect x = removeRect(row);
            c->setFillColor(theme::track);
            roundRect(c, x, theme::radius * 0.5, CDrawContext::kPathFilled);
            c->setFontColor(theme::text);
            c->drawString("x", x, kCenterText);
            ++row;
        }
        if (row == 0)
        {
            c->setFontColor(theme::textDim);
            c->drawString("No controllers mapped.", rowRect(0), kLeftText);
        }
        setDirty(false);
    }
    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (!buttons.isLeftButton()) return kMouseEventNotHandled;
        if (button(0).pointInside(where))
        {
            if (learn_ >= 0)
                learn_ = -1;
            else
                pickParameter(where);
            invalid();
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        if (button(1).pointInside(where))
        {
            ctx_.setProperty(ctx_.descriptor().midiMapProperty, "");
            invalid();
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        if (button(2).pointInside(where))
        {
            MidiMap m;
            m.fill(-1);
            commit(m);
            return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
        }
        const MidiMap m = map();
        int row = 0;
        for (int cc = 0; cc < 128; ++cc)
        {
            if (m[static_cast<size_t>(cc)] < 0) continue;
            if (removeRect(row).pointInside(where))
            {
                MidiMap n = m;
                n[static_cast<size_t>(cc)] = -1;
                commit(n);
                return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
            }
            ++row;
        }
        return kMouseEventNotHandled;
    }
    CMouseEventResult onMouseMoved(CPoint&, const CButtonState&) override
    {
        ctx_.status("MIDI controllers mapped to parameters (saved with the preset / project). Learn: pick a parameter, then move a "
                    "controller.");
        return kMouseEventHandled;
    }

private:
    MidiMap map() const
    {
        const PluginDescriptor& d = ctx_.descriptor();
        return d.midiMapProperty.empty() ? defaultMidiMap(d) : decodeMidiMap(d, ctx_.property(d.midiMapProperty));
    }
    void commit(const MidiMap& m)
    {
        const PluginDescriptor& d = ctx_.descriptor();
        if (!d.midiMapProperty.empty()) ctx_.setProperty(d.midiMapProperty, encodeMidiMap(d, m));
        invalid();
    }
    CRect button(int i) const
    {
        const CRect r = getViewSize();
        return CRect(r.left + 4 + i * 92, r.top + 4, r.left + 4 + i * 92 + 86, r.top + 26);
    }
    CRect rowRect(int i) const
    {
        const CRect r = getViewSize();
        return CRect(r.left + 4, r.top + 34 + i * 22, r.right - 4, r.top + 34 + (i + 1) * 22);
    }
    CRect removeRect(int i) const
    {
        const CRect rr = rowRect(i);
        return CRect(rr.right - 24, rr.top + 3, rr.right - 6, rr.bottom - 3);
    }
    /** Pops up the parameters (grouped like the host sees them); the chosen one waits for a controller. */
    void pickParameter(const CPoint& where)
    {
        CFrame* frame = ctx_.hostFrame();
        if (!frame) return;
        const PluginDescriptor& d = ctx_.descriptor();
        auto menu = makeOwned<COptionMenu>();
        std::vector<std::pair<std::string, COptionMenu*>> groups;
        for (size_t i = 0; i < d.params.size(); ++i)
        {
            const ParamSpec& p = d.params.at(i);
            if (!(p.flags & kParamAutomatable) || (p.flags & (kParamHidden | kParamIsBypass))) continue;
            const std::string g = p.group.empty() ? "Other" : p.group;
            COptionMenu* sub = nullptr;
            for (auto& [name, m] : groups)
                if (name == g) sub = m;
            if (!sub)
            {
                sub = new COptionMenu();
                groups.emplace_back(g, sub);
            }
            sub->addEntry(p.name.c_str())->setTag(static_cast<int32_t>(i));
        }
        for (auto& [name, sub] : groups)
        {
            menu->addEntry(sub, name.c_str());
            sub->forget();
        }
        CPoint at = where;
        localToFrame(at);
        const TelemetryFrame* t = ctx_.telemetry();
        baseCC_ = t && ccSlot_ >= 0 ? static_cast<int>(std::lround(t->values[ccSlot_])) : -1;
        baseVal_ = t && valSlot_ >= 0 ? t->values[valSlot_] : 0.0f;
        menu->popup(frame, at, [this](COptionMenu* m) {
            int32_t idx = -1;
            if (COptionMenu* last = m->getLastItemMenu(idx))
                if (CMenuItem* item = last->getEntry(idx))
                {
                    learn_ = item->getTag();
                    const TelemetryFrame* tf = ctx_.telemetry();
                    baseCC_ = tf && ccSlot_ >= 0 ? static_cast<int>(std::lround(tf->values[ccSlot_])) : -1;
                    baseVal_ = tf && valSlot_ >= 0 ? tf->values[valSlot_] : 0.0f;
                    invalid();
                }
        });
    }
    int ccSlot_ = -1, valSlot_ = -1;
    int learn_ = -1, baseCC_ = -1, shownCC_ = -1;
    float baseVal_ = 0.0f;
};

// =============================================================================================
// Per-key curve editor for every KeyCurve property in the descriptor
// =============================================================================================
class KeymapEditorView final : public CustomView
{
public:
    KeymapEditorView(const CRect& r, ViewContext& ctx) : CustomView(r, ctx)
    {
        for (const auto& p : ctx.descriptor().properties)
            if (p.kind == PropertySpec::Kind::KeyCurve) props_.push_back(&p);
        lo_ = std::max(0, ctx.descriptor().keyLow);
        hi_ = std::min(127, ctx.descriptor().keyHigh);
        load();
    }

    void refresh() override
    {
        if (!painting_) load();
        invalid();
    }

    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        c->setFillColor(theme::bg);
        roundRect(c, r, theme::radius * 0.67, CDrawContext::kPathFilled);
        if (props_.empty()) return;
        // tabs and buttons
        c->setFont(theme::font(10.0, true));
        for (size_t i = 0; i < props_.size(); ++i)
        {
            const CRect t = tabRect(static_cast<int>(i));
            c->setFillColor(static_cast<int>(i) == sel_ ? theme::accent(Accent::Tuning) : theme::track);
            roundRect(c, t, theme::radius * 0.67, CDrawContext::kPathFilled);
            c->setFontColor(static_cast<int>(i) == sel_ ? theme::bg : theme::text);
            c->drawString(props_[i]->name.c_str(), t, kCenterText);
        }
        for (int bi = 0; bi < 3; ++bi)
        {
            static const char* names[] = {"Reset", "Smooth", "Ramp"};
            const CRect t = buttonRect(bi);
            c->setFillColor(theme::track);
            roundRect(c, t, theme::radius * 0.67, CDrawContext::kPathFilled);
            c->setFontColor(theme::text);
            c->drawString(names[bi], t, kCenterText);
        }
        // graph
        const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
        const CRect g = graphRect();
        c->setFillColor(theme::panel);
        c->drawRect(g, kDrawFilled);
        const double yDef = valueY(p.defaultValue);
        c->setFrameColor(theme::panelEdge);
        c->setLineWidth(1.0);
        c->drawLine(CPoint(g.left, yDef), CPoint(g.right, yDef));
        const int n = hi_ - lo_ + 1;
        const double bw = g.getWidth() / n;
        const CColor col = theme::accent(Accent::Tuning);
        for (int k = lo_; k <= hi_; ++k)
        {
            const double x0 = g.left + (k - lo_) * bw;
            const double y = valueY(values_[static_cast<size_t>(k)]);
            c->setFillColor(isBlackKey(k) ? mix(col, theme::bg, 0.35) : col);
            c->drawRect(CRect(x0 + 0.5, std::min(y, yDef), x0 + bw - 0.5, std::max(y, yDef) + 1.0), kDrawFilled);
            if (k % 12 == 0)
            {
                c->setFont(theme::font(8.0));
                c->setFontColor(theme::textDim);
                c->drawString(noteName(k).c_str(), CRect(x0 - 10, g.bottom + 1, x0 + 20, g.bottom + 12), kLeftText);
            }
        }
        c->setFont(theme::font(8.5));
        c->setFontColor(theme::textDim);
        c->drawString(fmtVal(p, p.maxValue).c_str(), CRect(g.right - 80, g.top + 1, g.right - 3, g.top + 12), kRightText);
        c->drawString(fmtVal(p, p.minValue).c_str(), CRect(g.right - 80, g.bottom - 12, g.right - 3, g.bottom - 1), kRightText);
        setDirty(false);
    }

    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (props_.empty()) return kMouseEventNotHandled;
        for (size_t i = 0; i < props_.size(); ++i)
            if (tabRect(static_cast<int>(i)).pointInside(where))
            {
                sel_ = static_cast<int>(i);
                load();
                invalid();
                return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
            }
        for (int bi = 0; bi < 3; ++bi)
            if (buttonRect(bi).pointInside(where))
            {
                action(bi);
                return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
            }
        if (!graphRect().pointInside(where)) return kMouseEventNotHandled;
        painting_ = true;
        reset_ = !buttons.isLeftButton() || buttons.isAltSet();
        lastKey_ = -1;
        paint(where);
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseMoved(CPoint& where, const CButtonState& buttons) override
    {
        if (painting_ && (buttons.isLeftButton() || buttons.isRightButton()))
        {
            paint(where);
            return kMouseEventHandled;
        }
        if (!props_.empty() && graphRect().pointInside(where))
        {
            const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
            const int k = keyAt(where);
            ctx_.status(p.name + "  " + noteName(k) + ": " + fmtVal(p, values_[static_cast<size_t>(k)]) + "  -  " + p.help +
                        "  (drag to draw, right-click / Alt = reset)");
        }
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseUp(CPoint&, const CButtonState&) override
    {
        if (painting_) commit();
        painting_ = false;
        return kMouseEventHandled;
    }

private:
    CRect tabRect(int i) const
    {
        const CRect r = getViewSize();
        const double avail = r.getWidth() - 16.0 - 3 * 64.0 - 12.0;
        const double w = std::min(110.0, avail / std::max<size_t>(1, props_.size()) - 4.0);
        return CRect(r.left + 8 + i * (w + 4), r.top + 6, r.left + 8 + i * (w + 4) + w, r.top + 26);
    }
    CRect buttonRect(int i) const
    {
        const CRect r = getViewSize();
        return CRect(r.right - 8 - (3 - i) * 64, r.top + 6, r.right - 8 - (3 - i) * 64 + 60, r.top + 26);
    }
    CRect graphRect() const
    {
        const CRect r = getViewSize();
        return CRect(r.left + 8, r.top + 34, r.right - 8, r.bottom - 16);
    }
    double valueY(double v) const
    {
        const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
        const CRect g = graphRect();
        const double t = (v - p.minValue) / std::max(1e-9f, p.maxValue - p.minValue);
        return g.bottom - std::clamp(t, 0.0, 1.0) * g.getHeight();
    }
    int keyAt(const CPoint& p) const
    {
        const CRect g = graphRect();
        const int n = hi_ - lo_ + 1;
        return std::clamp(lo_ + static_cast<int>((p.x - g.left) / (g.getWidth() / n)), lo_, hi_);
    }
    static std::string fmtVal(const PropertySpec& p, double v) { return fmt("%.3g", v) + (p.unit.empty() ? "" : " " + p.unit); }
    void load()
    {
        if (props_.empty()) return;
        const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
        values_ = decodeKeyCurve(ctx_.property(p.key), p.defaultValue);
    }
    void commit()
    {
        const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
        ctx_.setProperty(p.key, encodeKeyCurve(values_, p.defaultValue));
    }
    void paint(const CPoint& where)
    {
        const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
        const CRect g = graphRect();
        const int k = keyAt(where);
        const double t = std::clamp((g.bottom - where.y) / g.getHeight(), 0.0, 1.0);
        const double v = reset_ ? p.defaultValue : p.minValue + t * (p.maxValue - p.minValue);
        const int a = lastKey_ < 0 ? k : std::min(k, lastKey_), b = lastKey_ < 0 ? k : std::max(k, lastKey_);
        for (int i = a; i <= b; ++i)
        {
            const double f = (lastKey_ < 0 || a == b) ? 1.0 : static_cast<double>(i - lastKey_) / (k - lastKey_);
            values_[static_cast<size_t>(i)] = static_cast<float>(lastKey_ < 0 || reset_ ? v : lerpV(lastVal_, v, f));
        }
        lastKey_ = k;
        lastVal_ = v;
        ctx_.status(p.name + "  " + noteName(k) + ": " + fmtVal(p, v));
        invalid();
    }
    static double lerpV(double a, double b, double t) { return a + (b - a) * std::clamp(t, 0.0, 1.0); }
    void action(int bi)
    {
        const PropertySpec& p = *props_[static_cast<size_t>(sel_)];
        if (bi == 0)
            std::fill(values_.begin(), values_.end(), p.defaultValue);
        else if (bi == 1)
        {
            std::vector<float> s = values_;
            for (int k = lo_ + 1; k < hi_; ++k)
                s[static_cast<size_t>(k)] = 0.25f * values_[static_cast<size_t>(k - 1)] + 0.5f * values_[static_cast<size_t>(k)] + 0.25f * values_[static_cast<size_t>(k + 1)];
            values_ = s;
        }
        else
        {
            const float a = values_[static_cast<size_t>(lo_)], b = values_[static_cast<size_t>(hi_)];
            for (int k = lo_; k <= hi_; ++k) values_[static_cast<size_t>(k)] = a + (b - a) * static_cast<float>(k - lo_) / static_cast<float>(hi_ - lo_);
        }
        commit();
        invalid();
    }

    std::vector<const PropertySpec*> props_;
    std::vector<float> values_;
    int sel_ = 0, lo_ = 21, hi_ = 108;
    bool painting_ = false, reset_ = false;
    int lastKey_ = -1;
    double lastVal_ = 0.0;
};

// =============================================================================================
// Loader for text properties (Scala .scl / .kbm)
// =============================================================================================
class FileLoaderView final : public CustomView
{
public:
    FileLoaderView(const CRect& r, ViewContext& ctx) : CustomView(r, ctx)
    {
        for (const auto& p : ctx.descriptor().properties)
            if (p.kind == PropertySpec::Kind::Text) props_.push_back(&p);
    }

    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setDrawMode(kAntiAliasing);
        for (size_t i = 0; i < props_.size(); ++i)
        {
            const PropertySpec& p = *props_[i];
            const CRect row = rowRect(static_cast<int>(i));
            c->setFont(theme::font(9.5, true));
            c->setFontColor(theme::text);
            c->drawString(p.name.c_str(), CRect(row.left, row.top, row.left + 110, row.bottom), kLeftText);
            for (int b = 0; b < 2; ++b)
            {
                const CRect br = button(static_cast<int>(i), b);
                c->setFillColor(theme::track);
                roundRect(c, br, theme::radius * 0.67, CDrawContext::kPathFilled);
                c->setFontColor(theme::text);
                c->drawString(b == 0 ? ("Load ." + p.fileExtension).c_str() : "Clear", br, kCenterText);
            }
            c->setFont(theme::font(9.5));
            c->setFontColor(theme::textDim);
            c->drawString(describe(ctx_.property(p.key)).c_str(), CRect(button(static_cast<int>(i), 1).right + 8, row.top, r.right - 4, row.bottom),
                          kLeftText);
        }
        setDirty(false);
    }

    CMouseEventResult onMouseDown(CPoint& where, const CButtonState& buttons) override
    {
        if (!buttons.isLeftButton()) return kMouseEventNotHandled;
        for (size_t i = 0; i < props_.size(); ++i)
        {
            if (button(static_cast<int>(i), 1).pointInside(where))
            {
                ctx_.setProperty(props_[i]->key, "");
                invalid();
                return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
            }
            if (button(static_cast<int>(i), 0).pointInside(where))
            {
                load(*props_[i]);
                return kMouseDownEventHandledButDontNeedMovedOrUpEvents;
            }
        }
        return kMouseEventNotHandled;
    }
    CMouseEventResult onMouseMoved(CPoint&, const CButtonState&) override
    {
        if (!props_.empty()) ctx_.status(props_[0]->help);
        return kMouseEventHandled;
    }

private:
    CRect rowRect(int i) const
    {
        const CRect r = getViewSize();
        const double h = std::min(26.0, r.getHeight() / std::max<size_t>(1, props_.size()));
        return CRect(r.left + 4, r.top + i * h, r.right - 4, r.top + (i + 1) * h);
    }
    CRect button(int i, int b) const
    {
        const CRect row = rowRect(i);
        const double x = row.left + 112 + b * 74;
        return CRect(x, row.top + 3, x + 70, row.bottom - 3);
    }
    static std::string describe(const std::string& text)
    {
        if (text.empty()) return "(none)";
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '!') continue;
            return line;
        }
        return "(loaded)";
    }
    void load(const PropertySpec& p)
    {
        auto* sel = CNewFileSelector::create(ctx_.hostFrame(), CNewFileSelector::kSelectFile);
        if (!sel) return;
        sel->setTitle(("Load " + p.name).c_str());
        sel->addFileExtension(CFileExtension(p.name.c_str(), p.fileExtension.c_str()));
        const std::string key = p.key;
        sel->run([this, key](CNewFileSelector* s) {
            if (s->getNumSelectedFiles() == 0) return;
            std::ifstream in(s->getSelectedFile(0), std::ios::binary);
            if (!in)
            {
                ctx_.status("Could not open the file");
                return;
            }
            std::stringstream ss;
            ss << in.rdbuf();
            ctx_.setProperty(key, ss.str());
            ctx_.status("Loaded " + std::string(s->getSelectedFile(0)));
            invalid();
        });
        sel->forget();
    }
    std::vector<const PropertySpec*> props_;
};

} // namespace

CustomView* createCustomView(const std::string& id, const CRect& r, ViewContext& ctx)
{
    if (id == "keyboard") return new KeyboardView(r, ctx);
    if (id == "string_diagram") return new StringDiagramView(r, ctx);
    if (id == "mic_placement") return new MicPlacementView(r, ctx);
    if (id == "keymap_editor") return new KeymapEditorView(r, ctx);
    if (id == "scala_loader") return new FileLoaderView(r, ctx);
    if (id == "mode_eq") return new ModeEqView(r, ctx);
    if (id == "midi_map") return new MidiMapView(r, ctx);
    return nullptr;
}

} // namespace sim::gui
