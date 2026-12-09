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

// The polyBLEP residual of a unit step at phase 0, for phase t (cycles) at dt a sample: nonzero only within a sample
// either side of the edge.
inline float polyBlep (float t, float dt)
{
    if (t < dt)
    {
        const float x = t / dt;
        return x + x - x * x - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        const float x = (t - 1.0f) / dt;
        return x * x + x + x + 1.0f;
    }
    return 0.0f;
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

    void render (float* __restrict left, float* __restrict right, uint32_t frames, uint64_t firstFrame)
    {
#ifdef TBMPC_SP16
        uint32_t i = 0;
        float pitchBuf[maxLfoChunk];
        float cutoffBuf[maxLfoChunk];
        while (i < frames)
        {
            if ((tick & 7u) == 0)
                control();
            const uint32_t untilControl = (! dirty && ! moving) ? (frames - i) : (8u - (tick & 7u));
            uint32_t chunk = (frames - i) < untilControl ? (frames - i) : untilControl;

            if (! silent())
            {
                const bool pitchMod = smooth[pitchDepth] > 0.0f;
                const bool cutoffMod = smooth[cutoffDepth] > 0.0f;
                const float* pBuf = nullptr;
                const float* cBuf = nullptr;
                if (pitchMod || cutoffMod)
                {
                    if (chunk > maxLfoChunk)
                        chunk = maxLfoChunk;
                    if (pitchMod)
                    {
                        fillLfo (pitchBuf, chunk, firstFrame + i, lfoClock, pitchLfo);
                        pBuf = pitchBuf;
                    }
                    if (cutoffMod)
                    {
                        if (pitchMod && sharedLfoWave)
                            cBuf = pitchBuf;
                        else
                        {
                            fillLfo (cutoffBuf, chunk, firstFrame + i, lfoClock, cutoffLfo);
                            cBuf = cutoffBuf;
                        }
                    }
                }
                const bool driveOn = smooth[driveWet] > 0.0f;
                if (! driveOn)
                    driving = false;

                uint32_t produced;
                if (filterKind == filter303)
                    produced = renderChunk<filter303> (left + i, chunk, pBuf, cBuf, driveOn);
                else if (filterKind == filter18dB)
                    produced = renderChunk<filter18dB> (left + i, chunk, pBuf, cBuf, driveOn);
                else
                    produced = renderChunk<filterTwinPeak> (left + i, chunk, pBuf, cBuf, driveOn);

                if (driveOn)
                    applyDriveAndClip (left + i, produced);

                i += produced;
                tick += produced;
            }
            else if (meg != 0.0f || sweep != 0.0f
                     || (sliding && (moving || dirty || noteGlide || glide303() || slideEndCv < slideStartCv)))
            {
                left[i] = 0.0f;
                idle();
                ++i;
                ++tick;
            }
            else
            {
                // An upward applet slide holds its starting pitch. Apply it once in case Glide changed.
                if (sliding)
                    slide();
                // Nothing moves until the next gate: the rest of this run is silence. The knobs are taken as they are
                // (eased or not, they end the same, whatever the host's block size). The filter starts clean at the
                // next gate, as after idle(): a note held until its MEG died comes here straight from sample().
                s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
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
#else
        for (uint32_t i = 0; i < frames; ++i)
        {
            if ((tick++ & 7) == 0)
                control();
            float y = 0.0f;
            if (! silent())
                y = sample (firstFrame + i);
            else if (meg != 0.0f || sweep != 0.0f
                     || (sliding && (moving || dirty || noteGlide || glide303() || slideEndCv < slideStartCv)))
                idle(); // the VCA is shut: only the envelopes and the slide go on
            else
            {
                // An upward applet slide holds its starting pitch. Apply it once in case Glide changed.
                if (sliding)
                    slide();
                // Nothing moves until the next gate: the rest of this run is silence. The knobs are taken as they are
                // (eased or not, they end the same, whatever the host's block size). The filter starts clean at the
                // next gate, as after idle(): a note held until its MEG died comes here straight from sample().
                s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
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
                tick += n - 1;
                return;
            }
            left[i] = y;
            if (right)
                right[i] = y;
        }
#endif
    }

private:
    bool glide303() const { return knob[ParamId::glide] >= 0.5f; }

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
        s1 = s2 = s3 = s4 = t1 = t2 = t3 = t4 = 0.0f;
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

    [[gnu::noinline]] void retarget()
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
        if (far < 1.0e-5f)
        {
            for (int k = 0; k < smoothed; ++k)
                smooth[k] = target[k];
            moving = false;
        }
        tuneMoved |= smooth[tune] != previousTune;
    }

#ifdef TBMPC_SP16
    static constexpr uint32_t maxLfoChunk = 64;

    static void zeroBuffer (float* __restrict dst, uint32_t frames)
    {
        uint32_t i = 0;
#ifdef __ARM_NEON
        const float32x4_t zero = vdupq_n_f32 (0.0f);
        for (; i + 4 <= frames; i += 4)
            vst1q_f32 (dst + i, zero);
#endif
        for (; i < frames; ++i)
            dst[i] = 0.0f;
    }

    static void copyStereo (float* __restrict dst, const float* __restrict src, uint32_t frames)
    {
        uint32_t i = 0;
#ifdef __ARM_NEON
        for (; i + 4 <= frames; i += 4)
            vst1q_f32 (dst + i, vld1q_f32 (src + i));
#endif
        for (; i < frames; ++i)
            dst[i] = src[i];
    }

    [[gnu::noinline]] static void fillLfo (float* __restrict dst, uint32_t count, uint64_t firstFrame,
                                           const LfoClock& clock, const ToneLfo& lfo)
    {
        const LfoClock::Chunk chunk = clock.chunkAt (firstFrame, count);
        const double lfoPhase = lfo.basePhase();
        const double lfoBeat = lfo.baseBeat();
        const double lfoCycles = lfo.rateCycles();
        const LfoShape shape = lfo.waveShape();
#ifdef __ARM_NEON
        if (chunk.fast32 && ! chunk.checkHeld)
        {
            const uint32_t e0 = static_cast<uint32_t> (chunk.elapsed0);
            const double clkBeat = chunk.beat;
            const double clkStep = chunk.step;
            const auto phaseAtK = [&] (uint32_t k) -> double {
                const double b = clkBeat + static_cast<double> (e0 + k) * clkStep;
                return lfoPhase + (b - lfoBeat) * lfoCycles;
            };
            if (shape == LfoShape::sine)
            {
                const float32x4_t vHalfConst = vdupq_n_f32 (0.5f);
                const uint32x4_t vSignMask = vdupq_n_u32 (0x80000000u);
                const float32x4_t vTwoPi = vdupq_n_f32 (6.283185307179586f);
                const float32x4_t vOne = vdupq_n_f32 (1.0f);
                const float32x4_t vC3 = vdupq_n_f32 (-1.0f / 6.0f);
                const float32x4_t vC5 = vdupq_n_f32 (1.0f / 120.0f);
                const float32x4_t vC7 = vdupq_n_f32 (-1.0f / 5040.0f);
                const float32x4_t vC9 = vdupq_n_f32 (1.0f / 362880.0f);
                uint32_t k = 0;
                for (; k + 4 <= count; k += 4)
                {
                    float cyc[4];
                    for (uint32_t j = 0; j < 4; ++j)
                    {
                        const double p = phaseAtK (k + j);
                        cyc[j] = static_cast<float> (p - ToneLfo::wholeCycleOf (p + 0.5));
                    }
                    const float32x4_t vCyc = vld1q_f32 (cyc);
                    const float32x4_t vHalf = vabsq_f32 (vCyc);
                    const float32x4_t vFolded = vminq_f32 (vHalf, vsubq_f32 (vHalfConst, vHalf));
                    const float32x4_t vSigned = vbslq_f32 (vSignMask, vCyc, vFolded);
                    const float32x4_t vX = vmulq_f32 (vTwoPi, vSigned);
                    const float32x4_t vX2 = vmulq_f32 (vX, vX);
                    float32x4_t vP = vmlaq_f32 (vC7, vX2, vC9);
                    vP = vmlaq_f32 (vC5, vX2, vP);
                    vP = vmlaq_f32 (vC3, vX2, vP);
                    vP = vmlaq_f32 (vOne, vX2, vP);
                    vst1q_f32 (dst + k, vmulq_f32 (vX, vP));
                }
                for (; k < count; ++k)
                    dst[k] = ToneLfo::waveValue (phaseAtK (k), LfoShape::sine);
                return;
            }
            for (uint32_t k = 0; k < count; ++k)
                dst[k] = ToneLfo::waveValue (phaseAtK (k), shape);
            return;
        }
#endif
        const ToneLfo local = lfo;
        for (uint32_t k = 0; k < count; ++k)
            dst[k] = local.valueAt (chunk.beatAtOffset (k));
    }

    [[gnu::noinline]] void applyDriveAndClip (float* __restrict buf, uint32_t count)
    {
        const float pre = smooth[drivePre];
        const float post = smooth[drivePost];
        const float wet = smooth[driveWet];
        const float g = smooth[gain];
        float lastIn = clipIn;
        float lastInt = lastClipIntegral;
        bool drv = driving;
        bool valid = clipIntegralValid;
        for (uint32_t k = 0; k < count; ++k)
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
        clipIn = lastIn;
        lastClipIntegral = lastInt;
        driving = drv;
        clipIntegralValid = valid;
    }

    template <int Kind>
    [[gnu::noinline]] uint32_t renderChunk (float* __restrict out, uint32_t frames,
                                            const float* __restrict pBuf, const float* __restrict cBuf, bool driveOn)
    {
        const float accentScale = accentOn ? smooth[accentAmount] : 0.0f;
        const float megDec = accentOn ? accentDecay : megDecay;
        const bool smoothGlide = noteGlide || glide303();

        // Only keep mutated hot DSP state in locals so VFP/NEON registers do not spill to stack.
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

        if (! slidingL && tuneMovedL)
        {
            dtL = minFinite (exp2Fast (logBaseOverRate + pitchOctL + smooth[tune]), 0.45f);
            tuneMovedL = false;
        }

        float ls1 = 0.0f, ls2 = 0.0f, ls3 = 0.0f, ls4 = 0.0f;
#ifdef __ARM_NEON
        auto makePair = [] (float lo, float hi) -> float32x2_t {
            return vset_lane_f32 (hi, vdup_n_f32 (lo), 1);
        };
        float32x2_t vr1 {}, vr2 {}, vr3 {}, vr4 {};
        const float32x2_t vOne = vdup_n_f32 (1.0f);
        const float32x2_t vMinAngle = vdup_n_f32 (minAngle);
        const float32x2_t vMaxAngle = makePair (maxAngle * 0.70710678f, maxAngle);
        const float32x2_t vScale = makePair (1.0f, smooth[spreadMul]);
        const float32x2_t vTan1 = vdup_n_f32 (0.33333333f);
        const float32x2_t vTan2 = vdup_n_f32 (0.13333333f);
        const float32x2_t vTan3 = vdup_n_f32 (0.05396825f);
        const float32x2_t vK = vdup_n_f32 (smooth[reso]);
        const float32x2_t vClipLo = vdup_n_f32 (-1.5f);
        const float32x2_t vClipHi = vdup_n_f32 (1.5f);
        const float32x2_t vClipC = vdup_n_f32 (4.0f / 27.0f);
#else
        float lt1 = 0.0f, lt2 = 0.0f, lt3 = 0.0f, lt4 = 0.0f;
#endif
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
#ifdef __ARM_NEON
            vr1 = makePair (s1, t1); vr2 = makePair (s2, t2); vr3 = makePair (s3, t3); vr4 = makePair (s4, t4);
#else
            ls1 = s1; ls2 = s2; ls3 = s3; ls4 = s4;
            lt1 = t1; lt2 = t2; lt3 = t3; lt4 = t4;
#endif
        }

        uint32_t produced = frames;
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
            if (gateOpen)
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
            {
                const float bendOctaves = smooth[pitchDepth] * pBuf[k];
                oscDt = minFinite (exp2Fast (logBaseOverRate + pitchOctL + smooth[tune] + bendOctaves), 0.45f);
            }

            float p = phaseL + oscDt;
            p -= p >= 1.0f ? 1.0f : 0.0f;
            phaseL = p;
            float osc;
            if (square)
            {
                float q = p + 0.5f;
                q -= q >= 1.0f ? 1.0f : 0.0f;
                osc = (p < 0.5f ? 1.0f : -1.0f) + polyBlep (p, oscDt) - polyBlep (q, oscDt);
            }
            else
                osc = 2.0f * p - 1.0f - polyBlep (p, oscDt);

            float cutoff = smooth[cutBase] + megL * smooth[envDepth] + sweepL * accentOctaves;
            if (cBuf)
                cutoff += smooth[cutoffDepth] * cBuf[k];
            const float angle = exp2Fast (cutoff);

            float y4;
            if constexpr (Kind == filter303)
            {
                const float g = tanOf (clampAngle (angle, maxAngle));
                const float resoVal = smooth[reso];
                const float q1 = 1.0f + g, q2 = 1.0f + g * (3.0f + g), q3 = 1.0f + g * (5.0f + g * (6.0f + g));
                const float q4 = 1.0f + g * (7.0f + g * (15.0f + g * (10.0f + g)));
                const float g2 = g * g, qk = q4 + resoVal * g2 * g2;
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
                const float n3 = ls3 * q1 + g * ls4, n2 = ls2 * q2 + g * n3, n1 = ls1 * q3 + g * n2;
                const float a4 = ls4 * iq1, a3 = n3 * iq2, a2 = n2 * iq3, a1 = n1 * iq4;
                const float b4 = g * iq1, b3 = g * q1 * iq2, b2 = g * q2 * iq3, b1 = g * q3 * iq4;
                const float S = a4 + b4 * (a3 + b3 * (a2 + b2 * a1));
                const float u = softClip ((osc * inputDrive - resoVal * S) * q4 * iqk);
                const float y1 = a1 + b1 * u, y2 = a2 + b2 * y1, y3 = a3 + b3 * y2;
                y4 = a4 + b4 * y3;
                ls1 = y1 + y1 - ls1;
                ls2 = y2 + y2 - ls2;
                ls3 = y3 + y3 - ls3;
                ls4 = y4 + y4 - ls4;
            }
            else if constexpr (Kind == filter18dB)
            {
                const float g = tanOf (clampAngle (angle, maxAngle));
                const float resoVal = smooth[reso];
                const float in = osc * inputDrive;
                const float a = 1.0f + g, a3 = a * a * a, D = a3 + resoVal * g * g * g;
                const float inv = 1.0f / (a * D), ia = inv * D, G = g * ia;
                const float S = G * (G * ls1 * ia + ls2 * ia) + ls3 * ia;
                const float u = softClip ((in - resoVal * S) * a3 * a * inv);
                const float y1 = G * u + ls1 * ia, y2 = G * y1 + ls2 * ia, y3 = G * y2 + ls3 * ia;
                ls1 = y1 + y1 - ls1;
                ls2 = y2 + y2 - ls2;
                ls3 = y3 + y3 - ls3;
                y4 = y3;
            }
            else
            {
#ifdef __ARM_NEON
                // Two independent 4-pole ladders evaluated simultaneously in 2-wide NEON (lane 0: lower, lane 1: upper).
                float32x2_t ang = vmul_f32 (vdup_n_f32 (angle), vScale);
                ang = vmin_f32 (vmax_f32 (ang, vMinAngle), vMaxAngle);
                const float32x2_t ang2 = vmul_f32 (ang, ang);
                float32x2_t g = vmla_f32 (vTan2, ang2, vTan3);
                g = vmla_f32 (vTan1, ang2, g);
                g = vmla_f32 (vOne, ang2, g);
                g = vmul_f32 (ang, g);

                const float32x2_t a = vadd_f32 (vOne, g);
                const float32x2_t a2 = vmul_f32 (a, a);
                const float32x2_t a4 = vmul_f32 (a2, a2);
                const float32x2_t g2 = vmul_f32 (g, g);
                const float32x2_t D = vmla_f32 (a4, vmul_f32 (vK, g2), g2);
                const float32x2_t pv = vmul_f32 (a, D);
                const float inv = 1.0f / (vget_lane_f32 (pv, 0) * vget_lane_f32 (pv, 1));
                const float32x2_t invLH = vmul_f32 (vdup_n_f32 (inv), vrev64_f32 (pv));
                const float32x2_t ia = vmul_f32 (invLH, D);
                const float32x2_t norm = vmul_f32 (vmul_f32 (a4, a), invLH);

                const float32x2_t G = vmul_f32 (g, ia);
                const float32x2_t r1ia = vmul_f32 (vr1, ia);
                const float32x2_t r2ia = vmul_f32 (vr2, ia);
                const float32x2_t r3ia = vmul_f32 (vr3, ia);
                const float32x2_t r4ia = vmul_f32 (vr4, ia);
                float32x2_t S = vmla_f32 (r2ia, vmul_f32 (G, vr1), ia);
                S = vmla_f32 (r3ia, G, S);
                S = vmla_f32 (r4ia, G, S);

                const float32x2_t vIn = vdup_n_f32 (osc * inputDrive);
                float32x2_t u = vmul_f32 (vmls_f32 (vIn, vK, S), norm);
                u = vmin_f32 (vmax_f32 (u, vClipLo), vClipHi);
                u = vmul_f32 (u, vmls_f32 (vOne, vmul_f32 (vClipC, u), u));

                const float32x2_t y1 = vmla_f32 (r1ia, G, u);
                const float32x2_t y2 = vmla_f32 (r2ia, G, y1);
                const float32x2_t y3 = vmla_f32 (r3ia, G, y2);
                const float32x2_t y4v = vmla_f32 (r4ia, G, y3);
                vr1 = vsub_f32 (vadd_f32 (y1, y1), vr1);
                vr2 = vsub_f32 (vadd_f32 (y2, y2), vr2);
                vr3 = vsub_f32 (vadd_f32 (y3, y3), vr3);
                vr4 = vsub_f32 (vadd_f32 (y4v, y4v), vr4);
                y4 = (vget_lane_f32 (y4v, 1) - vget_lane_f32 (y4v, 0)) * twinPeakLevel;
#else
                const float resoVal = smooth[reso];
                const float gL = tanOf (clampAngle (angle, maxAngle * 0.70710678f));
                const float gH = tanOf (clampAngle (angle * smooth[spreadMul], maxAngle));
                const float in = osc * inputDrive;
                const float aL = 1.0f + gL, aL2 = aL * aL, aL4 = aL2 * aL2, gL2 = gL * gL, DL = aL4 + resoVal * gL2 * gL2;
                const float aH = 1.0f + gH, aH2 = aH * aH, aH4 = aH2 * aH2, gH2 = gH * gH, DH = aH4 + resoVal * gH2 * gH2;
                const float pL = aL * DL, pH = aH * DH, inv = 1.0f / (pL * pH), invL = inv * pH, invH = inv * pL;
                const float lo = ladder4 (in, gL, resoVal, invL * DL, aL4 * aL * invL, ls1, ls2, ls3, ls4);
                const float hi = ladder4 (in, gH, resoVal, invH * DH, aH4 * aH * invH, lt1, lt2, lt3, lt4);
                y4 = (hi - lo) * twinPeakLevel;
#endif
            }

            const float amp = vegL * (1.0f + accentVca * accentCv);
            const float v = y4 * amp * smooth[makeup];
            out[k] = driveOn ? v : softClip (v * smooth[gain]);

            if (! gateOpen && vegL == 0.0f)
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
#ifdef __ARM_NEON
            s1 = vget_lane_f32 (vr1, 0); t1 = vget_lane_f32 (vr1, 1);
            s2 = vget_lane_f32 (vr2, 0); t2 = vget_lane_f32 (vr2, 1);
            s3 = vget_lane_f32 (vr3, 0); t3 = vget_lane_f32 (vr3, 1);
            s4 = vget_lane_f32 (vr4, 0); t4 = vget_lane_f32 (vr4, 1);
#else
            s1 = ls1; s2 = ls2; s3 = ls3; s4 = ls4;
            t1 = lt1; t2 = lt2; t3 = lt3; t4 = lt4;
#endif
        }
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
        float osc;
        if (square)
        {
            float q = p + 0.5f;
            q -= q >= 1.0f ? 1.0f : 0.0f;
            osc = (p < 0.5f ? 1.0f : -1.0f) + polyBlep (p, oscDt) - polyBlep (q, oscDt);
        }
        else
            osc = 2.0f * p - 1.0f - polyBlep (p, oscDt);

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
            y4 = twinPeak (osc, tanOf (lower), tanOf (clampAngle (angle * smooth[spreadMul], maxAngle)), smooth[reso]);
        }
        else
        {
            const float x = clampAngle (angle, maxAngle);
            const float x2 = x * x;
            const float g = x * (1.0f + x2 * (0.33333333f + x2 * (0.13333333f + x2 * 0.05396825f)));
            if (filterKind == filter303)
                y4 = diodeLadder (osc, g);
            else
                y4 = threeStages (osc, g, smooth[reso]);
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

    [[gnu::always_inline]] float diodeLadder (float osc, float g)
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
        const float a4 = s4 * iq1, a3 = n3 * iq2, a2 = n2 * iq3, a1 = n1 * iq4;
        const float b4 = g * iq1, b3 = g * q1 * iq2, b2 = g * q2 * iq3, b1 = g * q3 * iq4;
        const float S = a4 + b4 * (a3 + b3 * (a2 + b2 * a1));
        // The feedback, then the input stage's soft clip.
        const float u = softClip ((osc * inputDrive - k * S) * q4 * iqk);
        const float y1 = a1 + b1 * u, y2 = a2 + b2 * y1, y3 = a3 + b3 * y2, y4 = a4 + b4 * y3;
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
    [[gnu::always_inline]] float threeStages (float osc, float g, float k)
    {
        const float in = osc * inputDrive;
        const float a = 1.0f + g, a3 = a * a * a, D = a3 + k * g * g * g;
        const float inv = 1.0f / (a * D), ia = inv * D, G = g * ia;
        const float S = G * (G * s1 * ia + s2 * ia) + s3 * ia;
        const float u = softClip ((in - k * S) * a3 * a * inv);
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
    [[gnu::always_inline]] float twinPeak (float osc, float gL, float gH, float k)
    {
        const float in = osc * inputDrive;
        const float aL = 1.0f + gL, aL2 = aL * aL, aL4 = aL2 * aL2, gL2 = gL * gL, DL = aL4 + k * gL2 * gL2;
        const float aH = 1.0f + gH, aH2 = aH * aH, aH4 = aH2 * aH2, gH2 = gH * gH, DH = aH4 + k * gH2 * gH2;
        const float pL = aL * DL, pH = aH * DH, inv = 1.0f / (pL * pH), invL = inv * pH, invH = inv * pL;
        const float lo = ladder4 (in, gL, k, invL * DL, aL4 * aL * invL, s1, s2, s3, s4);
        const float hi = ladder4 (in, gH, k, invH * DH, aH4 * aH * invH, t1, t2, t3, t4);
        return (hi - lo) * twinPeakLevel;
    }

    // One 4-pole ladder of Twin Peak's, given 1 / (1 + g) and 1 / (1 + k G^4).
    [[gnu::always_inline]] static float ladder4 (float in, float g, float k, float ia, float norm, float& r1, float& r2, float& r3, float& r4)
    {
        const float G = g * ia;
        const float S = G * (G * (G * r1 * ia + r2 * ia) + r3 * ia) + r4 * ia;
        const float u = softClip ((in - k * S) * norm);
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

    // Hot per-sample DSP state packed first (~7 Cortex-A9 32 B cache lines).
    float smooth[smoothed] {};
    float phase = 0.0f, dt = 0.0f;
    float s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, s4 = 0.0f, t1 = 0.0f, t2 = 0.0f, t3 = 0.0f, t4 = 0.0f;
    float meg = 0.0f, veg = 0.0f, sweep = 0.0f, clipIn = 0.0f, lastClipIntegral = 0.0f;
    float megAttack = 0.0f, megDecay = 0.0f, decayKnob = 0.0f, accentDecay = 0.0f;
    float vegAttack = 0.0f, vegDecay = 0.0f, vegRelease = 0.0f, sweepCoeff = 0.0f, glideCoeff = 0.0f;
    float pitchOct = 0.0f, targetOct = 0.0f, logBaseOverRate = 0.0f;
    int filterKind = filter303;
    uint32_t tick = 0;
    bool megAttacking = false, vegAttacking = false, gateOpen = false, accentOn = false;
    bool sliding = false, square = false, dirty = true, moving = false, tuneMoved = true;
    bool noteGlide = false; // this slide is a note's glide (Mode: Notes)
    bool driving = false;   // Drive was on last sample (clipIn holds its input)
    bool clipIntegralValid = false;
    bool sharedLfoWave = true;
    // Warm LFO & applet slide state (only read when LFOs or applet slide are active).
    LfoClock lfoClock;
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
