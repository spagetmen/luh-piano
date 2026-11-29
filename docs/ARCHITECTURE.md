# Architecture

The project is split so that **DSP, GUI and plugin format never depend on each other's internals**.
The only things that cross the boundaries are plain data structures and two small interfaces.

```
                         ┌───────────────────────────────┐
                         │ sim_model  (core/model)        │  format-neutral contracts, no DSP, no GUI
                         │  ParamSpec / ParamRegistry     │
                         │  PluginDescriptor + UiLayout   │
                         │  IProcessor, Event, ParamChange│
                         │  TelemetryFrame, StateCodec    │
                         └──────▲──────────────▲──────────┘
                                │              │
         ┌──────────────────────┴───┐      ┌───┴───────────────────────────┐
         │ sim_dsp  (core/dsp)       │      │ sim_gui  (gui)                 │
         │  physics + realtime engine│      │  VSTGUI *core* only            │
         │  implements IProcessor    │      │  builds the editor from a      │
         │  EMITS the descriptor     │      │  PluginDescriptor it is handed │
         └──────────▲────────────────┘      │  talks to IEditorHost only     │
                    │                       └───────────▲───────────────────┘
                    │                                   │
             ┌──────┴───────────────────────────────────┴──────┐
             │ adapters/vst3   (the only code that sees the SDK) │
             │  Binding.hpp  - engine factory, class ids, names  │
             │  Processor    - VST3 buses/events/automation      │
             │                 -> sim::IProcessor                 │
             │  Controller   - params/units/programs from the    │
             │                 descriptor; implements IEditorHost │
             │  PlugView     - IPlugView embedding gui::Editor   │
             └───────────────────────────────────────────────────┘
             ┌──────────────────────────┐
             │ tools/render (sim_render) │  a second "driver": offline renderer using the same
             └──────────────────────────┘  descriptor + IProcessor contracts
```

Dependency rules (enforced by the CMake targets):

| target        | may link            | must not include                     |
|---------------|---------------------|--------------------------------------|
| `sim_model`   | -                   | DSP, VSTGUI, any plugin SDK          |
| `sim_dsp`     | `sim_model`         | VSTGUI, any plugin SDK               |
| `sim_gui`     | `sim_model`, `vstgui` | `sim_dsp`, any plugin SDK          |
| `adapters/*`  | everything above + its SDK | engine headers other than `sim/dsp/Factory.hpp` (only in `Binding.hpp`) |

## The two contracts

### `sim::IProcessor` (core/model/include/sim/model/Processor.hpp)

Everything a host needs from an engine:

* `prepare(ProcessSetup)` / `release()` - sample rate, max block, **offline** flag (offline = deterministic,
  physics re-solved synchronously, bit-exact for any block size).
* `process(ProcessData)` - realtime, never allocates/locks. Takes sample-accurate `Event`s
  (note on/off, CC, pressure...) and `ParamChange`s **in plain physical units**, plus optional excitation
  input channels. Returns `silent` and, ~30x per second, a `TelemetryFrame*`. Optional extra output buses
  (`ProcessData::auxOutputs`, declared by `PluginDescriptor::auxOutputs`): pass the buses the host has
  activated; a null / zero-channel bus means "not connected" and the engine plays its sources on the main output.
* Thread-safe from any non-audio thread: `setParam/getParam`, `saveState/loadState` (text),
  `setProperty/getProperty` (structured non-automatable state such as per-key curves and Scala files),
  `setPresetName`, `queueEvent` (on-screen keyboard), `requestReset`, `tailSeconds`.

All the thread juggling that every format would otherwise re-implement (state handover with `try_lock`,
SPSC queues for out-of-band params/events, worker-thread model rebuilds, CC-to-parameter mapping,
FTZ/DAZ) lives behind this interface in `core/dsp/src/Processor.cpp`.

### `sim::gui::IEditorHost` (gui/include/sim/gui/Editor.hpp)

