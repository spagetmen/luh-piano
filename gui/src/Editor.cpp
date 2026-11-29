// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
//
// GUI - editor generated from the PluginDescriptor.
//
// Layout: header (name, presets, global controls, meters, settings), page tabs, the selected page, the footer view
// (keyboard) and a status bar. Pages are rows of panels on a 12-column grid: a row always spans the full width,
// panels in a row share one height, every panel has the same title row and padding, and items sit on the panel's own
// cell grid, vertically centred in their row. The settings panel (performance, MIDI, interface, About) overlays the
// pages; interface preferences are per user (not per preset) and rebuild the editor when changed.
#include "sim/gui/Editor.hpp"

#include "Theme.hpp"
#include "Views.hpp"
#include "Widgets.hpp"

#include "sim/model/StateCodec.hpp"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfileselector.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/controls/cscrollbar.h"
#include "vstgui/lib/cscrollview.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/platform/platformfwd.h"
#include "vstgui/lib/vstguiinit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace sim::gui {

namespace {

constexpr double kScales[] = {0.75, 0.9, 1.0, 1.15, 1.3, 1.5, 1.75, 2.0};
constexpr double kKnobH = 74.0;  ///< caption + knob + value
constexpr double kSmallH = 40.0; ///< caption + menu / field / toggle / readout
constexpr double kRowH = 78.0;   ///< custom views: rows * kRowH
constexpr double kHeaderH = 64.0;
constexpr double kTabsH = 30.0;
constexpr double kFooterH = 86.0;
constexpr double kStatusH = 22.0;
constexpr double kStripRowH = 24.0; ///< row height in channel-strip sections
constexpr double kMeterH = 8.0;
constexpr double kMargin = 10.0; ///< page edge
constexpr double kGap = 8.0;     ///< between panels
constexpr double kPad = 10.0;    ///< panel side / bottom padding
constexpr double kTitleH = 32.0; ///< panel title row + spacing
constexpr double kItemGap = 6.0; ///< between rows of items

// file extension of saved instruments; files from before the rename are read as well
constexpr const char* kFileExt = "luhpiano";
constexpr const char* kOldFileExt = "aseinst";

enum : int32_t
{
    kTagPreset = 1000000,
    kTagZoom,
    kTagPrefTheme,
    kTagPrefAccent,
    kTagPrefFont,
    kTagPrefText,
    kTagPrefCorners,
    kTagPrefTooltips,
    kTagPrefKeepPerf,
    kTagMacroBase = 1100000,
};

std::string fileStem(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    std::string s = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = s.find_last_of('.');
    if (dot != std::string::npos && dot > 0) s = s.substr(0, dot);
    return s;
}

/** "https://site.com/donate?utm..." -> "site.com/donate" (what the user is shown before a link opens). */
std::string displayUrl(const std::string& url)
{
    std::string s = url;
    const size_t scheme = s.find("://");
    if (scheme != std::string::npos) s = s.substr(scheme + 3);
    const size_t q = s.find_first_of("?#");
    if (q != std::string::npos) s = s.substr(0, q);
    if (s.rfind("www.", 0) == 0) s = s.substr(4);
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

/** Appends the placement of a link as a campaign tag when the URL already carries campaign tags. */
std::string tagged(const std::string& url, const char* placement)
{
    if (url.find("utm_") == std::string::npos) return url;
    return url + (url.find('?') == std::string::npos ? "?" : "&") + "utm_content=" + placement;
}

PlatformType platformOf(NativeWindow k)
{
    switch (k)
    {
        case NativeWindow::Win32HWND: return PlatformType::kHWND;
        case NativeWindow::CocoaNSView: return PlatformType::kNSView;
        case NativeWindow::X11Window: return PlatformType::kX11EmbedWindowID;
    }
    return PlatformType::kDefaultNative;
}

/** Multi-line text block. */
class TextBlock : public CView
{
public:
    TextBlock(const CRect& r, std::vector<std::string> lines) : CView(r), lines_(std::move(lines)) { setMouseEnabled(false); }
    void draw(CDrawContext* c) override
    {
        const CRect r = getViewSize();
        c->setFont(theme::font(10.5));
        c->setFontColor(theme::text);
        double y = r.top;
        for (const auto& l : lines_)
        {
            c->drawString(l.c_str(), CRect(r.left, y, r.right, y + 16), kLeftText);
            y += l.empty() ? 8 : 17;
        }
        setDirty(false);
    }

private:
    std::vector<std::string> lines_;
};

} // namespace

// =============================================================================================
struct Editor::Impl final : public VSTGUIEditorInterface, public IControlListener, public ViewContext
{
    Impl(const PluginDescriptor& d, IEditorHost& h) : desc(d), host(h)
    {
        // restore zoom and page from the adapter's editor state ("zoom=1.15;page=2")
        const std::string ui = host.getUiState();
        double z = 1.0;
        int p = 0;
        if (std::sscanf(ui.c_str(), "zoom=%lf;page=%d", &z, &p) >= 1)
        {
            userScale = std::clamp(z, 0.5, 2.5);
            page = std::max(0, p);
        }
        // "settings=N" opens the settings panel on tab N (editor review tool)
        const size_t st = ui.find("settings=");
        if (st != std::string::npos) openSettingsTab = std::atoi(ui.c_str() + st + 9);
        prefs = loadPrefs(desc.name);
        theme::apply(prefs);
    }

    // ---------------------------------------------------------------- VSTGUIEditorInterface
    void beginEdit(int32_t index) override
    {
        if (desc.params.find(static_cast<ParamId>(index))) host.beginGesture(static_cast<ParamId>(index));
    }
    void endEdit(int32_t index) override
    {
        if (desc.params.find(static_cast<ParamId>(index))) host.endGesture(static_cast<ParamId>(index));
    }

    // ---------------------------------------------------------------- IControlListener
    void valueChanged(CControl* c) override
    {
        const int32_t tag = c->getTag();
        if (tag == kTagPreset)
        {
            applyPreset(static_cast<int>(presetMenu->getCurrentIndex()));
            return;
        }
        if (tag == kTagZoom)
        {
            const int i = std::clamp(static_cast<int>(zoomMenu->getCurrentIndex()), 0, static_cast<int>(std::size(kScales)) - 1);
            setUserScale(kScales[i]);
            return;
        }
        if (tag >= kTagPrefTheme && tag <= kTagPrefKeepPerf)
        {
            changePref(tag, c);
            return;
        }
        if (tag >= kTagMacroBase && tag < kTagMacroBase + static_cast<int32_t>(macros.size()))
        {
            auto* menu = static_cast<FlatMenu*>(c);
            const int choice = static_cast<int>(menu->getCurrentIndex()) - 1; // entry 0 is the macro title
            menu->setCurrent(0);
            applyMacro(*macros[static_cast<size_t>(tag - kTagMacroBase)], choice);
            return;
        }
        const ParamSpec* p = desc.params.find(static_cast<ParamId>(tag));
        if (!p) return;
        if (isChoiceMenu(*p))
            if (auto* menu = dynamic_cast<COptionMenu*>(c))
            {
                // menu over a continuous param: entries are its named values, the last one is "Custom" (no change)
                const size_t i = static_cast<size_t>(std::max<int32_t>(0, menu->getCurrentIndex()));
                const double cur = host.paramValue(p->id);
                const double n = i < p->namedValues.size() ? toNormalized(*p, p->namedValues[i].first) : cur;
                if (n != cur) host.performGesture(p->id, n);
                syncControls(p->id, n, nullptr); // also puts the menu back on "Custom" if that was picked
                status(p->name + ":  " + formatValue(*p, toPlain(*p, n)), 60);
                for (auto* v : customs) v->refresh();
                return;
            }
        double n = std::clamp(static_cast<double>(c->getValueNormalized()), 0.0, 1.0);
        if (const int steps = stepCount(*p)) n = std::round(n * steps) / steps;
        host.performGesture(p->id, n);
        syncControls(p->id, n, c);
        status(p->name + ":  " + formatValue(*p, toPlain(*p, n)) + ((p->flags & kParamRestart) ? "  (applies when the host restarts the plug-in)" : ""),
               60);
        for (auto* v : customs) v->refresh();
    }

