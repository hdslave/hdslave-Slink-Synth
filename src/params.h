// The parameters: one table for the CLAP side (names, ranges, text) and the engine (what a knob means).
// Ids are fixed forever: a saved project keeps its values by id. New parameters take new ids.
#pragma once

#include "scales.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "lfo.h"

#ifndef SLINK_VERSION
#define SLINK_VERSION "0.9.33"
#endif

namespace slink
{
namespace ParamId
{
enum : uint32_t
{
    tuning = 0, cutoff, resonance, envMod, decay, accent, waveform, volume, glide,
    seedMode, seed, regen, density, scale, root, octave, steps, transpose, clockDiv, reset,
    mode, seedBack, swing, // 0.2.0
    gate, mutate, // 0.3.0
    drive, slideTime, accentDecay, filter, peakSpread, // 0.4.0
    pitchLfoAmount, pitchLfoSpeed, cutoffLfoAmount, cutoffLfoSpeed, // 0.5.5
    pitchLfoShape, cutoffLfoShape,
    accentFrom, // 0.9.33
    count
};
}

enum class Kind : uint8_t { continuous, integer, choice, button };
// How a value reads.
enum class Unit : uint8_t { semitones, cutoffHz, percent, decay, seedHex, signedInt, plainInt, choice, button, slideTime, octaves, lfoRate };

struct Param
{
    uint32_t id;
    const char* name;
    const char* module;
    float min, max, def;
    Kind kind;
    Unit unit;
    const char* const* choices; // for Kind::choice: max - min + 1 names
};

// --- What the knobs mean -----------------------------------------------------------------------------------------
// 0 V from the sequencer is C2 (65.4 Hz), the 303's low C; Tuning moves it a semitone or so either way, as the
// panel's does (here up to an octave).
constexpr float voiceBaseHz = 65.406391f;

// Filter: the 303's diode ladder; Twin Peak, two 4-pole low passes, the lower subtracted from the higher (the band
// between them, a resonant peak at each edge); 18 dB, three equal stages in a loop that rings into oscillation at the
// top of Resonance.
enum Filter : int { filter303 = 0, filterTwinPeak = 1, filter18dB = 2 };
inline const char* const filterChoices[] = { "Diode", "Twin Peak", "18 dB" };

// Cutoff: 7 octaves, exponential. Each filter is calibrated as the 303's service notes set the 303's: with Cutoff at
// its middle and Resonance full (Env Mod at 0), the resonant peak sits at 500 Hz. That fixes each filter's nominal
// frequency at the middle (its peak at full Resonance is this far above it: 1.161 for the diode ladder, 0.981 for Twin
// Peak's lower filter, 1.774 for three stages). The diode ladder then runs from 38 Hz to 4.9 kHz nominal: the top
// where it was before the calibration, more room at the bottom.
constexpr float cutoffOctaves = 7.0f;
constexpr float filterCenterHz[3] = { 430.5f, 509.6f, 281.8f };
inline float nominalHz (int filter, float k) { return filterCenterHz[filter] * std::exp2 ((k - 0.5f) * cutoffOctaves); }
// A Cutoff saved by 0.1 - 0.3 (state version 1): 5.3 octaves from 130 Hz, the diode ladder's nominal frequency. The
// knob that gives the same frequency now.
inline float cutoffFromVersion1 (float k) { return 0.5f + (std::log2 (130.0f / filterCenterHz[0]) + 5.3f * k) / cutoffOctaves; }

// Resonance: each filter's feedback at full turn. The diode ladder would ring on its own from about 18.4 and Twin
// Peak's 4-pole ladders from 4: full turn stops short of both. Three stages ring from 8: the top of the knob (from
// 86 %) self-oscillates.
constexpr float filterFeedback[3] = { 17.0f, 3.7f, 8.6f };
inline float feedbackOf (int filter, float resonance) { return std::sqrt (resonance) * filterFeedback[filter]; }

// Peak Spread (Twin Peak): the upper peak, this many octaves over the lower (Cutoff's).
constexpr float spreadLowest = 0.5f, spreadHighest = 4.0f;

// What Cutoff reads: the frequency you hear as the filter's edge, with Resonance as it is and Env Mod at 0. For the
// low passes, the top of the passband (3 dB under the response's highest point: with Resonance at 0 the diode
// ladder's is about a ninth of its nominal frequency, from about 10 % on close to its peak); for Twin Peak, the band's
// lower edge. Worked out from the filters' analog responses (frequencies over the nominal one).
inline float filterGain2AtRatio (int filter, float k, double spreadRatio, double w)
{
    if (filter == filter303)
    {
        // s = j*w -> s^4 + 7 s^3 + 15 s^2 + 10 s + 1 + k
        const double w2 = w * w;
        const double re = w2 * w2 - 15.0 * w2 + 1.0 + k;
        const double im = w * (10.0 - 7.0 * w2);
        return (float) (1.0 / (re * re + im * im));
    }
    if (filter == filter18dB)
    {
        // (1 + j*w)^3 + k = (1 - 3 w^2 + k) + j*w*(3 - w^2)
        const double w2 = w * w;
        const double re = 1.0 - 3.0 * w2 + k;
        const double im = w * (3.0 - w2);
        return (float) (1.0 / (re * re + im * im));
    }
    // Twin Peak: |1 / ((1 + s / r)^4 + k) - 1 / ((1 + s)^4 + k)|^2 = |z2 - z1|^2 / (|z1|^2 * |z2|^2)
    const double u = w / spreadRatio;
    const double u2 = u * u, om1 = 1.0 - u2;
    const double r1 = om1 * om1 - 4.0 * u2 + k, i1 = 4.0 * u * om1;
    const double w2 = w * w, om2 = 1.0 - w2;
    const double r2 = om2 * om2 - 4.0 * w2 + k, i2 = 4.0 * w * om2;
    const double dr = r2 - r1, di = i2 - i1;
    return (float) ((dr * dr + di * di) / ((r1 * r1 + i1 * i1) * (r2 * r2 + i2 * i2)));
}

inline float filterGain2 (int filter, float k, float spreadOctaves, double w)
{
    return filterGain2AtRatio (filter, k, filter == filterTwinPeak ? std::exp2 ((double) spreadOctaves) : 1.0, w);
}

inline float cutoffEdgeRatio (int filter, float resonance, float spreadOctaves)
{
    // The last answer, kept per thread (the screen asks for Cutoff's text several times a paint).
    thread_local struct { int filter = -1; float resonance = 0.0f, spread = 0.0f, ratio = 1.0f; } last;
    if (last.filter == filter && last.resonance == resonance && (filter != filterTwinPeak || last.spread == spreadOctaves))
        return last.ratio;
    const float k = feedbackOf (filter, resonance);
    constexpr int points = 480;
    constexpr double from = -2.5, to = 1.5; // log10 of the frequency over the nominal one
    static const auto frequency = [] {
        std::array<double, points> result {};
        for (int i = 0; i < points; ++i)
            result[i] = std::pow (10.0, from + (to - from) * i / (points - 1));
        return result;
    }();
    auto at = [] (int i) { return frequency[i]; };
    const double spreadRatio = filter == filterTwinPeak ? std::exp2 ((double) spreadOctaves) : 1.0;
    auto gainAt = [=] (double w) { return filterGain2AtRatio (filter, k, spreadRatio, w); };
    auto remember = [&] (float ratio) {
        last.filter = filter, last.resonance = resonance, last.spread = spreadOctaves, last.ratio = ratio;
        return ratio;
    };
    int top = 0;
    double best = -1.0;
    int i = 0;
    const int step = filter == filterTwinPeak ? -1 : 1; // the low passes' upper edge; the band's lower one
    if (filter == filter303 || filter == filter18dB)
    {
        // Denominator |D(jw)|^2 is strictly convex in w^2 for all k >= 0, so gain(w) is strictly unimodal.
        auto denomAt = [=] (double w) {
            const double w2 = w * w;
            if (filter == filter303)
            {
                const double re = w2 * w2 - 15.0 * w2 + 1.0 + k;
                const double im = w * (10.0 - 7.0 * w2);
                return re * re + im * im;
            }
            const double re = 1.0 - 3.0 * w2 + k;
            const double im = w * (3.0 - w2);
            return re * re + im * im;
        };
        const bool hasPeak = (filter == filter303) ? (k > 70.0f / 30.0f) : (k > 0.5f);
        if (hasPeak)
        {
            int lo = 0, hi = points - 1;
            while (lo < hi)
            {
                const int mid = (lo + hi) >> 1;
                if (denomAt (at (mid)) > denomAt (at (mid + 1))) lo = mid + 1;
                else hi = mid;
            }
            top = lo;
        }
        best = gainAt (at (top));
        const double half = best * 0.5;
        int lo = top, hi = points - 1;
        while (lo < hi)
        {
            const int mid = (lo + hi + 1) >> 1;
            if (gainAt (at (mid)) >= half) lo = mid;
            else hi = mid - 1;
        }
        i = lo;
    }
    else
    {
        // Twin Peak: gain(w) is strictly unimodal on (0, sqrt(spreadRatio)); binary-search peak and -3 dB lower edge.
        const double below = std::sqrt (spreadRatio);
        const double invSpread = 1.0 / spreadRatio;
        auto twinGainD = [=] (double w) {
            const double u = w * invSpread;
            const double u2 = u * u, om1 = 1.0 - u2;
            const double r1 = om1 * om1 - 4.0 * u2 + k, i1 = 4.0 * u * om1;
            const double w2 = w * w, om2 = 1.0 - w2;
            const double r2 = om2 * om2 - 4.0 * w2 + k, i2 = 4.0 * w * om2;
            const double dr = r2 - r1, di = i2 - i1;
            return (dr * dr + di * di) / ((r1 * r1 + i1 * i1) * (r2 * r2 + i2 * i2));
        };
        int lim = (int) ((0.5 * (double) spreadOctaves * 0.3010299956639812 - from) / (to - from) * (points - 1));
        if (lim < 0) lim = 0;
        if (lim >= points) lim = points - 1;
        while (lim + 1 < points && at (lim + 1) < below) ++lim;
        while (lim > 0 && at (lim) >= below) --lim;
        int lo = 0, hi = lim;
        while (lo < hi)
        {
            const int mid = (lo + hi) >> 1;
            if (twinGainD (at (mid)) < twinGainD (at (mid + 1))) lo = mid + 1;
            else hi = mid;
        }
        top = lo;
        best = (float) twinGainD (at (top));
        const double half = best * 0.5;
        lo = 0;
        hi = top;
        while (lo < hi)
        {
            const int mid = (lo + hi) >> 1;
            if ((float) twinGainD (at (mid)) >= half) hi = mid;
            else lo = mid + 1;
        }
        i = lo;
    }
    const double half = best * 0.5;
    if (i + step < 0 || i + step >= points)
        return remember ((float) at (i));
#if defined(SLINK_SP16) && defined(__arm__)
    // Geometric-mean bisection uses hardware vsqrt.f64 instead of 41 soft-float libm exp() calls.
    double insideW = at (i), outsideW = at (i + step);
    for (int n = 0; n < 40; ++n)
    {
        const double mid = std::sqrt (insideW * outsideW);
        (gainAt (mid) >= half ? insideW : outsideW) = mid;
    }
    return remember ((float) std::sqrt (insideW * outsideW));
#else
    double inside = std::log (at (i)), outside = std::log (at (i + step));
    for (int n = 0; n < 40; ++n)
    {
        const double mid = 0.5 * (inside + outside);
        (gainAt (std::exp (mid)) >= half ? inside : outside) = mid;
    }
    return remember ((float) std::exp (0.5 * (inside + outside)));
#endif
}

// The other values a parameter's text depends on: Cutoff reads by Filter, Resonance and Peak Spread.
struct TextContext
{
    float resonance = 0.6f, filter = 0.0f, spread = 1.5f;
};
inline float cutoffHz (float k, const TextContext& c)
{
    const int f = (int) c.filter;
    return nominalHz (f, k) * cutoffEdgeRatio (f, c.resonance, c.spread);
}
inline float cutoffKnob (float hz, const TextContext& c)
{
    const int f = (int) c.filter;
    return 0.5f + std::log2 (hz / (filterCenterHz[f] * cutoffEdgeRatio (f, c.resonance, c.spread))) / cutoffOctaves;
}

// Env Mod at full: the MEG opens the cutoff 4.5 octaves above a floor 1.3 octaves under the Cutoff knob.
constexpr float envModOctaves = 4.5f, envModFloorOctaves = 1.3f;

// Decay: the MEG's time to fall 40 dB, 200 ms to 2 s. Accent Decay is an accented step's, over the same range; its
// default, the shortest, is the 303's (whose accented steps always take it).
constexpr float decayShortest = 0.2f, decayLongest = 2.0f;
inline float decaySeconds (float k) { return decayShortest * std::pow (decayLongest / decayShortest, k); }
inline float decayKnob (float s) { return std::log (s / decayShortest) / std::log (decayLongest / decayShortest); }

// Slide Time: the 303 glide's time constant (Slide: 303, and a note's glide in Mode: Notes), 5 ms to 200 ms; it reads
// as the time to arrive (95 %, three time constants). The 303's own, 20 ms (there in 60 ms), is the default, and the
// default gives exactly that constant (the sound is the same to the bit as before the knob was added).
constexpr float glideSeconds = 0.020f;
constexpr float slideShortest = 0.005f, slideLongest = 0.200f;
constexpr float slideTimeDefault = 0.37581190f; // log (20 / 5) / log (200 / 5)
inline float slideSeconds (float k)
{
    return k == slideTimeDefault ? glideSeconds : slideShortest * std::pow (slideLongest / slideShortest, k);
}
inline float slideKnob (float s)
{
    if (std::fabs (s - glideSeconds) < 1.0e-6f) // the default, exactly (typed as "60 ms")
        return slideTimeDefault;
    return std::log (s / slideShortest) / std::log (slideLongest / slideShortest);
}

// Drive: after the VCA, a soft clipper driven up to +30 dB, its level made up so a turn changes the colour more than
// the loudness. 0 is no drive at all (the voice as before).
constexpr float driveOctaves = 5.0f;


// The module's update rate: TB-3PO's slide moves a step each tick of it.
constexpr double moduleTickRate = 1.0e6 / 60.0;

inline const char* const waveChoices[] = { "Saw", "Square" };
inline const char* const glideChoices[] = { "TB-3PO", "303" };
// Full-period seed succession for an explicit roll while transport resets are locked.
inline uint16_t nextPanelSeed(uint16_t seed) { return uint16_t(25173u * seed + 13849u); }
inline const char* const seedModeChoices[] = { "Random", "Locked" };
inline const char* const modeChoices[] = { "Sequence", "Notes" };
// A step pad hit at this velocity or louder is accented (as 303-style synths read MIDI). In Mode: Notes the velocity is
// Accent From's. It was this one before that parameter, so a project from before it keeps its accents (stateLoad).
constexpr int fixedAccentVelocity = 100;
inline bool accents (float velocity, float from) { return velocity >= from / 127.0f - 1.0e-6f; }
// DriftOS plays a step nobody gave a velocity at 100, and an accent has a decay of its own: from 100, a line without
// velocities is all accents and Decay does nothing. A new Slink on SP-16 accents from just above it.
#ifdef SLINK_SP16
constexpr float accentFromDefault = fixedAccentVelocity + 1;
#else
constexpr float accentFromDefault = fixedAccentVelocity;
#endif
// 0 V is C2: in Mode: Notes, MIDI note 36 (C2) plays the pitch the sequencer's 0 V does.
constexpr int noteAtZeroVolts = 36;
// Mode: Sequence: the step pads.
//   hdslaveOS (the drum map in slink.cpp: pads A01 - A16 send 36 - 51 whatever the track's octave, key or scale, and
//   - / + move the bank, B = 52 - 67, C = 68 - 83, D = 84 - 99): every key is a pad. Its slot, (key - 36) mod 16,
//   is the step it plays (steps 1 - 16), and its bank, floor ((key - 36) / 16) held to -2 .. +3, an octave up or down
//   a bank (padOf): A - D are 0, +1, +2, +3 octaves. No key transposes: the Transpose knob does. Steps 17 - 32 are the
//   sequencer's alone. Mode: Notes is not touched by this: every key plays its own pitch (52 plays 52).
//   SP-16 (a track's pitch 0 is 60): notes 60 .. 60 + max (16, Steps) - 1 play steps 1 .. (its panel auditions any of
//   the 32 steps so), any other key transposes the pattern by its distance from 60 while it is held, and Mode: Notes is
//   chromatic.
#ifdef SLINK_SP16
constexpr int firstStepPad = 60;
constexpr bool padBanks = false;
#else
constexpr int firstStepPad = 36;
constexpr bool padBanks = true;
#endif
constexpr int stepPads = 16;
// A key under the bank rule: the pad's slot (0 - 15) and its bank's shift in semitones (-24 .. +36).
struct PadKey
{
    int slot, shift;
};
inline PadKey padOf (int key)
{
    const int from = key - firstStepPad;
    const int bank = from >= 0 ? from / stepPads : -((-from + stepPads - 1) / stepPads);
    return { from - bank * stepPads, 12 * std::clamp (bank, -2, 3) };
}
// Pitch bend's range, and how far the mod wheel at its top opens the cutoff.
constexpr float bendSemitones = 2.0f, modWheelOctaves = 3.0f;
inline const char* const rootChoices[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
inline const char* const resetChoices[] = { "Play", "1 Bar", "2 Bars", "4 Bars", "8 Bars", "Off" };
constexpr int resetBars[] = { 0, 1, 2, 4, 8, 0 };
// The clock: a step is this many quarter notes at the host's tempo.
inline const char* const clockDivChoices[] = { "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T", "1/64" };
constexpr double clockDivBeats[] = { 2.0, 1.0, 2.0 / 3.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125, 1.0 / 12.0, 0.0625 };
static_assert (sizeof (clockDivBeats) / sizeof (clockDivBeats[0]) == sizeof (clockDivChoices) / sizeof (clockDivChoices[0]), "a length a choice");

using P = Param;
#define CONT(id, name, module, lo, hi, def, unit) P { ParamId::id, name, module, lo, hi, def, Kind::continuous, Unit::unit, nullptr }
#define INT(id, name, module, lo, hi, def, unit) P { ParamId::id, name, module, lo, hi, def, Kind::integer, Unit::unit, nullptr }
#define CHOICE(id, name, module, list, def) P { ParamId::id, name, module, 0.0f, (float) (sizeof (list) / sizeof (list[0]) - 1), def, Kind::choice, Unit::choice, list }
#define BUTTON(id, name, module) P { ParamId::id, name, module, 0.0f, 1.0f, 0.0f, Kind::button, Unit::button, nullptr }

// In the order a host lists them, three to a page as Melodee's Edit page shows them (when the plug-in's own page is not
// there): the 303's panel and what 0.4 added to it (Tuning, Cutoff, Resonance; Env Mod, Decay, Accent; Waveform,
// Volume, Drive; Filter, Peak Spread, Accent Decay; the slide, its time and what plays the voice), then TB-3PO's
// settings (the seed; Seed Back, Mutate, density; scale, root, octave; length, gate, transpose) and the clock.
inline constexpr Param paramTable[] = {
    CONT (tuning, "Tuning", "Voice", -12.0f, 12.0f, 0.0f, semitones),
    CONT (cutoff, "Cutoff", "Voice", 0.0f, 1.0f, 0.518f, cutoffHz),
    CONT (resonance, "Resonance", "Voice", 0.0f, 1.0f, 0.6f, percent),
    CONT (envMod, "Env Mod", "Voice", 0.0f, 1.0f, 0.5f, percent),
    CONT (decay, "Decay", "Voice", 0.0f, 1.0f, 0.35f, decay),
    CONT (accent, "Accent", "Voice", 0.0f, 1.0f, 0.6f, percent),
    CHOICE (waveform, "Waveform", "Voice", waveChoices, 0.0f),
    CONT (volume, "Volume", "Voice", 0.0f, 1.0f, 0.75f, percent),
    CONT (drive, "Drive", "Voice", 0.0f, 1.0f, 0.0f, percent),
    CHOICE (filter, "Filter", "Voice", filterChoices, 0.0f),
    CONT (peakSpread, "Peak Spread", "Voice", spreadLowest, spreadHighest, 1.5f, octaves),
    CONT (accentDecay, "Accent Decay", "Voice", 0.0f, 1.0f, 0.0f, decay),
    CHOICE (glide, "Slide", "Voice", glideChoices, 0.0f),
    CONT (slideTime, "Slide Time", "Voice", 0.0f, 1.0f, slideTimeDefault, slideTime),
    CHOICE (mode, "Mode", "Sequencer", modeChoices, 0.0f),
    CHOICE (seedMode, "Seed Mode", "Sequencer", seedModeChoices, 1.0f),
    INT (seed, "Seed", "Sequencer", 0.0f, 65535.0f, 12345.0f, seedHex),
    BUTTON (regen, "Regen", "Sequencer"),
    BUTTON (seedBack, "Seed Back", "Sequencer"),
    CONT (mutate, "Mutate", "Sequencer", 0.0f, 1.0f, 0.0f, percent),
    INT (density, "Density", "Sequencer", -7.0f, 7.0f, 5.0f, signedInt),
    P { ParamId::scale, "Scale", "Sequencer", 0.0f, (float) (scaleCount - 1), (float) appletDefaultScale, Kind::choice, Unit::choice, scaleNames },
    CHOICE (root, "Root", "Sequencer", rootChoices, 0.0f),
    INT (octave, "Octave", "Sequencer", -3.0f, 3.0f, 0.0f, signedInt),
    INT (steps, "Steps", "Sequencer", 1.0f, 32.0f, 16.0f, plainInt),
    CONT (gate, "Gate", "Sequencer", 0.1f, 0.95f, 0.5f, percent),
    INT (transpose, "Transpose", "Sequencer", -36.0f, 36.0f, 0.0f, signedInt),
    CHOICE (clockDiv, "Clock Div", "Clock", clockDivChoices, 5.0f),
    CONT (swing, "Swing", "Clock", 0.5f, 0.75f, 0.5f, percent),
    CHOICE (reset, "Reset", "Clock", resetChoices, 0.0f),
    CONT (pitchLfoAmount, "Pitch LFO Amount", "Tone", 0.0f, 1.0f, 0.0f, percent),
    CONT (pitchLfoSpeed, "Pitch LFO Speed", "Tone", lfoMinRate, lfoMaxRate, lfoDefaultRate, lfoRate),
    CONT (cutoffLfoAmount, "Cutoff LFO Amt", "Voice", 0.0f, 1.0f, 0.0f, percent),
    CONT (cutoffLfoSpeed, "Cutoff LFO Speed", "Voice", lfoMinRate, lfoMaxRate, lfoDefaultRate, lfoRate),
    CHOICE (pitchLfoShape, "Pitch LFO Shape", "Tone", lfoShapeNames, 0.0f),
    CHOICE (cutoffLfoShape, "Cutoff LFO Shape", "Voice", lfoShapeNames, 0.0f),
    INT (accentFrom, "Accent From", "Voice", 1.0f, 127.0f, accentFromDefault, plainInt),
};
#undef CONT
#undef INT
#undef CHOICE
#undef BUTTON

constexpr uint32_t paramCount = sizeof (paramTable) / sizeof (paramTable[0]);
static_assert (paramCount == ParamId::count, "every id has one row");

struct IndexOfId
{
    int16_t row[ParamId::count];
    constexpr IndexOfId() : row()
    {
        for (uint32_t i = 0; i < ParamId::count; ++i)
            row[i] = -1;
        for (uint32_t i = 0; i < paramCount; ++i)
            row[paramTable[i].id] = (int16_t) i;
    }
};
inline constexpr IndexOfId indexOfId {};
inline int paramIndex (uint32_t id) { return id < ParamId::count ? indexOfId.row[id] : -1; }

inline float clampParam (const Param& p, float v)
{
    if (! (v >= p.min)) v = p.min; // NaN too
    if (v > p.max) v = p.max;
    return p.kind == Kind::continuous ? v : std::round (v);
}

#ifdef SLINK_SP16
namespace fmt
{
inline void writeText (char* dst, uint32_t size, const char* src)
{
    if (size == 0) return;
    uint32_t i = 0;
    while (i + 1 < size && src[i] != '\0')
    {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

inline char* appendUint (char* out, char* end, uint32_t v)
{
    char tmp[12];
    int n = 0;
    do { tmp[n++] = (char) ('0' + (v % 10u)); v /= 10u; } while (v != 0u);
    while (n > 0 && out < end) *out++ = tmp[--n];
    return out;
}

inline char* appendLiteral (char* out, char* end, const char* s)
{
    while (*s && out < end) *out++ = *s++;
    return out;
}

inline void writeInt (char* dst, uint32_t size, int v, bool plusSign, const char* suffix = "")
{
    if (size == 0) return;
    char* out = dst;
    char* const end = dst + size - 1;
    uint32_t mag;
    if (v < 0)
    {
        if (out < end) *out++ = '-';
        mag = 0u - (uint32_t) v;
    }
    else
    {
        if (plusSign && out < end) *out++ = '+';
        mag = (uint32_t) v;
    }
    out = appendUint (out, end, mag);
    out = appendLiteral (out, end, suffix);
    *out = '\0';
}

[[gnu::noinline, gnu::noclone]] inline void writeFixed (char* dst, uint32_t size, double val, int decimals, bool plusSign, const char* suffix)
{
    if (size == 0) return;
    char* out = dst;
    char* const end = dst + size - 1;
    const bool neg = std::signbit (val);
    if (neg)
    {
        if (out < end) *out++ = '-';
    }
    else if (plusSign && out < end)
    {
        *out++ = '+';
    }
    const double absVal = std::fabs (val);
    const double scale = decimals == 0 ? 1.0 : decimals == 2 ? 100.0 : 1000.0;
    // Match glibc snprintf's round-half-to-even (under default RN mode).
    const uint32_t scaled = (uint32_t) std::llrint (absVal * scale);
    if (decimals == 0)
    {
        out = appendUint (out, end, scaled);
    }
    else if (decimals == 2)
    {
        const uint32_t whole = scaled / 100u;
        const uint32_t frac = scaled - whole * 100u;
        out = appendUint (out, end, whole);
        if (out < end) *out++ = '.';
        if (out < end) *out++ = (char) ('0' + (frac / 10u));
        if (out < end) *out++ = (char) ('0' + (frac % 10u));
    }
    else
    {
        const uint32_t whole = scaled / 1000u;
        const uint32_t frac = scaled - whole * 1000u;
        out = appendUint (out, end, whole);
        if (out < end) *out++ = '.';
        if (out < end) *out++ = (char) ('0' + (frac / 100u));
        const uint32_t rem = frac % 100u;
        if (out < end) *out++ = (char) ('0' + (rem / 10u));
        if (out < end) *out++ = (char) ('0' + (rem % 10u));
    }
    out = appendLiteral (out, end, suffix);
    *out = '\0';
}

inline void writeHex4 (char* dst, uint32_t size, unsigned v)
{
    if (size == 0) return;
    static constexpr char hex[] = "0123456789abcdef";
    char* out = dst;
    char* const end = dst + size - 1;
    for (int shift = 12; shift >= 0 && out < end; shift -= 4)
        *out++ = hex[(v >> shift) & 15u];
    *out = '\0';
}
} // namespace fmt
#endif

inline void formatParam (const Param& p, float v, char* text, uint32_t size, const TextContext& context = {})
{
    v = clampParam (p, v);
#ifdef SLINK_SP16
    switch (p.unit)
    {
        case Unit::semitones: fmt::writeFixed (text, size, (double) v, 2, true, " st"); break;
        case Unit::cutoffHz:
        {
            const float hz = cutoffHz (v, context);
            if (hz < 1000.0f) fmt::writeFixed (text, size, (double) hz, 0, false, " Hz");
            else fmt::writeFixed (text, size, (double) (hz / 1000.0f), 2, false, " kHz");
            break;
        }
        case Unit::percent: fmt::writeFixed (text, size, (double) (v * 100.0f), 0, false, " %"); break;
        case Unit::decay:
        {
            const float s = decaySeconds (v);
            if (s < 1.0f) fmt::writeFixed (text, size, (double) (s * 1000.0f), 0, false, " ms");
            else fmt::writeFixed (text, size, (double) s, 2, false, " s");
            break;
        }
        case Unit::lfoRate:
            if (const auto* detent = lfoDetent (v))
                fmt::writeText (text, size, detent->label);
            else
                fmt::writeFixed (text, size, 1.0 / (double) v, 3, false, " beat");
            break;
        case Unit::octaves: fmt::writeFixed (text, size, (double) v, 2, false, " oct"); break;
        case Unit::slideTime: fmt::writeFixed (text, size, (double) (slideSeconds (v) * 3000.0f), 0, false, " ms"); break;
        case Unit::seedHex: fmt::writeHex4 (text, size, (unsigned) v); break;
        case Unit::signedInt: fmt::writeInt (text, size, (int) v, true); break;
        case Unit::plainInt: fmt::writeInt (text, size, (int) v, false); break;
        case Unit::choice: fmt::writeText (text, size, p.choices[(int) v]); break;
        case Unit::button: fmt::writeText (text, size, v >= 0.5f ? "Pressed" : "Press"); break;
    }
#else
    switch (p.unit)
    {
        case Unit::semitones: std::snprintf (text, size, "%+.2f st", v); break;
        case Unit::cutoffHz:
        {
            const float hz = cutoffHz (v, context);
            if (hz < 1000.0f) std::snprintf (text, size, "%.0f Hz", hz);
            else std::snprintf (text, size, "%.2f kHz", hz / 1000.0f);
            break;
        }
        case Unit::percent: std::snprintf (text, size, "%.0f %%", v * 100.0f); break;
        case Unit::decay:
        {
            const float s = decaySeconds (v);
            if (s < 1.0f) std::snprintf (text, size, "%.0f ms", s * 1000.0f);
            else std::snprintf (text, size, "%.2f s", s);
            break;
        }
        case Unit::lfoRate:
            if (const auto* detent = lfoDetent (v))
                std::snprintf (text, size, "%s", detent->label);
            else
                std::snprintf (text, size, "%.3f beat", 1.0 / v);
            break;
        case Unit::octaves: std::snprintf (text, size, "%.2f oct", v); break;
        case Unit::slideTime: std::snprintf (text, size, "%.0f ms", slideSeconds (v) * 3000.0f); break; // the time to arrive
        case Unit::seedHex: std::snprintf (text, size, "%04x", (unsigned) v); break; // as the module shows it
        case Unit::signedInt: std::snprintf (text, size, "%+d", (int) v); break;
        case Unit::plainInt: std::snprintf (text, size, "%d", (int) v); break;
        case Unit::choice: std::snprintf (text, size, "%s", p.choices[(int) v]); break;
        case Unit::button: std::snprintf (text, size, "%s", v >= 0.5f ? "Pressed" : "Press"); break;
    }
#endif
}

// Reads text as formatParam writes it (units optional); a choice by its name or its number; the seed in hex.
inline bool parseParam (const Param& p, const char* text, float& v, const TextContext& context = {})
{
    if (p.kind == Kind::choice)
    {
        if (p.id == ParamId::scale)
        {
            if (strcasecmp (text, "6-ED2") == 0) return v = float (scaleFromVersion2 (87)), true;
            if (strcasecmp (text, "Bohlen-Pierce =") == 0) return v = float (scaleFromVersion2 (115)), true;
            if (strcasecmp (text, "Melodic Minor (Asc)") == 0) return v = float (ascendingMelodicMinorScale), true;
        }
        const int n = (int) (p.max - p.min) + 1;
        for (int i = 0; i < n; ++i)
            if (strcasecmp (text, p.choices[i]) == 0)
                return v = (float) i, true;
    }
    // Hosts can still enter the two earlier labels for the same slide values.
    if (p.id == ParamId::glide)
    {
        if (strcasecmp (text, "Tick") == 0) return v = 0.f, true;
        if (strcasecmp (text, "Glide") == 0) return v = 1.f, true;
    }
    if (p.kind == Kind::button)
    {
        v = (strcasecmp (text, "Pressed") == 0 || std::atof (text) >= 0.5) ? 1.0f : 0.0f;
        return true;
    }
    char* end = nullptr;
    if (p.unit == Unit::seedHex)
    {
        const unsigned long x = std::strtoul (text, &end, 16);
        if (end == text)
            return false;
        v = clampParam (p, (float) x);
        return true;
    }
    const double x = std::strtod (text, &end);
    if (end == text || ! std::isfinite (x))
        return false;
    while (*end == ' ')
        ++end;
    if (p.id == ParamId::scale && *end != '\0')
        return false;
    if (p.unit == Unit::lfoRate)
    {
        double beats = x;
        if (*end == '/')
        {
            const char* start = end + 1;
            const double divisor = std::strtod (start, &end);
            if (end == start || !(divisor > 0.0) || !std::isfinite (divisor))
                return false;
            beats /= divisor;
            while (*end == ' ')
                ++end;
        }
        if (!(beats > 0.0) || (*end != '\0' && strcasecmp (end, "beat") && strcasecmp (end, "beats")))
            return false;
        v = clampParam (p, (float) (1.0 / beats));
        return true;
    }
    const bool kilo = (*end == 'k' || *end == 'K');
    const bool milli = (end[0] == 'm' && end[1] == 's');
    switch (p.unit)
    {
        case Unit::cutoffHz: v = cutoffKnob ((float) (kilo ? x * 1000.0 : x), context); break;
        case Unit::decay: v = decayKnob ((float) (milli ? x / 1000.0 : x)); break;
        case Unit::slideTime: v = slideKnob ((float) (milli ? x / 1000.0 : x) / 3.0f); break;
        case Unit::percent: v = (float) (x / 100.0); break;
        default: v = (float) x; break;
    }
    v = clampParam (p, v);
    return true;
}
} // namespace slink
