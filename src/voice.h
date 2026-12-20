// The voice: a TB-303-style bass synthesizer, made for the least work a sample at the host's rate.
//
//   VCO (saw or square, band-limited with polyBLEP; its pitch from the sequencer, with its slide)
//     --> Filter (zero-delay feedback, one soft clip in each loop): the 303's 4-pole diode ladder; Twin Peak, two
//         4-pole transistor-style ladders, the lower subtracted from the higher; or 18 dB, three equal stages
//     --> VCA --> Drive --> Volume --> soft ceiling --> out
//
//   MEG (the filter's envelope): retriggered by each new gate (not by a slide), its decay the Decay knob, or Accent
//     Decay on an accented step: the step's own, slid into or not. Env Mod sets how far it opens the filter and how
//     far it lowers the cutoff's floor, as on the 303.
//   VEG (the VCA's envelope): a fixed, long decay while the gate is open; a few ms to close when it shuts.
//   Drive (off at 0): after the VCA, a soft clipper (first-order antiderivative anti-aliasing), its level made up.
//   Accent (a 5 V gate): the MEG, scaled by Accent, adds to the VCA and, through the "accent sweep" smoother that
//     the Resonance knob slows down (as its second gang does on the 303), to the cutoff: accents in a row at high
//     resonance build up.
//
// Cost, a sample, while sounding: one exp2 (cutoff), one division (the filter's solve; Twin Peak's two ladders share
// it), about 110 other operations (Twin Peak about twice that); a second division while Drive is on; the pitch's exp2
// only while it slides or the tuning moves. With the VCA shut: the envelopes only, then nothing. Either way the
// filter is cleared on the way to silence, so every gate after one starts it clean.
// The knobs are eased every 8 samples.
#pragma once