    // ---------------------------------------------------------------- ViewContext
    const PluginDescriptor& descriptor() const override { return desc; }
    const ParamSpec* spec(std::string_view key) const override { return desc.params.findByKey(key); }
    double plain(std::string_view key, double fallback) const override
    {
        const ParamSpec* p = spec(key);
        return p ? toPlain(*p, host.paramValue(p->id)) : fallback;
    }
    void begin(std::string_view key) override
    {
        if (const ParamSpec* p = spec(key)) host.beginGesture(p->id);
    }
    void perform(std::string_view key, double v) override
    {
        if (const ParamSpec* p = spec(key))
        {
            const double n = toNormalized(*p, v);
            host.performGesture(p->id, n);
            syncControls(p->id, n, nullptr);
        }
    }
    void end(std::string_view key) override
    {
        if (const ParamSpec* p = spec(key)) host.endGesture(p->id);
    }
    std::string property(std::string_view key) const override { return host.getProperty(key); }
    void setProperty(std::string_view key, std::string_view value) override
    {
        host.setProperty(key, value);
        for (auto* v : customs) v->refresh();
    }
    void playNote(int note, float velocity, bool on) override { host.playNote(note, velocity, on); }
    const TelemetryFrame* telemetry() const override { return haveTel ? &tel : nullptr; }
    void status(const std::string& text) override { status(text, 0); }
    VSTGUI::CFrame* hostFrame() const override { return VSTGUIEditorInterface::frame; }

    // ---------------------------------------------------------------- lifecycle
    bool open(void* parent, NativeWindow kind)
    {
        if (VSTGUIEditorInterface::frame) return false;
        auto* f = new CFrame(CRect(0, 0, Editor::kBaseWidth, Editor::kBaseHeight), this);
        VSTGUIEditorInterface::frame = f;
        f->setBackgroundColor(theme::bg);
        build();
        if (!f->open(parent, platformOf(kind)))
        {
            f->forget();
            VSTGUIEditorInterface::frame = nullptr;
            clearRefs();
            return false;
        }
        f->enableTooltips(prefs.tooltips, 800);
        applyZoom();
        timer = makeOwned<CVSTGUITimer>([this](CVSTGUITimer*) { onIdle(); }, 33, true);
        return true;
    }

    void close()
    {
        if (timer) timer->stop();
        timer = nullptr;
        if (auto* f = VSTGUIEditorInterface::frame)
        {
            VSTGUIEditorInterface::frame = nullptr;
            f->close(); // releases the frame and its children
        }
        clearRefs();
    }

    void clearRefs()
    {
        bound.clear();
        customs.clear();
        readouts.clear();
        macros.clear();
        pages.clear();
        settingsTabs.clear();
        presetMenu = zoomMenu = nullptr;
        settingsButton = nullptr;
        statusLabel = nullptr;
        presetLabel = nullptr;
        help = nullptr;
        tabs = nullptr;
        settingsTabBar = nullptr;
        settings = nullptr;
        meters[0] = meters[1] = nullptr;
        levelMeters.clear();
    }

    /** Re-creates every view (after an interface preference changed); keeps page, zoom and the open settings tab. */
    void rebuild()
    {
        CFrame* f = VSTGUIEditorInterface::frame;
        if (!f) return;
        const bool settingsOpen = settings && settings->isVisible();
        f->removeAll();
        clearRefs();
        theme::apply(prefs);
        f->setBackgroundColor(theme::bg);
        build();
        if (settingsOpen) showSettings(true);
        f->enableTooltips(prefs.tooltips, 800);
        f->invalid();
    }

    double absScale() const { return userScale * contentScale; }

    void applyZoom()
    {
        if (auto* f = VSTGUIEditorInterface::frame) f->setZoom(absScale());
    }

    void setUserScale(double s)
    {
        userScale = s;
        applyZoom();
        host.requestResize(static_cast<int>(std::lround(Editor::kBaseWidth * absScale())), static_cast<int>(std::lround(Editor::kBaseHeight * absScale())));
        saveUiState();
    }

    void saveUiState()
    {
        char b[64];
        std::snprintf(b, sizeof b, "zoom=%.3f;page=%d", userScale, page);
        host.setUiState(b);
    }

    // ---------------------------------------------------------------- building blocks
    struct Bound
    {
        CControl* control;
        ParamId id;
    };
    struct ReadoutBinding
    {
        Readout* view;
        const TelemetrySpec* spec;
    };

    void registerControl(CControl* c, const ParamSpec& p)
    {
        c->setDefaultValue(static_cast<float>(toNormalized(p, p.defaultValue)));
        c->setValueNormalized(static_cast<float>(host.paramValue(p.id)));
        c->setTooltipText(p.help.c_str());
        bound.push_back({c, p.id});
    }

    /** A menu param: a List, or a continuous param offered through its named values. */
    static bool isChoiceMenu(const ParamSpec& p) { return p.curve != ParamCurve::List && !p.namedValues.empty(); }
    static int choiceIndex(const ParamSpec& p, double n)
    {
        const int i = namedValueIndex(p, toPlain(p, n));
        return i < 0 ? static_cast<int>(p.namedValues.size()) : i; // last entry: "Custom"
    }

    FlatMenu* makeParamMenu(const CRect& r, const ParamSpec& p)
    {
        auto* m = new FlatMenu(r, this, static_cast<int32_t>(p.id));
        m->setHover(hoverFor(p), {});
        if (isChoiceMenu(p))
        {
            for (const auto& nv : p.namedValues) m->addEntry(nv.second.c_str());
            m->addEntry("Custom");
            m->setMin(0.0f);
            m->setMax(static_cast<float>(p.namedValues.size()));
            m->setDefaultValue(static_cast<float>(choiceIndex(p, toNormalized(p, p.defaultValue))));
            m->setValue(static_cast<float>(choiceIndex(p, host.paramValue(p.id))));
            m->setTooltipText(p.help.c_str());
            bound.push_back({m, p.id});
            return m;
        }
        for (const auto& s : p.items) m->addEntry(s.c_str());
        m->setMin(0.0f);
        m->setMax(static_cast<float>(std::max<size_t>(1, p.items.size()) - 1));
        registerControl(m, p);
        return m;
    }

