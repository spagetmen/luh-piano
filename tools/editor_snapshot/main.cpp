// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// Editor snapshot tool (Windows). Loads the built .vst3 like a host, opens the editor on every
// page in a real window and writes PNG screenshots, so the generated GUI can be reviewed without a DAW.
//
//   sim_editor_snapshot "path/to/Luh Piano.vst3" out_dir [zoom]

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#define NOMINMAX
#include <windows.h>
#include <gdiplus.h>

#include <cstdio>
#include <string>

#pragma comment(lib, "gdiplus.lib")

using namespace Steinberg;
using namespace Steinberg::Vst;

static int pngClsid(CLSID* clsid)
{
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    std::string buf(size, '\0');
    auto* info = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    Gdiplus::GetImageEncoders(num, size, info);
    for (UINT i = 0; i < num; ++i)
        if (wcscmp(info[i].MimeType, L"image/png") == 0)
        {
            *clsid = info[i].Clsid;
            return static_cast<int>(i);
        }
    return -1;
}

static void pump(int ms)
{
    const DWORD end = GetTickCount() + static_cast<DWORD>(ms);
    while (GetTickCount() < end)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static bool capture(HWND wnd, int w, int h, const std::wstring& path)
{
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    const BOOL ok = PrintWindow(wnd, mem, PW_RENDERFULLCONTENT);
    SelectObject(mem, old);
    bool saved = false;
    if (ok)
    {
        Gdiplus::Bitmap image(bmp, nullptr);
        CLSID clsid;
        if (pngClsid(&clsid) >= 0) saved = image.Save(path.c_str(), &clsid, nullptr) == Gdiplus::Ok;
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return saved;
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf("usage: sim_editor_snapshot plugin.vst3 out_dir [zoom]\n");
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Gdiplus::GdiplusStartupInput gin;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &gin, nullptr);

    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module)
    {
        std::printf("cannot load module: %s\n", err.c_str());
        return 1;
    }
    auto host = owned(new HostApplication);
    PluginContextFactory::instance().setPluginContext(host);
    IPtr<PlugProvider> provider;
    for (auto& ci : module->getFactory().classInfos())
        if (ci.category() == kVstAudioEffectClass) provider = owned(new PlugProvider(module->getFactory(), ci, true));
    if (!provider) return 1;
    IPtr<IComponent> component = owned(provider->getComponent());
    IPtr<IEditController> controller = owned(provider->getController());
    const std::string outDir = argv[2];
    const double zoom = argc > 3 ? std::atof(argv[3]) : 1.0;
    CreateDirectoryA(outDir.c_str(), nullptr);

    int shots = 0;
    // shots 0..7: the pages (the editor clamps past the last one); 8..11: the settings panel's tabs
    for (int page = 0; page < 12; ++page)
    {
        char ui[96];
        if (page < 8)
            std::snprintf(ui, sizeof ui, "zoom=%.3f;page=%d", zoom, page);
        else
            std::snprintf(ui, sizeof ui, "zoom=%.3f;page=0;settings=%d", zoom, page - 8);
        auto s = owned(new MemoryStream);
        int32 written = 0;
        s->write(ui, static_cast<int32>(std::strlen(ui)), &written);
        s->seek(0, IBStream::kIBSeekSet, nullptr);
        controller->setState(s);
        IPtr<IPlugView> view = owned(controller->createView(ViewType::kEditor));
        if (!view) break;
        ViewRect r;
        view->getSize(&r);
        HWND wnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"editor snapshot", WS_POPUP | WS_VISIBLE, 0, 0, r.getWidth(), r.getHeight(), nullptr,
                                   nullptr, GetModuleHandleW(nullptr), nullptr);
        if (view->attached(wnd, kPlatformTypeHWND) != kResultOk)
        {
            DestroyWindow(wnd);
            break;
        }
        pump(400);
        char name[256];
        if (page < 8)
            std::snprintf(name, sizeof name, "%s\\page%d.png", outDir.c_str(), page);
        else
            std::snprintf(name, sizeof name, "%s\\settings%d.png", outDir.c_str(), page - 8);
        std::wstring wpath(name, name + std::strlen(name));
        if (capture(wnd, r.getWidth(), r.getHeight(), wpath))
        {
            std::printf("wrote %s (%dx%d)\n", name, r.getWidth(), r.getHeight());
            ++shots;
        }
        view->removed();
        view = nullptr;
        DestroyWindow(wnd);
        pump(50);

    }
    Gdiplus::GdiplusShutdown(token);
    return shots > 0 ? 0 : 1;
}