#include "ladder_edge.h"
#include "params.h"
#include "tb3po.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace tbmpc
{
// 2^x to about 3e-6 relative, for x within +-30.
inline float exp2Fast (float x)
{
#if defined(TBMPC_SP16) && defined(__arm__)
    // ARMv7 VFPv3 vcvtr.s32.f32 rounds with the current FPSCR mode (nearest-even), matching std::rint
    // for |x| <= 126 without calling the sysroot's soft-float libm rintf().
    float roundedInt, xi;
    asm ("vcvtr.s32.f32 %0, %2\n\t"
         "vcvt.f32.s32  %1, %0"
         : "=&t"(roundedInt), "=t"(xi)
         : "t"(x));
    int32_t n;
    std::memcpy (&n, &roundedInt, sizeof (n));
    const float f = x - xi;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    const int32_t bits = (n + 127) << 23;
    float scale;
    std::memcpy (&scale, &bits, sizeof (scale));
    return p * scale;
#else
    const float xi = std::rint (x), f = x - xi;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    const int32_t bits = ((int32_t) xi + 127) << 23;
    float scale;
    std::memcpy (&scale, &bits, sizeof (scale));
    return p * scale;
#endif
}

#if defined(TBMPC_SP16) && defined(__ARM_NEON)
struct alignas(32) DspConsts
{
    // Cache line 0 (32 B): exp2Fast4 + tanOf4 (hot on every active filter callback)
    float magic;      // 12582912.0f
    float e5;         // 0.00133336f
    float e4;         // 0.00961813f
    float e3;         // 0.05550411f
    float e2;         // 0.24022651f
    float e1;         // 0.69314718f
    float t3;         // 0.05396825f
    float t2;         // 0.13333333f
    // Cache line 1 (32 B): tan1 + clamp + softClip + osc/VCA + TwinPeak
    float t1;         // 0.33333333f
    float minAng;     // 0.0013f
    float clipC;      // 4.0f / 27.0f
    float inputDrv;   // 0.8f
    float accVca;     // 1.2f
    float megFloor;   // 1.0e-6f
    float maxOscDt;   // 0.45f
    float twinMaxLo;  // 0.70710678f
    // Cache line 2 (32 B): Drive + LFO sine (touched only when Drive or LFO sine is active)
    float inv27;      // 1.0f / 27.0f
    float c05625;     // 0.5625f
    float epsDrive;   // 1.0e-4f
    float twoPi;      // 6.283185307179586f
    float s3;         // -1.0f / 6.0f
    float s5;         // 1.0f / 120.0f
    float s7;         // -1.0f / 5040.0f
    float s9;         // 1.0f / 362880.0f
};

inline constexpr DspConsts kDspConsts = {
    12582912.0f, 0.00133336f, 0.00961813f, 0.05550411f,
    0.24022651f, 0.69314718f, 0.05396825f, 0.13333333f,
    0.33333333f, 0.0013f,     4.0f / 27.0f, 0.8f,
    1.2f,        1.0e-6f,     0.45f,       0.70710678f,
    1.0f / 27.0f, 0.5625f,    1.0e-4f,     6.283185307179586f,
    -1.0f / 6.0f, 1.0f / 120.0f, -1.0f / 5040.0f, 1.0f / 362880.0f
};

[[gnu::always_inline]] inline const DspConsts* dspConstsPtr()
{
    const DspConsts* p = &kDspConsts;
    asm ("" : "+r"(p));
    return p;
}

[[gnu::always_inline]] inline float32x4_t exp2Fast4 (float32x4_t x, const DspConsts* c)
{
    // Round-to-nearest-even via IEEE-754 magic bias (1.5 * 2^23); valid for |x| <= 126 in RN+FTZ mode.
    // Prevent LICM from hoisting and spilling six 16-byte vectors across the outer renderChunk loop.
    const DspConsts* pConst = c;
    asm ("" : "+r"(pConst));
    const float32x4_t k0 = vld1q_f32 (&pConst->magic); // [magic, e5, e4, e3]
    const float32x4_t k1 = vld1q_f32 (&pConst->e2);    // [e2, e1, t3, t2]
    const float32x4_t vMagic = vdupq_lane_f32 (vget_low_f32 (k0), 0);
    const float32x4_t y = vaddq_f32 (x, vMagic);
    const float32x4_t xi = vsubq_f32 (y, vMagic);
    const float32x4_t f = vsubq_f32 (x, xi);
    float32x4_t p = vmlaq_lane_f32 (vdupq_lane_f32 (vget_high_f32 (k0), 0), f, vget_low_f32 (k0), 1);
    p = vmlaq_f32 (vdupq_lane_f32 (vget_high_f32 (k0), 1), f, p);
    p = vmlaq_f32 (vdupq_lane_f32 (vget_low_f32 (k1), 0), f, p);
    p = vmlaq_f32 (vdupq_lane_f32 (vget_low_f32 (k1), 1), f, p);
    p = vmlaq_f32 (vdupq_n_f32 (1.0f), f, p);
    const int32x4_t bits = vshlq_n_s32 (vaddq_s32 (vreinterpretq_s32_f32 (y), vdupq_n_s32 (127)), 23);
    return vmulq_f32 (p, vreinterpretq_f32_s32 (bits));
}

[[gnu::always_inline]] inline float32x4_t softClip4 (float32x4_t x, float clipC)
{
    x = vminq_f32 (vmaxq_f32 (x, vdupq_n_f32 (-1.5f)), vdupq_n_f32 (1.5f));
    return vmulq_f32 (x, vmlsq_f32 (vdupq_n_f32 (1.0f), vmulq_n_f32 (x, clipC), x));
}

// ARMv7 GCC 11 lowers vcgtq_f32/vcgeq_f32/vcltq_f32 to 4x scalar VFP vcmpe without -funsafe-math-optimizations.
// Callers are guarded by FlushDenormals::neonSafe() (FTZ=1, RN=0) with finite, non-denormal thresholds.
[[gnu::always_inline]] inline uint32x4_t neonVcgtq (float32x4_t a, float32x4_t b)
{
#ifdef __arm__
    uint32x4_t r;
    asm ("vcgt.f32 %q0, %q1, %q2" : "=w"(r) : "w"(a), "w"(b));
    return r;
#else
    return vcgtq_f32 (a, b);
#endif
}

[[gnu::always_inline]] inline uint32x4_t neonVcgeq (float32x4_t a, float32x4_t b)
{
#ifdef __arm__
    uint32x4_t r;
    asm ("vcge.f32 %q0, %q1, %q2" : "=w"(r) : "w"(a), "w"(b));
    return r;
#else
    return vcgeq_f32 (a, b);
#endif
}
#endif

inline float minFinite (float a, float b)
{
#ifdef TBMPC_SP16
    return a < b ? a : b;
#else
    return std::fmin (a, b);
#endif
}

inline float clampf (float x, float lo, float hi) { return std::fmin (std::fmax (x, lo), hi); }

// A cubic soft clip: x - 4/27 x^3 up to +-1.5, where it reaches +-1 with a flat slope, then +-1. No division.
inline float softClip (float x)
{
#ifdef TBMPC_SP16
    const float bounded = x > -1.5f ? x : -1.5f;
    x = bounded < 1.5f ? bounded : 1.5f;
#else
    x = clampf (x, -1.5f, 1.5f);
#endif
    return x * (1.0f - (4.0f / 27.0f) * x * x);
}

// --- The voice's fixed values (the knobs' ranges are in params.h) ---------------------------------------------------
constexpr float megAttackSeconds = 0.0005f;  // the MEG's charge time constant (at its peak in 0.8 ms)
constexpr float vegAttackSeconds = 0.0006f;  // the VCA's (at full in 1 ms)
constexpr float vegDecaySeconds = 3.0f;      // the VCA's decay while the gate is held, to -40 dB
constexpr float vegReleaseSeconds = 0.003f;  // the VCA closing when the gate shuts (time constant)
constexpr float sweepFastest = 0.002f, sweepSlowest = 0.080f; // the accent sweep's time constant, Resonance 0 .. 1
constexpr float accentOctaves = 3.0f;        // the accent sweep at its top opens the cutoff this far
constexpr float accentVca = 1.2f;            // and lifts the VCA by this share (+7 dB at full Accent)
constexpr float inputDrive = 0.8f;           // the oscillator into the ladder's soft clip
constexpr float makeupShare = 0.75f;         // the part of the feedback's passband loss made up (as a power)
constexpr float outputGain = 0.9f;
constexpr float twinPeakLevel = 1.0f;       // Twin Peak's band against the low passes' level
constexpr float driveMakeup = 0.45f;         // Drive's level made up by 1 / (1 + this x its gain in octaves)
// The ladder's angle a sample (pi fc / rate): from 20 Hz at 48 kHz to fc = rate / pi (15 kHz at 48 kHz).
constexpr float minAngle = 0.0013f, maxAngle = 1.0f;

inline float clampAngle (float angle, float upper)
{
#ifdef TBMPC_SP16
    // The bounds are positive and finite. Like fmax, select the lower bound for NaN.
    const float bounded = angle > minAngle ? angle : minAngle;
    return bounded < upper ? bounded : upper;
#else
    return clampf (angle, minAngle, upper);
#endif
}

class Voice
{
public:
    void prepare (double hostRate)
    {
        rate = (float) hostRate;
        logPiOverRate = std::log2 ((float) M_PI / rate);
        logBaseOverRate = std::log2 (voiceBaseHz / rate);
        auto pole = [this] (double seconds) { return (float) std::exp (-1.0 / (seconds * rate)); };
        megAttack = 1.0f - pole (megAttackSeconds);
        vegAttack = 1.0f - pole (vegAttackSeconds);
        vegDecay = pole (vegDecaySeconds / std::log (100.0)); // to -40 dB in vegDecaySeconds
        vegRelease = pole (vegReleaseSeconds);
        ticksPerFrame = moduleTickRate / hostRate;
        reset();
    }

    void reset()
    {
        phase = 0.0f;
        s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
        filterClean = true;
        meg = veg = sweep = 0.0f;
        clipIn = 0.0f;
        driving = false;
        clipIntegralValid = false;
        dirtyKnobs = ~uint64_t {0};
        megAttacking = vegAttacking = gateOpen = accentOn = false;
        sliding = noteGlide = false;
        slideFrames = 0;
        pitchOct = targetOct = 0.0f;
        tick = 0;
        lfoClock = {};
        resetLfoPhase();
        dirty = true;
        retarget();
        for (int i = 0; i < smoothed; ++i)
            smooth[i] = target[i];
        moving = false;
        megDecay = decayKnob;
        tuneMoved = true;
    }

    // Pitch bend (semitones) and the mod wheel (0..1), from the host's MIDI: eased in as the knobs are.
    void bendTo (float semitones)
    {
        if (semitones != bend)
            bend = semitones, dirty = true;
    }
    void modWheelTo (float amount)
    {
        if (amount != modWheel)
            modWheel = amount, dirty = true;
    }

    // A knob, from the next sample.
    void set (uint32_t id, float v, uint64_t frame)
    {
        if (id >= ParamId::count || knob[id] == v)
            return;
        knob[id] = v;
        if (id == ParamId::pitchLfoSpeed || id == ParamId::cutoffLfoSpeed)
        {
            auto& lfo = id == ParamId::pitchLfoSpeed ? pitchLfo : cutoffLfo;
            lfo.setRate (v, lfoClock.beatAt (frame));
            sharedLfoWave = pitchLfo.sameWave (cutoffLfo);
        }
        else if (id == ParamId::pitchLfoShape || id == ParamId::cutoffLfoShape)
        {
            auto& lfo = id == ParamId::pitchLfoShape ? pitchLfo : cutoffLfo;
            lfo.setShape(static_cast<LfoShape>(v));
            sharedLfoWave = pitchLfo.sameWave(cutoffLfo);
        }
        else if (id == ParamId::glide)
        {
            glide303Mode = v >= 0.5f;
        }
        else
        {
            dirty = true;
            dirtyKnobs |= uint64_t {1} << id;
        }
    }

    void syncLfos (uint64_t frame, double beatsPerFrame, bool locate, double beat, bool playing)
    {
        lfoClock.set (frame, beatsPerFrame, locate, beat, playing);
        if (locate)
            resetLfoPhase();
    }

    // A step from the sequencer: the pitch CV the step starts at and the one it slides to (equal: no slide), in
    // 1/128 semitone from 0 V.
    void pitch (int32_t startCv, int32_t endCv)
    {
        noteGlide = false;
        slideStartCv = startCv;
        slideEndCv = endCv;
        slideFrames = 0;
        targetOct = (float) endCv * (1.0f / 1536.0f);
        tuneMoved = true;
        if (startCv == endCv)
        {
            pitchOct = targetOct;
            sliding = false;
            return;
        }
        sliding = true;
        pitchOct = (float) startCv * (1.0f / 1536.0f); // the slide moves from the first sample on (slide())
    }

    // Mode: Notes, a note played over a held one: the 303's glide from wherever the pitch is to `cv`, whatever Slide
    // says (the applet's slide belongs to its sequencer).
    void glide (int32_t cv)
    {
        targetOct = (float) cv * (1.0f / 1536.0f);
        slideEndCv = cv;
        noteGlide = true;
        sliding = pitchOct != targetOct;
        tuneMoved = true;
    }

    // The gate: shut, or open (normal or accented). Opening retriggers both envelopes; a change while open (a slide or
    // a legato note) switches the accent and the MEG's decay to the new step's, with no new envelope.
    void gate (bool open, bool accent)
    {
        if (open && ! gateOpen)
            megAttacking = vegAttacking = true;
        if (open)
            megDecay = accent ? accentDecay : decayKnob;
        gateOpen = open;
        accentOn = open && accent;
    }

    float filterEnvelope() const { return meg; }
    bool silent() const { return ! gateOpen && veg == 0.0f; }

    // A state was loaded: every smoothed knob is at its new value now (and a note's glide arrived), rather than
    // easing there over the next hundred samples. The sequencer's own slide is timing, not a knob: it goes on.
    void settle()
    {
        if (dirty)
            retarget();
        for (int i = 0; i < smoothed; ++i)
            smooth[i] = target[i];
        moving = false;
        if (sliding && (noteGlide || glide303()))
            pitchOct = targetOct, sliding = false;
        tuneMoved = true;
    }

#ifdef TBMPC_SP16
#if defined(__arm__)
    [[gnu::section(".text.hot.voice_render")]]
#endif
    void render (float* __restrict left, float* __restrict right, uint32_t frames, uint64_t firstFrame)
    {
        uint32_t i = 0;
        while (i < frames)
        {
            if ((tick & 7u) == 0)
                control();
            const uint32_t untilControl = (! dirty && ! moving) ? (frames - i) : (8u - (tick & 7u));
            uint32_t chunk = (frames - i) < untilControl ? (frames - i) : untilControl;

            if (! silent())
            {
                filterClean = false;
                const bool pitchMod = smooth[pitchDepth] > 0.0f;
                const bool cutoffMod = smooth[cutoffDepth] > 0.0f;
                const bool driveOn = smooth[driveWet] > 0.0f;
                if (! driveOn)
                    driving = false;

                if (! sliding && tuneMoved)
                    updateDt();

                uint32_t produced;
                if (pitchMod || cutoffMod)
                    produced = renderLfoChunk (left + i, chunk, firstFrame + i, pitchMod, cutoffMod, driveOn);
                else if (filterKind == filter303)
                    produced = renderChunk303 (left + i, chunk, nullptr, nullptr, driveOn);
                else if (filterKind == filter18dB)
                    produced = renderChunk18dB (left + i, chunk, nullptr, nullptr, driveOn);
                else
                    produced = renderChunkTwinPeak (left + i, chunk, nullptr, nullptr, driveOn);

                if (driveOn)
                    applyDriveAndClip (left + i, produced);

                i += produced;
                tick += produced;
            }
            else if (meg != 0.0f || sweep != 0.0f
                     || (sliding && (moving || dirty || noteGlide || glide303() || slideEndCv < slideStartCv)))
            {
                if (! sliding)
                {
                    if (! filterClean)
                    {
                        s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
                        filterClean = true;
                    }
                    const uint32_t untilCtrl = (! dirty && ! moving) ? (frames - i) : (8u - (tick & 7u));
                    const uint32_t chunk = (frames - i) < untilCtrl ? (frames - i) : untilCtrl;
                    float megL = meg;
                    float sweepL = sweep;
                    const float megDec = megDecay;
                    const float swpC = sweepCoeff;
                    constexpr float envFloor = 1.0e-6f;
                    uint32_t done = 0;
                    if (sweepL == 0.0f)
                    {
                        while (done < chunk && megL != 0.0f)
                        {
                            megL *= megDec;
                            if (megL < envFloor)
                                megL = 0.0f;
                            ++done;
                        }
                    }
                    else if (megL == 0.0f)
                    {
                        while (done < chunk && sweepL != 0.0f)
                        {
                            sweepL -= sweepL * swpC;
                            if (std::fabs (sweepL) < envFloor)
                                sweepL = 0.0f;
                            ++done;
                        }
                    }
                    else
                    {
                        while (done < chunk && (megL != 0.0f || sweepL != 0.0f))
                        {
                            megL *= megDec;
                            if (megL < envFloor)
                                megL = 0.0f;
                            sweepL -= sweepL * swpC;
                            if (std::fabs (sweepL) < envFloor)
                                sweepL = 0.0f;
                            ++done;
                        }
                    }
                    meg = megL;
                    sweep = sweepL;
                    zeroBuffer (left + i, done);
                    i += done;
                    tick += done;
                }
                else
                {
                    left[i] = 0.0f;
                    idle();
                    ++i;
                    ++tick;
                }
            }
            else
            {
                // An upward applet slide holds its starting pitch. Apply it once in case Glide changed.
                if (sliding)
                    slide();
                // Nothing moves until the next gate: the rest of this run is silence. The knobs are taken as they are
                // (eased or not, they end the same, whatever the host's block size). The filter starts clean at the
                // next gate, as after idle(): a note held until its MEG died comes here straight from sample().
                if (! filterClean)
                {
                    s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
                    filterClean = true;
                }
                if (dirty)
                    retarget();
                if (moving)
                {
                    for (int k = 0; k < smoothed; ++k)
                        smooth[k] = target[k];
                    moving = false;
                    tuneMoved = true;
                }
                const uint32_t n = frames - i;
                zeroBuffer (left + i, n);
                if (right && right != left)
                {
                    if (i > 0)
                        copyStereo (right, left, i);
                    zeroBuffer (right + i, n);
                }
                tick += n;
                return;
            }
        }
        if (right && right != left && frames > 0)
            copyStereo (right, left, frames);
    }

    [[gnu::noinline, gnu::cold]] void renderScalarFallback (float* __restrict left, float* __restrict right, uint32_t frames, uint64_t firstFrame)
    {
        for (uint32_t i = 0; i < frames; ++i)
        {
            if ((tick++ & 7) == 0)
                controlScalar();
            float y = 0.0f;
            if (! silent())
            {
                filterClean = false;
                y = sample (firstFrame + i);
            }
            else if (meg != 0.0f || sweep != 0.0f
                     || (sliding && (moving || dirty || noteGlide || glide303() || slideEndCv < slideStartCv)))
                idle();
            else
            {
                if (sliding)
                    slide();
                if (! filterClean)
                {
                    s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
                    filterClean = true;
                }
                if (dirty)
                    retarget();
                if (moving)
                {
                    for (int k = 0; k < smoothed; ++k)
                        smooth[k] = target[k];
                    moving = false;
                    tuneMoved = true;
                }
                const uint32_t n = frames - i;
                zeroBuffer (left + i, n);
                if (right && right != left)
                    zeroBuffer (right + i, n);
                tick += n - 1;
                return;
            }
            left[i] = y;
            if (right)
                right[i] = y;
        }
    }
#else
    void render (float* __restrict left, float* __restrict right, uint32_t frames, uint64_t firstFrame)
    {
        uint32_t i = 0;
        while (i < frames)
        {
            if ((tick & 7u) == 0)
                control();
            if (! silent())
            {
                filterClean = false;
                const float y = sample (firstFrame + i);
                left[i] = y;
                if (right)
                    right[i] = y;
                ++i;
                ++tick;
                continue;
            }
            const bool slideTail = sliding && (moving || dirty || noteGlide || glide303() || slideEndCv < slideStartCv);
            if (meg != 0.0f || sweep != 0.0f || slideTail)
            {
                // A slide still advances one sample at a time. A settled release batches the same
                // envelope steps up to the next knob update, which is where control() used to run.
                if (sliding)
                {
                    left[i] = 0.0f;
                    if (right)
                        right[i] = 0.0f;
                    idle();
                    ++i;
                    ++tick;
                    continue;
                }
                if (! filterClean)
                {
                    s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
                    filterClean = true;
                }
                const uint32_t room = 8u - (tick & 7u);
                const uint32_t chunk = (frames - i) < room ? (frames - i) : room;
                uint32_t done = 0;
                while (done < chunk && (meg != 0.0f || sweep != 0.0f))
                {
                    meg *= megDecay;
                    if (meg < 1.0e-6f)
                        meg = 0.0f;
                    sweep -= sweep * sweepCoeff;
                    if (std::fabs (sweep) < 1.0e-6f)
                        sweep = 0.0f;
                    ++done;
                }
                std::memset (left + i, 0, sizeof (float) * done);
                if (right)
                    std::memset (right + i, 0, sizeof (float) * done);
                i += done;
                tick += done;
                continue;
            }
            // An upward applet slide holds its starting pitch. Apply it once in case Glide changed.
            if (sliding)
                slide();
            // Nothing moves until the next gate: the rest of this run is silence. The knobs are taken as they are
            // (eased or not, they end the same, whatever the host's block size). The filter starts clean at the
            // next gate, as after idle(): a note held until its MEG died comes here straight from sample().
            if (! filterClean)
            {
                s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
                filterClean = true;
            }
            if (dirty)
                retarget();
            if (moving)
            {
                for (int k = 0; k < smoothed; ++k)
                    smooth[k] = target[k];
                moving = false;
                tuneMoved = true;
            }
            const uint32_t n = frames - i;
            std::memset (left + i, 0, sizeof (float) * n);
            if (right)
                std::memset (right + i, 0, sizeof (float) * n);
            tick += n;
            return;
        }
    }
#endif

private:
    bool glide303() const { return glide303Mode; }

    void resetLfoPhase()
    {
        pitchLfo.sync();
        cutoffLfo.sync();
        sharedLfoWave = pitchLfo.sameWave (cutoffLfo);
    }

    bool knobChanged (uint32_t id) const
    {
        return (dirtyKnobs & (uint64_t {1} << id)) != 0;
    }

    // A silent sample: the filter starts clean at the next gate; the MEG, the accent sweep and the slide go on.
    void idle()
    {
        if (! filterClean)
        {
            s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
            filterClean = true;
        }
        meg *= megDecay;
        if (meg < 1.0e-6f)
            meg = 0.0f;
        sweep -= sweep * sweepCoeff;
        if (std::fabs (sweep) < 1.0e-6f)
            sweep = 0.0f;
        slide();
    }

    // The slide at this sample: the 303's glide (a one-pole step on), or the applet's (its value at this frame).
    void slide()
    {
        if (! sliding)
            return;
        const float previousPitch = pitchOct;
        if (noteGlide || glide303())
        {
            pitchOct += (targetOct - pitchOct) * glideCoeff;
            if (std::fabs (targetOct - pitchOct) < 1.0e-6f)
                pitchOct = targetOct, sliding = false;
        }
        else
        {
            slideToFrame(); // this sample's place on the applet's slide, then the next
            ++slideFrames;
        }
        tuneMoved |= pitchOct != previousPitch;
    }

    // The applet's slide at frame slideFrames after the step: one tick at the step, one more each 1/16666.7 s.
    [[gnu::noinline]] void slideToFrame()
    {
        const int64_t ticks = 1 + (int64_t) ((double) slideFrames * ticksPerFrame);
        const int32_t cv = Tb3po::slideAfter (slideStartCv, slideEndCv, ticks);
        pitchOct = (float) cv * (1.0f / 1536.0f);
        if (cv == slideEndCv)
            sliding = false;
    }

    // --- The knobs ---
    enum Smoothed { tune, cutBase, envDepth, reso, makeup, gain, accentAmount, drivePre, drivePost, driveWet, spreadMul, pitchDepth, cutoffDepth, smoothed };

#if defined(TBMPC_SP16) && defined(__arm__)
    [[gnu::noinline, gnu::section(".text.hot.voice_retarget")]]
#else
    [[gnu::noinline]]
#endif
    void retarget()
    {
        // Env Mod: more sweep, and a lower floor under it.
        const float envMod = knob[ParamId::envMod];
        // Tuning plus pitch bend; the cutoff's floor plus the mod wheel (both 0 until the host sends them).
        target[tune] = knob[ParamId::tuning] * (1.0f / 12.0f) + bend * (1.0f / 12.0f);
        // A filter of another kind starts clean, its feedback at once at the new kind's scale.
        const int kind = (int) knob[ParamId::filter];
        const bool switched = kind != filterKind;
        if (switched)
        {
            filterKind = kind;
            s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
            filterClean = true;
        }
        // The cutoff's floor in octaves: the filter's calibrated middle (params.h), the knob, Env Mod's lowering.
        const float centre = centreLog2[kind] - 0.5f * cutoffOctaves;
        target[cutBase] = centre + knob[ParamId::cutoff] * cutoffOctaves - envMod * envModFloorOctaves + logPiOverRate
                        + modWheel * modWheelOctaves;
        target[envDepth] = envMod * envModOctaves;
        if (knobChanged (ParamId::peakSpread))
            target[spreadMul] = std::exp2 (knob[ParamId::peakSpread]);
        // Resonance's taper: a ladder's peak rises over its passband only near the top of its feedback (the diode
        // ladder's by (1 + k) / (18.4 - k)); a square root spreads that over the knob (the diode ladder: +9 dB at
        // 60 %, +14 dB at 80 %, +22 dB full).
        if (switched || knobChanged (ParamId::resonance))
        {
            const float k = feedbackOf (kind, knob[ParamId::resonance]);
            target[reso] = k;
            if (switched)
                smooth[reso] = k;
            // Make up most of the passband loss due to feedback.
            target[makeup] = std::pow (1.0f + k, makeupShare);
        }
        target[gain] = knob[ParamId::volume] * knob[ParamId::volume] * outputGain;
        target[accentAmount] = knob[ParamId::accent];
        target[pitchDepth] = knob[ParamId::pitchLfoAmount] * pitchLfoOctaves;
        target[cutoffDepth] = knob[ParamId::cutoffLfoAmount] * cutoffLfoOctaves;
        // Drive: the clipper's gain in, the level made up after it, and how much of it is heard (all of it from an
        // eighth of the turn; at 0 none, and the voice skips it).
        if (knobChanged (ParamId::drive))
        {
            const float driveKnob = knob[ParamId::drive];
            target[drivePre] = std::exp2 (driveKnob * driveOctaves);
            target[drivePost] = 1.0f / (1.0f + driveMakeup * driveKnob * driveOctaves);
            target[driveWet] = minFinite (driveKnob * 8.0f, 1.0f);
        }
        // The 303 glide's time (Slide Time) and an accented step's MEG decay (Accent Decay), worked out as they were
        // when they were fixed, so their defaults give the same numbers.
        auto pole = [this] (double seconds) { return (float) std::exp (-1.0 / (seconds * rate)); };
        if (knobChanged (ParamId::slideTime))
            glideCoeff = 1.0f - pole (slideSeconds (knob[ParamId::slideTime]));
        if (knobChanged (ParamId::accentDecay))
            accentDecay = pole (decaySeconds (knob[ParamId::accentDecay]) / std::log (100.0));
        if (knobChanged (ParamId::decay))
            decayKnob = (float) std::exp (-std::log (100.0) / ((double) decaySeconds (knob[ParamId::decay]) * rate));
        if (gateOpen) // the step's own, accented or not: a knob turned in it cannot switch it
            megDecay = accentOn ? accentDecay : decayKnob;
        // The accent sweep's smoothing: quick at no resonance, slow at full.
        if (knobChanged (ParamId::resonance))
        {
            const double sweepSeconds = sweepFastest + sweepSlowest * knob[ParamId::resonance];
            sweepCoeff = 1.0f - (float) std::exp (-1.0 / (sweepSeconds * rate));
        }
        square = knob[ParamId::waveform] >= 0.5f;
        glide303Mode = knob[ParamId::glide] >= 0.5f;
        dirtyKnobs = 0;
        dirty = false;
        moving = true;
    }

    void control()
    {
        if (dirty)
            retarget();
        if (! moving)
            return;
        const float previousTune = smooth[tune];
        float far = 0.0f;
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
        const float32x4_t vQuarter = vdupq_n_f32 (0.25f);
        float32x4_t vFar = vdupq_n_f32 (0.0f);
        for (int k = 0; k < 12; k += 4)
        {
            const float32x4_t s = vld1q_f32 (smooth + k);
            const float32x4_t t = vld1q_f32 (target + k);
            const float32x4_t next = vmlaq_f32 (s, vsubq_f32 (t, s), vQuarter);
            vst1q_f32 (smooth + k, next);
            vFar = vmaxq_f32 (vFar, vabsq_f32 (vsubq_f32 (t, next)));
        }
        const float32x2_t m2 = vpmax_f32 (vget_low_f32 (vFar), vget_high_f32 (vFar));
        const float32x2_t m1 = vpmax_f32 (m2, m2);
        far = vget_lane_f32 (m1, 0);
        {
            smooth[12] += (target[12] - smooth[12]) * 0.25f;
            const float distance = std::fabs (target[12] - smooth[12]);
            if (distance > far)
                far = distance;
        }
#else
        for (int k = 0; k < smoothed; ++k)
        {
            smooth[k] += (target[k] - smooth[k]) * 0.25f;
            const float distance = std::fabs (target[k] - smooth[k]);
#ifdef TBMPC_SP16
            // The running maximum starts at +0. An unordered input leaves it unchanged.
            if (distance > far)
                far = distance;
#else
            far = std::fmax (far, distance);
#endif
        }
#endif
        if (far < 1.0e-5f)
        {
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
            vst1q_f32 (smooth + 0, vld1q_f32 (target + 0));
            vst1q_f32 (smooth + 4, vld1q_f32 (target + 4));
            vst1q_f32 (smooth + 8, vld1q_f32 (target + 8));
            smooth[12] = target[12];
#else
            for (int k = 0; k < smoothed; ++k)
                smooth[k] = target[k];
#endif
            moving = false;
        }
        tuneMoved |= smooth[tune] != previousTune;
    }

#ifdef TBMPC_SP16
    [[gnu::noinline, gnu::cold]] void controlScalar()
    {
        if (dirty)
            retarget();
        if (! moving)
            return;
        const float previousTune = smooth[tune];
        float far = 0.0f;
        for (int k = 0; k < smoothed; ++k)
        {
            smooth[k] += (target[k] - smooth[k]) * 0.25f;
            const float distance = std::fabs (target[k] - smooth[k]);
            if (distance > far)
                far = distance;
        }
        if (far < 1.0e-5f)
        {
            for (int k = 0; k < smoothed; ++k)
                smooth[k] = target[k];
            moving = false;
        }
        tuneMoved |= smooth[tune] != previousTune;
    }

    struct LfoChan
    {
        double basePhase, baseBeat, cycles;
        LfoShape shape;
        bool active;
        bool fastPosFloor;
    };

    struct LfoPlan
    {
        LfoClock::Chunk chunk;
        LfoChan pitch, cutoff;
        bool shared;
    };

    static constexpr uint32_t lfoTileMax = 16;

#if defined(__arm__)
    [[gnu::noinline, gnu::section(".text.hot.voice_lfo_chunk")]]
#else
    [[gnu::noinline]]
#endif
    uint32_t renderLfoChunk (float* __restrict out, uint32_t chunk, uint64_t startFrame,
                                               bool pitchMod, bool cutoffMod, bool driveOn)
    {
        LfoPlan plan {};
        plan.chunk = lfoClock.chunkAt (startFrame, chunk);
        const bool fastLinear = plan.chunk.fast32 && ! plan.chunk.checkHeld && plan.chunk.step >= 0.0;
        const uint32_t e0 = static_cast<uint32_t> (plan.chunk.elapsed0);
        const double b0 = fastLinear ? (plan.chunk.beat + static_cast<double> (e0) * plan.chunk.step) : 0.0;
        const double b1 = fastLinear ? (plan.chunk.beat + static_cast<double> (e0 + (chunk > 0 ? chunk - 1 : 0)) * plan.chunk.step) : 0.0;
        auto initChan = [&] (const ToneLfo& lfo, bool active) -> LfoChan {
            LfoChan c { lfo.basePhase(), lfo.baseBeat(), lfo.rateCycles(), lfo.waveShape(), active, false };
            if (active && fastLinear && c.cycles >= 0.0)
            {
                const double bias = c.shape == LfoShape::sine ? 0.5 : 0.0;
                const double p0 = c.basePhase + (b0 - c.baseBeat) * c.cycles + bias;
                const double p1 = c.basePhase + (b1 - c.baseBeat) * c.cycles + bias;
                c.fastPosFloor = (p0 >= 0.0 && p1 < 2147483647.0);
            }
            return c;
        };
        plan.pitch = initChan (pitchLfo, pitchMod);
        plan.shared = pitchMod && cutoffMod && sharedLfoWave;
        plan.cutoff = initChan (cutoffLfo, cutoffMod && ! plan.shared);
        plan.cutoff.active = cutoffMod;

        float pBuf[lfoTileMax];
        float cBuf[lfoTileMax];
        uint32_t done = 0;
        while (done < chunk)
        {
            const uint32_t sub = (chunk - done) < lfoTileMax ? (chunk - done) : lfoTileMax;
            const float* pPtr = nullptr;
            const float* cPtr = nullptr;
            if (pitchMod)
            {
                evalOneLfoTile (plan.chunk, plan.pitch, done, sub, pBuf);
                pPtr = pBuf;
            }
            if (cutoffMod)
            {
                if (plan.shared)
                    cPtr = pBuf;
                else
                {
                    evalOneLfoTile (plan.chunk, plan.cutoff, done, sub, cBuf);
                    cPtr = cBuf;
                }
            }
            uint32_t got;
            if (filterKind == filter303)
                got = renderChunk303 (out + done, sub, pPtr, cPtr, driveOn);
            else if (filterKind == filter18dB)
                got = renderChunk18dB (out + done, sub, pPtr, cPtr, driveOn);
            else
                got = renderChunkTwinPeak (out + done, sub, pPtr, cPtr, driveOn);
            done += got;
            if (got < sub)
                break;
        }
        return done;
    }

    [[gnu::always_inline]] static void zeroBuffer (float* __restrict dst, uint32_t frames)
    {
        uint32_t i = 0;
#ifdef __ARM_NEON
        const float32x4_t zero = vdupq_n_f32 (0.0f);
        for (; i + 8 <= frames; i += 8)
        {
            vst1q_f32 (dst + i, zero);
            vst1q_f32 (dst + i + 4, zero);
        }
        if (i + 4 <= frames)
        {
            vst1q_f32 (dst + i, zero);
            i += 4;
        }
        const uint32_t rem = frames - i;
        if (__builtin_expect (rem != 0u, 0))
        {
            dst[i] = 0.0f;
            if (rem > 1u) dst[i + 1] = 0.0f;
            if (rem > 2u) dst[i + 2] = 0.0f;
        }
#else
        for (; i < frames; ++i)
            dst[i] = 0.0f;
#endif
    }

    [[gnu::always_inline]] static void copyStereo (float* __restrict dst, const float* __restrict src, uint32_t frames)
    {
        uint32_t i = 0;
#ifdef __ARM_NEON
        for (; i + 8 <= frames; i += 8)
        {
            const float32x4_t a = vld1q_f32 (src + i);
            const float32x4_t b = vld1q_f32 (src + i + 4);
            vst1q_f32 (dst + i, a);
            vst1q_f32 (dst + i + 4, b);
        }
        if (i + 4 <= frames)
        {
            vst1q_f32 (dst + i, vld1q_f32 (src + i));
            i += 4;
        }
        const uint32_t rem = frames - i;
        if (__builtin_expect (rem != 0u, 0))
        {
            dst[i] = src[i];
            if (rem > 1u) dst[i + 1] = src[i + 1];
            if (rem > 2u) dst[i + 2] = src[i + 2];
        }
#else
        for (; i < frames; ++i)
            dst[i] = src[i];
#endif
    }

#ifdef __ARM_NEON
    [[gnu::always_inline]] static float32x4_t tanOf4 (float32x4_t x, float32x2_t kT3T2, float32x2_t kT1Min)
    {
        const float32x4_t x2 = vmulq_f32 (x, x);
        float32x4_t g = vmlaq_lane_f32 (vdupq_lane_f32 (kT3T2, 1), x2, kT3T2, 0);
        g = vmlaq_f32 (vdupq_lane_f32 (kT1Min, 0), x2, g);
        g = vmlaq_f32 (vdupq_n_f32 (1.0f), x2, g);
        return vmulq_f32 (x, g);
    }

#if defined(__arm__)
    [[gnu::noinline, gnu::section(".text.hot.voice_lfo")]]
#else
    [[gnu::noinline]]
#endif
    static void evalOneLfoTile (const LfoClock::Chunk& chunk, const LfoChan& c,
                                                  uint32_t k0, uint32_t n, float* __restrict dst)
    {
        const DspConsts* dc = dspConstsPtr();
        const bool isSine = c.shape == LfoShape::sine;
        const bool fastPos = chunk.fast32 && ! chunk.checkHeld && c.fastPosFloor;
        const double bias = isSine ? 0.5 : 0.0;
        const double clkBeat = chunk.beat;
        const double clkStep = chunk.step;
        const double lfoPhase = c.basePhase;
        const double lfoBeat = c.baseBeat;
        const double lfoCycles = c.cycles;
        if (__builtin_expect (fastPos, 1))
        {
            const uint32_t e0 = static_cast<uint32_t> (chunk.elapsed0) + k0;
            double p = lfoPhase + ((clkBeat + static_cast<double> (e0) * clkStep) - lfoBeat) * lfoCycles;
            const double pStep = clkStep * lfoCycles;
            #pragma GCC unroll 1
            for (uint32_t j = 0; j < n; ++j)
            {
                dst[j] = static_cast<float> (p - static_cast<double> (static_cast<int32_t> (p + bias)));
                p += pStep;
            }
        }
        else
        {
            #pragma GCC unroll 1
            for (uint32_t j = 0; j < n; ++j)
            {
                const double b = chunk.beatAtOffset (k0 + j);
                const double p = lfoPhase + (b - lfoBeat) * lfoCycles;
                dst[j] = static_cast<float> (p - ToneLfo::wholeCycleOf (p + bias));
            }
        }
        for (uint32_t j = n; j < ((n + 3u) & ~3u); ++j)
            dst[j] = 0.0f;

        switch (c.shape)
        {
            case LfoShape::sine:
            {
                const float32x4_t kS = vld1q_f32 (&dc->s3);
                const float32x4_t vHalfC = vdupq_n_f32 (0.5f);
                const uint32x4_t vSignMask = vdupq_n_u32 (0x80000000u);
                const float32x4_t vTwoPi = vdupq_n_f32 (dc->twoPi);
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                const float32x4_t vS3 = vdupq_lane_f32 (vget_low_f32 (kS), 0);
                const float32x4_t vS5 = vdupq_lane_f32 (vget_low_f32 (kS), 1);
                const float32x4_t vS7 = vdupq_lane_f32 (vget_high_f32 (kS), 0);
                const float32x2_t kS79 = vget_high_f32 (kS);
                #pragma GCC unroll 1
                for (uint32_t off = 0; off < n; off += 4)
                {
                    const float32x4_t vCyc = vld1q_f32 (dst + off);
                    const float32x4_t vHalf = vabsq_f32 (vCyc);
                    const float32x4_t vFolded = vminq_f32 (vHalf, vsubq_f32 (vHalfC, vHalf));
                    const float32x4_t vSigned = vbslq_f32 (vSignMask, vCyc, vFolded);
                    const float32x4_t vX = vmulq_f32 (vTwoPi, vSigned);
                    const float32x4_t vX2 = vmulq_f32 (vX, vX);
                    float32x4_t vP = vmlaq_lane_f32 (vS7, vX2, kS79, 1);
                    vP = vmlaq_f32 (vS5, vX2, vP);
                    vP = vmlaq_f32 (vS3, vX2, vP);
                    vP = vmlaq_f32 (vOne, vX2, vP);
                    vst1q_f32 (dst + off, vmulq_f32 (vX, vP));
                }
                break;
            }
            case LfoShape::triangle:
            {
                const float32x4_t vFour = vdupq_n_f32 (4.0f);
                const float32x4_t vTwo = vdupq_n_f32 (2.0f);
                const float32x4_t v075 = vdupq_n_f32 (0.75f);
                const float32x4_t v025 = vdupq_n_f32 (0.25f);
                #pragma GCC unroll 1
                for (uint32_t off = 0; off < n; off += 4)
                {
                    const float32x4_t vCyc = vld1q_f32 (dst + off);
                    const float32x4_t c4 = vmulq_f32 (vCyc, vFour);
                    const float32x4_t mid = vsubq_f32 (vTwo, c4);
                    const float32x4_t hi = vsubq_f32 (c4, vFour);
                    float32x4_t res = vbslq_f32 (neonVcgtq (v075, vCyc), mid, hi);
                    res = vbslq_f32 (neonVcgtq (v025, vCyc), c4, res);
                    vst1q_f32 (dst + off, res);
                }
                break;
            }
            case LfoShape::square:
            {
                const float32x4_t vHalf = vdupq_n_f32 (0.5f);
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                const float32x4_t vNegOne = vdupq_n_f32 (-1.0f);
                #pragma GCC unroll 1
                for (uint32_t off = 0; off < n; off += 4)
                {
                    const float32x4_t vCyc = vld1q_f32 (dst + off);
                    vst1q_f32 (dst + off, vbslq_f32 (neonVcgtq (vHalf, vCyc), vOne, vNegOne));
                }
                break;
            }
            case LfoShape::rampUp:
            {
                const float32x4_t vTwo = vdupq_n_f32 (2.0f);
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                #pragma GCC unroll 1
                for (uint32_t off = 0; off < n; off += 4)
                    vst1q_f32 (dst + off, vsubq_f32 (vmulq_f32 (vTwo, vld1q_f32 (dst + off)), vOne));
                break;
            }
            case LfoShape::rampDown:
            default:
            {
                const float32x4_t vTwo = vdupq_n_f32 (2.0f);
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                #pragma GCC unroll 1
                for (uint32_t off = 0; off < n; off += 4)
                    vst1q_f32 (dst + off, vsubq_f32 (vOne, vmulq_f32 (vTwo, vld1q_f32 (dst + off))));
                break;
            }
        }
    }
#else
#if defined(__arm__)
    [[gnu::noinline, gnu::section(".text.hot.voice_lfo")]]
#else
    [[gnu::noinline]]
#endif
    static void evalOneLfoTile (const LfoClock::Chunk& chunk, const LfoChan& c,
                                                  uint32_t k0, uint32_t n, float* __restrict dst)
    {
        for (uint32_t j = 0; j < n; ++j)
        {
            const double b = chunk.beatAtOffset (k0 + j);
            dst[j] = ToneLfo::waveValue (c.basePhase + (b - c.baseBeat) * c.cycles, c.shape);
        }
    }
#endif

#if defined(__arm__)
    [[gnu::noinline, gnu::section(".text.hot.voice_drive")]]
#else
    [[gnu::noinline]]
#endif
    void applyDriveAndClip (float* __restrict buf, uint32_t count)
    {
        const float pre = smooth[drivePre];
        const float post = smooth[drivePost];
        const float wet = smooth[driveWet];
        const float g = smooth[gain];
        float lastIn = clipIn;
        float lastInt = lastClipIntegral;
        bool drv = driving;
        bool valid = clipIntegralValid;
        uint32_t k = 0;
#ifdef __ARM_NEON
        const DspConsts* dc = dspConstsPtr();
        const float32x4_t kDrv = vld1q_f32 (&dc->inv27); // [inv27, c05625, epsDrive, twoPi]
        const float32x4_t vPre = vdupq_n_f32 (pre);
        const float32x4_t vPost = vdupq_n_f32 (post);
        const float32x4_t vWet = vdupq_n_f32 (wet);
        const float32x4_t vGain = vdupq_n_f32 (g);
        const float32x4_t vInv27 = vdupq_lane_f32 (vget_low_f32 (kDrv), 0);
        const float32x4_t v05625 = vdupq_lane_f32 (vget_low_f32 (kDrv), 1);
        const float32x4_t vEps = vdupq_lane_f32 (vget_high_f32 (kDrv), 0);
        const float32x4_t vClipC = vdupq_n_f32 (dc->clipC);
        while (k < count)
        {
            if (drv && valid && k + 4 <= count)
            {
                const float32x4_t v = vld1q_f32 (buf + k);
                const float32x4_t x = vmulq_f32 (v, vPre);
                const float32x4_t lastV = vextq_f32 (vdupq_n_f32 (lastIn), x, 3);
                const float32x4_t d = vsubq_f32 (x, lastV);
                const uint32x4_t gt = neonVcgtq (vabsq_f32 (d), vEps);
                const uint32x2_t all = vand_u32 (vget_low_u32 (gt), vget_high_u32 (gt));
                if ((vget_lane_u32 (all, 0) & vget_lane_u32 (all, 1)) != 0)
                {
                    const float32x4_t a = vabsq_f32 (x);
                    const float32x4_t x2 = vmulq_f32 (x, x);
                    const float32x4_t poly = vmulq_f32 (x2, vmlsq_f32 (vdupq_n_f32 (0.5f), x2, vInv27));
                    const float32x4_t lin = vsubq_f32 (a, v05625);
                    const float32x4_t integ = vbslq_f32 (neonVcgeq (a, vdupq_n_f32 (1.5f)), lin, poly);
                    const float32x4_t prevInteg = vextq_f32 (vdupq_n_f32 (lastInt), integ, 3);
                    const float32x4_t diff = vsubq_f32 (integ, prevInteg);
                    const float c0 = vgetq_lane_f32 (diff, 0) / vgetq_lane_f32 (d, 0);
                    const float c1 = vgetq_lane_f32 (diff, 1) / vgetq_lane_f32 (d, 1);
                    const float c2 = vgetq_lane_f32 (diff, 2) / vgetq_lane_f32 (d, 2);
                    const float c3 = vgetq_lane_f32 (diff, 3) / vgetq_lane_f32 (d, 3);
                    const float32x2_t clLo = vset_lane_f32 (c1, vdup_n_f32 (c0), 1);
                    const float32x2_t clHi = vset_lane_f32 (c3, vdup_n_f32 (c2), 1);
                    const float32x4_t clipped = vcombine_f32 (clLo, clHi);
                    const float32x4_t driven = vmlaq_f32 (v, vsubq_f32 (vmulq_f32 (clipped, vPost), v), vWet);
                    float32x4_t u = vmulq_f32 (driven, vGain);
                    u = vminq_f32 (vmaxq_f32 (u, vdupq_n_f32 (-1.5f)), vdupq_n_f32 (1.5f));
                    u = vmulq_f32 (u, vmlsq_f32 (vdupq_n_f32 (1.0f), vmulq_f32 (vClipC, u), u));
                    vst1q_f32 (buf + k, u);
                    lastIn = vgetq_lane_f32 (x, 3);
                    lastInt = vgetq_lane_f32 (integ, 3);
                    k += 4;
                    continue;
                }
            }
            const float v = buf[k];
            const float x = v * pre;
            const float last = drv ? lastIn : x;
            lastIn = x;
            drv = true;
            const float d = x - last;
            float clipped;
            if (std::fabs (d) > 1.0e-4f)
            {
                const float integral = clipIntegral (x);
                const float previous = valid ? lastInt : clipIntegral (last);
                clipped = (integral - previous) / d;
                lastInt = integral;
                valid = true;
            }
            else
            {
                clipped = softClip (0.5f * (x + last));
                valid = false;
            }
            const float driven = v + wet * (clipped * post - v);
            buf[k] = softClip (driven * g);
            ++k;
        }
#else
        for (; k < count; ++k)
        {
            const float v = buf[k];
            const float x = v * pre;
            const float last = drv ? lastIn : x;
            lastIn = x;
            drv = true;
            const float d = x - last;
            float clipped;
            if (std::fabs (d) > 1.0e-4f)
            {
                const float integral = clipIntegral (x);
                const float previous = valid ? lastInt : clipIntegral (last);
                clipped = (integral - previous) / d;
                lastInt = integral;
                valid = true;
            }
            else
            {
                clipped = softClip (0.5f * (x + last));
                valid = false;
            }
            const float driven = v + wet * (clipped * post - v);
            buf[k] = softClip (driven * g);
        }
#endif
        clipIn = lastIn;
        lastClipIntegral = lastInt;
        driving = drv;
        clipIntegralValid = valid;
    }

#if defined(__arm__)
    [[gnu::noinline, gnu::section(".text.hot.voice_dt")]]
#else
    [[gnu::noinline]]
#endif
    void updateDt()
    {
        dt = minFinite (exp2Fast (logBaseOverRate + pitchOct + smooth[tune]), 0.45f);
        tuneMoved = false;
    }

#if defined(__arm__)
    [[gnu::noinline, gnu::noclone, gnu::section(".text.hot.voice_chunk0")]]
#else
    [[gnu::noinline, gnu::noclone]]
#endif
    uint32_t renderChunk303 (float* __restrict out, uint32_t frames, const float* __restrict pBuf, const float* __restrict cBuf, bool driveOn)
    {
        return renderChunk<filter303> (out, frames, pBuf, cBuf, driveOn);
    }

#if defined(__arm__)
    [[gnu::noinline, gnu::noclone, gnu::section(".text.hot.voice_chunk1")]]
#else
    [[gnu::noinline, gnu::noclone]]
#endif
    uint32_t renderChunk18dB (float* __restrict out, uint32_t frames, const float* __restrict pBuf, const float* __restrict cBuf, bool driveOn)
    {
        return renderChunk<filter18dB> (out, frames, pBuf, cBuf, driveOn);
    }

#if defined(__arm__)
    [[gnu::noinline, gnu::noclone, gnu::section(".text.hot.voice_chunk2")]]
#else
    [[gnu::noinline, gnu::noclone]]
#endif
    uint32_t renderChunkTwinPeak (float* __restrict out, uint32_t frames, const float* __restrict pBuf, const float* __restrict cBuf, bool driveOn)
    {
        return renderChunk<filterTwinPeak> (out, frames, pBuf, cBuf, driveOn);
    }

#ifdef __ARM_NEON
    // oscDrv holds the pitch steps on entry when varDt is true. Return a
    // bit per sample whose ladder input needs the corresponding edge.
    [[gnu::always_inline]] static uint32_t renderOscillator (float& phaseL, float dtL, bool varDt, float* oscDrv,
                                                            uint32_t m, bool squareL, float inDrv, float edgeMaxDt,
                                                            LadderEdge* edges)
    {
        // A group wholly between transitions has no polyBLEP or ladder
        // correction. Keep all four phase additions in their original order.
        if (m == 4u)
        {
            const float p0 = phaseL + (varDt ? oscDrv[0] : dtL);
            const float p1 = p0 + (varDt ? oscDrv[1] : dtL);
            const float p2 = p1 + (varDt ? oscDrv[2] : dtL);
            const float p3 = p2 + (varDt ? oscDrv[3] : dtL);
            float maxDt = dtL;
            if (varDt)
            {
                const float32x2_t halves = vmax_f32 (vld1_f32 (oscDrv), vld1_f32 (oscDrv + 2));
                maxDt = vget_lane_f32 (vpmax_f32 (halves, halves), 0);
            }
            // With nonnegative increments the phases only increase, so
            // p0..p3 cannot wrap if the last one is below this limit.
            // For square, check the shifted phase at the closest endpoint
            // using the same rounded sums as the per-sample path below.
            const float limit = 1.0f - maxDt;
            const bool high = p0 < 0.5f;
            if (p3 < limit && (! squareL || (high ? p3 + 0.5f < limit : (p0 + 0.5f) - 1.0f >= maxDt)))
            {
                if (squareL)
                    vst1q_f32 (oscDrv, vdupq_n_f32 (high ? inDrv : -inDrv));
                else
                {
                    const float32x4_t phases = { p0, p1, p2, p3 };
                    const float32x4_t saw = vsubq_f32 (vaddq_f32 (phases, phases), vdupq_n_f32 (1.0f));
                    vst1q_f32 (oscDrv, vmulq_n_f32 (saw, inDrv));
                }
                phaseL = p3;
                return 0;
            }
        }

        uint32_t edgeMask = 0;
        const auto recordEdge = [&] (uint32_t j, float side, float odt) {
            if (odt < edgeMaxDt && side != 0.0f)
            {
                edges[j] = { side, odt };
                edgeMask |= 1u << j;
            }
        };
        const float oneMinusConstDt = 1.0f - dtL;
        if (! squareL)
        {
            #pragma GCC unroll 1
            for (uint32_t j = 0; j < m; ++j)
            {
                const float odt = varDt ? oscDrv[j] : dtL;
                const float hiEdge = varDt ? (1.0f - odt) : oneMinusConstDt;
                float p = phaseL + odt;
                if (p >= 1.0f)
                    p -= 1.0f;
                phaseL = p;
                float osc = 2.0f * p - 1.0f;
                if (__builtin_expect (p < odt, 0))
                {
                    const float x = p / odt;
                    recordEdge (j, -(1.0f - x), odt);
                    osc -= (x + x - x * x - 1.0f);
                }
                else if (__builtin_expect (p > hiEdge, 0))
                {
                    const float x = (p - 1.0f) / odt;
                    recordEdge (j, 1.0f + x, odt);
                    osc -= (x * x + x + x + 1.0f);
                }
                oscDrv[j] = osc * inDrv;
            }
        }
        else
        {
            #pragma GCC unroll 1
            for (uint32_t j = 0; j < m; ++j)
            {
                const float odt = varDt ? oscDrv[j] : dtL;
                const float hiEdge = varDt ? (1.0f - odt) : oneMinusConstDt;
                float p = phaseL + odt;
                if (p >= 1.0f)
                    p -= 1.0f;
                phaseL = p;
                float osc;
                if (p < 0.5f)
                {
                    osc = 1.0f;
                    if (__builtin_expect (p < odt, 0))
                    {
                        const float x = p / odt;
                        recordEdge (j, 1.0f - x, odt);
                        osc += (x + x - x * x - 1.0f);
                    }
                    const float q = p + 0.5f;
                    if (__builtin_expect (q > hiEdge, 0))
                    {
                        const float x = (q - 1.0f) / odt;
                        recordEdge (j, 1.0f + x, odt);
                        osc -= (x * x + x + x + 1.0f);
                    }
                }
                else
                {
                    osc = -1.0f;
                    if (__builtin_expect (p > hiEdge, 0))
                    {
                        const float x = (p - 1.0f) / odt;
                        recordEdge (j, -(1.0f + x), odt);
                        osc += (x * x + x + x + 1.0f);
                    }
                    const float q = (p + 0.5f) - 1.0f;
                    if (__builtin_expect (q < odt, 0))
                    {
                        const float x = q / odt;
                        recordEdge (j, -(1.0f - x), odt);
                        osc -= (x + x - x * x - 1.0f);
                    }
                }
                oscDrv[j] = osc * inDrv;
            }
        }
        return edgeMask;
    }
#endif

    template <int Kind>
    [[gnu::always_inline]] uint32_t renderChunk (float* __restrict out, uint32_t frames,
                                                          const float* __restrict pBuf, const float* __restrict cBuf,
                                                          bool driveOn)
    {
#ifdef __ARM_NEON
        const DspConsts* dc = dspConstsPtr();
        const float accentScale = accentOn ? smooth[accentAmount] : 0.0f;
        const float megDec = accentOn ? accentDecay : megDecay;
        const bool gateOpenL = gateOpen;
        const bool squareL = square;

        float phaseL = phase;
        float dtL = dt;
        float pitchOctL = pitchOct;
        float megL = meg;
        float vegL = veg;
        float sweepL = sweep;
        bool megAtkL = megAttacking;
        bool vegAtkL = vegAttacking;
        bool slidingL = sliding;
        bool tuneMovedL = tuneMoved;

        float ls1 = 0.0f, ls2 = 0.0f, ls3 = 0.0f, ls4 = 0.0f;
        auto makePair = [] (float lo, float hi) -> float32x2_t {
            return vset_lane_f32 (hi, vdup_n_f32 (lo), 1);
        };
        float32x2_t vr1 {}, vr2 {}, vr3 {}, vr4 {};
        if constexpr (Kind == filter303)
        {
            ls1 = s1; ls2 = s2; ls3 = s3; ls4 = s4;
        }
        else if constexpr (Kind == filter18dB)
        {
            ls1 = s1; ls2 = s2; ls3 = s3;
        }
        else
        {
            vr1 = makePair (s1, t1); vr2 = makePair (s2, t2); vr3 = makePair (s3, t3); vr4 = makePair (s4, t4);
        }

        // Skip the extra ladder work for dry notes and pitches above the fade.
        const float edgeMaxDt = driveOn ? 280.0f / rate : 0.0f;
        uint32_t produced = frames;
        for (uint32_t k = 0; k < frames; k += 4)
        {
            uint32_t m = (frames - k) < 4u ? (frames - k) : 4u;
            float cut[4], amp[4], oscDrv[4];
            bool stoppedEarly = false;
            const bool hadSlide = slidingL;
            bool slideMoved = false;

            const float cutBaseVal = smooth[cutBase];
            const float envDepthVal = smooth[envDepth];
            const float megFloor = dc->megFloor;
            const float accVcaVal = dc->accVca;
            if (__builtin_expect (! slidingL && ! megAtkL && ! vegAtkL && gateOpenL, 1))
            {
                const float vegDec = vegDecay;
                const float swpC = sweepCoeff;
                #pragma GCC unroll 1
                for (uint32_t j = 0; j < m; ++j)
                {
                    megL *= megDec;
                    if (megL < megFloor)
                        megL = 0.0f;
                    vegL *= vegDec;
                    const float acv = accentScale * megL;
                    sweepL += (acv - sweepL) * swpC;
                    cut[j] = cutBaseVal + megL * envDepthVal + sweepL * accentOctaves;
                    amp[j] = vegL * (1.0f + accVcaVal * acv);
                }
            }
            else
            {
                const bool smoothGlide = noteGlide || glide303Mode;
                #pragma GCC unroll 1
                for (uint32_t j = 0; j < m; ++j)
                {
                    if (slidingL)
                    {
                        const float previousPitch = pitchOctL;
                        if (smoothGlide)
                        {
                            pitchOctL += (targetOct - pitchOctL) * glideCoeff;
                            if (std::fabs (targetOct - pitchOctL) < megFloor)
                                pitchOctL = targetOct, slidingL = false;
                        }
                        else
                        {
                            int32_t cv;
                            if (slideEndCv >= slideStartCv)
                                cv = slideStartCv;
                            else if (slideFrames > 0x3fffffff)
                                cv = slideEndCv;
                            else
                            {
                                const int32_t ticks = 1 + static_cast<int32_t> (static_cast<double> (static_cast<uint32_t> (slideFrames)) * ticksPerFrame);
                                const int32_t at = slideStartCv - 3 * ticks;
                                cv = at < slideEndCv ? slideEndCv : at;
                            }
                            pitchOctL = static_cast<float> (cv) * (1.0f / 1536.0f);
                            if (cv == slideEndCv)
                                slidingL = false;
                            ++slideFrames;
                        }
                        if (pitchOctL != previousPitch || tuneMovedL)
                        {
                            slideMoved = true;
                            tuneMovedL = false;
                        }
                    }
                    if (hadSlide)
                        oscDrv[j] = pitchOctL;
                    if (megAtkL)
                    {
                        megL += (1.25f - megL) * megAttack;
                        if (megL >= 1.0f)
                            megL = 1.0f, megAtkL = false;
                    }
                    else
                    {
                        megL *= megDec;
                        if (megL < megFloor)
                            megL = 0.0f;
                    }
                    if (gateOpenL)
                    {
                        if (vegAtkL)
                        {
                            vegL += (1.25f - vegL) * vegAttack;
                            if (vegL >= 1.0f)
                                vegL = 1.0f, vegAtkL = false;
                        }
                        else
                            vegL *= vegDecay;
                    }
                    else
                    {
                        vegL *= vegRelease;
                        if (vegL < 1.0e-5f)
                            vegL = 0.0f;
                    }
                    const float acv = accentScale * megL;
                    sweepL += (acv - sweepL) * sweepCoeff;
                    cut[j] = cutBaseVal + megL * envDepthVal + sweepL * accentOctaves;
                    amp[j] = vegL * (1.0f + accVcaVal * acv);
                    if (! gateOpenL && vegL == 0.0f)
                    {
                        m = j + 1;
                        stoppedEarly = true;
                        break;
                    }
                }
            }

            if (__builtin_expect (m < 4u, 0))
            {
                if (m <= 1u)
                {
                    cut[1] = 0.0f;
                    amp[1] = 0.0f;
                    oscDrv[1] = pitchOctL;
                }
                if (m <= 2u)
                {
                    cut[2] = 0.0f;
                    amp[2] = 0.0f;
                    oscDrv[2] = pitchOctL;
                }
                cut[3] = 0.0f;
                amp[3] = 0.0f;
                oscDrv[3] = pitchOctL;
            }

            const bool varDt = pBuf != nullptr || slideMoved;
            if (__builtin_expect (varDt, 0))
            {
                const float32x4_t vPOct = hadSlide ? vld1q_f32 (oscDrv) : vdupq_n_f32 (pitchOctL);
                float32x4_t vArg = vaddq_f32 (vaddq_f32 (vdupq_n_f32 (logBaseOverRate), vPOct), vdupq_n_f32 (smooth[tune]));
                const float32x4_t vMaxDt = vdupq_n_f32 (dc->maxOscDt);
                if (slideMoved && pBuf != nullptr)
                    dtL = minFinite (exp2Fast (logBaseOverRate + pitchOctL + smooth[tune]), dc->maxOscDt);
                if (pBuf != nullptr)
                    vArg = vmlaq_n_f32 (vArg, vld1q_f32 (pBuf + k), smooth[pitchDepth]);
                vst1q_f32 (oscDrv, vminq_f32 (exp2Fast4 (vArg, dc), vMaxDt));
                if (slideMoved && pBuf == nullptr)
                    dtL = oscDrv[m - 1];
            }

            float32x4_t vCut = vld1q_f32 (cut);
            if (__builtin_expect (cBuf != nullptr, 0))
                vCut = vmlaq_n_f32 (vCut, vld1q_f32 (cBuf + k), smooth[cutoffDepth]);
            const float32x4_t vAngle = exp2Fast4 (vCut, dc);

            LadderEdge edges[4];
            const float inDrv = dc->inputDrv;
            const uint32_t edgeMask = renderOscillator (phaseL, dtL, varDt, oscDrv, m, squareL, inDrv, edgeMaxDt, edges);

            const float resoVal = smooth[reso];
            const DspConsts* dcF = dc;
            asm ("" : "+r"(dcF));
            const float clipCVal = dcF->clipC;
            const float32x2_t kT3T2 = vld1_f32 (&dcF->t3);
            const float32x2_t kT1Min = vld1_f32 (&dcF->t1);
            float32x4_t vY4;
            if constexpr (Kind == filter303)
            {
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                const float32x4_t vX = vminq_f32 (vmaxq_f32 (vAngle, vdupq_lane_f32 (kT1Min, 1)), vOne);
                const float32x4_t vG = tanOf4 (vX, kT3T2, kT1Min);
                const float32x4_t vQ1 = vaddq_f32 (vOne, vG);
                const float32x4_t vQ2 = vmlaq_f32 (vOne, vG, vaddq_f32 (vdupq_n_f32 (3.0f), vG));
                const float32x4_t vQ3 = vmlaq_f32 (vOne, vG, vmlaq_f32 (vdupq_n_f32 (5.0f), vG, vaddq_f32 (vdupq_n_f32 (6.0f), vG)));
                const float32x4_t vQ4 = vmlaq_f32 (vOne, vG, vmlaq_f32 (vdupq_n_f32 (7.0f), vG, vmlaq_f32 (vdupq_n_f32 (15.0f), vG, vaddq_f32 (vdupq_n_f32 (10.0f), vG))));
                const float32x4_t vG2 = vmulq_f32 (vG, vG);
                const float32x4_t vQk = vmlaq_f32 (vQ4, vmulq_n_f32 (vG2, resoVal), vG2);
                const float32x4_t vP2 = vmulq_f32 (vQ1, vQ2);
                const float32x4_t vP3 = vmulq_f32 (vP2, vQ3);
                const float32x4_t vP4 = vmulq_f32 (vP3, vQ4);
                const float32x4_t vDen = vmulq_f32 (vP4, vQk);
                const float t0 = 1.0f / vgetq_lane_f32 (vDen, 0);
                const float t1 = 1.0f / vgetq_lane_f32 (vDen, 1);
                const float t2 = 1.0f / vgetq_lane_f32 (vDen, 2);
                const float t3 = 1.0f / vgetq_lane_f32 (vDen, 3);
                float32x4_t vT = vcombine_f32 (vset_lane_f32 (t1, vdup_n_f32 (t0), 1),
                                               vset_lane_f32 (t3, vdup_n_f32 (t2), 1));
                const float32x4_t vIqk = vmulq_f32 (vT, vP4);
                vT = vmulq_f32 (vT, vQk);
                const float32x4_t vIq4 = vmulq_f32 (vT, vP3);
                vT = vmulq_f32 (vT, vQ4);
                const float32x4_t vIq3 = vmulq_f32 (vT, vP2);
                vT = vmulq_f32 (vT, vQ3);
                const float32x4_t vIq2 = vmulq_f32 (vT, vQ1);
                const float32x4_t vIq1 = vmulq_f32 (vT, vQ2);
                struct { float32x4_t v[10]; } pack = { { vG, vQ1, vQ2, vQ3, vQ4, vIqk, vIq1, vIq2, vIq3, vIq4 } };
                // Specialize the feedback loop once per group. Without an
                // edge the ladder can stay in registers across all four samples.
                const auto solve = [&] (bool hasEdges) __attribute__((always_inline)) {
                    const float* p = reinterpret_cast<const float*> (&pack);
                    #pragma GCC unroll 1
                    for (uint32_t j = 0; j < m; ++j, ++p)
                    {
                        const float gj = p[0];
                        const float q1 = p[4], q2 = p[8], q3 = p[12];
                        const float iq1 = p[24], iq2 = p[28], iq3 = p[32], iq4 = p[36];
                        const float n3 = ls3 * q1 + gj * ls4;
                        const float n2 = ls2 * q2 + gj * n3;
                        const float n1 = ls1 * q3 + gj * n2;
                        const float a4 = ls4 * iq1, a3 = n3 * iq2, a2 = n2 * iq3, a1 = n1 * iq4;
                        const float b4 = gj * iq1, b3 = gj * q1 * iq2, b2 = gj * q2 * iq3, b1 = gj * q3 * iq4;
                        const float S = a4 + b4 * (a3 + b3 * (a2 + b2 * a1));
                        const float x = (oscDrv[j] - resoVal * S) * p[16] * p[20];
                        const float u = (! hasEdges || (edgeMask & (1u << j)) == 0) ? softClip (x)
                            : edges[j].clip (x, inDrv * (p[16] * p[20]), gj, rate, smooth[driveWet]);
                        const float y1 = a1 + b1 * u, y2 = a2 + b2 * y1, y3 = a3 + b3 * y2;
                        const float y4 = a4 + b4 * y3;
                        ls1 = y1 + y1 - ls1;
                        ls2 = y2 + y2 - ls2;
                        ls3 = y3 + y3 - ls3;
                        ls4 = y4 + y4 - ls4;
                        cut[j] = y4;
                    }
                };
                if (__builtin_expect (edgeMask == 0, 1))
                    solve (false);
                else
                    solve (true);
                vY4 = vld1q_f32 (cut);
            }
            else if constexpr (Kind == filter18dB)
            {
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                const float32x4_t vX = vminq_f32 (vmaxq_f32 (vAngle, vdupq_lane_f32 (kT1Min, 1)), vOne);
                const float32x4_t vG = tanOf4 (vX, kT3T2, kT1Min);
                const float32x4_t vA = vaddq_f32 (vOne, vG);
                const float32x4_t vA3 = vmulq_f32 (vmulq_f32 (vA, vA), vA);
                const float32x4_t vD = vmlaq_f32 (vA3, vmulq_f32 (vmulq_n_f32 (vG, resoVal), vG), vG);
                const float32x4_t vDen = vmulq_f32 (vA, vD);
                const float i0 = 1.0f / vgetq_lane_f32 (vDen, 0);
                const float i1 = 1.0f / vgetq_lane_f32 (vDen, 1);
                const float i2 = 1.0f / vgetq_lane_f32 (vDen, 2);
                const float i3 = 1.0f / vgetq_lane_f32 (vDen, 3);
                const float32x4_t vInv = vcombine_f32 (vset_lane_f32 (i1, vdup_n_f32 (i0), 1),
                                                       vset_lane_f32 (i3, vdup_n_f32 (i2), 1));
                const float32x4_t vIa = vmulq_f32 (vInv, vD);
                const float32x4_t vGcap = vmulq_f32 (vG, vIa);
                struct { float32x4_t v[5]; } pack = { { vA, vA3, vInv, vIa, vGcap } };
                const float* p = reinterpret_cast<const float*> (&pack);
                #pragma GCC unroll 1
                for (uint32_t j = 0; j < m; ++j, ++p)
                {
                    const float ia = p[12];
                    const float G = p[16];
                    const float s1ia = ls1 * ia, s2ia = ls2 * ia, s3ia = ls3 * ia;
                    const float S = G * (G * ls1 * ia + s2ia) + s3ia;
                    const float x = (oscDrv[j] - resoVal * S) * p[4] * p[0] * p[8];
                    const float u = __builtin_expect ((edgeMask & (1u << j)) == 0, 1) ? softClip (x)
                        : edges[j].clip (x, inDrv * (p[4] * p[0] * p[8]), G, rate,
                                         smooth[driveWet] * LadderEdge::belowOscillation (resoVal));
                    const float y1 = G * u + s1ia, y2 = G * y1 + s2ia, y3 = G * y2 + s3ia;
                    ls1 = y1 + y1 - ls1;
                    ls2 = y2 + y2 - ls2;
                    ls3 = y3 + y3 - ls3;
                    cut[j] = y3;
                }
                vY4 = vld1q_f32 (cut);
            }
            else
            {
                const float32x2_t vScale2 = makePair (1.0f, smooth[spreadMul]);
                const float32x2_t vMaxAngle2 = makePair (dcF->twinMaxLo, 1.0f);
                const float32x4_t vScale4 = vcombine_f32 (vScale2, vScale2);
                const float32x4_t vMaxAngle4 = vcombine_f32 (vMaxAngle2, vMaxAngle2);
                auto stepTwin = [&] (uint32_t j, float inS, float32x2_t ia, float32x2_t norm, float32x2_t G) -> float {
                    const float32x2_t r1ia = vmul_f32 (vr1, ia);
                    const float32x2_t r2ia = vmul_f32 (vr2, ia);
                    const float32x2_t r3ia = vmul_f32 (vr3, ia);
                    const float32x2_t r4ia = vmul_f32 (vr4, ia);
                    float32x2_t S = vmla_f32 (r2ia, vmul_f32 (G, vr1), ia);
                    S = vmla_f32 (r3ia, G, S);
                    S = vmla_f32 (r4ia, G, S);
                    const float32x2_t x = vmul_f32 (vmls_n_f32 (vdup_n_f32 (inS), S, resoVal), norm);
                    float32x2_t u;
                    if (__builtin_expect (edgeMask & (1u << j), 0))
                    {
                        const LadderEdge& edge = edges[j];
                        u = makePair (edge.clip (vget_lane_f32 (x, 0), inDrv * vget_lane_f32 (norm, 0),
                                                 vget_lane_f32 (G, 0), rate, smooth[driveWet]),
                                      edge.clip (vget_lane_f32 (x, 1), inDrv * vget_lane_f32 (norm, 1),
                                                 vget_lane_f32 (G, 1), rate, smooth[driveWet]));
                    }
                    else
                    {
                        u = vmin_f32 (vmax_f32 (x, vdup_n_f32 (-1.5f)), vdup_n_f32 (1.5f));
                        u = vmul_f32 (u, vmls_f32 (vdup_n_f32 (1.0f), vmul_n_f32 (u, clipCVal), u));
                    }
                    const float32x2_t y1 = vmla_f32 (r1ia, G, u);
                    const float32x2_t y2 = vmla_f32 (r2ia, G, y1);
                    const float32x2_t y3 = vmla_f32 (r3ia, G, y2);
                    const float32x2_t y4v = vmla_f32 (r4ia, G, y3);
                    vr1 = vsub_f32 (vadd_f32 (y1, y1), vr1);
                    vr2 = vsub_f32 (vadd_f32 (y2, y2), vr2);
                    vr3 = vsub_f32 (vadd_f32 (y3, y3), vr3);
                    vr4 = vsub_f32 (vadd_f32 (y4v, y4v), vr4);
                    return (vget_lane_f32 (y4v, 1) - vget_lane_f32 (y4v, 0)) * twinPeakLevel;
                };
                float32x2_t yLo = vdup_n_f32 (0.0f), yHi = vdup_n_f32 (0.0f);
                const uint32_t halves = (m + 1u) >> 1;
                #pragma GCC unroll 1
                for (uint32_t half = 0; half < halves; ++half)
                {
                    const float32x2_t aPair = half == 0 ? vget_low_f32 (vAngle) : vget_high_f32 (vAngle);
                    const float32x2x2_t z = vzip_f32 (aPair, aPair);
                    float32x4_t ang = vmulq_f32 (vcombine_f32 (z.val[0], z.val[1]), vScale4);
                    ang = vminq_f32 (vmaxq_f32 (ang, vdupq_lane_f32 (kT1Min, 1)), vMaxAngle4);
                    const float32x4_t g = tanOf4 (ang, kT3T2, kT1Min);
                    const float32x4_t a = vaddq_f32 (vdupq_n_f32 (1.0f), g);
                    const float32x4_t a2 = vmulq_f32 (a, a);
                    const float32x4_t a4 = vmulq_f32 (a2, a2);
                    const float32x4_t g2 = vmulq_f32 (g, g);
                    const float32x4_t D = vmlaq_f32 (a4, vmulq_n_f32 (g2, resoVal), g2);
                    const float32x4_t pv = vmulq_f32 (a, D);
                    const float inv0 = 1.0f / (vgetq_lane_f32 (pv, 0) * vgetq_lane_f32 (pv, 1));
                    const float inv1 = 1.0f / (vgetq_lane_f32 (pv, 2) * vgetq_lane_f32 (pv, 3));
                    const float32x4_t invPair = vcombine_f32 (vdup_n_f32 (inv0), vdup_n_f32 (inv1));
                    const float32x4_t invLH = vmulq_f32 (invPair, vrev64q_f32 (pv));
                    const float32x4_t ia = vmulq_f32 (invLH, D);
                    const float32x4_t norm = vmulq_f32 (vmulq_f32 (a4, a), invLH);
                    const float32x4_t G = vmulq_f32 (g, ia);

                    const uint32_t idx0 = half * 2;
                    const uint32_t pairEnd = (idx0 + 2u <= m) ? 2u : 1u;
                    float pairOut[2] = { 0.0f, 0.0f };
                    #pragma GCC unroll 1
                    for (uint32_t sub = 0; sub < pairEnd; ++sub)
                    {
                        const float32x2_t ia2 = sub == 0u ? vget_low_f32 (ia) : vget_high_f32 (ia);
                        const float32x2_t norm2 = sub == 0u ? vget_low_f32 (norm) : vget_high_f32 (norm);
                        const float32x2_t G2 = sub == 0u ? vget_low_f32 (G) : vget_high_f32 (G);
                        pairOut[sub] = stepTwin (idx0 + sub, oscDrv[idx0 + sub], ia2, norm2, G2);
                    }
                    const float32x2_t pair = makePair (pairOut[0], pairOut[1]);
                    if (half == 0)
                        yLo = pair;
                    else
                        yHi = pair;
                }
                vY4 = vcombine_f32 (yLo, yHi);
            }

            const float32x4_t vV = vmulq_n_f32 (vmulq_f32 (vY4, vld1q_f32 (amp)), smooth[makeup]);
            const float32x4_t vOut = driveOn ? vV : softClip4 (vmulq_n_f32 (vV, smooth[gain]), clipCVal);
            if (__builtin_expect (m == 4u, 1))
                vst1q_f32 (out + k, vOut);
            else
            {
                out[k] = vgetq_lane_f32 (vOut, 0);
                if (m > 1u)
                    out[k + 1] = vgetq_lane_f32 (vOut, 1);
                if (m > 2u)
                    out[k + 2] = vgetq_lane_f32 (vOut, 2);
            }

            if (__builtin_expect (stoppedEarly, 0))
            {
                produced = k + m;
                break;
            }
        }

        phase = phaseL;
        dt = dtL;
        pitchOct = pitchOctL;
        meg = megL;
        veg = vegL;
        sweep = sweepL;
        megAttacking = megAtkL;
        vegAttacking = vegAtkL;
        sliding = slidingL;
        tuneMoved = tuneMovedL;
        if constexpr (Kind == filter303)
        {
            s1 = ls1; s2 = ls2; s3 = ls3; s4 = ls4;
        }
        else if constexpr (Kind == filter18dB)
        {
            s1 = ls1; s2 = ls2; s3 = ls3;
        }
        else
        {
            s1 = vget_lane_f32 (vr1, 0); t1 = vget_lane_f32 (vr1, 1);
            s2 = vget_lane_f32 (vr2, 0); t2 = vget_lane_f32 (vr2, 1);
            s3 = vget_lane_f32 (vr3, 0); t3 = vget_lane_f32 (vr3, 1);
            s4 = vget_lane_f32 (vr4, 0); t4 = vget_lane_f32 (vr4, 1);
        }
#else
        uint32_t produced = frames;
        const float accentScale = accentOn ? smooth[accentAmount] : 0.0f;
        const float megDec = accentOn ? accentDecay : megDecay;
        const bool smoothGlide = noteGlide || glide303();
        const bool gateOpenL = gateOpen;
        const bool squareL = square;
        const float cutBaseVal = smooth[cutBase];
        const float envDepthVal = smooth[envDepth];
        float phaseL = phase, dtL = dt, pitchOctL = pitchOct, megL = meg, vegL = veg, sweepL = sweep;
        bool megAtkL = megAttacking, vegAtkL = vegAttacking, slidingL = sliding, tuneMovedL = tuneMoved;
        const float resoVal = smooth[reso];
        const float makeupVal = smooth[makeup];
        const float gainVal = smooth[gain];
        for (uint32_t k = 0; k < frames; ++k)
        {
            if (slidingL)
            {
                const float previousPitch = pitchOctL;
                if (smoothGlide)
                {
                    pitchOctL += (targetOct - pitchOctL) * glideCoeff;
                    if (std::fabs (targetOct - pitchOctL) < 1.0e-6f)
                        pitchOctL = targetOct, slidingL = false;
                }
                else
                {
                    pitchOct = pitchOctL;
                    sliding = true;
                    slideToFrame();
                    ++slideFrames;
                    pitchOctL = pitchOct;
                    slidingL = sliding;
                }
                if (pitchOctL != previousPitch || tuneMovedL)
                {
                    dtL = minFinite (exp2Fast (logBaseOverRate + pitchOctL + smooth[tune]), 0.45f);
                    tuneMovedL = false;
                }
            }
            if (megAtkL)
            {
                megL += (1.25f - megL) * megAttack;
                if (megL >= 1.0f)
                    megL = 1.0f, megAtkL = false;
            }
            else
            {
                megL *= megDec;
                if (megL < 1.0e-6f)
                    megL = 0.0f;
            }
            if (gateOpenL)
            {
                if (vegAtkL)
                {
                    vegL += (1.25f - vegL) * vegAttack;
                    if (vegL >= 1.0f)
                        vegL = 1.0f, vegAtkL = false;
                }
                else
                    vegL *= vegDecay;
            }
            else
            {
                vegL *= vegRelease;
                if (vegL < 1.0e-5f)
                    vegL = 0.0f;
            }
            const float accentCv = accentScale * megL;
            sweepL += (accentCv - sweepL) * sweepCoeff;
            float oscDt = dtL;
            if (pBuf)
                oscDt = minFinite (exp2Fast (logBaseOverRate + pitchOctL + smooth[tune] + smooth[pitchDepth] * pBuf[k]), 0.45f);
            float p = phaseL + oscDt;
            p -= p >= 1.0f ? 1.0f : 0.0f;
            phaseL = p;
            LadderEdge edge {};
            float osc;
            if (squareL)
            {
                float q = p + 0.5f;
                q -= q >= 1.0f ? 1.0f : 0.0f;
                const float rise = polyBlep (p, oscDt, 1.0f, edge);
                osc = (p < 0.5f ? 1.0f : -1.0f) + rise - polyBlep (q, oscDt, -1.0f, edge);
            }
            else
                osc = 2.0f * p - 1.0f - polyBlep (p, oscDt, -1.0f, edge);
            float cutoff = cutBaseVal + megL * envDepthVal + sweepL * accentOctaves;
            if (cBuf)
                cutoff += smooth[cutoffDepth] * cBuf[k];
            const float angle = exp2Fast (cutoff);
            float y4;
            if constexpr (Kind == filterTwinPeak)
            {
                const float lower = clampAngle (angle, maxAngle * 0.70710678f);
                y4 = twinPeak (edge, osc, tanOf (lower), tanOf (clampAngle (angle * smooth[spreadMul], maxAngle)), resoVal);
            }
            else if constexpr (Kind == filter303)
                y4 = diodeLadder (edge, osc, tanOf (clampAngle (angle, maxAngle)));
            else
                y4 = threeStages (edge, osc, tanOf (clampAngle (angle, maxAngle)), resoVal);
            const float ampVal = vegL * (1.0f + accentVca * accentCv);
            const float v = y4 * ampVal * makeupVal;
            out[k] = driveOn ? v : softClip (v * gainVal);
            if (! gateOpenL && vegL == 0.0f)
            {
                produced = k + 1;
                break;
            }
        }
        phase = phaseL;
        dt = dtL;
        pitchOct = pitchOctL;
        meg = megL;
        veg = vegL;
        sweep = sweepL;
        megAttacking = megAtkL;
        vegAttacking = vegAtkL;
        sliding = slidingL;
        tuneMoved = tuneMovedL;
#endif
        return produced;
    }
#endif

    [[gnu::always_inline]] float sample (uint64_t frame)
    {
        // Pitch: the slide, then the oscillator's increment (worked out only when the pitch or the tuning moves).
        slide();
        if (tuneMoved)
        {
            dt = minFinite (exp2Fast (logBaseOverRate + pitchOct + smooth[tune]), 0.45f);
            tuneMoved = false;
        }

        // Envelopes. An attack charges toward 1.25 and stops at 1 (as a capacitor aimed past its peak).
        if (megAttacking)
        {
            meg += (1.25f - meg) * megAttack;
            if (meg >= 1.0f)
                meg = 1.0f, megAttacking = false;
        }
        else
        {
            meg *= accentOn ? accentDecay : megDecay;
            if (meg < 1.0e-6f)
                meg = 0.0f;
        }
        if (gateOpen)
        {
            if (vegAttacking)
            {
                veg += (1.25f - veg) * vegAttack;
                if (veg >= 1.0f)
                    veg = 1.0f, vegAttacking = false;
            }
            else
                veg *= vegDecay;
        }
        else
        {
            veg *= vegRelease;
            if (veg < 1.0e-5f)
                veg = 0.0f;
        }
        const float accentCv = accentOn ? smooth[accentAmount] * meg : 0.0f;
        sweep += (accentCv - sweep) * sweepCoeff;

        // The oscillator.
        const bool pitchMod = smooth[pitchDepth] > 0.0f;
        const bool cutoffMod = smooth[cutoffDepth] > 0.0f;
        const double beat = pitchMod || cutoffMod ? lfoClock.beatAt (frame) : 0.0;
        float oscDt = dt;
        float pitchLfoSample = 0.0f;
        if (pitchMod)
        {
            pitchLfoSample = pitchLfo.valueAt (beat);
            const float bendOctaves = smooth[pitchDepth] * pitchLfoSample;
            oscDt = minFinite (exp2Fast (logBaseOverRate + pitchOct + smooth[tune] + bendOctaves), 0.45f);
        }
        float p = phase + oscDt;
        p -= p >= 1.0f ? 1.0f : 0.0f;
        phase = p;
        LadderEdge edge {};
        float osc;
        if (square)
        {
            float q = p + 0.5f;
            q -= q >= 1.0f ? 1.0f : 0.0f;
            const float rise = polyBlep (p, oscDt, 1.0f, edge);
            osc = (p < 0.5f ? 1.0f : -1.0f) + rise - polyBlep (q, oscDt, -1.0f, edge);
        }
        else
            osc = 2.0f * p - 1.0f - polyBlep (p, oscDt, -1.0f, edge);

        // The cutoff in octaves (with pi / rate folded in, so 2^x is the ladder's angle a sample), then g = tan
        // (its series to x^7: under 2.5 % low at the top of the range).
        float cutoff = smooth[cutBase] + meg * smooth[envDepth] + sweep * accentOctaves;
        if (cutoffMod)
        {
            const float modulation = pitchMod && sharedLfoWave ? pitchLfoSample : cutoffLfo.valueAt (beat);
            cutoff += smooth[cutoffDepth] * modulation;
        }
        const float angle = exp2Fast (cutoff);
        float y4;
        if (filterKind == filterTwinPeak)
        {
            // The lower ladder stops half an octave under the upper's top, so the band never closes up there (the
            // two at the same clamp would cancel).
            const float lower = clampAngle (angle, maxAngle * 0.70710678f);
            y4 = twinPeak (edge, osc, tanOf (lower), tanOf (clampAngle (angle * smooth[spreadMul], maxAngle)), smooth[reso]);
        }
        else
        {
            const float x = clampAngle (angle, maxAngle);
            const float x2 = x * x;
            const float g = x * (1.0f + x2 * (0.33333333f + x2 * (0.13333333f + x2 * 0.05396825f)));
            if (filterKind == filter303)
                y4 = diodeLadder (edge, osc, g);
            else
                y4 = threeStages (edge, osc, g, smooth[reso]);
        }

        // The VCA: its envelope, and the accent on top; then Drive, if it is on.
        const float amp = veg * (1.0f + accentVca * accentCv);
        float v = y4 * amp * smooth[makeup];
        if (smooth[driveWet] > 0.0f)
            v = drive (v);
        else
            driving = false;
        return softClip (v * smooth[gain]);
    }

    // tan of an angle up to 1 (its series to x^7: under 2.5 % low at the top).
    static float tanOf (float x)
    {
        const float x2 = x * x;
        return x * (1.0f + x2 * (0.33333333f + x2 * (0.13333333f + x2 * 0.05396825f)));
    }

    [[gnu::always_inline]] float diodeLadder (const LadderEdge& edge, float osc, float g)
    {
        // The diode ladder, linear part (Zavalishin's model): y1' = w (u - 2 y1 + y2), y2' = w (y1 - 2 y2 + y3),
        // y3' = w (y2 - 2 y3 + y4), y4' = w (y3 - y4); trapezoidal, solved from the top down so each stage is
        // a + b * (the stage under it), and the output y4 = S + G u. The solve's denominators are polynomials in g
        // (q1 .. q4; q4 is the ladder's own, 1 + 7g + 15g^2 + 10g^3 + g^4), so all five reciprocals come from one
        // division of their product: a division takes 13 cycles on the A55, a multiply 4 and pipelined.
        const float q1 = 1.0f + g, q2 = 1.0f + g * (3.0f + g), q3 = 1.0f + g * (5.0f + g * (6.0f + g));
        const float q4 = 1.0f + g * (7.0f + g * (15.0f + g * (10.0f + g)));
        const float k = smooth[reso];
        const float g2 = g * g, qk = q4 + k * g2 * g2; // q4 (1 + k G): the feedback solved without delay
        const float p2 = q1 * q2, p3 = p2 * q3, p4 = p3 * q4;
        float t = 1.0f / (p4 * qk);
        const float iqk = t * p4;
        t *= qk;
        const float iq4 = t * p3;
        t *= q4;
        const float iq3 = t * p2;
        t *= q3;
        const float iq2 = t * q1;
        const float iq1 = t * q2;
        const float n3 = s3 * q1 + g * s4, n2 = s2 * q2 + g * n3, n1 = s1 * q3 + g * n2;
        // Keep the MPC's original fused products in both the feedback sum and
        // the stage outputs. A branch between the two otherwise changes which
        // product rounds first, even when Drive is off.
        const auto stage = [] (float n, float iq, float v) {
#ifdef __ARM_FEATURE_FMA
            return std::fma (n, iq, v);
#else
            return n * iq + v;
#endif
        };
        const float a1 = n1 * iq4;
        const float b4 = g * iq1, b3 = g * q1 * iq2, b2 = g * q2 * iq3, b1 = g * q3 * iq4;
        const float S = stage (s4, iq1, b4 * stage (n3, iq2, b3 * stage (n2, iq3, b2 * a1)));
        // The feedback, then the input stage's soft clip.
        const float x = (osc * inputDrive - k * S) * q4 * iqk;
        const float u = edge.side == 0.0f ? softClip (x)
            : edge.clip (x, inputDrive * (q4 * iqk), g, rate, smooth[driveWet]);
        const float y1 = a1 + b1 * u, y2 = stage (n2, iq3, b2 * y1);
        const float y3 = stage (n3, iq2, b3 * y2), y4 = stage (s4, iq1, b4 * y3);
        s1 = y1 + y1 - s1;
        s2 = y2 + y2 - s2;
        s3 = y3 + y3 - s3;
        s4 = y4 + y4 - s4;
        return y4;
    }

    // Equal one-pole stages (trapezoidal: y = (g x + s) / (1 + g), then s = 2 y - s) in a loop with feedback k,
    // solved without delay: with a = 1 + g and G = g / a, the stages' output is G^n u + S (S: what their states give
    // alone), so u = (in - k S) / (1 + k G^n), then the input stage's soft clip. 1 / a and 1 / (1 + k G^n) both come
    // from the one division 1 / (a D), D = a^n + k g^n: 1 / a = D / (a D), 1 / (1 + k G^n) = a^(n+1) / (a D).

    // 18 dB: three stages. It rings at sqrt 3 times its nominal frequency, into oscillation from k = 8.
    [[gnu::always_inline]] float threeStages (const LadderEdge& edge, float osc, float g, float k)
    {
        const float in = osc * inputDrive;
        const float a = 1.0f + g, a3 = a * a * a, D = a3 + k * g * g * g;
        const float inv = 1.0f / (a * D), ia = inv * D, G = g * ia;
        const float S = G * (G * s1 * ia + s2 * ia) + s3 * ia;
        const float x = (in - k * S) * a3 * a * inv;
        const float u = edge.side == 0.0f ? softClip (x)
            : edge.clip (x, inputDrive * (a3 * a * inv), G, rate, smooth[driveWet] * LadderEdge::belowOscillation (k));
        const float y1 = G * u + s1 * ia, y2 = G * y1 + s2 * ia, y3 = G * y2 + s3 * ia;
        s1 = y1 + y1 - s1;
        s2 = y2 + y2 - s2;
        s3 = y3 + y3 - s3;
        return y3;
    }

    // Twin Peak: two 4-pole ladders on the same input, each with its own feedback and clip (states s for the lower,
    // t for the upper), the lower's output subtracted from the upper's: below both they cancel, between them the
    // upper passes and the lower has fallen, so the band between the cutoffs passes with a resonant peak at each edge.
    // One division for both: 1 / (pL pH), pL = aL DL, pH = aH DH.
    [[gnu::always_inline]] float twinPeak (const LadderEdge& edge, float osc, float gL, float gH, float k)
    {
        const float in = osc * inputDrive;
        const float aL = 1.0f + gL, aL2 = aL * aL, aL4 = aL2 * aL2, gL2 = gL * gL, DL = aL4 + k * gL2 * gL2;
        const float aH = 1.0f + gH, aH2 = aH * aH, aH4 = aH2 * aH2, gH2 = gH * gH, DH = aH4 + k * gH2 * gH2;
        const float pL = aL * DL, pH = aH * DH, inv = 1.0f / (pL * pH), invL = inv * pH, invH = inv * pL;
        const float lo = ladder4 (edge, in, gL, k, invL * DL, aL4 * aL * invL, s1, s2, s3, s4);
        const float hi = ladder4 (edge, in, gH, k, invH * DH, aH4 * aH * invH, t1, t2, t3, t4);
        return (hi - lo) * twinPeakLevel;
    }

    // One 4-pole ladder of Twin Peak's, given 1 / (1 + g) and 1 / (1 + k G^4).
    [[gnu::always_inline]] float ladder4 (const LadderEdge& edge, float in, float g, float k, float ia, float norm, float& r1, float& r2, float& r3, float& r4)
    {
        const float G = g * ia;
        const float S = G * (G * (G * r1 * ia + r2 * ia) + r3 * ia) + r4 * ia;
        const float x = (in - k * S) * norm;
        const float u = edge.side == 0.0f ? softClip (x)
            : edge.clip (x, inputDrive * norm, G, rate, smooth[driveWet]);
        const float y1 = G * u + r1 * ia, y2 = G * y1 + r2 * ia, y3 = G * y2 + r3 * ia, y4 = G * y3 + r4 * ia;
        r1 = y1 + y1 - r1;
        r2 = y2 + y2 - r2;
        r3 = y3 + y3 - r3;
        r4 = y4 + y4 - r4;
        return y4;
    }

    // Drive: the soft clip of the voice times its gain, with first-order antiderivative anti-aliasing (the clip's
    // integral's slope between this sample and the last: far less aliasing than clipping each sample, for one
    // division), blended in by driveWet.
    [[gnu::always_inline]] float drive (float v)
    {
        const float x = v * smooth[drivePre], last = driving ? clipIn : x; // back on: from this sample, no step
        clipIn = x;
        driving = true;
        const float d = x - last;
        float clipped;
        if (std::fabs (d) > 1.0e-4f)
        {
            const float integral = clipIntegral (x);
            const float previous = clipIntegralValid ? lastClipIntegral : clipIntegral (last);
            clipped = (integral - previous) / d;
            lastClipIntegral = integral;
            clipIntegralValid = true;
        }
        else
        {
            clipped = softClip (0.5f * (x + last));
            clipIntegralValid = false;
        }
        return v + smooth[driveWet] * (clipped * smooth[drivePost] - v);
    }

    // The integral of softClip from 0: x^2 / 2 - x^4 / 27 up to +-1.5, then |x| - 0.5625 (the clip at +-1).
    static float clipIntegral (float x)
    {
        const float a = std::fabs (x);
        if (a >= 1.5f)
            return a - 0.5625f;
        const float x2 = x * x;
        return x2 * (0.5f - x2 * (1.0f / 27.0f));
    }

    // Line 0 (32 B exact): Silent-check & control header.
    uint32_t tick = 0;
    float meg = 0.0f, veg = 0.0f, sweep = 0.0f;
    int filterKind = filter303;
    bool gateOpen = false, dirty = true, moving = false, sliding = false;
    bool filterClean = true, megAttacking = false, vegAttacking = false, accentOn = false;
    bool square = false, tuneMoved = true, noteGlide = false, driving = false;
    // Line 1 (32 B exact): LfoClock (touched every block by Engine::transport).
    alignas(32) LfoClock lfoClock;
    // Line 2 (32 B exact): Core oscillator, 303/18dB ladder state, and sustain decay rates.
    alignas(32) float phase = 0.0f;
    float dt = 0.0f;
    float s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, s4 = 0.0f;
    float megDecay = 0.0f, vegDecay = 0.0f;
    // Line 3 (32 B exact): Envelope/pitch coefficients.
    float sweepCoeff = 0.0f, megAttack = 0.0f, vegAttack = 0.0f, vegRelease = 0.0f;
    float decayKnob = 0.0f, accentDecay = 0.0f, pitchOct = 0.0f, logBaseOverRate = 0.0f;
    // Lines 4-5 (64 B exact): Smoothed parameters + ADAA clip state + mode flags.
    float smooth[smoothed] {};
    float clipIn = 0.0f, lastClipIntegral = 0.0f;
    bool clipIntegralValid = false, sharedLfoWave = true, glide303Mode = false;
    // Line 6 (24 B, only touched by Twin Peak or slides): second ladder + glide state.
    alignas(32) float t1 = 0.0f;
    float t2 = 0.0f, t3 = 0.0f, t4 = 0.0f;
    float glideCoeff = 0.0f, targetOct = 0.0f;
    // Warm LFO & applet slide state (only read when LFOs or applet slide are active).
    ToneLfo pitchLfo, cutoffLfo;
    double ticksPerFrame = 0.0;
    int32_t slideStartCv = 0, slideEndCv = 0;
    int64_t slideFrames = 0;
    // Cold control/retarget state (only read when knobs move).
    float rate = 48000.0f, logPiOverRate = 0.0f, bend = 0.0f, modWheel = 0.0f;
    // Each filter's calibrated middle in octaves, worked out once (retarget() used to take log2 of a constant).
    float centreLog2[3] = { std::log2 (filterCenterHz[0]), std::log2 (filterCenterHz[1]), std::log2 (filterCenterHz[2]) };
    float target[smoothed] {};
    float knob[ParamId::count] {};
    uint64_t dirtyKnobs = ~uint64_t {0};
};
} // namespace tbmpc
