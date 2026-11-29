// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
//
// GUI - colours, fonts and the user's interface preferences (theme, accent, font, text size, corners).
// The theme is a set of mutable globals: the editor applies the preferences and rebuilds its views.
#pragma once

#include "sim/model/Layout.hpp"

#include "vstgui/lib/ccolor.h"
#include "vstgui/lib/cfont.h"

#include <string>
#include <vector>

namespace sim::gui {

/** Editor preferences of this user (all instances, all projects): stored in the user's settings folder, never in a
 *  preset or project. */
struct Prefs
{
    int theme = 0;      ///< themeNames()
    int accent = 0;     ///< accentNames(): 0 = a colour per section
    int font = 0;       ///< fontNames()
    int textSize = 1;   ///< 0 small, 1 normal, 2 large
    int corners = 0;    ///< 0 rounded, 1 square
    bool tooltips = true;
    bool keepPerformance = false; ///< loading presets / files from the editor keeps the current system settings
};

const std::vector<std::string>& themeNames();
const std::vector<std::string>& accentNames();
const std::vector<std::string>& fontNames();
const std::vector<std::string>& textSizeNames();
const std::vector<std::string>& cornerNames();

/** Settings file of `product` (e.g. %APPDATA%\<product>\editor.cfg). Missing / unreadable file = defaults. */
Prefs loadPrefs(const std::string& product);
bool savePrefs(const std::string& product, const Prefs& p);

/** Opens a web link in the user's browser. */
void openUrl(const std::string& url);

namespace theme {

using VSTGUI::CColor;

inline CColor bg {17, 18, 22, 255};
inline CColor bgHeader {24, 26, 32, 255};
inline CColor panel {27, 29, 35, 255};
inline CColor panelEdge {46, 50, 60, 255};
inline CColor text {226, 229, 235, 255};
inline CColor textDim {146, 153, 166, 255};
inline CColor track {54, 58, 69, 255};
inline CColor good {110, 205, 120, 255};
inline CColor warn {240, 196, 70, 255};
inline CColor bad {235, 85, 80, 255};
inline CColor ivory {236, 232, 220, 255};
inline CColor ebony {30, 30, 34, 255};
inline CColor boardWood {58, 44, 34, 255};
inline CColor mic[4] = {{86, 182, 255, 255}, {120, 220, 140, 255}, {255, 120, 190, 255}, {200, 160, 255, 255}};
inline int accentMode = 0;
inline double fontScale = 1.0;
inline std::string fontName;
inline double radius = 6.0; ///< panel corner radius (controls use 2/3 of it)

/** Sets the colours and fonts above from the preferences. */
void apply(const Prefs& p);

CColor accent(Accent a);

inline VSTGUI::SharedPointer<VSTGUI::CFontDesc> font(double size, bool bold = false)
{
    const std::string& name = fontName.empty() ? std::string(VSTGUI::kNormalFont->getName()) : fontName;
    return VSTGUI::makeOwned<VSTGUI::CFontDesc>(name.c_str(), size * fontScale, bold ? VSTGUI::kBoldFace : VSTGUI::kNormalFace);
}

/** Readable text colour on a filled accent. */
inline CColor onAccent(const CColor& c) { return (c.red * 299 + c.green * 587 + c.blue * 114) / 1000 > 140 ? CColor(20, 20, 24, 255) : CColor(250, 250, 250, 255); }

} // namespace theme
} // namespace sim::gui
