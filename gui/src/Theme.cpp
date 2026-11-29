// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "Theme.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace sim::gui {

namespace {

std::filesystem::path settingsFile(const std::string& product)
{
    namespace fs = std::filesystem;
    fs::path base;
#if defined(_WIN32)
    if (const char* a = std::getenv("APPDATA")) base = a;
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) base = fs::path(h) / "Library" / "Application Support";
#else
    if (const char* x = std::getenv("XDG_CONFIG_HOME"))
        base = x;
    else if (const char* h = std::getenv("HOME"))
        base = fs::path(h) / ".config";
#endif
    if (base.empty()) return {};
    return base / fs::u8path(product) / "editor.cfg";
}

int clampIndex(int v, size_t n) { return std::clamp(v, 0, static_cast<int>(n) - 1); }

} // namespace

const std::vector<std::string>& themeNames()
{
    static const std::vector<std::string> v {"Dark", "Midnight", "Light", "High contrast"};
    return v;
}
const std::vector<std::string>& accentNames()
{
    static const std::vector<std::string> v {"A colour per section", "Amber", "Ocean", "Emerald", "Rose", "Graphite"};
    return v;
}
const std::vector<std::string>& fontNames()
{
    static const std::vector<std::string> v {"System", "Segoe UI", "Arial", "Verdana", "Georgia", "Consolas"};
    return v;
}
const std::vector<std::string>& textSizeNames()
{
    static const std::vector<std::string> v {"Small", "Normal", "Large"};
    return v;
}
const std::vector<std::string>& cornerNames()
{
    static const std::vector<std::string> v {"Rounded", "Square"};
    return v;
}

Prefs loadPrefs(const std::string& product)
{
    Prefs p;
    const auto f = settingsFile(product);
    if (f.empty()) return p;
    std::ifstream in(f);
    std::string line;
    while (std::getline(in, line))
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const int v = std::atoi(line.c_str() + eq + 1);
        if (k == "theme") p.theme = clampIndex(v, themeNames().size());
        else if (k == "accent") p.accent = clampIndex(v, accentNames().size());
        else if (k == "font") p.font = clampIndex(v, fontNames().size());
        else if (k == "text_size") p.textSize = clampIndex(v, textSizeNames().size());
        else if (k == "corners") p.corners = clampIndex(v, cornerNames().size());
        else if (k == "tooltips") p.tooltips = v != 0;
        else if (k == "keep_performance") p.keepPerformance = v != 0;
    }
    return p;
}

bool savePrefs(const std::string& product, const Prefs& p)
{
    const auto f = settingsFile(product);
    if (f.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(f.parent_path(), ec);
    std::ofstream out(f, std::ios::trunc);
    out << "theme=" << p.theme << "\naccent=" << p.accent << "\nfont=" << p.font << "\ntext_size=" << p.textSize << "\ncorners=" << p.corners
        << "\ntooltips=" << (p.tooltips ? 1 : 0) << "\nkeep_performance=" << (p.keepPerformance ? 1 : 0) << "\n";
    return static_cast<bool>(out);
}

void openUrl(const std::string& url)
{
    if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) return; // web links only
#if defined(_WIN32)
    const int n = MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 1)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, w.data(), n);
    ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    std::string safe;
    for (char c : url)
        if (c != '\'' && c != '"' && c != '\\' && c != '`' && c != '$') safe += c;
#if defined(__APPLE__)
    const std::string cmd = "open '" + safe + "' &";
#else
    const std::string cmd = "xdg-open '" + safe + "' >/dev/null 2>&1 &";
#endif
    (void)std::system(cmd.c_str());
#endif
}

namespace theme {

void apply(const Prefs& p)
{
    switch (p.theme)
    {
        case 1: // midnight
            bg = {13, 17, 28, 255};
            bgHeader = {18, 24, 40, 255};
            panel = {21, 28, 45, 255};
            panelEdge = {38, 50, 78, 255};
            text = {222, 230, 245, 255};
            textDim = {140, 156, 186, 255};
            track = {44, 56, 86, 255};
            ebony = {26, 28, 36, 255};
            boardWood = {54, 44, 40, 255};
            break;
        case 2: // light
            bg = {236, 236, 232, 255};
            bgHeader = {222, 222, 216, 255};
            panel = {248, 248, 245, 255};
            panelEdge = {200, 200, 194, 255};
            text = {32, 34, 38, 255};
            textDim = {104, 108, 116, 255};
            track = {214, 214, 208, 255};
            ebony = {40, 40, 44, 255};
            boardWood = {196, 160, 120, 255};
            break;
        case 3: // high contrast
            bg = {0, 0, 0, 255};
            bgHeader = {0, 0, 0, 255};
            panel = {10, 10, 10, 255};
            panelEdge = {200, 200, 200, 255};
            text = {255, 255, 255, 255};
            textDim = {215, 215, 215, 255};
            track = {70, 70, 70, 255};
            ebony = {20, 20, 20, 255};
            boardWood = {70, 50, 30, 255};
            break;
        default: // dark
            bg = {17, 18, 22, 255};
            bgHeader = {24, 26, 32, 255};
            panel = {27, 29, 35, 255};
            panelEdge = {46, 50, 60, 255};
            text = {226, 229, 235, 255};
            textDim = {146, 153, 166, 255};
            track = {54, 58, 69, 255};
            ebony = {30, 30, 34, 255};
            boardWood = {58, 44, 34, 255};
            break;
    }
    accentMode = p.accent;
    fontScale = p.textSize == 0 ? 0.92 : p.textSize == 2 ? 1.1 : 1.0;
    fontName = p.font > 0 && p.font < static_cast<int>(fontNames().size()) ? fontNames()[static_cast<size_t>(p.font)] : std::string();
    radius = p.corners == 1 ? 1.5 : 6.0;
}

CColor accent(Accent a)
{
    switch (accentMode)
    {
        case 1: return {244, 162, 72, 255};
        case 2: return {70, 160, 232, 255};
        case 3: return {82, 196, 132, 255};
        case 4: return {232, 104, 150, 255};
        case 5: return {160, 166, 176, 255};
        default: break;
    }
    switch (a)
    {
        case Accent::Hammer: return {244, 162, 72, 255};
        case Accent::String: return {222, 190, 70, 255};
        case Accent::Damper: return {130, 188, 100, 255};
        case Accent::Body: return {206, 140, 92, 255};
        case Accent::Air: return {86, 168, 236, 255};
        case Accent::Tuning: return {170, 140, 236, 255};
        case Accent::Hybrid: return {236, 110, 160, 255};
        default: return {244, 162, 72, 255};
    }
}

} // namespace theme
} // namespace sim::gui
