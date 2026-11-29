# Physics notes

All quantities are SI. Key index k = MIDI note - 21. Code: `core/dsp/src/Physics.cpp`, `Design.cpp`,
`Engine.cpp`, `Tuning.cpp`.

## Modal synthesis

Every vibrating element is a sum of exact modes integrated with complex one-pole "phasors":

    z[n+1] = p (z[n] + x[n]),   p = exp((-sigma + i omega) T),   displacement q = Im z

This is the impulse-invariant discretisation of `q'' + 2 sigma q' + omega^2 q = f(t)/M`: an impulse of
force F at sample n adds `x = F T phi(x_F) / (M omega)` to the mode. There is no dispersion filter to
design and no stability condition: partial frequencies and decay rates are exactly the physical ones.
Positions along the string (hammer, damper, preparation, contact patches) are **projections onto mode
shapes**, which is why nodal harmonics appear and vanish exactly as on a real instrument.

## String

* Mersenne: `T = 4 L^2 f0^2 mu`; `mu` = core + close-wound wrap (annulus x pi/4 packing).
* Inharmonicity mostly from the core (the winding adds mass, and only a little stiffness - Fletcher 1964):
  `B = pi^3 (E d^4 + s E_w (D^4 - d^4)) / (64 T L^2)`, partials `f_n = n f0 sqrt(1 + B n^2)`. `s` ("Winding
  stiffness", default 1.5 % of a solid tube) brings the bass up to measured grand values (B(A0) ~1.9e-4, minimum
  ~5e-5 around C2); core-only gave 8.6e-5 at A0 and an organ-like, too harmonic bass. f0 is chosen so the
  *first partial* hits the tuning target.
* Irregularity ("Partial irregularity", cents): each partial of each string and polarization is detuned by a
  deterministic hash (~sqrt(n), larger in the wound bass and the top octaves), and each polarization *pair* is
  tilted out of the vertical/horizontal planes (mostly a few degrees, some partials up to ~45 deg at the
  extremes). The hammer then excites both members of a tilted pair and both reach the bridge: false beats and
  uneven decays, also on single bass strings. 0 = the ideal, perfectly regular string.
* Speaking length `L ~ 0.39 m (440/f)^0.9`, foreshortened smoothly towards the bass length limit;
  "Length scale" multiplies every L at constant pitch (B ~ 1/L^4).
* Two transverse polarizations per string. The vertical one couples to the bridge through
  `sigma_bridge = 2 f0 Z0 Re Y(omega)` (Z0 = sqrt(T mu)); the horizontal one through the bridge-pin side
  bearing (sin^2 of the pin angle). Unison strings are coupled through the bridge (Weinreich): each string
  carries only its own bridge loss, and every few samples `z_i -= w_i sum_{j != i} w_j z_j` with
  `w = sqrt(T sigma_bridge) x vertical component`, so in-phase unison motion decays at N sigma_bridge (prompt
  sound) while out-of-phase motion keeps only the intrinsic losses (aftersound); unison detuning, hammer
  alignment and polarization mix the two. The effect is strong when the bridge dominates the losses (low air
  and core loss, as measured on real pianos); with large intrinsic losses the decay stays single-stage.
* Losses: air (constant), anelastic core loss `eta omega / 2`, `omega^2` term (thermoelastic/viscous,
  plus inter-winding friction for wound strings), bridge loss above, agraffe leakage. Air drag is a force per unit
  length ~ the outer diameter, so its rate goes as diameter / mass per length: "Air damping" is the plain wires' value
  and a wound string gets it times `(D / d_core) (mu_core / mu)` (continuous at the wound break; D1 ~0.36). The same
  rate for every string capped the low bass at a ~10 s T60 (D1 partial 1: 0.5 of 0.7 /s); now ~18 s.
* Partials: the "Model richness" budget is per key (strings x partials): single and two-string bass notes get the
  partials a trichord uses (up to 160 below the band limit), so D1 is no longer cut off at 64 x f1 (~2.4 kHz) while its
  partials still reach the bridge almost undiminished.
* Tension modulation: `dT/T = (EA/8) sum (k_n/L)^2 |z_n|^2 / T`; every partial is rotated by
  `omega_n dT/(2T)` (pitch glide on hard attacks).
