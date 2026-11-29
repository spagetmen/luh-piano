// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Luke Faez
// DSP - realtime piano engine. Owned by PianoProcessor; never allocates after prepare().
#pragma once

#include "sim/dsp/Design.hpp"
#include "sim/dsp/PianoParams.hpp"
#include "sim/model/Telemetry.hpp"
#include "WorkerPool.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace sim::dsp {

struct alignas(64) KeyState
{
    // struck string banks (vertical | horizontal), see StringBank
    alignas(32) float zr[kMaxStrings][2 * kMaxModes];
    alignas(32) float zi[kMaxStrings][2 * kMaxModes];
    alignas(32) float pr[kMaxStrings][2 * kMaxModes];
    alignas(32) float pi[kMaxStrings][2 * kMaxModes];
    /// bridge-force weights while gliding from a previous design's to the current one after a model swap (an instant
    /// switch is a broadband step in every ringing string's output); kd.str[s].out is used directly once done
    alignas(32) float outG[kMaxStrings][2 * kMaxModes];
    int outGlide = 0; ///< control periods left in the glide
    /// modes still computed per string and polarization while the string rings freely (multiple of 8); the
    /// decayed upper partials above are zero (see Engine::control). Full stride while an exciter acts.
    int liveV[kMaxStrings] {}, liveH[kMaxStrings] {};
    int coupleCtr = 0; ///< per-key sample counter: unison coupling runs every kCoupleEvery samples
    bool active = false;

    // exciter
    bool hammer = false;
    bool driven = false; ///< plectrum: moves at constant speed, not decelerated
    bool ebow = false;
    float hx = 0, hv = 0;
    float K[kMaxStrings] {};
    float p = 2.5f;
    float mass = 0.01f;
    float dpPrev[kMaxStrings] {};
    float Fprev[kMaxStrings] {}; ///< last contact force (Newton warm start)
    float delta[kMaxStrings] {};
    bool released[kMaxStrings] {};
    float releaseForce = 0;
    int contactSamples = 0, noContactRun = 0, firstContact = -1, lastContact = -1, hammerAge = 0;
    float ebowY[kMaxStrings] {};
    float ebowEnv[kMaxStrings] {};
    float ebowGain = 0, ebowTarget = 0, ebowV0 = 1;

    // damping / pedals
    bool keyDown = false;
    bool sostenuto = false;
    float engage = 1.0f; ///< damper engagement 0 (lifted) .. 1 (resting)
    float fallTau = 0.03f;
    float bleed = 0;
    float memory = 0;
    float glide = 0;
    float level = 0;
    int quiet = 0;
    float steal = 0.0f; ///< > 0: fading out (polyphony limit), per-sample gain factor applied until silent

    // sympathetic bank (state lives in the engine's segment-contiguous SoA, see Engine::sZr_)
    bool sympActive = false;
    bool sympDriven = false;
    float sympLevel = 0;
    int sympQuiet = 0;
    float engageApplied = -1.0f, glideApplied = -1.0f, sympEngageApplied = -1.0f; ///< pole cache keys

    // auxiliary resonators (complex states)
    float lgr[kMaxStrings][kMaxLong] {}, lgi[kMaxStrings][kMaxLong] {}; ///< longitudinal modes per string
    float hpX = 0, hpY = 0;
    // backcheck catch of the rebounding hammer (impulse into the action and frame), per-sample countdown
    int catchIn = -1, catchT = -1, catchLen = 1;
    float catchJ = 0;
    float dr = 0, di = 0;
    float tr = 0, ti = 0;

    // scheduled keybed knock
    int knockIn = -1;
    float knockAmp = 0;

    // Output of the current chunk. A key renders on any thread (Engine::renderKey, WorkerPool) into its own buffers;
    // Engine::mixKey then sums the keys in key order, so the result does not depend on the threads.
    alignas(32) float keyOut[kControlPeriod] {};   ///< bridge force (x key gain)
    alignas(32) float frameOut[kControlPeriod] {}; ///< force into the frame (impact reaction, backcheck catch)
    bool frameUsed = false;
    uint32_t rng = 0x9E3779B9u; ///< own noise stream (termination buzz), seeded per key
};

