// Additional anti-aliasing at the ladder input for driven bass notes.
#pragma once

#include <algorithm>
#include <cmath>

namespace slink
{
inline float softClip (float x);

struct LadderEdge
{
    // The two polyBLEP samples straddling a jump have opposite signs and
    // complementary weights. Zero everywhere else. dt is in cycles per sample.
    float side, dt;

    // Preserve the 18 dB ladder's free-running oscillation. Even a very
    // small correction can change its phase once feedback reaches 8.
    static float belowOscillation (float k)
    {
        return std::clamp (2.0f * (8.0f - k), 0.0f, 1.0f);
    }

    [[gnu::noinline]] float clip (float x, float amplitude, float g, float rate, float wet) const
    {
        const float y = softClip (x);
        // Fade over one octave in pitch and ladder bandwidth. Use the current
        // coefficient as a low-frequency estimate, including modulation
        // and treating the two Twin Peak ladders independently.
        const float pitch = dt * rate;
        const float bandwidth = g * rate * (1.0f / 3.14159265f);
        if (wet == 0.0f || pitch >= 280.0f || bandwidth >= 1100.0f)
            return y;
        const float mix = wet * std::min (1.0f, 2.0f - pitch / 140.0f)
                              * std::min (1.0f, 2.0f - bandwidth / 550.0f);

        // Clipping a smoothed step makes its area depend on where the edge
        // lands between samples. That periodic error folds back into the bass.
        // Hold feedback fixed locally. Reconstruct the opposite sample of the
        // step, whose distance from the jump is w instead of 1-w.
        const float w = std::fabs (side), t = 1.0f - w;
        const float a = std::copysign (amplitude, side);
        const float b = x - a * (1.0f - w * w);
        const float pair = y + softClip (b - a * (1.0f - t * t));

        // Preserve the phase-averaged area, plus the linear change in time
        // spent on either side. At the boundary and midpoint the two squared
        // step heights sum to 1 and 9/8. Weights 7/15 and 8/15 give the exact
        // mean 16/15 for a cubic clip, and sample the flat shoulders too.
        const float hi = softClip (b + a), lo = softClip (b - a);
        const float boundary = softClip (b) + 0.5f * (hi + lo);
        const float middle = softClip (b + 0.75f * a) + softClip (b - 0.75f * a);
        const float mean = (7.0f * boundary + 8.0f * middle) * (1.0f / 15.0f);
        const float target = mean + (0.5f - w) * (hi - lo);
        return y + mix * w * (target - pair);
    }
};

// The polyBLEP residual of a unit step at phase 0, for phase t (cycles) at dt a sample: nonzero only within a sample
// either side of the edge.
inline float polyBlep (float t, float dt, float direction, LadderEdge& edge)
{
    if (t < dt)
    {
        const float x = t / dt;
        edge = { direction * (1.0f - x), dt };
        return x + x - x * x - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        const float x = (t - 1.0f) / dt;
        edge = { -direction * (1.0f + x), dt };
        return x * x + x + x + 1.0f;
    }
    return 0.0f;
}
} // namespace slink