* Longitudinal motion (Bank & Sujbert 2005): per string, modes `xi_k` at `k c_L/2L` (c_L = sqrt(E A_core / mu)),
  `M_L xi_k'' + ... = G_k`, `G_k = -EA k pi^3/(4 L^2) sum_n n (n+k) q_n q_{n+k}` (the k-th spatial component of the
  squared slope; the sum-index terms lie far below resonance). Only pairs whose sum frequency `f_n + f_{n+k}` is near
  `f_k` drive a mode resonantly, so each mode reads a 9-pair window around the best pair (O(modes x 9) per sample).
  Bridge force `EA (k pi/L) (-1)^k xi_k`, plus the direct squared-slope tension force at the bridge (phantom partials
  at `f_m + f_n`). Both are in-plane; "Longitudinal / phantoms" is their coupling into the board (bridge rocking).
* Free-free bar and clamped-free tine shapes use exact roots (1.875, 4.694, ... / 4.730, 7.853, ...),
  evaluated in an overflow-free form; all shapes are normalized to modal mass mu L / 2.

## Hammer and other exciters

Felt: `F = K [ (1 + a) d^p - a d_prev^p ]` (power law with Stulov hysteresis, a = tau/T), solved
**implicitly** each sample with Newton's method using the string's one-sample compliance at the contact
(`G = sum phi_n * in_n * Im p_n`) and the hammer's `T^2/m`. Velocity raises the exponent; hardness is
interpolated between the pp/mf/ff voicing layers; repeated strikes compact the felt (memory with
recovery time). Base stiffness follows Chaigne & Askenfelt / Stulov (~1e5 N/m at 0.4 mm for C4). Per
unison string: contact offsets (alignment/tilt, wear), contact weights (una corda shift), and a contact
patch that widens with compression (dynamic flattening; modal averaging `sin(n pi x) sinc(n pi w / 2)`).
The hammer starts just short of the string's *current* position (a re-struck string is still moving; starting
at the rest line could embed the felt instantly = a click). Newton is warm-started from the previous force.

Partial culling (Engine::control, fixed 32-sample grid so renders stay block-size invariant): while nothing
excites a string (no hammer, E-Bow or rattle), trailing 8-partial blocks whose bridge force is below 2e-9 N
are zeroed and no longer computed; a new strike restores the full bank. Tension modulation only rotates
phases, so a decayed partial cannot come back on its own.

Impact knock ("Impact knock", 0 dB = as computed, no free level): (1) the contact pulse into the bridge. The
modal sum is band-limited; its static bridge reaction to a force at the strike point, `sum 2 (-1)^n phi_n / (n pi
(1 + B n^2))`, stops at the last partial while the continuum's goes on (-> -xi). The rest reaches the bridge directly
with the contact force; it is large in the treble (C8: 0.06 N per N) where only a few partials fit, negligible in the
bass. (2) The agraffe end takes `(1 - xi) F` into the iron frame, and the rebounding hammer is caught by the backcheck
(impulse 1.2 m v_rebound, 3 ms half-sine, after 2 cm of fall) through the action: 8 frame modes (plate frequencies
and Q, modal mass 1/4 of ~160 kg x board scale, unbaffled perforated-plate radiation). Measured in isolation the
knock is ~-45 dB under the note in the mid register and ~-17 dB at C8.

Plectrum: linear spring pushed at constant speed, released above a velocity-dependent force.
E-Bow: velocity feedback `F = G tanh(v / v0)` with amplitude control.

## Dampers, pedals, sympathetic resonance

Damper decay added per mode: `sigma_d,n = sigma_0 * <phi_n^2>_felt / <phi_1^2>_felt`, with the felt's
spatial average `1/2 - 1/2 cos(2 k_n x) sinc(k_n w)`. A damper at x = 1/2 leaves every even partial
untouched (flageolet). Engagement follows the keys, the half-pedal curve, sostenuto / harmonic /
bass-sustain modes, keyframe cross-bleed, with release-velocity dependent fall time.

Sympathetic strings: one reduced bank per key, driven by the bridge acceleration of its bridge segment
(`q_n'' = a_bridge 2 (-1)^n / k_n`, moving-boundary decomposition). Board A is the bare plate; by
reciprocity the drive must see the admittance the strings' own losses see, so each sympathetic partial's
input carries `kBridgeLossScale x coupling x Re Y / |Y_poles|` at its own segment and frequency. Worked through,
the feed-forward exchange rate between two strings at one frequency is `T out_i out_j |Y_drive| / (2 M w)`; two
strings on a shared resistive bridge (the unison coupling) exchange at the same expression with `c Re Y`, so the
drive is made to see exactly the admittance the losses see (test `sympathetic_exchange_matches_the_bridge_network`:
within a few %; the former mass-loading^2 approximation was 0.17-7x off). The bank stands for all unison strings
moving together, so its damping includes the other strings' bridge loss (`sigma + (N - 1) sigma_bridge`).