struct NoiseBurst
{
    bool active = false;
    float amp = 0, decay = 0, attack = 0, env = 0;
    float f = 0, q = 0, lp = 0, bp = 0;
    int segment = -1; ///< board segment, or -1 = airborne
    uint32_t rng = 1; ///< own stream: output independent of how blocks are split
};

class Engine
{
public:
    Engine();
    ~Engine();

    void prepare(double sampleRate, int maxBlock, const double* values, uint32_t noiseSeed);
    void reset();
    /** Realtime: switch to a new design, keeping vibrating states (indexed by mode number). */
    void setDesign(const PianoDesign* d);
    const PianoDesign* design() const { return design_; }

    void noteOn(int note, float velocity);
    void noteOff(int note, float releaseVelocity);
    void allNotesOff();

    /** Renders n samples (no events inside). out: 2 * kNumOutputBuses channel pointers (L, R per bus); the main
     *  pair is required, a null aux pair means that bus is not connected and its sources go to the main output.
     *  ext may be null. */
    void render(float* const* out, const float* const* ext, int numExt, int n);

    /** Not realtime: the struck strings of the sounding keys are spread over `threads` threads (the calling thread
     *  and threads - 1 workers; <= 1: all on the calling thread). The output is identical either way. */
    void setThreads(int threads);

