// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// VST3 adapter - plug-in factory and module init.
#include "Binding.hpp"
#include "Vst3Controller.hpp"
#include "Vst3Processor.hpp"

#include "sim/gui/Editor.hpp"

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "public.sdk/source/main/moduleinit.h"
#include "public.sdk/source/main/pluginfactory.h"

// The GUI library initialises VSTGUI's platform layer itself, so the adapter does not need the VST3 GUI
// bindings (vstgui_support); a CLAP adapter would make the same two calls from clap_entry init/deinit.
static Steinberg::ModuleInitializer gInitGui([] { sim::gui::initPlatform(Steinberg::getPlatformModuleHandle()); });
static Steinberg::ModuleTerminator gExitGui([] { sim::gui::shutdownPlatform(); });

#define SIM_VERSION_STR "0.2.0"

BEGIN_FACTORY("Luke Faez", "https://lukefaez.com", "", PFactoryInfo::kUnicode)

DEF_CLASS2(INLINE_UID_FROM_FUID(sim::vst3::kProcessorUID), PClassInfo::kManyInstances, kVstAudioEffectClass, sim::vst3::kPluginName,
           Vst::kDistributable, sim::vst3::kSubCategory, SIM_VERSION_STR, kVstVersionString, sim::vst3::Processor::createInstance)

DEF_CLASS2(INLINE_UID_FROM_FUID(sim::vst3::kControllerUID), PClassInfo::kManyInstances, kVstComponentControllerClass, "Luh Piano Controller", 0,
           "", SIM_VERSION_STR, kVstVersionString, sim::vst3::Controller::createInstance)

END_FACTORY