    HoverCallback hoverFor(const ParamSpec& p)
    {
        const std::string text = p.name + (p.unit.empty() ? "" : "  [" + p.unit + "]") + "  -  " + p.help;
        return [this, text](const std::string&) { status(text, 0); };
    }

    static Widget resolveWidget(const LayoutItem& it, const ParamSpec& p)
    {
        if (it.widget != Widget::Auto) return it.widget;
        if (p.curve == ParamCurve::List) return Widget::Menu;
        if (p.curve == ParamCurve::Toggle) return Widget::Toggle;
        return Widget::Knob;
    }

    double itemHeight(const LayoutItem& it, bool strip) const
    {
        if (strip && it.kind != LayoutItem::Kind::Custom && it.kind != LayoutItem::Kind::Break) return kStripRowH;
        switch (it.kind)
        {
            case LayoutItem::Kind::Custom: return std::max(1, it.rows) * kRowH - 6.0;
            case LayoutItem::Kind::Macro:
            case LayoutItem::Kind::Meter:
            case LayoutItem::Kind::Readout: return kSmallH;
            case LayoutItem::Kind::Break: return 0.0;
            case LayoutItem::Kind::Param:
            {
                const ParamSpec* p = desc.params.find(it.param);
                if (!p) return 0.0;
                return resolveWidget(it, *p) == Widget::Knob ? kKnobH : kSmallH;
            }
        }
        return kSmallH;
    }

    struct Placed
    {
        const LayoutItem* item;
        CRect rect;
    };

    /** Items of a section on its cell grid (relative to the content origin); small items are centred in their row. */
    std::vector<Placed> layoutSection(const LayoutSection& s, double cellW, double& contentH) const
    {
        std::vector<Placed> out;
        const bool strip = s.style == SectionStyle::Strip;
        const double rowGap = strip ? 3.0 : kItemGap;
        const double g = strip ? 3.0 : 0.0; // strips: a small gutter between the cells of a row
        const int cols = std::max(1, s.columns);
        struct Cell
        {
            const LayoutItem* it;
            int col, span;
            double h;
        };
        std::vector<std::vector<Cell>> rows(1);
        int col = 0;
        for (const auto& it : s.items)
        {
            if (it.kind == LayoutItem::Kind::Break)
            {
                if (col > 0)
                {
                    rows.emplace_back();
                    col = 0;
                }
                continue;
            }
            const int span = std::clamp(it.span, 1, cols);
            const double ih = itemHeight(it, strip);
            if (ih <= 0.0) continue;
            if (col + span > cols)
            {
                rows.emplace_back();
                col = 0;
            }
            rows.back().push_back({&it, col, span, ih});
            col += span;
        }
        double y = 0.0;
        bool first = true;
        for (const auto& row : rows)
        {
            if (row.empty()) continue;
            double rh = 0.0;
            for (const auto& c : row) rh = std::max(rh, c.h);
            if (!first) y += rowGap;
            first = false;
            for (const auto& c : row)
            {
                const double top = c.it->kind == LayoutItem::Kind::Custom ? y : y + std::floor(0.5 * (rh - c.h));
                const double l = c.col * cellW + (c.col > 0 ? g : 0.0), r = (c.col + c.span) * cellW - (c.col + c.span < cols ? g : 0.0);
                out.push_back({c.it, CRect(l, top, r, top + c.h)});
            }
            y += rh;
        }
        contentH = y;
        return out;
    }

    struct PlacedSection
    {
        const LayoutSection* s;
        std::vector<Placed> items;
        CRect r;
    };

    /** Rows of sections on the 12-column grid of a page `width` wide. Returns the content height. */
    double layoutPage(const std::vector<LayoutSection>& sections, double width, std::vector<PlacedSection>& out) const
    {
        out.clear();
        const double unit = (width - 2.0 * kMargin + kGap) / kPageColumns;
        std::vector<std::vector<const LayoutSection*>> rows;
        int used = kPageColumns;
        for (const auto& s : sections)
        {
            const int w = std::clamp(s.width > 0 ? s.width : s.columns, 1, kPageColumns);
            if (rows.empty() || s.newRow || used + w > kPageColumns)
            {
                rows.emplace_back();
                used = 0;
            }
            rows.back().push_back(&s);
            used += w;
        }
        double y = kMargin;
        for (const auto& row : rows)
        {
            // widths in columns; a row that does not add up to 12 gives the rest to its last panel
            std::vector<int> w;
            int sum = 0;
            for (const auto* s : row)
            {
                w.push_back(std::clamp(s->width > 0 ? s->width : s->columns, 1, kPageColumns));
                sum += w.back();
            }
            if (sum < kPageColumns) w.back() += kPageColumns - sum;
            double rowH = 0.0;
            const size_t first = out.size();
            int colAt = 0;
            for (size_t i = 0; i < row.size(); ++i)
            {
                const LayoutSection& s = *row[i];
                const double left = kMargin + colAt * unit, right = kMargin + (colAt + w[i]) * unit - kGap;
                colAt += w[i];
                const double cellW = (right - left - 2.0 * kPad) / std::max(1, s.columns);
                double ch = 0.0;
                auto items = layoutSection(s, cellW, ch);
                const double h = kTitleH + ch + kPad;
                out.push_back({&s, std::move(items), CRect(left, y, right, y + h)});
                rowH = std::max(rowH, h);
            }
            for (size_t k = first; k < out.size(); ++k) out[k].r.bottom = y + rowH; // a row shares one height
            y += rowH + kGap;
        }
        return y - kGap + kMargin;
    }

    /** Adds the panels and controls of a laid-out page to a container. */
    void populate(CViewContainer* parent, const std::vector<PlacedSection>& secs)
    {
        for (const auto& s : secs)
        {
            const CColor col = theme::accent(s.s->accent);
            auto* panel = new SectionPanel(s.r, s.s->title, col);
            if (!s.s->help.empty()) panel->setTooltipText(s.s->help.c_str());
            parent->addView(panel);
            for (const auto& p : s.items)
            {
                CRect r = p.rect;
                r.offset(s.r.left + kPad, s.r.top + kTitleH);
                addItem(parent, *p.item, r, col, s.s->style == SectionStyle::Strip);
            }
        }
    }

    /** Caption at the left of a strip cell, returns the remaining control rect. */
    CRect stripCaption(CViewContainer* parent, const CRect& r, const std::string& text, bool show)
    {
        if (!show || text.empty()) return r;
        const double lw = std::clamp(r.getWidth() * 0.4, 30.0, 82.0);
        parent->addView(new Label(CRect(r.left, r.top, r.left + lw - 4, r.bottom), text, theme::textDim, kLeftText));
        return CRect(r.left + lw, r.top, r.right, r.bottom);
    }

    void addCaption(CViewContainer* parent, const CRect& r, const std::string& text)
    {
        parent->addView(new Label(CRect(r.left + 2, r.top, r.right - 2, r.top + 13), text, theme::textDim, kLeftText));
    }

