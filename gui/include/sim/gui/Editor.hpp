// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// GUI - plugin-format-neutral editor.
//
// The editor is generated from an sim::PluginDescriptor (pages, sections, parameter metadata, macros,
// custom views, telemetry slots) and talks to "the host" only through IEditorHost. A plugin adapter
// (VST3, CLAP, ...) implements IEditorHost on top of its own parameter/state machinery and embeds the
// editor into the native window handle the host provides. No VST3/CLAP types appear here, and the
// editor never includes engine headers: it only sees the descriptor it is handed.
#pragma once

#include "sim/model/Descriptor.hpp"
#include "sim/model/Telemetry.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace sim::gui {

/** Implemented by the plugin-format adapter. All calls happen on the UI thread. */
class IEditorHost
{
public:
    virtual ~IEditorHost() = default;

    // parameters (normalized 0..1, as hosts automate them)
    virtual double paramValue(ParamId id) const = 0;
    virtual void beginGesture(ParamId id) = 0;
    virtual void performGesture(ParamId id, double normalized) = 0;
    virtual void endGesture(ParamId id) = 0;

    // structured, non-automatable state (key maps, tuning files)
    virtual std::string getProperty(std::string_view key) const = 0;
    virtual void setProperty(std::string_view key, std::string_view value) = 0;

    /** Audition from the on-screen keyboard (velocity 0..1; on = false releases). */
    virtual void playNote(int midiNote, float velocity, bool on) = 0;
    /** Newest telemetry frame if one arrived since the last call. */
    virtual bool pollTelemetry(TelemetryFrame& out) = 0;
    /** Ask the host window to resize (after a zoom change). Returns false if refused. */
    virtual bool requestResize(int width, int height) = 0;

    /** Editor-only persistent state (zoom factor, last page), stored by the adapter with its own state. */
    virtual std::string getUiState() const { return {}; }
    virtual void setUiState(std::string_view) {}

    /** Display name of the current preset (adapters persist it with the state). */
    virtual std::string presetName() const { return {}; }
    virtual void setPresetName(std::string_view) {}
};

enum class NativeWindow
{
    Win32HWND,
    CocoaNSView,
    X11Window,
};

class Editor
{
public:
    static constexpr int kBaseWidth = 1200;
    static constexpr int kBaseHeight = 800;

    Editor(const PluginDescriptor& descriptor, IEditorHost& host);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    bool open(void* parent, NativeWindow kind);
    void close();
    bool isOpen() const;

    /** Current pixel size (base size times the zoom factor). */
    int width() const;
    int height() const;
    double scale() const;
    /** Host-driven size change (e.g. a resizable host window): picks the closest zoom factor. */
    void setSize(int width, int height);
    /** HiDPI content scale reported by the host (multiplies the user zoom). */
    void setContentScale(double factor);

    /** Host -> editor notifications (UI thread). */
    void paramChanged(ParamId id, double normalized);
    void propertyChanged(std::string_view key);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/** Call once per loaded module before the first editor opens (moduleHandle = HINSTANCE / CFBundleRef / dlopen
 *  handle) and once when the module unloads. Adapters that already initialise VSTGUI may skip this. */
void initPlatform(void* moduleHandle);
void shutdownPlatform();

} // namespace sim::gui
