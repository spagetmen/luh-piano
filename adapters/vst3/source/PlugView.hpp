// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - IPlugView that embeds the format-neutral sim::gui::Editor.
#pragma once

#include "sim/gui/Editor.hpp"

#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "public.sdk/source/common/pluginview.h"

#include <memory>

namespace sim::vst3 {

class Controller;

class PlugView : public Steinberg::CPluginView, public Steinberg::IPlugViewContentScaleSupport
{
public:
    PlugView(Controller* controller, const PluginDescriptor& desc);
    ~PlugView() override;

    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API removed() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canResize() SMTG_OVERRIDE { return Steinberg::kResultFalse; }
    Steinberg::tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) SMTG_OVERRIDE;

    sim::gui::Editor& editor() { return *editor_; }
    /** Called by the controller when the editor asks for a new size (zoom). */
    bool resize(int width, int height);
    void detachController() { controller_ = nullptr; }

    OBJ_METHODS(PlugView, Steinberg::CPluginView)
    DEFINE_INTERFACES
        DEF_INTERFACE(Steinberg::IPlugViewContentScaleSupport)
    END_DEFINE_INTERFACES(Steinberg::CPluginView)
    REFCOUNT_METHODS(Steinberg::CPluginView)

private:
    Controller* controller_;
    std::unique_ptr<sim::gui::Editor> editor_;
};

} // namespace sim::vst3
