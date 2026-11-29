# Luh Piano

A physically modelled piano (and cross-morphing acoustic instrument), free software under the
[GNU GPL v3 or later](LICENSE). Every string, hammer, damper, the soundboard, case and microphones are simulated -
nothing is sampled. It is built so that **DSP, GUI and plugin format are independent**: the engine describes itself (parameters, units, help, presets,
editor layout) through a format-neutral descriptor, the GUI is generated from that descriptor, and
the VST3 adapter is thin glue that a CLAP/VST2/AU adapter can replace without touching either.
See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/PHYSICS.md](docs/PHYSICS.md).

## Build (Windows)

```
.\build.ps1                      # configure + build + engine tests + Steinberg validator + host test + renders + install
.\build.ps1 -NoInstall
tools\windows\build-and-log.cmd  # same, everything logged to build-log.txt (ends with BUILD_EXIT_CODE=0 on success)
```

Needs CMake 3.25+, Visual Studio 2022+, and the VST3 SDK (found at `$env:VST3_SDK_ROOT`,
`includes\vst3sdk`, `..\..\sdks\vst3sdk` or `%USERPROFILE%\dev\sdks\vst3sdk`). Engine and tests alone
(no SDK): `cmake --preset engine-only && cmake --build --preset engine-only`.

Outputs: `build\VST3\Release\Luh Piano.vst3`, `build\bin\Release\sim_tests.exe`, `sim_render.exe`,
`vst3_host_test.exe`, `validator.exe`. The bundle is installed to `%LOCALAPPDATA%\Programs\Common\VST3`.

Offline renderer (a second "driver" on the same contracts):

```
sim_render --preset "Concert Grand" --pedal --notes "0:48:0.6:2,0.5:64:0.7:1.5" --out piano.wav
sim_render --set "tuning.temperament=Werckmeister III" --set hammer.hardness=2 --chord 48,55,60,64
sim_render --list        # every parameter with range, unit and default
sim_render --presets
sim_render --state "My Piano.luhpiano" --midi take.mid --sr 44100 --out take.wav  # saved instrument + MIDI file (notes, CC64)
```

Matching a recording (same MIDI performance rendered and recorded): `sim_compare` aligns the two and reports
level, tonal balance (attack vs decay frames), decay rates, velocity response, register balance, stereo width,
tail and tuning, plus a `SCORE` line to minimise:

```
sim_compare --ref recording.wav --test take.wav --midi take.mid
sim_compare --ref recording.wav --test take.wav --partials 2.5:4.7:36:12   # partial levels of one key in a window
sim_compare --ref recording.wav --test take.wav --midi take.mid --per-note  # isolated notes: B, tuning, partials, decays, release
sim_compare --ref recording.wav --test take.wav --midi take.mid --intervals # beating of octaves, fifths, thirds
sim_compare --ref recording.wav --midi take.mid --self-floor              # metric floor: repeated notes within one file
sim_compare --ref any.wav --midi take.mid --clicks 20                     # pops / drop-outs not explained by note-ons
sim_render --realtime --block 128 --spikes 10 ...                         # plugin path; lists the slowest blocks
```

## Layout

```
core/model    sim_model   format-neutral contracts (ParamSpec, PluginDescriptor, UiLayout, IProcessor, StateCodec, TelemetryFrame)
core/dsp      sim_dsp     physics design + realtime engine + IProcessor implementation + descriptor
gui           sim_gui     descriptor-driven VSTGUI editor; talks to sim::gui::IEditorHost only
adapters/vst3 LuhPiano    VST3 glue (Binding.hpp is the only engine-specific file)
tools/render              offline renderer (presets, saved states, MIDI files)
tools/compare             render-vs-recording analysis (tool only, no engine dependency)
tools/vst3_host_test      loads the bundle like a DAW (audio, MIDI, automation, programs, state, editor)
tests                     engine/model tests (pitch, temperaments, stretch, Scala, flageolet dampers, determinism, no audio-thread allocation, ...)
```