Bridge loading: open strings resonating at the same frequency share the bridge motion (each back-force cancels a
share `N sigma_b / sigma_total` at resonance). Each sympathetic mode's drive is divided by `1 + sum lambda_r`,
`lambda_r = N sigma_b,r / (sigma_rest,r + engage_r sigma_damp,r) x 1/(1 + (dw/(s_j + s_r))^2)` over the other keys'
overlapping modes (neighbour lists from the design; recomputed on the control grid when dampers move). Without it
the ~10 strings with a partial at the octave of a held C4 each drew as if alone (+25 dB over the source partial),
and the halo grew with the square of the coupling; now it saturates (test checks 3x coupling). Without it an open string drew far more energy than the struck string loses to
the bridge: the pedal halo swelled over the note and twanged (the bare plate is most over-mobile high up). Keys are grouped into 12 bridge
segments, so string<->board coupling is a 12 x modes sparse matrix instead of keys x modes; the
resonators of a segment are one contiguous SIMD run, computed only while a segment rings or is driven.
The sympathetic strings radiate through a second, feed-forward copy of the board modes, so the
string->board->string loop never closes (unconditionally stable).

Each sympathetic mode is computed *relative to the same string with its damper down*: a reference copy `w` with the
damper-down poles `q` runs on the same input, and the radiated state is the difference,
`x = w + drive in, w <- q x, z <- p (z + x) - w` (one more complex multiply per mode, `simd::rotateRel`). Off resonance
a damped string reacts on the bridge almost exactly like an open one (the felt only adds loss near the string's own
frequencies), so lifting the dampers may only add what builds up at the resonances. Computing the open strings' full
response instead (the damped ones contribute nothing) switched their whole off-resonance reaction in at once when the
pedal went down over ringing notes: a broadband step ~10-20 dB under the notes within the first 5 ms, loudest early in
the decay. Now the halo builds over the damper lift (~40 ms) and reaches the level it has with the pedal down before the
notes (test `pedal_press_on_held_notes_blooms_without_a_step`); it is exactly 0 while the damper is down and dies at
the damper's rate on release. Strings without a damper (above the top damped key) have no reference (`q = 0`).

## Soundboard and body

Orthotropic Kirchhoff plate: `D1 = E_L h^3/12(1 - nu nu)`, `D2 = E_R h^3/... + ribs`,
`D3 = D1 nu_RL + 2 G h^3/12`, effective bending thickness from the edge taper, rib mass and stiffness
spread over the rib spacing, membrane stress from the crown/downbearing and a shallow-shell term
`E/(rho R^2)`. Boundary blends simply supported -> clamped through the effective half-wave count
(m + r/2). Damping: wood loss, rim absorption at low frequency, radiation damping above coincidence.

The driving-point admittance seen by each bridge segment (exact sum over the lowest 200 physical modes +
infinite-plate tail `1/(8 sqrt(D rho h))`, reduced by the local bridge mass) sets every string partial's
bridge loss. Three corrections keep single notes from being singled out by the plate's idealisations (the treble
"twang" that moved from register to register when the board's size or density moved the modes):

* Modal overlap: the rectangular plate's modes are sparser and, at the default loss, sharper than a real board's
  (outline, ribs, bridges and rim split and spread them; measured overlap ~0.7 at 500 Hz at a ~2 % loss factor and a
  near-constant modal density, Ege, Boutillon & Rebillat 2013). Each admittance mode is damped to at least
  `0.7 (f / 500)^1.5` (below 500 Hz) / `0.7 f / 500` (above) times `pi x local spacing`; the low bass stays exact.
* Bridge mass: a lumped mass in series with the exact modal sum, `Y / (1 + i w m Y)`, resonated with the plate's
  spring-like reactance below every mode (`w m Im Y -> 1`): 5-10x peaks of Re Y between modes (F5 drew 1.9 /s against
  ~0.17 for its neighbours; it plucked and died). The real bridge is glued along the board and its mass is part of the
  board's modes, so the mass acts on the board's *average* admittance: `Re Y' = Re Y / |1 + i w m Y_smooth|^2`, with
  `Y_smooth` the modal sum broadened to Q ~5 (tabulated per segment; its reactance is spring-like low and mass-like
  high, where it adds to the bridge mass).