    void addItem(CViewContainer* parent, const LayoutItem& it, const CRect& r, const CColor& accent, bool strip = false)
    {
        if (strip && it.kind == LayoutItem::Kind::Param)
        {
            const ParamSpec* p = desc.params.find(it.param);
            if (!p) return;
            const std::string label = it.label.empty() ? p->shortName : it.label;
            const ParamSpec def = *p;
            switch (resolveWidget(it, *p))
            {
                case Widget::Toggle:
                {
                    auto* t = new ToggleButton(CRect(r.left, r.top + 1, r.right, r.bottom - 1), this, static_cast<int32_t>(p->id), label, accent);
                    t->setHover(hoverFor(*p), {});
                    registerControl(t, *p);
                    parent->addView(t);
                    break;
                }
                case Widget::Menu:
                {
                    CRect c = stripCaption(parent, r, label, it.caption);
                    parent->addView(makeParamMenu(CRect(c.left, c.top + 1, c.right, c.bottom - 1), *p));
                    break;
                }
                default:
                {
                    CRect c = stripCaption(parent, r, label, it.caption);
                    auto* f = makeField(CRect(c.left, c.top + 1, c.right, c.bottom - 1), def);
                    f->setBoxed(true, accent, def.minValue < 0.0 && def.maxValue > 0.0 && def.curve == ParamCurve::Linear);
                    parent->addView(f);
                    break;
                }
            }
            return;
        }
        switch (it.kind)
        {
            case LayoutItem::Kind::Meter:
            {
                CRect m = r;
                if (strip)
                    m = CRect(r.left, r.getCenter().y - kMeterH * 0.5, r.right, r.getCenter().y + kMeterH * 0.5);
                else
                {
                    addCaption(parent, r, it.label.empty() ? "Level" : it.label);
                    m = CRect(r.left + 2, r.top + 22, r.right - 2, r.top + 22 + kMeterH);
                }
                auto* v = new PeakMeter(m);
                parent->addView(v);
                levelMeters.push_back({v, it.telemetrySlot});
                break;
            }
            case LayoutItem::Kind::Param:
            {
                const ParamSpec* p = desc.params.find(it.param);
                if (!p) return;
                const std::string label = it.label.empty() ? p->shortName : it.label;
                const ParamSpec def = *p;
                switch (resolveWidget(it, *p))
                {
                    case Widget::Menu:
                        addCaption(parent, r, label);
                        parent->addView(makeParamMenu(CRect(r.left + 2, r.top + 15, r.right - 2, r.top + 37), *p));
                        break;
                    case Widget::Toggle:
                    {
                        auto* t = new ToggleButton(CRect(r.left + 4, r.top + 14, r.right - 4, r.top + 37), this, static_cast<int32_t>(p->id), label, accent);
                        t->setHover(hoverFor(*p), {});
                        registerControl(t, *p);
                        parent->addView(t);
                        break;
                    }
                    case Widget::Value:
                    {
                        addCaption(parent, r, label);
                        auto* f = makeField(CRect(r.left + 2, r.top + 15, r.right - 2, r.top + 37), def);
                        f->setBoxed(true, accent, def.minValue < 0.0 && def.maxValue > 0.0 && def.curve == ParamCurve::Linear);
                        parent->addView(f);
                        break;
                    }
                    default:
                    {
                        parent->addView(new Label(CRect(r.left, r.top, r.right, r.top + 13), label));
                        const double k = 42.0;
                        auto* knob = new ArcKnob(CRect(r.getCenter().x - k * 0.5, r.top + 14, r.getCenter().x + k * 0.5, r.top + 14 + k), this,
                                                 static_cast<int32_t>(p->id), accent);
                        knob->setFormatter([def](float n) { return formatValue(def, toPlain(def, n), false); });
                        knob->setBipolar(def.minValue < 0.0 && def.maxValue > 0.0 && def.curve == ParamCurve::Linear);
                        knob->setHover(hoverFor(*p), {});
                        registerControl(knob, *p);
                        parent->addView(knob);
                        parent->addView(makeField(CRect(r.left, r.top + 58, r.right, r.top + 73), def));
                        break;
                    }
                }
                break;
            }
            case LayoutItem::Kind::Macro:
            {
                const int32_t tag = kTagMacroBase + static_cast<int32_t>(macros.size());
                macros.push_back(&it.macro);
                auto* m = new FlatMenu(CRect(r.left + 2, r.top + 15, r.right - 2, r.top + 37), this, tag, true);
                m->addEntry(it.macro.name.c_str());
                for (const auto& c : it.macro.choices) m->addEntry(c.name.c_str());
                m->setMin(0.0f);
                m->setMax(static_cast<float>(it.macro.choices.size()));
                m->setCurrent(0);
                const std::string helpText = it.macro.name + "  -  sets several physical parameters at once (they stay individually editable)";
                m->setHover([this, helpText](const std::string&) { status(helpText, 0); }, {});
                m->setTooltipText(helpText.c_str());
                addCaption(parent, r, "Preset values");
                parent->addView(m);
                break;
            }
            case LayoutItem::Kind::Readout:
            {
                const TelemetrySpec* ts = nullptr;
                for (const auto& t : desc.telemetry)
                    if (t.slot == it.telemetrySlot) ts = &t;
                if (!ts) return;
                auto* v = new Readout(CRect(r.left + 2, r.top + 2, r.right - 2, r.bottom - 2), it.label.empty() ? ts->name : it.label, accent);
                parent->addView(v);
                readouts.push_back({v, ts});
                break;
            }
            case LayoutItem::Kind::Custom:
                if (CustomView* v = createCustomView(it.custom, r, *this))
                {
                    parent->addView(v);
                    customs.push_back(v);
                }
                break;
            default: break;
        }
    }

    ValueField* makeField(const CRect& r, const ParamSpec& def)
    {
        auto* f = new ValueField(r, this, static_cast<int32_t>(def.id), [def](float n) { return formatValue(def, toPlain(def, n)); },
                                 [def](const std::string& text, float& n) {
                                     double p;
                                     if (!parseValue(def, text, p)) return false;
                                     n = static_cast<float>(toNormalized(def, p));
                                     return true;
                                 });
        registerControl(f, def);
        f->setTooltipText((def.help + "\nDrag left/right (Ctrl = fine), double-click to type ('35 cm', '2 kHz', 'C#3', '-6 dB'), Shift-click = default").c_str());
        f->setHover(hoverFor(def));
        f->refresh();
        return f;
    }

