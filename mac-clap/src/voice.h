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
// only while it slides or the tuning moves. With the VCA shut: the envelopes only, then nothing.
// The knobs are eased every 8 samples.
#pragma once

#include "../../src/ladder_edge.h"
#include "params.h"
#include "tb3po.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace slink
{
// 2^x to about 3e-6 relative, for x within +-30.
inline float exp2Fast (float x)
{
    const float xi = std::rint (x), f = x - xi;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    const int32_t bits = ((int32_t) xi + 127) << 23;
    float scale;
    std::memcpy (&scale, &bits, sizeof (scale));
    return p * scale;
}

// Ordinary compares. std::fmin and std::fmax are library calls on x64 Windows, inside the sample loop.
inline float higher (float x, float lo) { return x > lo ? x : lo; }
inline float lower (float x, float hi) { return x < hi ? x : hi; }
inline float clampf (float x, float lo, float hi) { return lower (higher (x, lo), hi); }

// A cubic soft clip: x - 4/27 x^3 up to +-1.5, where it reaches +-1 with a flat slope, then +-1. No division.
inline float softClip (float x)
{
    x = clampf (x, -1.5f, 1.5f);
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
            lfo.setShape (static_cast<LfoShape> (v));
            sharedLfoWave = pitchLfo.sameWave (cutoffLfo);
        }
        else
        {
            dirty = true;
            dirtyKnobs |= uint64_t {1} << id;
        }
    }

    void syncLfos (uint64_t frame, double beatsPerFrame, bool locate, double beat)
    {
        lfoClock.set (frame, beatsPerFrame, locate, beat);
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

    float filterEnvelopeLevel() const { return meg; }
    bool silent() const { return ! gateOpen && veg == 0.0f; }

    // A restored state starts at its saved knob positions. A sequenced slide keeps its timing.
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
            std::memset (left + i, 0, sizeof (float) * n);
            if (right)
                std::memset (right + i, 0, sizeof (float) * n);
            tick += n;
            return;
        }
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
    void slideToFrame()
    {
        const int64_t ticks = 1 + (int64_t) ((double) slideFrames * ticksPerFrame);
        const int32_t cv = Tb3po::slideAfter (slideStartCv, slideEndCv, ticks);
        pitchOct = (float) cv * (1.0f / 1536.0f);
        if (cv == slideEndCv)
            sliding = false;
    }

    // --- The knobs ---
    enum Smoothed { tune, cutBase, envDepth, reso, makeup, gain, accentAmount, drivePre, drivePost, driveWet, spreadMul, pitchDepth, cutoffDepth, smoothed };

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
            target[driveWet] = lower (driveKnob * 8.0f, 1.0f);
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
            // The running maximum starts at +0. An unordered input leaves it unchanged.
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

    [[gnu::always_inline]] float sample (uint64_t frame)
    {
        // Pitch: the slide, then the oscillator's increment (worked out only when the pitch or the tuning moves).
        slide();
        if (tuneMoved)
        {
            dt = lower (exp2Fast (logBaseOverRate + pitchOct + smooth[tune]), 0.45f);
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
            oscDt = lower (exp2Fast (logBaseOverRate + pitchOct + smooth[tune] + bendOctaves), 0.45f);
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
        const float x = clampf (angle, minAngle, maxAngle);
        const float x2 = x * x;
        const float g = x * (1.0f + x2 * (0.33333333f + x2 * (0.13333333f + x2 * 0.05396825f)));
        // Dispatch outside the equal-stage ladders so the compiler can still fuse
        // their ordinary feedback and state updates in the original order.
        // g / (1 + g) * rate below the upper fade limit, without a division.
        constexpr float limit = 1100.0f * (float) M_PI;
        const bool correcting = edge.side != 0.0f && smooth[driveWet] > 0.0f
                             && edge.dt * rate < 280.0f && g * (rate - limit) < limit;
        float y4;
        if (filterKind == filter303)
            y4 = diodeLadder (edge, osc, g);
        else if (filterKind == filter18dB)
            y4 = correcting && smooth[reso] < 8.0f
                ? threeStages (&edge, osc, g, smooth[reso])
                : threeStages (nullptr, osc, g, smooth[reso]);
        else
        {
            // The lower ladder stops half an octave under the upper's top, so the band never closes up there (the
            // two at the same clamp would cancel).
            const float lower = clampf (angle, minAngle, maxAngle * 0.70710678f);
            y4 = correcting
                ? twinPeak (&edge, osc, tanOf (lower), tanOf (clampf (angle * smooth[spreadMul], minAngle, maxAngle)), smooth[reso])
                : twinPeak (nullptr, osc, tanOf (lower), tanOf (clampf (angle * smooth[spreadMul], minAngle, maxAngle)), smooth[reso]);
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
        const float a4 = s4 * iq1, a3 = n3 * iq2, a2 = n2 * iq3, a1 = n1 * iq4;
        const float b4 = g * iq1, b3 = g * q1 * iq2, b2 = g * q2 * iq3, b1 = g * q3 * iq4;
        const float S = a4 + b4 * (a3 + b3 * (a2 + b2 * a1));
        // The feedback, then the input stage's soft clip.
        const float x = (osc * inputDrive - k * S) * q4 * iqk;
        const float u = edge.side == 0.0f ? softClip (x)
            : edge.clip (x, inputDrive * (q4 * iqk), g, rate, smooth[driveWet]);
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
    [[gnu::always_inline]] float threeStages (const LadderEdge* edge, float osc, float g, float k)
    {
        const float in = osc * inputDrive;
        const float a = 1.0f + g, a3 = a * a * a, D = a3 + k * g * g * g;
        const float inv = 1.0f / (a * D), ia = inv * D, G = g * ia;
        const float S = G * (G * s1 * ia + s2 * ia) + s3 * ia;
        const float x = (in - k * S) * a3 * a * inv;
        const float u = edge == nullptr ? softClip (x)
            : edge->clip (x, inputDrive * (a3 * a * inv), G, rate, smooth[driveWet] * LadderEdge::belowOscillation (k));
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
    [[gnu::always_inline]] float twinPeak (const LadderEdge* edge, float osc, float gL, float gH, float k)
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
    [[gnu::always_inline]] float ladder4 (const LadderEdge* edge, float in, float g, float k, float ia, float norm, float& r1, float& r2, float& r3, float& r4)
    {
        const float G = g * ia;
        const float S = G * (G * (G * r1 * ia + r2 * ia) + r3 * ia) + r4 * ia;
        const float x = (in - k * S) * norm;
        const float u = edge == nullptr ? softClip (x)
            : edge->clip (x, inputDrive * norm, G, rate, smooth[driveWet]);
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

    float rate = 48000.0f, logPiOverRate = 0.0f, logBaseOverRate = 0.0f;
    const float centreLog2[3] = { std::log2 (filterCenterHz[0]), std::log2 (filterCenterHz[1]), std::log2 (filterCenterHz[2]) };
    float knob[ParamId::count] {};
    float target[smoothed] {}, smooth[smoothed] {};
    LfoClock lfoClock;
    ToneLfo pitchLfo, cutoffLfo;
    float phase = 0.0f, dt = 0.0f;
    float s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, s4 = 0.0f, t1 = 0.0f, t2 = 0.0f, t3 = 0.0f, t4 = 0.0f;
    int filterKind = filter303;
    float meg = 0.0f, veg = 0.0f, sweep = 0.0f, clipIn = 0.0f;
    float megAttack = 0.0f, megDecay = 0.0f, decayKnob = 0.0f, accentDecay = 0.0f;
    float vegAttack = 0.0f, vegDecay = 0.0f, vegRelease = 0.0f, sweepCoeff = 0.0f, glideCoeff = 0.0f;
    float pitchOct = 0.0f, targetOct = 0.0f, bend = 0.0f, modWheel = 0.0f;
    double ticksPerFrame = 0.0;
    int32_t slideStartCv = 0, slideEndCv = 0;
    int64_t slideFrames = 0;
    uint32_t tick = 0;
    bool megAttacking = false, vegAttacking = false, gateOpen = false, accentOn = false;
    bool sliding = false, square = false, dirty = true, moving = false, tuneMoved = true;
    bool noteGlide = false; // this slide is a note's glide (Mode: Notes)
    bool filterClean = true;
    bool driving = false;   // Drive was on last sample (clipIn holds its input)
    static_assert (ParamId::count <= 64, "one dirty bit per parameter");
    uint64_t dirtyKnobs = ~uint64_t {0};
    float lastClipIntegral = 0.0f;
    bool clipIntegralValid = false;
    bool sharedLfoWave = true;
};
} // namespace slink