* Strong coupling: the bridge loss `2 f0 Z0 Re Y` is a weak-coupling result. Each board mode adds `s_j`; once `s_j`
  approaches the mode's own damping, string partial and board mode split into two normal modes that beat and decay
  together, neither faster than about half the mode's damping. Each mode's contribution is
  `sigma_j / 2 (1 - sqrt(1 - 4 s_j / sigma_j))` (the slower of two coupled resonators at equal tuning), capped at
  `sigma_j / 2`: F#2's fundamental on the (2, 2) mode drew 8.6 /s from a mode damped at 4.7 /s (a dead note), now
  2.4 /s. The sympathetic drive uses the same effective admittance (it must see what the losses see).

Notes whose partial still lands on a resolved low mode (D4 at 294 Hz on the (3, 5) mode, overlap ~0.3 there) keep a
faster decay: real boards have such dead spots too.

"Modal overlap" (default 1 = the measured values above) scales both minimum overlaps, the admittance's (string losses)
and the resolved low modes' (`kLowModeOverlap`): lower brings back more note-to-note character (single notes bloom or
die faster, moving with the board's size and density), higher evens the board out.

The sounding board is a dense set of fixed, shared poles (Bank's fixed-pole parallel filter, as in his real-time
modal piano), 48/64/96/128 by quality or 48-256 set directly ("Soundboard resolution"), replacing the former sparse modes + diffuse FDN + drive-point patch (which
rang up over 60-100 ms and left 25-35 dB notches between the sparse low modes):

* All physical plate modes below the band limit are computed (~1400 up to 17 kHz for the default board).
* Low region: while the modes are sparser than the grid, each is its own pole with its exact shape and radiation,
  damped to at least `0.35 pi x local spacing` (fills the anti-resonance notches without merging the resonances).
* Above: log-spaced poles, damped at least as much as their spacing (`pi f (r - 1)`: neighbours cross at -3 dB) and
  never less than the physical damping, so damping rises with frequency. Every physical mode is spread over the poles
  near it with a log-frequency kernel at least as wide as the local mode spacing; pole k is a "super-mode"
  `Phi_k = sum_j c_kj phi_j` (consistent shapes at the bridge segments and the radiating surface: reciprocal, and
  spaced mics see different shapes). Each `c_kj` carries a fixed pseudo-random sign: with all-positive coefficients a
  super-mode is `sum_m sin(m pi x) ~ cot(pi x / 2) / 2`, piled up towards the x = 0 / y = 0 corner, and every grid pole
  was louder over the bass side (a symmetric pair leaned +5.7 dB left for every note). Power matching holds for any
  signs; the resolved low modes keep +1.
* Band power per segment: a grid pole's drive from a bridge segment, `sum_j c_kj phi_j(segment)`, is a sum of many
  random-signed terms, so its power scattered around the expected `sum_j c_kj^2 phi_j^2` like noise (a quarter of the
  (segment, pole) pairs 10-50 dB low). One pole spans about a semitone, so a segment had semitone-wide holes for every
  note on it (treble fundamentals at 1.7-2.5 kHz 15-24 dB under their second partials at both mics: tinny notes in some
  registers). A pole stands for a band of modes, so its drive takes the band's expected power and keeps the sum's sign
  (overlapping poles still interfere, segments still differ in phase). The fitted board points take the same. The mic
  projections (which move) are pulled towards the expected power softly and continuously through zero:
  `s -> s sqrt((1 + b) E / (s^2 + b E))`, b = 0.5 (a hard normalisation flipped whole poles when a sum crossed zero).
  The multipole vectors of each grid pole are scaled to the band's direction-averaged power, keeping their moment mix.
* Levels: `c_kj = sqrt(kappa sigma_k / sigma_j) / A_k^(1/4)` matches incoherent modal power; with growing modal
  overlap the true response becomes partly coherent, so one gain per grid pole is then fitted (damped fixed-point
  iteration on band powers) to the exact modal sum of 8 bridge-segment -> board-point transfers. Test: radiated
  transfer within a few dB of the full modal sum in every octave, step-to-step ripple ~4x smaller.
* Cost: one complex one-pole per pole per board (board B for the sympathetic strings shares the poles); the design
  solve takes ~60-80 ms (worker thread at below-normal priority; resonance sums in real arithmetic, each mode's
  response shared by all calibration pairs).

