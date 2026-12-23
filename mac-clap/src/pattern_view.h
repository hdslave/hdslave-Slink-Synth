#pragma once
#include <clap/clap.h>
#include <cstdint>
#include <cstring>

namespace slink
{
struct PatternView
{
    int32_t steps, current, seed, running;
    uint32_t gates, slides, accents;  // a bit a step
    int16_t pitch[32];                // each step's pitch CV, 1/128 semitone
    uint32_t mix;                     // a mutated pattern's number (0: a seed's own)...
    uint16_t mixCells[32];            // ...and the step cells its first edit saves (Tb3po::asEdits)
    bool operator== (const PatternView& o) const { return std::memcmp (this, &o, sizeof (*this)) == 0; }
};
static_assert (sizeof (PatternView) == 160, "no padding: compared and copied as bytes");


}