    /** A scrolling page container for laid-out sections. */
    CScrollView* makePage(const CRect& area, const std::vector<LayoutSection>& sections, double* contentHeight = nullptr)
    {
        const double W = area.getWidth();
        std::vector<PlacedSection> secs;
        double contentH = layoutPage(sections, W, secs);
        const bool overflow = contentH > area.getHeight() + 0.5;
        if (overflow) contentH = layoutPage(sections, W - 12.0, secs); // leave room for the scrollbar
        auto* scroll = new CScrollView(area, CRect(0, 0, overflow ? W - 12 : W, std::max(contentH, area.getHeight())),
                                       (overflow ? CScrollView::kVerticalScrollbar : 0) | CScrollView::kDontDrawFrame, 8);
        scroll->setBackgroundColor(theme::bg);
        if (auto* sb = scroll->getVerticalScrollbar())
        {
            sb->setScrollerColor(theme::panelEdge);
            sb->setBackgroundColor(theme::bg);
            sb->setFrameColor(theme::bg);
        }
        populate(scroll, secs);
        if (contentHeight) *contentHeight = contentH;
        return scroll;
    }

    // ---------------------------------------------------------------- the editor
    void build()
    {
        CFrame* f = VSTGUIEditorInterface::frame;
        const double W = Editor::kBaseWidth, H = Editor::kBaseHeight;
        buildHeader(f, W);

        // ---- pages
        std::vector<std::string> titles;
        for (const auto& p : desc.layout.pages) titles.push_back(p.title);
        page = std::clamp(page, 0, std::max(0, static_cast<int>(titles.size()) - 1));
        tabs = new TabBar(CRect(0, kHeaderH, W, kHeaderH + kTabsH), titles, [this](int i) { showPage(i); });
        tabs->setCurrent(page);
        f->addView(tabs);
        const CRect area(0, kHeaderH + kTabsH, W, H - kFooterH - kStatusH);
        for (size_t pi = 0; pi < desc.layout.pages.size(); ++pi)
        {
            auto* scroll = makePage(area, desc.layout.pages[pi].sections);
            scroll->setVisible(static_cast<int>(pi) == page);
            f->addView(scroll);
            pages.push_back(scroll);
        }

        // ---- footer (custom view, typically the keyboard)
        const CRect foot(kMargin, H - kFooterH - kStatusH + 4, W - kMargin, H - kStatusH - 2);
        if (desc.layout.footer.kind == LayoutItem::Kind::Custom)
            if (CustomView* v = createCustomView(desc.layout.footer.custom, foot, *this))
            {
                f->addView(v);
                customs.push_back(v);
            }

        // ---- status bar: hints on the left, the (optional) support link on the right, out of the way
        const double ctaW = desc.donateUrl.empty() ? 0.0 : 190.0;
        statusLabel = new Label(CRect(kMargin + 2, H - kStatusH, W - kMargin - ctaW - 8, H), "", theme::textDim, kLeftText);
        f->addView(statusLabel);
        if (!desc.donateUrl.empty())
        {
            auto* cta = new LinkButton(CRect(W - kMargin - ctaW, H - kStatusH + 1, W - kMargin, H - 1), "Support " + desc.name,
                                       [this] { openUrl(tagged(desc.donateUrl, "statusbar")); }, true);
            cta->setHover([this](const std::string& h) { status(h, 0); },
                          "Opens " + displayUrl(desc.donateUrl) + " in your browser. Entirely optional: " + desc.name +
                              " is free software and a contribution unlocks nothing.");
            cta->setTooltipText(("Opens " + displayUrl(desc.donateUrl) + " in your browser").c_str());
            f->addView(cta);
        }
        status("", 0);

        buildSettings(f, W, H);
        if (openSettingsTab >= 0)
        {
            settingsTab = openSettingsTab;
            openSettingsTab = -1;
            showSettings(true);
        }
        help = new HelpOverlay(CRect(0, 0, W, H), desc.layout.helpLines);
        help->setVisible(false);
        f->addView(help);
    }

    void buildHeader(CFrame* f, double W)
    {
        auto* header = new CViewContainer(CRect(0, 0, W, kHeaderH));
        header->setBackgroundColor(theme::bgHeader);
        f->addView(header);
        header->addView(new Label(CRect(16, 9, 170, 31), desc.name, theme::text, kLeftText, true, 17.0));
        header->addView(new Label(CRect(16, 33, 170, 49), "physically modelled piano", theme::textDim, kLeftText, false, 10.0));
        // presets
        const double px = 176.0;
        presetMenu = new FlatMenu(CRect(px, 10, px + 252, 33), this, kTagPreset);
        for (const auto& p : desc.presets) presetMenu->addEntry((p.category + "  /  " + p.name).c_str());
        presetMenu->setTooltipText("Factory presets (also exposed to the host as programs)");
        for (size_t i = 0; i < desc.presets.size(); ++i)
            if (desc.presets[i].name == host.presetName()) presetIndex = static_cast<int>(i);
        presetMenu->setCurrent(presetIndex);
        header->addView(presetMenu);
        header->addView(new ActionButton(CRect(px + 256, 10, px + 282, 33), "<", [this] { stepPreset(-1); }));
        header->addView(new ActionButton(CRect(px + 284, 10, px + 310, 33), ">", [this] { stepPreset(1); }));
        header->addView(new ActionButton(CRect(px, 37, px + 66, 56), "Load...", [this] { loadStateFile(); }));
        header->addView(new ActionButton(CRect(px + 70, 37, px + 136, 56), "Save...", [this] { saveStateFile(); }));
        presetLabel = new Label(CRect(px + 142, 37, px + 310, 56), host.presetName(), theme::textDim, kLeftText);
        header->addView(presetLabel);
        // global controls on a uniform 66 px grid
        double hx = px + 330.0;
        for (const auto& it : desc.layout.header)
        {
            const ParamSpec* p = it.kind == LayoutItem::Kind::Param ? desc.params.find(it.param) : nullptr;
            if (p && resolveWidget(it, *p) == Widget::Knob)
            {
                const ParamSpec def = *p;
                header->addView(new Label(CRect(hx, 4, hx + 62, 15), p->shortName));
                auto* knob = new ArcKnob(CRect(hx + 15, 15, hx + 47, 47), this, static_cast<int32_t>(p->id), theme::accent(Accent::Default));
                knob->setFormatter([def](float n) { return formatValue(def, toPlain(def, n), false); });
                knob->setHover(hoverFor(*p), {});
                registerControl(knob, *p);
                header->addView(knob);
                header->addView(makeField(CRect(hx, 47, hx + 62, 60), def));
            }
            else
                addItem(header, it, CRect(hx, 10, hx + 62, 10 + kSmallH), theme::accent(Accent::Default));
            hx += 66.0;
        }
        // output meters, zoom, settings, help
        for (int ch = 0; ch < 2; ++ch)
        {
            meters[ch] = new PeakMeter(CRect(W - 330, 18 + ch * 10, W - 230, 25 + ch * 10));
            header->addView(meters[ch]);
        }
        for (const auto& t : desc.telemetry)
        {
            if (t.key == "peak_l") peakSlot[0] = t.slot;
            if (t.key == "peak_r") peakSlot[1] = t.slot;
        }
        header->addView(new Label(CRect(W - 330, 38, W - 230, 52), "output", theme::textDim));
        zoomMenu = new FlatMenu(CRect(W - 220, 18, W - 150, 41), this, kTagZoom);
        int best = 0;
        for (int i = 0; i < static_cast<int>(std::size(kScales)); ++i)
        {
            char b[16];
            std::snprintf(b, sizeof b, "%d %%", static_cast<int>(std::lround(kScales[i] * 100)));
            zoomMenu->addEntry(b);
            if (std::abs(kScales[i] - userScale) < std::abs(kScales[best] - userScale)) best = i;
        }
        zoomMenu->setCurrent(best);
        zoomMenu->setTooltipText("Window size");
        header->addView(zoomMenu);
        settingsButton = new ActionButton(CRect(W - 142, 18, W - 56, 41), "Settings", [this] { showSettings(!(settings && settings->isVisible())); });
        settingsButton->setHover([this](const std::string& h) { status(h, 0); }, "Performance, MIDI controllers, look of the editor, About");
        header->addView(settingsButton);
        header->addView(new ActionButton(CRect(W - 48, 18, W - 14, 41), "?", [this] {
            if (help) help->setVisible(!help->isVisible());
        }));
    }