Everything the editor needs from a host, all on the UI thread:
`paramValue` / `beginGesture` / `performGesture` / `endGesture` (normalized), `getProperty` / `setProperty`,
`playNote`, `pollTelemetry`, `requestResize`, persisted editor state (`getUiState` / `setUiState`), preset name.

The editor itself (`sim::gui::Editor`) exposes `open(nativeParent, NativeWindow::Win32HWND|CocoaNSView|X11Window)`,
`close`, size/zoom/content-scale, and `paramChanged` / `propertyChanged` notifications. It creates its own
VSTGUI `CFrame` using VSTGUI's own `VSTGUIEditorInterface` - the VST3 GUI bindings (`vstgui_support`,
`VSTGUIEditor`, `VST3Editor`) are **not** used. VSTGUI's platform layer is initialised with
`sim::gui::initPlatform(moduleHandle)`.

## The descriptor: DSP emits the GUI's metadata

`sim::dsp::pianoDescriptor()` (core/dsp/src/PianoDescriptor.cpp) returns a `PluginDescriptor`:

* **Parameters** - stable numeric id + stable text key, physical range and unit, curve (linear/log/power/
  integer/list/toggle), display hints (note name, percent, dB, pan), help text, flags
  (automatable, rebuilds physics, bypass), default MIDI CC. Formatting and parsing with SI-prefix aware
  units (`"35 cm"` into a metre parameter, `"900 MPa"` into GPa, `"C#3"`) are generic. A continuous
  parameter may carry `namedValues` (labelled points, e.g. polar patterns): it stays continuous for hosts and
  state, displays/parses by label on a point, and a `Widget::Menu` hint shows the points as a menu (+ "Custom").
* **Properties** - per-key curves (128 floats) and text blobs (Scala files) with ranges/units.
* **Telemetry slots** - name/unit/precision of each `TelemetryFrame::values[i]`.
* **Presets** - parameter overrides by key + properties.
* **Layout** - pages -> sections -> items. An item is a parameter (with a widget hint), a **macro**
  (a GUI-side menu that writes several raw parameters, e.g. "Sitka spruce" -> E_L, E_R, G, rho, eta;
  hosts only ever automate the raw physical values), a telemetry **readout** or level **meter**, or a
  **custom view** id. Sections are a knob grid or a **strip** (mixer channel: compact caption + value-field
  rows); pages are rows of sections on a 12-column grid: `width` is a section's share of the row (in columns, a row
  sums to 12; the last panel takes any rest), `columns` its own item grid, `newRow` starts a row.

The GUI turns this into knobs, menus, toggles, value fields (drag left/right, Ctrl = fine, double-click to
type with units, Shift-click = default), tooltips/status help,
section panels with auto-flow layout, scrolling pages, a preset browser, state file load/save, zoom and a
help overlay. Nothing in `gui/` knows that it is drawing a piano.

### Custom views and key conventions