## Feature matrix vs. the design document

Legend: **yes** implemented, **approx** simplified model, **no** not implemented.

| Area | Feature | Status |
|---|---|---|
| Hammer | nonlinear felt `F = K d^p`, velocity-dependent exponent | yes |
| | hardness profiling pp / mf / ff | yes |
| | hysteresis (Stulov) and felt memory / recovery | yes |
| | continuous strike point x/L, keyboard tilt, per-key offsets | yes |
| | contact width + dynamic flattening | yes |
| | unison alignment (micro-timing across strings), felt wear | yes |
| | impact knock from hammer mass/speed: contact pulse into the bridge (band-limit residual), agraffe reaction + backcheck catch into the frame | yes (physical level, trim) |
| | strike noise, keybed knock (dip, punching hardness) | yes |
| | let-off / escapement threshold (silent key presses) | yes (threshold; no drop-screw mechanics) |
| | una corda with shift distance and fresh felt | yes |
| | dedicated bounce / restrike mechanics | approx (restrikes act on the vibrating string) |
| Strings | exact stiff-string partials, B from metallurgy (rho, E, gauge, length, Mersenne tension) | yes |
| | wound strings: core/wrap ratio, wrap density, inter-winding friction | yes |
| | longitudinal modes + phantom partials | yes (Bank-Sujbert: per-string longitudinal modes driven by the resonant transverse pairs; coupling to the board is a level) |
| | tension modulation (pitch glide) | yes |
| | unison detune, per-key spread | yes |
| | two polarizations, bridge-pin coupling (double decay) | yes |
| | duplex / aliquot segments (ratio, level, muting) | approx (one resonator per key) |
| | agraffe friction, termination play (buzz) | approx |
| | Poisson's ratio | no (does not enter thin-rod/string theory used here) |
| | Weinreich coupled unisons (prompt sound / aftersound) | yes (unison strings' partials coupled through the bridge loss) |
| Damping | continuous damper position (flageolet releases), width, wear, geometry | yes |
| | release-velocity dependent fall, half pedal curve, top damper key | yes |
| | sostenuto / harmonic (partial lift) / bass sustain | yes |
| | pedal thump / release noise, key release noise, keyframe cross-bleed | yes |
| | sympathetic resonance (sparse bridge-segment solver, relative to the damped strings: no step when the pedal goes down over ringing notes) | yes |
| Prepared | 7 object types, position, mass (Rayleigh shift), damping, rattle, per-key painting | yes |
| Alt. excitation | plectrum, E-Bow | yes |
| | bowed string | no |
| Body | orthotropic board (E_L, E_R, G, rho, eta), thickness + taper, ribs, crown + downbearing | yes |
| | dense fixed-pole board (Bank): resolved low modes + log grid fitted to ~1400 physical modes, overlapping poles | yes |
| | rim rigidity / absorption, wood/rim/plate macros | yes |
| | radiation efficiency per mode (Wallace's exact baffled-plate integral for the low modes), open-underside short circuit, monopole as volume acceleration | yes |
| | outline irregularity: net volume of the low dipole / quadrupole modes a rectangle cancels (fills 55-200 Hz); modal overlap control | approx (statistical, not a shaped outline) |
| | bridge mass, bass bridge decoupling, pin angle, admittance -> string decay (measured modal overlap, strong-coupling limit) | yes |
| | iron plate ring, Helmholtz cavity with lid | yes |
| | rib species / cut-off bar geometry, FEM | no |
| Tuning | temperaments (exact comma fractions), key, A4 | yes |
| | stretch from the model's own inharmonicity (2:1 / 4:2 / 6:3 / aural blend) | yes |
| | Scala .scl / .kbm, per-key offsets | yes |
| | MTS-ESP | no (needs the MTS-ESP client library; would live in the engine, not the adapters) |
| Mics / room | 4 mics: xyz, aim, polar pattern (named patterns menu, continuous for automation), gain/pan, delay alignment | yes |
| | "Air (multipole)" mic type (default): 6 board multipoles at one phase centre, one interpolated delay (no combing when moving a mic), air absorption, lid shadow; "Air (image paths)": supersonic shapes under the mic + direct / lid / floor paths with mirror-image receivers; both: evanescent near field, a direct field per bridge segment (per-note localisation and arrival time) and, for mics further out, the board's higher-order directivity (spaced pairs decorrelate) | yes |
| | polar patterns shape direction (per arrival), proximity bass of the gradient part (physical 1/(kd) shelf) and diffuse room pickup | yes |
| | mic positions relative to the instrument (follow the soundboard scale); plan / side views with zoom and pan | yes |
| | per-mic and room output routing (Main + 5 stereo aux outputs; unconnected aux plays on Main) | yes |
| | contact transducers (soundboard / bridge / plate) | yes |
| | lid shadow + reflection, floor material + height | approx (geometric single-edge test, image sources) |
| | room reverb | yes (FDN) |
| | body EQ: 8 bands that sit on the soundboard's strongest mode per octave and follow it when the model changes | yes (biquads per output bus) |
| | HRTF binaural | no |
| Hybrid | exciter x vibrating element (string / bar / tine) x body (board / tubes / open) | yes |
| | structural scaling (string length, board area) | yes |
| | external audio excitation (aux input) into board and/or strings | yes |
| | continuous model-to-model morph | no |

## System settings and the editor

The Settings button opens:

* **Performance** - internal sample rate (the physics runs at up to 48 kHz by default and is resampled to the host:
  half the CPU in 88.2/96 kHz sessions), model richness (partials and board modes), soundboard resolution (48-256
  poles), multithreading (the strings of the sounding keys over 2-4 cores, identical output), maximum sounding keys,
  decay detail, sympathetic partials, with live DSP load / latency readouts (each setting's tooltip gives its measured
  CPU cost). These are saved in presets and projects
  because they change the sound slightly; "Keep my performance settings when loading presets" (a per-computer
  preference) makes the editor leave yours alone.
* **MIDI** - controller map with MIDI learn (pick a parameter, move a knob or pedal), saved with the preset/project.
  Defaults: CC64 sustain, CC66 middle pedal, CC67 una corda.
* **Interface** - theme (dark, midnight, light, high contrast), colours, font, text size, corners, tooltips; stored
  per user, not in presets.
* **About** - version, licence, credits and links.

Instruments are saved as `.luhpiano` text files (older `.aseinst` files load too).

## Support

Luh Piano is free and stays free. If it is useful to you, you can support its development at
[lukefaez.com/donate](https://lukefaez.com/donate) - optional, unlocks nothing; the plug-in never sends any data.

## Status

* `sim_tests`: 57 engine/model tests (pitch within 0.5 cent, temperaments to 0.001 cent, Scala, flageolet dampers,
  bit-exact offline rendering incl. internal-rate resampling and multithreading, no audio-thread allocations, seamless model swaps,
  body EQ, polyphony limit, MIDI map, stale-mic regression, pedal press over ringing notes, presets).
* Steinberg validator: 47/47, extensive 537/537. `vst3_host_test`: all passed (audio, MIDI incl. CC64 through the
  controller proxies, automation, programs, state, PresetFile round trip, editor attached to a native window).
* 10-note chord with the pedal down: about 15 % of one core (AVX2, 48 kHz; the low bass's per-key partial budget adds
  ~10 % to that when the chord has bass notes); a 96 kHz session costs the same with the
  default internal rate (about 30 % at full rate).
* `sim_editor_snapshot` writes a PNG of every editor page and settings tab for review.

## Licence

Copyright (C) 2026 Luke Faez. Licensed under the GNU General Public License, version 3 or (at your option) any later
version - see [LICENSE](LICENSE). Every source file carries an `SPDX-License-Identifier: GPL-3.0-or-later` header.
Built with the Steinberg VST3 SDK (MIT) and VSTGUI (BSD-3-Clause). VST is a trademark of Steinberg Media
Technologies GmbH.