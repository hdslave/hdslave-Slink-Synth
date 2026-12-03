// Shared by the MPC and desktop builds. The knob runs from 1/4 to 8 cycles per beat.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace tbmpc
{
constexpr float lfoMinRate = 0.25f, lfoMaxRate = 8.0f, lfoDefaultRate = 1.0f;
constexpr float pitchLfoOctaves = 2.0f / 12.0f, cutoffLfoOctaves = 3.0f;

struct LfoDetent { double cyclesPerBeat; const char* label; };
inline constexpr LfoDetent lfoDetents[] = { { 1.0, "1/1" }, { 4.0 / 3.0, "3/4" }, { 2.0, "1/2" }, { 3.0, "1/3" } };

inline const LfoDetent* lfoDetent (float rate)
{
    // A half-step either side on the MPC's 7-bit pots. Keep the raw knob value so fine adjustments can cross the detent.
    constexpr double radius = (lfoMaxRate - lfoMinRate) / (2.0 * 127.0);
    for (const auto& d : lfoDetents)
        if (std::fabs (rate - d.cyclesPerBeat) <= radius)
            return &d;
    return nullptr;
}

class LfoClock
{
public:
    double beatAt (uint64_t frame) const { return beat + (double) (frame - anchor) * step; }

    void set (uint64_t frame, double beatsPerFrame, bool locate, double songBeat)
    {
        if (locate || step != beatsPerFrame)
        {
            beat = locate ? songBeat : beatAt (frame);
            anchor = frame;
            step = beatsPerFrame;
        }
    }

private:
    uint64_t anchor = 0;
    double beat = 0.0, step = 0.0;
};

class SineLfo
{
public:
    void sync() { phase = beat = 0.0; }

    void setRate (float rate, double at)
    {
        const auto* detent = lfoDetent (rate);
        const double next = detent ? detent->cyclesPerBeat : rate;
        if (next != cycles)
        {
            phase = phaseAt (at);
            phase -= std::floor (phase);
            beat = at;
            cycles = next;
        }
    }

    float valueAt (double at) const { return sineValue (phaseAt (at)); }

protected:
    static float sineValue (double p)
    {
        const float cycle = (float) (p - std::floor (p + 0.5));
        const float half = std::fabs (cycle);
        // Fold onto [-pi/2, pi/2]. The ninth-order sine is within 4e-6 there.
        // The desktop build compares directly: on x64 Windows std::fmin is a library call in this loop.
        const float span = 0.5f - half;
#if defined(SLINK_DESKTOP)
        const float folded = half < span ? half : span;
#else
        const float folded = std::fmin (half, span);
#endif
        const float x = 6.283185307179586f * std::copysign (folded, cycle);
        const float x2 = x * x;
        return x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f + x2 / 362880.0f))));
    }

    double phaseAt (double at) const { return phase + (at - beat) * cycles; }

    double phase = 0.0, beat = 0.0, cycles = lfoDefaultRate;
};
enum class LfoShape : uint8_t { sine, triangle, square, rampUp, rampDown, count };
inline constexpr const char* lfoShapeNames[] = { "Sine", "Triangle", "Square", "Ramp Up", "Ramp Down" };
static_assert (sizeof (lfoShapeNames) / sizeof (lfoShapeNames[0]) == unsigned (LfoShape::count));

class ToneLfo : public SineLfo
{
public:
    void setShape (LfoShape next) { shape = next; }

    // Sharing the pitch result is safe only if the filter LFO has the identical phase history.
    bool sameWave (const ToneLfo& other) const
    {
        return shape == other.shape && std::memcmp (&phase, &other.phase, sizeof (phase)) == 0
            && std::memcmp (&beat, &other.beat, sizeof (beat)) == 0
            && std::memcmp (&cycles, &other.cycles, sizeof (cycles)) == 0;
    }

    static float waveValue (double phase, LfoShape shape)
    {
        if (shape == LfoShape::sine)
            return sineValue (phase);
        const float cycle = (float) (phase - std::floor (phase));
        switch (shape)
        {
            case LfoShape::triangle:
                if (cycle < 0.25f) return 4.0f * cycle;
                if (cycle < 0.75f) return 2.0f - 4.0f * cycle;
                return 4.0f * cycle - 4.0f;
            case LfoShape::square: return cycle < 0.5f ? 1.0f : -1.0f;
            case LfoShape::rampUp: return 2.0f * cycle - 1.0f;
            case LfoShape::rampDown: return 1.0f - 2.0f * cycle;
            default: return sineValue (phase);
        }
    }

    float valueAt (double at) const { return waveValue (phaseAt (at), shape); }

private:
    LfoShape shape = LfoShape::sine;
};
} // namespace tbmpc