Custom views are created by id (`keyboard`, `string_diagram`, `mic_placement`, `keymap_editor`,
`scala_loader`, `mode_eq` (keys `body_eq.bandN_gain`, telemetry `body_eq.bandN_hz`), `midi_map`). They bind to parameters **by key**, e.g. the mic view looks for `mic1.x`, `mic1.y`,
`mic1.z`, `mic1.azimuth`, ... and `lid.angle`; the string diagram for `hammer.strike_point`,
`damper.position`, `prep.position`. Missing keys simply disable that part of the view. The key-map editor
and Scala loader are fully generic (they iterate the descriptor's properties).

### System settings, MIDI controllers, latency

* `kParamSystem` marks performance / resolution parameters. They are ordinary parameters (saved in states and
  presets), shown in the editor's settings panel (`UiLayout::settings`) instead of the pages; the editor can keep the
  user's values when it loads a preset (a per-user preference). `kParamRestart` marks values applied at `prepare()`
  (the internal sample rate): an adapter hands the new value to the processor and asks the host to restart it.
* `IProcessor::latencySamples()` reports the latency of the current setup (internal-rate resampling).
* MIDI controllers: the engine owns the controller map, a text property named by `PluginDescriptor::midiMapProperty`
  (`sim/model/MidiMap.hpp`: "64=pedal.sustain;1=room.mix", empty = the `ParamSpec::midiCC` defaults). Adapters pass
  controllers as `EventKind::Controller` events; parameters the engine moves itself come back in
  `ProcessStatus::changed` and are reported to the host. (VST3 delivers controllers only as parameter changes, so the
  adapter maps every controller to a hidden proxy parameter and turns proxy changes back into controller events.)
  Telemetry slot key `last_cc` lets the editor learn controllers.
* About / support: `license`, `sourceUrl`, `donateUrl`, `aboutLines` in the descriptor; the editor shows them on its
  About page and an unobtrusive support link in the status bar. Interface preferences are the editor's own and never
  part of a state.

## Threading

| thread | does |
|---|---|
| audio | `IProcessor::process`: events/params, engine render, telemetry snapshot |
| design worker (`core/dsp/src/DesignWorker`) | re-solves the physical model (~10-20 ms) when a structural parameter or property changes; hands it over through an atomic pointer swap; old models are freed on the worker |
| string workers (`core/dsp/src/WorkerPool`, "Multithreading" setting, off by default) | the struck strings of the sounding keys, one control period (32 samples) at a time, fork/join from the audio thread (which works on items too); started at `prepare()`, spin ~200 us after a job, then sleep. Each key renders into its own buffers (`KeyState::keyOut/frameOut`, own RNG) and the audio thread sums them in key order: output bit-identical to one thread (test) |
| UI / host | parameter edits, state, properties, editor |

Offline (`ProcessSetup::offline`): the model is solved synchronously inside `process()` so renders are
deterministic; a test asserts bit-identical output for block sizes 64 vs 333.

## Writing a new format adapter (CLAP, VST2, AU, standalone)

1. New folder `adapters/<format>/` linking `sim_dsp`, `sim_gui` and the format SDK. Copy `Binding.hpp`
   (factory, ids, names) - it is the only engine-specific file.
2. **Processor side** - on activate call `IProcessor::prepare`; per block translate the format's events
   to `sim::Event` (note on/off/CC/pressure; CC numbers mapped to parameters through `ParamSpec::midiCC`
   happen inside the engine) and its automation to `sim::ParamChange` with `toPlain(spec, normalized)`
   (CLAP already sends plain values), call `process`, forward the returned `TelemetryFrame` to your GUI
   side (single-process formats can keep it in an `sim::LatestValue<TelemetryFrame>`).
3. **Parameters** - enumerate `descriptor.params`; use `stepCount`, `toPlain/toNormalized`,
   `formatValue/parseValue` for display and text entry; `group` gives the module/unit path.
4. **State** - store `saveState()` text as your opaque chunk; restore with `loadState()`.
   (`sim::decodeState` gives a controller-side copy of the values and properties if the format has a
   separate controller.)
5. **Editor** - implement `sim::gui::IEditorHost` (about 15 one-line methods), create `sim::gui::Editor`,
   call `open(parentHandle, NativeWindow::...)` from the format's attach/set_parent call, and
   `paramChanged` when the host changes a value. Call `sim::gui::initPlatform(moduleHandle)` once at module
   load (CLAP: `clap_entry.init`).

CLAP mapping cheat sheet:

| CLAP | core contracts |
|---|---|
| `clap_plugin_params.get_info/value_to_text/text_to_value` | `ParamSpec`, `formatValue`, `parseValue` (plain values, no normalization needed) |
| `CLAP_EVENT_PARAM_VALUE` | `ParamChange{offset, id, value}` |
| `CLAP_EVENT_NOTE_ON/OFF`, `CLAP_EVENT_MIDI` | `Event{NoteOn/NoteOff/Controller}` |
| `clap_plugin_state.save/load` | `saveState()` / `loadState()` |
| `clap_plugin_gui.set_parent` | `Editor::open(window.win32 / cocoa / x11, ...)` |
| `clap_plugin_tail.get` | `tailSeconds()` |
| `clap_host_params.request_flush` | not needed (engine applies params at block start) |
