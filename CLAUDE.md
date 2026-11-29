# CLAUDE.md - Luh Piano project context

Physically modelled piano / acoustic instrument engine (VST3 first), GPL-3.0-or-later. Read README.md (feature
matrix), docs/ARCHITECTURE.md (layering, contracts, how to add a format) and docs/PHYSICS.md (models, calibration).

## Primary design requirement (do not erode)

**DSP and GUI must stay strictly decoupled from the plugin format, and from each other.** A new driver
(CLAP, VST2, AU, standalone) must be writable without touching DSP internals or the GUI.

* `sim_model` (core/model, namespace `sim`): format-neutral contracts only. No DSP, no VSTGUI, no SDK.
* `sim_dsp` (core/dsp, `sim::dsp`): engine + `IProcessor` implementation + **emits the descriptor** (params, units,
  help, presets, telemetry slots, editor layout, settings sections, About text). Never includes VSTGUI or an SDK.
* `sim_gui` (gui, `sim::gui`): builds the editor from a `PluginDescriptor` it is handed; talks to
  `sim::gui::IEditorHost` only; uses VSTGUI *core* (not vstgui_support / VST3Editor). Never links sim_dsp.
  Custom views bind to parameters by **key** ("mic1.x"), never by engine ids. Interface preferences (theme, font...)
  are the GUI's own, stored per user (`%APPDATA%\<name>\editor.cfg`), never in presets.
* `adapters/vst3`: the only SDK code. `source/Binding.hpp` is the only engine-specific file.
* `tools/render` is a second driver on the same contracts.
* Product name "Luh Piano" lives in the descriptor / Binding.hpp only; code uses generic names (`sim`, core, DSP).

## Build / test

```
.\build.ps1 -NoInstall            # configure, build, sim_tests, validator -e, VST3 host test, renders
tools\windows\build-and-log.cmd   # same, logged to build-log.txt (BUILD_EXIT_CODE=0)
cmake --preset engine-only && cmake --build --preset engine-only   # engine + tests, no SDK
build\bin\Release\sim_editor_snapshot.exe "build\VST3\Release\Luh Piano.vst3" <dir>   # PNG of every page + settings tab
```

* SDK: VST 3.8.1 (MIT) with VSTGUI 4.15, found via `-Sdk`, `$env:VST3_SDK_ROOT`, `includes\vst3sdk` (git-ignored;
  may be a *file* symlink, build.ps1 resolves links first) or `..\..\sdks\vst3sdk`.
* VS 2022 (MSVC 14.44), CMake 3.25+. sim_dsp builds with /fp:fast /arch:AVX2 (option SIM_ENABLE_AVX2).
* After an out-of-memory / interrupted build, rebuild clean: stale objects compiled against an older
  `PluginDescriptor` layout made the plugin see zero parameters (validator "bypass not in sync"). Low memory:
  `cmake --build build --config Release -- /m:1 /p:CL_MPCount=1`.
* Status: sim_tests 57/57, validator 47/47 and extensive 537/537, host test all passed, editor pages and settings
  tabs reviewed via the snapshot tool.