    // ---------------------------------------------------------------- settings panel
    void buildSettings(CFrame* f, double W, double H)
    {
        const CRect area(0, kHeaderH, W, H - kStatusH);
        settings = new CViewContainer(area);
        settings->setBackgroundColor(theme::bg);
        settings->setVisible(false);
        f->addView(settings);
        const std::vector<std::string> names {"Performance", "MIDI", "Interface", "About"};
        settingsTabBar = new TabBar(CRect(0, 0, W, kTabsH), names, [this](int i) { showSettingsTab(i); });
        settings->addView(settingsTabBar);
        settings->addView(new ActionButton(CRect(W - 96, 3, W - 14, kTabsH - 3), "Done", [this] { showSettings(false); }));
        const CRect content(0, kTabsH, W, area.getHeight());
        // performance and MIDI: the descriptor's system sections
        for (int t = 0; t < 2; ++t)
        {
            std::vector<LayoutSection> secs;
            if (t < static_cast<int>(desc.layout.settings.size())) secs.push_back(desc.layout.settings[static_cast<size_t>(t)]);
            double h = 0.0;
            auto* pg = makePage(content, secs, &h);
            if (t == 0)
            {
                // under the section: the editor's own option for presets (a per-user preference)
                const double y = h - kMargin + 6.0;
                auto* keep = new ToggleButton(CRect(kMargin, y, kMargin + 340, y + 24), this, kTagPrefKeepPerf,
                                              "Keep my performance settings when loading presets", theme::accent(Accent::Default));
                keep->setValueNormalized(prefs.keepPerformance ? 1.0f : 0.0f);
                keep->setTooltipText("Presets and saved instruments include these settings. When this is on, loading one from the editor "
                                     "keeps yours (host programs and project recall still restore everything).");
                pg->addView(keep);
                pg->addView(new Label(CRect(kMargin + 352, y, W - kMargin, y + 24), "(this computer only - not saved in presets)", theme::textDim,
                                      kLeftText));
            }
            pg->setVisible(false);
            settings->addView(pg);
            settingsTabs.push_back(pg);
        }
        // interface: the user's preferences (this computer, every instance)
        {
            auto* pg = new CViewContainer(content);
            pg->setBackgroundColor(theme::bg);
            const CRect panelR(kMargin, kMargin, W * 0.5 - kGap * 0.5, kMargin + kTitleH + 6 * 30 + kPad);
            pg->addView(new SectionPanel(panelR, "Look", theme::accent(Accent::Default)));
            struct Row
            {
                const char* label;
                int32_t tag;
                const std::vector<std::string>* items;
                int value;
            };
            const Row rows[] = {{"Theme", kTagPrefTheme, &themeNames(), prefs.theme},
                                {"Colours", kTagPrefAccent, &accentNames(), prefs.accent},
                                {"Font", kTagPrefFont, &fontNames(), prefs.font},
                                {"Text size", kTagPrefText, &textSizeNames(), prefs.textSize},
                                {"Corners", kTagPrefCorners, &cornerNames(), prefs.corners}};
            double y = panelR.top + kTitleH;
            for (const auto& row : rows)
            {
                pg->addView(new Label(CRect(panelR.left + kPad, y, panelR.left + 130, y + 24), row.label, theme::textDim, kLeftText));
                auto* m = new FlatMenu(CRect(panelR.left + 130, y + 1, panelR.right - kPad, y + 24), this, row.tag);
                for (const auto& s : *row.items) m->addEntry(s.c_str());
                m->setCurrent(row.value);
                pg->addView(m);
                y += 30;
            }
            auto* tips = new ToggleButton(CRect(panelR.left + kPad, y + 1, panelR.left + 220, y + 24), this, kTagPrefTooltips, "Tooltips",
                                          theme::accent(Accent::Default));
            tips->setValueNormalized(prefs.tooltips ? 1.0f : 0.0f);
            pg->addView(tips);
            pg->addView(new TextBlock(CRect(W * 0.5 + kGap, kMargin + 8, W - kMargin, content.getHeight()),
                                      {"These preferences belong to this computer and apply to every instance.",
                                       "They are not part of presets or projects.", "", "Window size: the zoom menu in the header."}));
            pg->setVisible(false);
            settings->addView(pg);
            settingsTabs.push_back(pg);
        }
        // about
        {
            auto* pg = new CViewContainer(content);
            pg->setBackgroundColor(theme::bg);
            const CRect panelR(kMargin, kMargin, W - kMargin, content.getHeight() - kMargin);
            pg->addView(new SectionPanel(panelR, "About " + desc.name, theme::accent(Accent::Default)));
            pg->addView(new Label(CRect(panelR.left + kPad, panelR.top + kTitleH, panelR.right, panelR.top + kTitleH + 26), desc.name, theme::text,
                                  kLeftText, true, 18.0));
            std::string sub = "Version " + desc.version + (desc.vendor.empty() ? "" : "   -   by " + desc.vendor);
            if (!desc.license.empty()) sub += "   -   " + desc.license;
            pg->addView(new Label(CRect(panelR.left + kPad, panelR.top + kTitleH + 28, panelR.right, panelR.top + kTitleH + 44), sub, theme::textDim,
                                  kLeftText));
            const double ty = panelR.top + kTitleH + 60;
            pg->addView(new TextBlock(CRect(panelR.left + kPad, ty, panelR.right - kPad, ty + 17.0 * static_cast<double>(desc.aboutLines.size() + 1)),
                                      desc.aboutLines));
            const double by = ty + 17.0 * static_cast<double>(desc.aboutLines.size()) + 16.0;
            double bx = panelR.left + kPad;
            if (!desc.url.empty())
            {
                auto* b = new ActionButton(CRect(bx, by, bx + 200, by + 26), "Website: " + displayUrl(desc.url), [this] { openUrl(desc.url); });
                b->setHover([this](const std::string& h) { status(h, 0); }, "Opens " + displayUrl(desc.url) + " in your browser");
                pg->addView(b);
                bx += 210;
            }
            if (!desc.sourceUrl.empty())
            {
                auto* b = new ActionButton(CRect(bx, by, bx + 200, by + 26), "Source code", [this] { openUrl(desc.sourceUrl); });
                b->setHover([this](const std::string& h) { status(h, 0); }, "Opens " + displayUrl(desc.sourceUrl) + " in your browser");
                pg->addView(b);
                bx += 210;
            }
            if (!desc.donateUrl.empty())
            {
                auto* b = new ActionButton(CRect(bx, by, bx + 230, by + 26), "Support " + desc.name + "...",
                                           [this] { openUrl(tagged(desc.donateUrl, "about")); });
                b->setHighlighted(true);
                b->setHover([this](const std::string& h) { status(h, 0); },
                            "Opens " + displayUrl(desc.donateUrl) + " in your browser (optional - unlocks nothing)");
                pg->addView(b);
                pg->addView(new Label(CRect(bx + 240, by, panelR.right - kPad, by + 26), "opens " + displayUrl(desc.donateUrl), theme::textDim, kLeftText));
            }
            pg->setVisible(false);
            settings->addView(pg);
            settingsTabs.push_back(pg);
        }
        showSettingsTab(std::clamp(settingsTab, 0, static_cast<int>(settingsTabs.size()) - 1));
    }