    void fillTelemetry(TelemetryFrame& f);
    bool isSilent() const { return silentFrames_ > 4; }

private:
    double P(uint32_t id) const { return values_[index_[id]]; }
    void control();
    void renderChunk(int off, int len, const float* const* ext, int numExt);
    void renderKey(int k, int len);
    void mixKey(int k, int len);
    static void renderKeyJob(void* self, int item);
    void updateKeyPoles(int k, KeyState& ks, const KeyDesign& kd);
    void updateMics();
    void updateRoom();
    void triggerNoise(float amp, float freq, float q, float decaySec, int segment, float attackSec = 0.0005f);
    float noise()
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<float>(static_cast<int32_t>(rng_)) * (1.0f / 2147483648.0f);
    }
    void startExciter(int k, float velocity);

    WorkerPool pool_;
    int chunkLen_ = 0; ///< length of the chunk renderKeyJob renders

    const PianoDesign* design_ = nullptr;
    const double* values_ = nullptr;
    const int16_t* index_ = nullptr;
    double sr_ = 48000.0;
    float T_ = 1.0f / 48000.0f;
    uint32_t rng_ = 0x12345678u;
    int ctrlCountdown_ = 0;
    int silentFrames_ = 0;
    uint64_t sampleClock_ = 0;

    std::unique_ptr<std::array<KeyState, kNumKeys>> keys_;
    std::array<int, kNumKeys> activeList_ {};
    int numActive_ = 0;
    int numSymp_ = 0; ///< sympathetic resonators currently computed

    // Sympathetic resonators of all keys in one structure-of-arrays, grouped by bridge segment: each segment
    // is one contiguous SIMD run driven by that segment's bridge acceleration, and its summed output is the
    // segment's force on board B. Keys that are damped or already struck get zero input gain.
    // z is the string's response *relative to itself with the damper down* (w, poles q): a damped string reacts
    // on the bridge off resonance just like an open one, so lifting the dampers adds only the resonant part
    // (computing the open strings' full response made every pedal press an instant broadband step).
    static constexpr int kSympCap = kNumKeys * kMaxSympModes;
    struct SympSoA
    {
        alignas(32) float zr[kSympCap];
        alignas(32) float zi[kSympCap];
        alignas(32) float wr[kSympCap]; ///< the same string with its damper down
        alignas(32) float wi[kSympCap];
        alignas(32) float pr[kSympCap];
        alignas(32) float pi[kSympCap];
        alignas(32) float qr[kSympCap]; ///< damper-down poles (0 for undamped strings: z is then the full response)
        alignas(32) float qi[kSympCap];
        alignas(32) float in[kSympCap];
        alignas(32) float out[kSympCap];
        alignas(32) float outTgt[kSympCap]; ///< the current design's output weights (out glides there after a swap)
    };
    int sympGlide_ = 0; ///< control periods left in the output-weight glide
    std::unique_ptr<SympSoA> symp_;
    float loadEngage_[kNumKeys] {}; ///< damper engagement the bridge loading was last computed with
    bool loadDirty_ = true;
    int sOff_[kNumKeys] {};
    int sLen_[kNumKeys] {};
    int segBegin_[kNumSegments + 1] {};
    bool segLive_[kNumSegments] {};
    void layoutSymp(const PianoDesign* old);
    void updateSympPoles(int k, KeyState& ks, const KeyDesign& kd);

    // per-chunk buffers (kControlPeriod samples)
    alignas(32) float segF_[kNumSegments][kControlPeriod] {};
    bool segUsed_[kNumSegments] {};
    alignas(32) float airBuf_[kControlPeriod] {};
    alignas(32) float tubeBuf_[kControlPeriod] {};
    alignas(32) float directBuf_[kControlPeriod] {};
    alignas(32) float extStr_[kControlPeriod] {};
    alignas(32) float frameF_[kControlPeriod] {}; ///< force into the frame modes (hammer reaction, backcheck)
    bool frameUsed_ = false;
    alignas(32) float busBuf_[kNumOutputBuses][2][kControlPeriod] {}; ///< chunk result per output bus
    bool busAvail_[kNumOutputBuses] {true}; ///< connected by the host (main always)
    bool busUsed_[kNumOutputBuses] {true};  ///< something is routed there (main always)
    int micRoute_[kNumMics] {};
    int roomRoute_ = 0;

    // soundboard
    // Board A is driven by struck strings, noises and the external input; it drives the sympathetic strings.
    // Board B (same modes) radiates the sympathetic strings only, so string->board->string never closes a
    // loop (unconditionally stable; the strings' energy loss to the bridge is in their own decay rates).
    // B is not stored by itself: bzr2_/bzi2_ hold the *sum* A + B (same poles, input uA + uB), which is all the
    // radiation needs - one projection per mic instead of two while the pedal is down. A alone (bzr_) drives
    // the sympathetic strings. While B is idle the sum equals A and is not computed.
    alignas(32) float bzr_[kMaxBoardModes] {}, bzi_[kMaxBoardModes] {};
    alignas(32) float bzr2_[kMaxBoardModes] {}, bzi2_[kMaxBoardModes] {};
    alignas(32) float bU2_[kMaxBoardModes] {};
    alignas(32) float volVelRe_[kMaxBoardModes] {}, volVelIm_[kMaxBoardModes] {};
    alignas(32) float segAccRe_[kNumSegments][kMaxBoardModes] {}, segAccIm_[kNumSegments][kMaxBoardModes] {};
    float segAccPeak_[kNumSegments] {};
    float sympF_[kNumSegments] {};
    bool boardBLive_ = false;
    bool sumValid_ = false; ///< bzr2_/bzi2_ hold A + B (else they are stale and A alone radiates)
    bool sympWatch_ = false;
    alignas(32) float bpr_[kMaxBoardModes] {}, bpi_[kMaxBoardModes] {};
    alignas(32) float bAccRe_[kMaxBoardModes] {}, bAccIm_[kMaxBoardModes] {};
    alignas(32) float bVelRe_[kMaxBoardModes] {}, bVelIm_[kMaxBoardModes] {};
    alignas(32) float bU_[kMaxBoardModes] {};
    alignas(32) float micWRe_[kNumMics][kMaxBoardModes] {}, micWIm_[kNumMics][kMaxBoardModes] {};
    /// image-path mics: pole weights of the lid / floor image receivers (the reflections' own view of the board)
    alignas(32) float reflWRe_[kNumMics][2][kMaxBoardModes] {}, reflWIm_[kNumMics][2][kMaxBoardModes] {};
    float segAcc_[kNumSegments] {};
    bool segNeedAcc_[kNumSegments] {};
    float plr_[kNumPlateModes] {}, pli_[kNumPlateModes] {};
    // physical frame modes (impact knock): velocity phasors, poles
    float fzr_[kNumPlateModes] {}, fzi_[kNumPlateModes] {}, fpr_[kNumPlateModes] {}, fpi_[kNumPlateModes] {};
    bool frameLive_ = false;
    float cavR_ = 0, cavI_ = 0, cavCos_ = 1, cavSin_ = 0, cavDecay_ = 0;

    static constexpr int kFdn = 8; // room reverb lines

    // microphones
    struct Path
    {
        float delay = 0, target = 0; ///< samples
        float raw = 0;               ///< geometric delay before alignment (target = raw - common offset)
        float gain = 0, targetGain = 0;
        float lpCoef = 0, lpState = 0;
        /// proximity effect of the capsule's gradient part for this path: + prox * LP(x) (bass shelf)
        float prox = 0, proxTgt = 0, proxCoef = 0, proxLp = 0;
    };
    /// Air (modal) capsule: multipole mix gains (polar pattern and underside sign folded in) and its filters
    static constexpr int kMultipoles = 6; ///< monopole, dipole x / y, quadrupole xx / xy / yy (board centre)
    struct ModalCapsule
    {
        float w[kMultipoles] {}, wTgt[kMultipoles] {}; ///< multipole weights of the pressure at the mic (no pattern)
        float pat = 1, patTgt = 1;       ///< polar pattern gain for the wave from the board centre
        float prox = 0, proxTgt = 0;     ///< proximity bass shelf of the gradient part: += prox * LP(pressure)
        float proxCoef = 0, proxLp = 0;
        float offCoef = 0, offLp = 0;    ///< off-axis darkening (1-pole LP)
        float airCoef = 0, airLp = 0;    ///< air absorption (1-pole LP matched at 10 kHz)
        float lidG = 1, lidGTgt = 1;     ///< lid occlusion high-shelf gain above ~1.5 kHz
        float lidCoef = 0, lidLp = 0;
    };
    struct Mic
    {
        bool on = false;
        int type = 0;
        Path path[3]; ///< direct, lid image, floor image (Air (modal): direct only)
        std::vector<float> line;
        int pos = 0;
        float gainL = 0, gainR = 0, tgtL = 0, tgtR = 0;
        double cache[kNumMicFields] {};
        ModalCapsule cap;
        float lidLeak = 1.0f, lidLeakTgt = 1.0f; ///< smoothed per sample (an occlusion switch must not click)
        /// Image paths: the lid / floor reflections, each the signal of its own image receiver (reflWRe_), on its own line
        std::vector<float> refl[2];
        float mono[3] {}; ///< image paths: each receiver's weight of the shared (differentiated) monopole signal
        float diffuse = 1.0f; ///< room send: diffuse-field sensitivity of the pattern, relative to a cardioid
        bool snap = true; ///< jump to the computed delays / gains instead of gliding there (after a reset or silence)
        bool dormant = true; ///< off and faded out: line and filters cleared, nothing computed
    };
    std::array<Mic, kNumMics> mics_ {};
    // Direct bridge field (both air mic types): the sound radiated around each bridge segment, as by a point-driven
    // plate (mass law, p = rho0 F cos(theta) / (2 pi m'' R)), with its own distance, delay and pattern gain to every
    // air mic. The pole grid represents the board's reverberant field incoherently (its super-modes lose where a
    // note drives the bridge); this field carries the localisation and the per-note arrival times.
    struct DirectTap
    {
        float delay = 2, target = 2, raw = 2; ///< samples (raw: geometric, before the common alignment offset)
        float gain = 0, targetGain = 0;       ///< Pa per newton
    };
    std::vector<float> segLine_[kNumSegments]; ///< bridge force history per segment (sized like the mic lines)
    int segLinePos_ = 0;
    int segQuiet_[kNumSegments] {}; ///< samples since the segment's last non-zero force (the line is silent past its length)
    DirectTap direct_[kNumMics][kNumSegments] {};
    float directLp_[kNumMics][3] {}; ///< 2nd-order high-pass (below the grid the resolved modes are exact), shelf
    float directHpCoef_ = 0;
    float directShelfCoef_ = 0, directShelfG_ = 0; ///< high shelf at coincidence: gain 1 + G above it
    bool directLive_ = false; ///< some segment's line still holds force
    float directField(int m); ///< mic m's direct bridge field for the current sample (Pa)
    // Air (modal): board pole velocities projected on the multipoles (Pa at 1 m, per pole), shared by every modal
    // mic, computed only while a modal mic plays. The monopole weights are divided by the pole's frequency (x the
    // reference) and the summed monopole is differentiated: its pressure follows the volume acceleration (monoPrev_).
    alignas(32) float mpRe_[kMultipoles][kMaxBoardModes] {}, mpIm_[kMultipoles][kMaxBoardModes] {};
    /// the same from the subsonic modes only (image-path mics take the supersonic ones from the shapes under the mic)
    float mpSubRe_[kMultipoles][kMaxBoardModes] {}, mpSubIm_[kMultipoles][kMaxBoardModes] {};
    // per-pole multipole vectors (Pa at 1 m, without the pole velocity mapping: grid poles are evaluated per mic) and
    // their direction-averaged rms (the higher-order field's level), all modes / subsonic ones (Engine.cpp)
    float mpVec_[kMultipoles][kMaxBoardModes] {}, mpVecSub_[kMultipoles][kMaxBoardModes] {};
    float mpRand_[kMaxBoardModes] {}, mpRandSub_[kMaxBoardModes] {};
    bool mpDirty_ = true;
    bool modalLive_ = false;
    bool imageLive_ = false; ///< an image-path mic plays (its shared monopole is computed)
    float monoPrev_ = 0.0f, monoSubPrev_ = 0.0f; ///< last monopole samples (multipole mics / image-path mics)
    float monoDiff_ = 1.0f;                     ///< sr / (2 pi kMonoRefHz)
    void updateMultipoles();
    double lidCache_[4] {};
    double micRef_[2] {-1.0, -1.0}; ///< mean air-mic position on the board (coherent low-frequency field)
    double mainScale_ = 1.0;

    // room FDN
    std::vector<float> roomBuf_[kFdn];
    int roomLen_[kFdn] {}, roomPos_[kFdn] {};
    float roomGain_[kFdn] {}, roomLp_[kFdn] {}, roomDamp_ = 0;
    std::vector<float> preBuf_;
    int prePos_ = 0, preLen_ = 1;
    float roomMix_ = 0, roomMixTgt_ = 0;
    double roomCache_[4] {};

    // noises
    std::array<NoiseBurst, 24> bursts_ {};

    // pedals
    float sustain_ = 0, soft_ = 0;
    bool sostenutoDown_ = false;
    float lastSustain_ = 0;
    float masterGain_ = 0, masterTgt_ = 0, masterStep_ = 0;
    float roomMixStep_ = 0;
    float micStepL_[kNumMics] {}, micStepR_[kNumMics] {};
    float width_ = 1;

    // body EQ: kBodyEqBands peaking biquads centred on the body's modes (BoardDesign::eqHz), transposed direct
    // form II, per channel of every used bus (sum of buses = main mix); bands at 0 dB are skipped
    static constexpr int kEqBands = kBodyEqBands;
    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        bool on = false;
    };
    Biquad eq_[kEqBands] {};
    float eqZ_[kNumOutputBuses][2][kEqBands][2] {};
    bool eqOn_ = false;
    double eqCache_[2 * kEqBands + 1] {};
    void updateEq();

    // system settings
    int polyphony_ = kNumKeys;
    float cullForce_ = 2e-9f, silentLevel_ = 2e-7f;
    void limitPolyphony(int incoming);

    // telemetry
    float peakL_ = 0, peakR_ = 0, micPeak_[kNumMics] {}, roomPeak_ = 0;
    int lastKey_ = -1;
    float lastSpeed_ = 0, lastContactMs_ = 0;
    int activeModes_ = 0;
};

/** Mic positions are given for a concert-grand-sized board (Soundboard scale 1x) and scale with the board's linear
 *  size, so a mic keeps its place on the instrument when it is resized. */
inline double micScale(const BoardDesign& bd) { return static_cast<double>(bd.width) / 1.45; }

} // namespace sim::dsp