* Line endings: LF (`.gitattributes`); every source file starts with the SPDX header.
* Matching a recording: `sim_render --state x.luhpiano --midi take.mid --sr 44100` then
  `sim_compare --ref rec.wav --test out.wav --midi take.mid` (SCORE line; `eqdist` = what a static EQ can't fix).
  `--per-note` analyses isolated notes (B, tuning, partial levels and decays, damper release, 1/6-octave transfer
  error); `--intervals` measures dyad beating. The calibration performance MIDI file is not part of the repo.
* The former output EQ (`eq.*`, ids 1150-1171) is hidden and no longer processed (states that used it, e.g. an old
  "Calibration Match", now sound without it; the body EQ `body_eq.*` is its replacement).
* `sim_render --repeat 5 --block 64 ...` prints per-block DSP load (min over runs, robust to other processes);
  `--realtime` runs the plugin path (background model solver).

## Invariants

* Audio thread: no allocation, no locks, no waiting (test `no_allocations_on_the_audio_thread`, counts
  only the calling thread's allocations). Heavy work: `DesignWorker` (atomic pointer handover).
* Multithreading (`system.threads`, `WorkerPool`): `Engine::renderKey` may run on a worker thread. It must touch only
  its own `KeyState` (output in `keyOut` / `frameOut`, noise from `ks.rng`) and read-only data; everything shared
  (segment forces, frame, tube / direct buffers, noise bursts) happens in `mixKey` / `control` on the audio thread, in
  key order, so the output is bit-identical to one thread (test `multithreading_renders_identically`). Workers set
  FTZ/DAZ themselves; the pool is started at prepare() only.
* `PianoProcessor::process` sets FTZ/DAZ (decaying resonators otherwise go denormal: 4x slowdown).
* Offline renders are bit-exact for any block size (test), also when resampling from the internal rate (events
  map to internal sample ceil(e x ratio) from absolute positions). Anything per-chunk must not depend on chunk
  length: per-sample ramps over one control period, per-burst RNG streams, per-sample deactivation.
* Parameter ids and keys are saved-state compatibility: add, never renumber/rename; list items keep their order (only
  labels may change). State is text keyed by parameter **key** (`sim-state 1`; `ase-state 1` still read), unknown
  keys ignored. Old `.aseinst` files load.
* System settings (`kParamSystem`: internal rate, richness, polyphony, detail, sympathetic partials) are saved in
  presets/states; `kParamRestart` params apply at prepare() (the VST3 controller sends the value, then
  restartComponent(kLatencyChanged)).
* VST3 keeps its class ids from before the rename (projects keep loading). Every MIDI CC reaches the engine through a
  hidden proxy parameter (`kMidiCCParamBase + cc`); the engine's `midi.map` property decides what it moves and reports
  the change back as output parameter changes. Changing the map needs no host re-query.
* Out-of-band params are applied before the offline rebuild check; flushes while inactive are kept.
* Never write `f(a[i].x, a[i++].y)` (unsequenced; MSVC evaluated the increment first and dropped the
  last parameter change of every block - this was the validator's bypass failure).
* Sympathetic strings radiate through a second, feed-forward board (board B) so the string-board-string
  loop never closes; a struck key's own resonator is not driven. B is stored as the sum A + B while live (one
  projection per mic); A alone drives the sympathetic strings. Their drive gains carry the same bridge
  admittance as the string losses (reciprocity); don't reintroduce a free calibration factor.
* Partial culling skips decayed upper partials only while no exciter acts; anything that injects energy into
  a struck bank (new exciters, rattles) must reset `liveV/liveH` to the full stride.
* Engine::reset must leave every per-rate buffer position valid: prepare() resizes lines for the new rate.
* Soundboard = dense fixed-pole bank (Design.cpp): resolved low modes + log grid, physical modes projected with
  power-matched coefficients and one fitted gain per grid pole. A pole's output is one waveform shared by all
  mics: per-mic phase rotations of poles break the coherent sum of overlapping poles (note levels then depend on
  the pattern; the halo test caught it). Mic weights are evaluated from the physical modes (live mic positions).
* Sympathetic energy consistency: open strings are driven through c Re Y / |Y_poles| (the admittance their losses
  see) and divided by the bridge loading of the other open strings at their frequencies (SympBank nb* lists). Both
  are needed for the halo to saturate with the bridge coupling instead of growing ~coupling^2. Cached
  control-rate quantities must refresh at a resolution that is negligible against what they scale (the loading
  once used a 0.005 engagement step: x ~300 /s damper loss, it stayed stale and every model swap jumped the halo).
* Sympathetic resonators are computed relative to the same string with its damper down (reference state `w`, poles
  `q`, `simd::rotateRel`): off resonance a damped string reacts on the bridge like an open one, so lifting dampers adds
  only the resonant build-up. Computing the open strings' full response put an instant broadband step on every pedal
  press over ringing notes (test `pedal_press_on_held_notes_blooms_without_a_step`). Undamped top strings: q = 0.
* Outline irregularity (`board.outline`, `BoardDesign::physMono`): a net-volume moment and the matching monopole
  efficiency for non-odd-odd modes, faded out over 300-500 Hz. Keep it below there: a monopole moment on the grid poles
  only reshuffles their directivity (+-4 dB per treble note when it was applied to every mode).
* A model swap must be inaudible: `model_swap_is_seamless` (no-op rebuild < -50 dB, real change no click).
  String and sympathetic output weights glide to the new design over 16 control periods (an instant switch is a
  broadband step, audible with the multipole mics). Rebuild-triggering pops also come from stale caches refreshed by
  setDesign, or from solve time competing with the host's audio threads (DesignWorker runs below normal priority).
* Mic alignment subtracts one common offset from every air mic's *raw* geometric delay (`Path::raw`), always
  recomputed over all mics; delay glides are slew-limited (kDelaySlew). Aligning only the changed mics against
  already-aligned ones was the "pop when moving a mic with Align on" bug. A mic that is off and faded out is dormant:
  line and filters cleared, delays/gains snapped to their targets (test `switching_a_mic_on_plays_no_stale_audio`).
* Mic positions are board-relative (metres at Soundboard scale 1x, scaled by sqrt(scale) in the engine); the GUI
  draws the board at a fixed size. Presets with a non-default board scale store relative positions.
* Output buses: main + kNumAuxOutputs stereo aux (mic N / room `*.output` params). Room is fed by all mics wherever
  they are routed (weighted by each pattern's diffuse-field sensitivity, cardioid = 1); width and the body EQ run per
  bus, so the sum of the buses equals the unrouted mix (test).
* Mic types: index 4 "Air (multipole)" is the default (shared multipole pole weights, one path, Lagrange delay);
  index 0 "Air (image paths)". Treat both as air mics wherever type matters (`isAirMic`); the GUI tells air from contact
  by the type label prefix "Air". Polar pattern is continuous + `namedValues` (menu).
* Both air types share three board terms (PHYSICS.md "Radiation to air microphones"): radiated field (multipoles for
  subsonic modes, shape under the mic for supersonic ones in image paths), evanescent near field, and the direct bridge
  field (per-segment taps: the only thing that carries where a note is). Don't put the raw mode shape under the mic
  back on subsonic modes or the near field: every grid pole is a random sum of shapes, so it makes each mic a random
  filter. Image-path reflections have their own mirror-image receivers (not delayed copies: those combed).
* Grid-pole coefficients `c_kj` carry fixed pseudo-random signs (Design.cpp); all-positive ones piled every
  super-mode up over the bass corner (test `air_pair_localizes_and_stays_smooth`).
* A grid pole is a band: its drive from each segment (and the fitted board points) takes the band's expected power
  with the sum's sign; mic projections are pulled there softly (continuous through zero; a hard normalisation flipped
  poles on 5 mm moves); each pole's multipole vector keeps its mix at the band's power. Raw random-signed sums left
  semitone-wide holes per segment (tinny registers that moved with the board's size / density).
* Radiation efficiency is per mode at its own frequency (Wallace below ~500 Hz, times the open underside's short
  circuit). Don't re-add multipole high-passes: the efficiency already holds the k^4 / k^6 law. The resolved low
  poles' monopole is a shared, differentiated signal (pressure ~ volume acceleration); grid poles are evaluated per mic
  (capsule pattern + proximity as a complex gain per pole) because their higher-order share depends on the mic's
  distance (far field only: even 2 % at the close pair scattered its ILD).
* String bridge losses: admittance modes damped to the measured modal overlap (kAdmOverlap), the bridge mass applied
  against the smoothed admittance (a lumped mass on the exact sum resonated: single dead / twangy notes), and each
  mode's contribution limited by strong coupling (bridgeResistance). The sympathetic drive must use the same
  effective admittance.
* Partial budget is per key (strings x partials): single / bichord bass strings get up to 160 partials at "High".
  Air damping scales for wound strings by (D / d_core)(mu_core / mu).
* Close mics default to 0.3 m: over the bass side a full-stick lid is only ~0.5 m high, so higher mics
  are geometrically behind the lid (shadowed / low-passed).
* Editor: pages are rows of sections on a 12-column grid (`LayoutSection::width`); keep each row summing to 12.
  ValueField is double-click style (a single or Shift click never opens text entry).

## Known gaps / ideas (only if asked)

* Not implemented: MTS-ESP, HRTF binaural, bowed strings, continuous model-to-model morph, FEM body.
* CLAP adapter (cheat sheet in ARCHITECTURE.md), macOS/Linux builds (code is portable, untested).
* Tone calibration was done by measurement (pitch, decay, spectra, transfer); it has not been tuned by ear. The
  air-mic rework (direct field, near field, grid signs) and the radiation / admittance / band-power changes after it
  changed the board's colour: the body EQ / "Calibration Match" fit predates them.
* The rectangular plate's low modes left a radiation trough at ~55-90 Hz (only dipole / quadrupole modes there). The
  outline irregularity (default 0.7) fills it statistically (+6..+15 dB); a shaped outline (real mode shapes of a
  grand's board) is not modelled. A dip around 100-125 Hz remains.
* Pedal halo: since the band-power drives and the admittance fixes it builds more slowly in the first second (the open
  strings absorb at the note's partials; C4 pedal-down -1 dB at 0.5-2 s) and blooms later (+7..12 dB after 3 s).
* The direct bridge field arrives with the reverberant (pole) field at the same time; a real board's reverberant field
  lags the direct one by the bending-wave travel time (~1-3 ms), a further precedence cue not modelled.