Radiation to air microphones (both air types share the three board terms below; Engine::updateMics):

* Radiated (far) field: every physical mode radiates `rho c sqrt(eff A / 4 pi) v` with its radiation efficiency at its
  own frequency. Below ~500 Hz that is Wallace's (1972) exact baffled-plate integral
  `64 k^2 a b / (pi^6 m^2 n^2) int int [F_m(alpha) F_n(beta)]^2 sin(theta)` (odd-odd ~k^2 volume sources, odd-even
  ~k^4 dipoles, even-even ~k^6), above it the edge / corner average `(f/fc)^2 / (1 + (f/fc)^2)` (close to Maidanik's;
  the two agree at 400-500 Hz, blended over 300-500 Hz). The former `(f/fc)^2` plus a fixed odd-odd floor made the (1, 1)
  mode at 38 Hz over-efficient and the dipole modes between it and ~150 Hz 8-10x too weak. Times the open underside's
  acoustic short circuit `x^2 / (1 + x^2)`, `x = f / (c / (2 pi d))`, d = half the board's size (67 Hz at scale 1): the
  anti-phase radiation of the open underside reaches the top around the rim at long wavelengths, which is why a low
  A0-D1 fundamental is weak in recordings although the bridge drives it fully. The resolved low poles' monopole is read
  as volume *acceleration* (its weight divided by `w_k / w_ref` and the shared monopole signal differentiated): unchanged
  at resonance, but a mode's mass-controlled tail radiates flat above it (it fell 6 dB/oct) and its stiffness-controlled
  skirt falls 12 dB/oct below it. Outline irregularity ("Outline irregularity", default 0.7): on the rectangle only
  odd-odd modes displace net air, so the dipole and quadrupole modes that fill 55-150 Hz radiated ~k^4 / k^6 and the
  bass's second and third partials came out ~10 dB under a real board's. A grand's bent, tapering outline with its cut
  bass corner leaves every mode a net volume of the order of an odd-odd mode of the same indices, with a sign set by
  where the outline cuts it: volume `eps (2 / m pi)(2 / n pi) A` with a fixed pseudo-random sign, i.e. an added monopole
  moment and efficiency `eps^2 sigma_11(f) / (m n)^2` (volume^2 scaling, the (1, 1) mode's Wallace efficiency at f). It
  fades out over 300-500 Hz, where the band-average radiation already treats every mode alike. Measured with a pair 1.6 m
  in front of the keyboard (bridge force -> mic) at 0.7 against 0: 57-90 Hz +6..+15 dB, 127-200 Hz +6..+14 dB, 250-450 Hz
  within +-4 dB, 28-36 Hz unchanged, above 500 Hz within 0.5 dB; single notes A0-C3 +2..+4 dB, the treble within 0.3 dB. Its spatial character: the multipole
  expansion about the board centre (below) for subsonic modes, which radiate from their edges and corners only; the
  mode shape under the mic for supersonic ones (plate wavenumber below the acoustic one, `supersonicShare`), whose field
  above the board follows the vibration pattern.
* Evanescent near field: a mode of plate wavenumber kappa > k gives `p = rho c k / sqrt(kappa^2 - k^2) v
  exp(-sqrt(kappa^2 - k^2) h)` at height h above its pattern (the infinite-plate field), so only low-order modes
  reach a mic. It replaced a `k * size` term on the raw velocity of every mode under the mic: each grid pole is a sum of
  many high-order shapes, so that made every mic a random filter (per-note colour, harsh, 4-5 dB changes for a 5 mm
  move).
* Direct bridge field: the pole grid represents the reverberant board field incoherently (a super-mode no longer knows
  where a note drives the bridge), so localisation is carried by an explicit field around each bridge segment: a
  point-driven plate's mass law `p = rho0 F cos(theta) / (2 pi m'' R)` below coincidence, a high shelf above it of
  `sqrt(Y_inf eta_rad / (eta_rad + eta) 12 pi c m''^2 / rho0)` (the free bending wave's radiated power over the mass law,
  ~13.7x for the default board, `BoardDesign::directShelf`), high-passed (2nd order) at the end of the resolved low
  modes (`gridHz`, where the exact shapes carry it). One tap per segment and mic: its own distance, delay (Lagrange,
  slew-limited glide, included in "Align"), board-normal directivity, polar pattern for that direction and a lid
  shadow. Sympathetic string forces drive it too.

Below ~150 Hz the shape under each mic blends into the shape at the air mics' mean position (the field is coherent
across the pair: side/mid -15 dB at 63 Hz in recordings). Then polar pattern, distance, air absorption, a geometric lid
shadow/reflection test and a floor image (material reflection/absorption, anti-phase underside). Both air types share
an output trim of +5 dB (`kAirMicTrim`): it keeps the default close pair at the loudness it had before the near field
was made physical. Plus iron-plate modes (the "chime", driven by |F| F; the same modes take the physical knock), a
Helmholtz cavity with the lid opening as its neck, and an 8-line room FDN. "Diffuse body" is kept registered (hidden)
for old states only.