    void showSettings(bool show)
    {
        if (!settings) return;
        settings->setVisible(show);
        if (settingsButton) settingsButton->setHighlighted(show);
        if (show) showSettingsTab(settingsTab);
        if (auto* f = VSTGUIEditorInterface::frame) f->invalid();
    }

    void showSettingsTab(int i)
    {
        settingsTab = i;
        if (settingsTabBar) settingsTabBar->setCurrent(i);
        for (size_t t = 0; t < settingsTabs.size(); ++t) settingsTabs[t]->setVisible(static_cast<int>(t) == i);
        if (settings) settings->invalid();
    }

    void changePref(int32_t tag, CControl* c)
    {
        auto index = [&] { return static_cast<int>(static_cast<COptionMenu*>(c)->getCurrentIndex()); };
        switch (tag)
        {
            case kTagPrefTheme: prefs.theme = index(); break;
            case kTagPrefAccent: prefs.accent = index(); break;
            case kTagPrefFont: prefs.font = index(); break;
            case kTagPrefText: prefs.textSize = index(); break;
            case kTagPrefCorners: prefs.corners = index(); break;
            case kTagPrefTooltips:
                prefs.tooltips = c->getValueNormalized() >= 0.5f;
                if (auto* f = VSTGUIEditorInterface::frame) f->enableTooltips(prefs.tooltips, 800);
                savePrefs(desc.name, prefs);
                return;
            case kTagPrefKeepPerf:
                prefs.keepPerformance = c->getValueNormalized() >= 0.5f;
                savePrefs(desc.name, prefs);
                status(prefs.keepPerformance ? "Presets loaded from the editor keep your performance settings" : "Presets load their own performance settings",
                       90);
                return;
            default: return;
        }
        savePrefs(desc.name, prefs);
        rebuildPending = true; // not from inside the menu's own callback
    }

    void showPage(int i)
    {
        page = i;
        for (size_t p = 0; p < pages.size(); ++p) pages[p]->setVisible(static_cast<int>(p) == i);
        if (settings && settings->isVisible()) showSettings(false);
        saveUiState();
        if (auto* f = VSTGUIEditorInterface::frame) f->invalid();
    }

    // ---------------------------------------------------------------- sync
    void syncControls(ParamId id, double n, CControl* except)
    {
        for (auto& b : bound)
            if (b.id == id && b.control != except && !b.control->isEditing())
            {
                const ParamSpec* p = desc.params.find(id);
                if (p && isChoiceMenu(*p) && dynamic_cast<COptionMenu*>(b.control))
                    b.control->setValue(static_cast<float>(choiceIndex(*p, n)));
                else
                    b.control->setValueNormalized(static_cast<float>(n));
                if (auto* vf = dynamic_cast<ValueField*>(b.control)) vf->refresh();
                b.control->invalid();
            }
    }

    void paramChanged(ParamId id, double n)
    {
        if (!VSTGUIEditorInterface::frame) return;
        syncControls(id, n, nullptr);
        dirtyCustoms = true;
    }

    void propertyChanged()
    {
        for (auto* v : customs) v->refresh();
    }

    void status(const std::string& text, int hold)
    {
        if (!statusLabel) return;
        if (text.empty() && statusHold > 0) return;
        statusLabel->setText(text.empty() ? "Hover over a control for its physics; drag values left/right (Ctrl = fine), double-click to type, Shift-click to reset; ? for help" : text);
        statusHold = hold;
    }

    void onIdle()
    {
        if (rebuildPending)
        {
            rebuildPending = false;
            rebuild();
            return;
        }
        if (dirtyCustoms)
        {
            dirtyCustoms = false;
            for (auto* v : customs) v->refresh();
        }
        if (host.pollTelemetry(tel))
        {
            haveTel = true;
            stale = 0;
            for (auto& r : readouts)
            {
                const float v = tel.values[r.spec->slot];
                char b[48];
                if (r.spec->unit == "note")
                    std::snprintf(b, sizeof b, "%s", v > 0 ? noteName(static_cast<int>(std::lround(v))).c_str() : "-");
                else
                    std::snprintf(b, sizeof b, "%.*f%s%s", r.spec->precision, v, r.spec->unit.empty() ? "" : " ", r.spec->unit.c_str());
                r.view->setValue(b);
            }
            for (int ch = 0; ch < 2; ++ch)
                if (meters[ch] && peakSlot[ch] >= 0) meters[ch]->push(tel.values[peakSlot[ch]]);
            for (auto& [m, slot] : levelMeters)
                if (slot >= 0 && slot < TelemetryFrame::kSlots) m->push(tel.values[slot]);
            for (auto* v : customs)
                if (v->wantsTelemetry()) v->onTelemetry();
        }
        else if (++stale > 4)
        {
            for (auto* m : meters)
                if (m) m->push(0.0f);
            for (auto& lm : levelMeters) lm.first->push(0.0f);
        }
        if (presetLabel) presetLabel->setText(host.presetName());
        if (statusHold > 0 && --statusHold == 0) status("", 0);
    }

    // ---------------------------------------------------------------- presets and state files
    /** Applies a full value set (preset / file). System settings are kept when the user asked for that. */
    void applyValues(const std::vector<double>& values)
    {
        for (size_t i = 0; i < desc.params.size() && i < values.size(); ++i)
        {
            const ParamSpec& p = desc.params.at(i);
            if (p.flags & kParamIsBypass) continue;
            if (prefs.keepPerformance && (p.flags & kParamSystem)) continue;
            const double n = toNormalized(p, values[i]);
            if (std::abs(host.paramValue(p.id) - n) < 1e-9) continue;
            host.beginGesture(p.id);
            host.performGesture(p.id, n);
            host.endGesture(p.id);
            syncControls(p.id, n, nullptr);
        }
    }

    void applyProperties(const std::vector<std::pair<std::string, std::string>>& props)
    {
        for (const auto& ps : desc.properties)
        {
            std::string v;
            for (const auto& [k, val] : props)
                if (k == ps.key) v = val;
            if (host.getProperty(ps.key) != v) host.setProperty(ps.key, v);
        }
    }

