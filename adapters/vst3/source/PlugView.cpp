// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
#include "PlugView.hpp"

#include "Vst3Controller.hpp"

#include <cstring>

using namespace Steinberg;

namespace sim::vst3 {

PlugView::PlugView(Controller* controller, const PluginDescriptor& desc)
: CPluginView(nullptr), controller_(controller), editor_(std::make_unique<sim::gui::Editor>(desc, *controller))
{
    ViewRect r(0, 0, editor_->width(), editor_->height());
    setRect(r);
}

PlugView::~PlugView()
{
    editor_->close();
    if (controller_) controller_->viewClosed(this);
}

tresult PLUGIN_API PlugView::isPlatformTypeSupported(FIDString type)
{
#if SMTG_OS_WINDOWS
    if (std::strcmp(type, kPlatformTypeHWND) == 0) return kResultTrue;
#elif SMTG_OS_MACOS
    if (std::strcmp(type, kPlatformTypeNSView) == 0) return kResultTrue;
#elif SMTG_OS_LINUX
    if (std::strcmp(type, kPlatformTypeX11EmbedWindowID) == 0) return kResultTrue;
#endif
    return kResultFalse;
}

tresult PLUGIN_API PlugView::attached(void* parent, FIDString type)
{
    if (isPlatformTypeSupported(type) != kResultTrue) return kResultFalse;
#if SMTG_OS_WINDOWS
    const auto kind = sim::gui::NativeWindow::Win32HWND;
#elif SMTG_OS_MACOS
    const auto kind = sim::gui::NativeWindow::CocoaNSView;
#else
    const auto kind = sim::gui::NativeWindow::X11Window;
#endif
    if (!editor_->open(parent, kind)) return kResultFalse;
    ViewRect r(0, 0, editor_->width(), editor_->height());
    setRect(r);
    if (plugFrame) plugFrame->resizeView(this, &r);
    return CPluginView::attached(parent, type);
}

tresult PLUGIN_API PlugView::removed()
{
    editor_->close();
    return CPluginView::removed();
}

tresult PLUGIN_API PlugView::onSize(ViewRect* newSize)
{
    if (newSize) editor_->setSize(newSize->getWidth(), newSize->getHeight());
    return CPluginView::onSize(newSize);
}

tresult PLUGIN_API PlugView::setContentScaleFactor(ScaleFactor factor)
{
    editor_->setContentScale(factor);
    resize(editor_->width(), editor_->height());
    return kResultTrue;
}

bool PlugView::resize(int width, int height)
{
    ViewRect r(0, 0, width, height);
    if (plugFrame) return plugFrame->resizeView(this, &r) == kResultTrue;
    setRect(r);
    return true;
}

} // namespace sim::vst3