Measured by `air_pair_localizes_and_stays_smooth` (default close pair, single notes A0..A7 against the bridge force):
the grid-sign fix took the mean inter-channel level difference from +5.7 dB (every note leaning left) to about 0; with
the band-power drives, Wallace efficiencies and the rest above the bass-minus-treble difference is now +3.2 dB (image
paths) / +5.2 dB (multipole), the treble notes sit at +0.7 / -1.0 dB and the mean is positive by geometry (the bass
bridge and the tenor end of the treble bridge lie under or near the left mic); ILD scatter 2.5 / 3.9 dB. Bridge-force
to mic transfer of a wide pair (2 m apart, 0.8 m above the player's position) over the bass: the D1 fundamental now
~16-21 dB under the 300 Hz-1 kHz average (it was ~6 dB, above its 2nd partial).

Mic coordinates are relative to the instrument: metres on a concert-grand-sized board (Soundboard scale 1x), multiplied
by the board's linear scale `sqrt(scale)` (positions, lid hinge height, minimum distances, near-field sizes). A mic
keeps its place on the instrument when it is resized and the editor always draws the board at the same size; the floor
stays where it physically is.

"Air (multipole)" mic type (`MicType::AirModal`, the default, Engine::updateMultipoles): instead of the mode shape under
the mic and three paths, every physical mode is projected on six moments of the board about its centre (normalized x, y
in [-1, 1]): monopole 1, dipoles x / y, quadrupoles x^2 - 1/3, xy, y^2 - 1/3 (closed-form separable integrals of
sin(m pi xi) sin(n pi eta)). The moments are mic-independent pole weights, so 6 dot products per sample serve every
multipole mic. Six moments cannot carry the level of high-order modes (moments ~ 1/(m n)), so each mode's moment vector
is rescaled to the image-path mic's `rho c sqrt(eff A / 4 pi)` power averaged over directions: levels per mode family
are kept, the spatial character comes from the multipoles. Per mic: direction u from the board centre mixes the
pressure `g0 m0 + g1 (ux m1x + uy m1y) + g2 (ux^2 m2xx + 2 ux uy m2xy + uy^2 m2yy)` with g0 = 1/d, g1 = g0 min(1, 0.5/d),
g2 = g0 min(1, 0.25/d^2) (d relative to the board size, >= 8 cm at scale 1). (The former 120 / 280 Hz high-passes of the
dipoles / quadrupoles are gone: each mode's level already carries its low-frequency efficiency, so they counted it
twice.) The shared multipole signals carry the resolved low poles; the grid poles' far field is evaluated per mic
(their moments at the mic's direction, times the capsule's pattern and proximity shelf at the pole's frequency as a
complex gain), because a share of it goes to the higher orders: the expansion stops at the quadrupoles, whose pattern
varies slowly with direction, while a ~1.5 m board radiates with angular detail down to ~lambda / size, so a pair 2 m
apart heard nearly one signal (coherence 0.6-1.0 above 300 Hz against 0.2-0.7 in recordings of spaced pairs). The share
`0.5 x^2 / (1 + x^2) d^4 / (1 + d^4)` (x = f / 300 Hz, d = distance / 1.5 m: ~1 % for the close pair, ~70 % at 2 m) is a
fixed pseudo-random field per pole (8 standing waves of random direction and phase, unit mean square: correlation
~sinc(k distance)) over the mic's position up to 1.5 m and its direction beyond (lambda / board size, van
Cittert-Zernike). Close to the board the near and direct fields carry the geometry, and a mic over the centre sees little
of most poles' multipoles: there even a 2 % random share scattered the pair's level differences. The image-path mic's
subsonic far field takes the same. The capsule then applies its pattern to the wave from the board centre
(omni share alpha + (1 - alpha) cos theta), the proximity shelf of its gradient part (below), off-axis 1-pole
darkening 3.5..20 kHz scaled by the gradient share, air absorption matched at 10 kHz (0.15 dB/m x "Air absorption")
and a lid occlusion high shelf (-6 dB above 1.5 kHz when the centre->mic ray crosses the lid, soft over the last 10 cm
of the panel); then one cubic-Lagrange fractional delay (slew-limited glide, shared "Align"). The near field (per-mic
pole weights, pattern for the wave from straight below) joins the capsule input; the direct bridge field is added
after the delay. Airborne extras (cavity, plate, frame, noises, tubes) join the monopole. No lid or floor image paths:
that is the point (a 5 mm move changes 1/3-octave levels by ~0.5 dB vs ~4.4 dB for the image-path mic, whose top octave follows the supersonic patterns under it). Each mode's
multipole power equals the image-path mic's radiated term (kModalLevel 1); the two types agree within ~1 dB at the
close pair and at 3 m (they differed by ~11 dB there while the image-path mic's close level came from the raw velocity
under it).