    void applyPreset(int index)
    {
        const int n = static_cast<int>(desc.presets.size());
        if (n == 0) return;
        index = ((index % n) + n) % n;
        presetIndex = index;
        const PresetSpec& pr = desc.presets[static_cast<size_t>(index)];
        applyValues(presetValues(desc, pr));
        std::vector<std::pair<std::string, std::string>> props;
        for (const auto& x : pr.properties) props.emplace_back(x.key, x.value);
        // a factory preset does not carry a controller map: keep the user's
        if (!desc.midiMapProperty.empty()) props.emplace_back(desc.midiMapProperty, host.getProperty(desc.midiMapProperty));
        applyProperties(props);
        host.setPresetName(pr.name);
        if (presetMenu) presetMenu->setCurrent(index);
        propertyChanged();
        status("Preset: " + pr.name, 90);
    }

    void stepPreset(int d) { applyPreset(presetIndex + d); }

    void loadStateFile()
    {
        auto* sel = CNewFileSelector::create(hostFrame(), CNewFileSelector::kSelectFile);
        if (!sel) return;
        sel->setTitle("Load instrument");
        sel->addFileExtension(CFileExtension((desc.name + " instrument").c_str(), kFileExt));
        sel->addFileExtension(CFileExtension((desc.name + " instrument (older)").c_str(), kOldFileExt));
        sel->run([this](CNewFileSelector* s) {
            if (s->getNumSelectedFiles() == 0) return;
            const std::string path = s->getSelectedFile(0);
            std::ifstream in(path, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            StateData d;
            if (!in || !decodeState(desc, ss.str(), d))
            {
                status("Not a " + desc.name + " instrument file: " + path, 150);
                return;
            }
            applyValues(d.values);
            applyProperties(d.properties);
            host.setPresetName(d.presetName.empty() ? fileStem(path) : d.presetName);
            propertyChanged();
            status("Loaded " + path, 120);
        });
        sel->forget();
    }

    void saveStateFile()
    {
        auto* sel = CNewFileSelector::create(hostFrame(), CNewFileSelector::kSelectSaveFile);
        if (!sel) return;
        sel->setTitle("Save instrument");
        sel->setDefaultExtension(CFileExtension((desc.name + " instrument").c_str(), kFileExt));
        const std::string name = host.presetName().empty() ? std::string("My Piano") : host.presetName();
        sel->setDefaultSaveName((name + "." + kFileExt).c_str());
        sel->run([this](CNewFileSelector* s) {
            if (s->getNumSelectedFiles() == 0) return;
            std::string path = s->getSelectedFile(0);
            const std::string ext = std::string(".") + kFileExt;
            if (path.size() < ext.size() || path.substr(path.size() - ext.size()) != ext) path += ext;
            StateData d;
            d.presetName = fileStem(path);
            for (size_t i = 0; i < desc.params.size(); ++i) d.values.push_back(toPlain(desc.params.at(i), host.paramValue(desc.params.at(i).id)));
            for (const auto& ps : desc.properties) d.properties.emplace_back(ps.key, host.getProperty(ps.key));
            std::ofstream out(path, std::ios::binary);
            out << encodeState(desc, d);
            if (!out)
            {
                status("Could not write " + path, 150);
                return;
            }
            host.setPresetName(d.presetName);
            status("Saved " + path + " (includes the performance settings and the MIDI map)", 120);
        });
        sel->forget();
    }

    void applyMacro(const MacroSpec& m, int choice)
    {
        if (choice < 0 || choice >= static_cast<int>(m.choices.size())) return;
        const MacroChoice& c = m.choices[static_cast<size_t>(choice)];
        for (size_t i = 0; i < c.params.size(); ++i)
            if (const ParamSpec* p = desc.params.find(c.params[i]))
            {
                const double n = toNormalized(*p, c.values[i]);
                host.beginGesture(p->id);
                host.performGesture(p->id, n);
                host.endGesture(p->id);
                syncControls(p->id, n, nullptr);
            }
        for (auto* v : customs) v->refresh();
        status(m.name + ": " + c.name, 90);
    }

    // ---------------------------------------------------------------- data
    const PluginDescriptor& desc;
    IEditorHost& host;
    Prefs prefs;
    SharedPointer<CVSTGUITimer> timer;
    double userScale = 1.0, contentScale = 1.0;
    int page = 0, presetIndex = 0, settingsTab = 0, openSettingsTab = -1;
    std::vector<Bound> bound;
    std::vector<CustomView*> customs;
    std::vector<ReadoutBinding> readouts;
    std::vector<const MacroSpec*> macros;
    std::vector<CScrollView*> pages;
    std::vector<CViewContainer*> settingsTabs;
    FlatMenu* presetMenu = nullptr;
    FlatMenu* zoomMenu = nullptr;
    ActionButton* settingsButton = nullptr;
    Label* statusLabel = nullptr;
    Label* presetLabel = nullptr;
    HelpOverlay* help = nullptr;
    TabBar* tabs = nullptr;
    TabBar* settingsTabBar = nullptr;
    CViewContainer* settings = nullptr;
    PeakMeter* meters[2] {};
    int peakSlot[2] = {-1, -1};
    std::vector<std::pair<PeakMeter*, int>> levelMeters; ///< layout meters and their telemetry slots
    TelemetryFrame tel {};
    bool haveTel = false;
    bool dirtyCustoms = false;
    bool rebuildPending = false;
    int stale = 0, statusHold = 0;
};

// =============================================================================================
Editor::Editor(const PluginDescriptor& d, IEditorHost& h) : impl_(std::make_unique<Impl>(d, h)) {}
Editor::~Editor() { close(); }

bool Editor::open(void* parent, NativeWindow kind) { return impl_->open(parent, kind); }
void Editor::close() { impl_->close(); }
bool Editor::isOpen() const { return impl_->hostFrame() != nullptr; }
int Editor::width() const { return static_cast<int>(std::lround(kBaseWidth * impl_->absScale())); }
int Editor::height() const { return static_cast<int>(std::lround(kBaseHeight * impl_->absScale())); }
double Editor::scale() const { return impl_->absScale(); }

void Editor::setSize(int w, int /*h*/)
{
    const double want = static_cast<double>(w) / (kBaseWidth * impl_->contentScale);
    double best = kScales[0];
    for (double s : kScales)
        if (std::abs(s - want) < std::abs(best - want)) best = s;
    if (std::abs(best - impl_->userScale) > 1e-6)
    {
        impl_->userScale = best;
        impl_->applyZoom();
        impl_->saveUiState();
    }
}

void Editor::setContentScale(double f)
{
    impl_->contentScale = std::clamp(f, 0.5, 4.0);
    impl_->applyZoom();
}

void Editor::paramChanged(ParamId id, double n) { impl_->paramChanged(id, n); }
void Editor::propertyChanged(std::string_view) { impl_->propertyChanged(); }

void initPlatform(void* moduleHandle) { VSTGUI::init(static_cast<VSTGUI::PlatformInstanceHandle>(moduleHandle)); }
void shutdownPlatform() { VSTGUI::exit(); }

} // namespace sim::gui