"Air (image paths)" (`MicType::Air`): direct, lid-image and floor-image paths, each with its own delay (cubic
Lagrange: a linear read is a delay-dependent low-pass that a gliding delay modulates), pattern gain for its direction of
arrival, off-axis darkening (omni capsules a little, directional ones more) and proximity shelf for its own distance.
Each path has its own receiver: the mic, or its mirror image in the lid plane / below the floor (seeing the underside).
A reflection then sees the board from elsewhere (other shapes under it, another direction for the multipoles), so it
is coherent with the direct sound at low frequencies and decorrelated above, instead of being a delayed copy of it that
combs regularly (and sweeps like a flanger when the mic moves). Costs one dot product per audible path.

How a pattern shapes the sound (both air types):

* direction: gain alpha + (1 - alpha) cos theta per arrival (figure-8 rear in anti-phase);
* proximity: a first-order gradient capsule hears a spherical wave as `1 + 1 / (j k d)` - +3 dB at c / (2 pi d), rising
  6 dB/octave below. Modelled on the gradient part only (omni: none) as a bass shelf `1 + (G - 1) / (1 + j f / f1)`,
  G = the physical boost at 50 Hz (capped at +12 dB, where real capsules roll off), f1 = fc / G; "Proximity" scales
  G - 1 (100 % = physical);
* room: the room is fed by the mics, each weighted by its pattern's diffuse-field sensitivity
  `sqrt(alpha^2 + (1 - alpha)^2 / 3)` relative to a cardioid (so the calibrated room level of the default cardioid pair
  is unchanged): omni +4.8 dB, hypercardioid -1.2 dB, figure-8 0 dB vs. cardioid.

A mic that is off and faded out is dormant: its delay line and filters are cleared and its delays / gains are kept
snapped to their targets, so switching it on starts at its current position and alignment (it used to replay stale
audio and sweep from wherever it was switched off). The shared multipole high-passes are cleared while no multipole mic
plays, for the same reason.

The polar pattern stays one continuous parameter (saved states and automation unchanged); its `namedValues` (omni 1,
wide cardioid 0.7, cardioid 0.5, supercardioid 0.37, hypercardioid 0.25, figure-8 0) display by name and the GUI
offers them as a menu (a value between them shows "Custom").

Body EQ (replaces the former output EQ, whose parameters are still read from old states but no longer processed):
eight RBJ peaking bands on every used output bus. Band b sits in the octave centred on 55 x 2^b Hz (55 Hz .. 7 kHz) at
the physical board mode the bridge drives hardest and that radiates best there (`sum_g phi_g^2 x efficiency /
damping`, BoardDesign::eqHz); the centres move with the model, so a band keeps shaping "its" resonance when the wood,
size or ribs change. One shared Q. Flat by default.

## Model swaps

A rebuild hands the engine a new design while strings ring. States carry over by mode number. The output weights of
the ringing strings (bridge force per mode, including the key gain) and of the sympathetic resonators glide from the
old design's values to the new ones over 16 control periods (~10 ms) - switching them instantly is a broadband step
in every ringing string, audible with the brighter multipole mics (`model_swap_is_seamless`).

## Performance settings

* Internal sample rate (applied at prepare): the engine and the model run at min(host rate, cap) and a 32-tap
  Kaiser-windowed sinc interpolator (polyphase, cut-off 0.45 of the internal rate) brings the output to the host rate;
  latency 16 internal samples, reported to the host. Events at host sample e apply before internal sample
  ceil(e x ratio), so offline renders stay identical for any host block size.
* Max sounding keys: beyond the limit the quietest released key (or the quietest held one) gets an extra decay of
  350 /s in its poles (-60 dB in ~20 ms) and shuts down through the normal silence check.
* Decay detail: the bridge-force threshold of partial culling and the key silence level (Full / Balanced (calibrated) /
  Lean / Minimal).
* Board B (sympathetic radiation) is stored as the sum A + B while it is live: radiation (mics, cavity) needs one
  projection per mic instead of two with the pedal down; A alone still drives the sympathetic strings.
* Soundboard resolution: the pole count (from the richness, or 48-256). Measured with a 10-note pedalled chord at
  48 kHz, 64-sample blocks: 48 poles ~20 %, 128 ~22 %, 256 ~25 % of one core. Sympathetic partials 4 / 16 / 32: ~19 /
  21 / 24 % (sympathetic resonance off: 14 %). Richness Eco / High / Ultra: ~18 / 22 / 23 %. Two more mics: +1 %. The
  editor's tooltips quote these.
* Multithreading (Off / 2-4 threads, applied at prepare): the struck strings of the sounding keys run on a small
  fork/join pool once 4 or more keys sound; the board, the sympathetic strings (coupled to board A every sample) and the
  mics stay on the audio thread. Bit-identical output. 16-note pedalled chord at Ultra, 64-sample blocks: median block
  load 30 % -> 21 % (2 threads) -> 19 % (4 threads); in the paced realtime path at 128 samples 40 % -> 26 % with no
  block over budget (6 of 1500 without).
## Tuning

Temperaments are built from their circle of fifths with exact comma fractions (Pythagorean comma
23.46 c, syntonic 21.51 c, schisma 1.95 c) and normalized so A stays at the reference. Stretch: with the
reference octave C4-B4 fixed, each octave is tuned so partial 2q of the lower note equals partial q of
the upper note using the *model's own* B per note:

    P1(k)/P1(k-12) = 2 sqrt(1 + 4 q^2 B_lo) / sqrt(1 + B_lo) * sqrt(1 + B_hi) / sqrt(1 + q^2 B_hi)

(q = 1, 2, 3 or an aural blend). Scala `.scl` (cents and ratios) and `.kbm` (mapping, reference,
formal octave, unmapped keys) are supported.

## Calibration constants (Design.cpp / Engine.cpp)

| constant | value | meaning |
|---|---|---|
| `kBridgeLossScale` | 0.2 | real bridges are stiffer than the bare plate model (bridge + ribs + crown). Was 0.05: the bridge loss was then a small share of the intrinsic losses, so unison in-phase and out-of-phase motion decayed alike (~6 dB in 0.4 s vs ~10 dB in recordings). At 0.2 the in-phase motion dominates the first second (prompt sound). Raising it needed the energy-consistent sympathetic drive (below), or the halo grew ~coupling^2 |
| `kLowModeOverlap` | 0.35 | resolved low board modes damped to this share of the overlap with their neighbours |
| `kMicCoherenceHz` | 150 | below this the air mics hear one coherent field (c / 2 pi d, d ~ 0.36 m) |
| `kAdmOverlap`, `kAdmOverlapHz` | 0.7, 500 Hz | minimum modal overlap of the bridge admittance (string losses), ~f^1.5 below, ~f above (Ege et al.) |
| `kHighOrderShare`, `kHighOrderHz`, `kHighOrderDist` | 0.5, 300 Hz, 1.5 m | far-field share of the grid poles' higher-order (beyond quadrupole) field |
| `kMonoRefHz` | 100 Hz | reference of the low poles' differentiated monopole (gain 1 there) |
| `kHfLoss` | 1.1e-9 s | omega^2 loss coefficient (Chaigne & Askenfelt b3 order) |
| `kBridgeStiffening` | 3 | bridges + cut-off bars + rim lining in the plate stiffness |
| (removed) `kSympScale` | - | sympathetic drive is now physical: `kBridgeLossScale` x bridge coupling x mass loading^2 (Design.cpp) |
| `kPascalToFs` | 0.012 | ~80 Pa at the close mics = 0 dBFS (before master volume) |

Typical derived values (tests print them): A4 tension 725 N, B(A4) 9e-4, B(C8) 2e-2, C2 3.3 kN,
board's lowest mode ~38 Hz, T60 of the first partial C2 ~10 s, A4 ~6 s, C7 ~2.4 s (horizontal
polarization rings longer).
