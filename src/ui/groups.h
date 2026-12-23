// Parameter order and hardware labels for the MPC pages.
#pragma once
#include "../params.h"
#include "page.h"
#include <iterator>

namespace slink::layout
{
inline constexpr hdui::Field performance[] = {
    { ParamId::cutoff, "CUTOFF" }, { ParamId::resonance, "RESONANCE" }, { ParamId::envMod, "ENV MOD" },
};
inline constexpr hdui::Field voice[] = {
    performance[0], performance[1], performance[2],
    { ParamId::decay, "DECAY" }, { ParamId::accent, "ACCENT" }, { ParamId::accentDecay, "ACCENT DECAY" },
    { ParamId::waveform, "WAVEFORM" },
    { ParamId::tuning, "TUNING" }, { ParamId::volume, "VOLUME" },
    { ParamId::cutoffLfoAmount, "LFO AMOUNT" }, { ParamId::cutoffLfoSpeed, "LFO SPEED" },
    { ParamId::cutoffLfoShape, "LFO SHAPE" },
};
inline constexpr hdui::Field tone[] = {
    { ParamId::glide, "SLIDE" }, { ParamId::slideTime, "303 TIME" },
    { ParamId::filter, "FILTER" }, { ParamId::peakSpread, "PEAK SPREAD" }, { ParamId::drive, "DRIVE" },
    { ParamId::pitchLfoAmount, "LFO AMOUNT" }, { ParamId::pitchLfoSpeed, "LFO SPEED" },
    { ParamId::pitchLfoShape, "LFO SHAPE" }, { ParamId::accentFrom, "ACCENT FROM" },
};
inline constexpr hdui::Field sequencer[] = {
    { ParamId::mode, "MODE" }, { ParamId::seedMode, "SEED MODE" }, { ParamId::seed, "SEED" }, { ParamId::regen, "REGEN" },
    { ParamId::seedBack, "SEED BACK" }, { ParamId::mutate, "MUTATE" }, { ParamId::density, "DENSITY" },
    { ParamId::scale, "SCALE" }, { ParamId::root, "ROOT" }, { ParamId::octave, "OCTAVE" }, { ParamId::steps, "STEPS" },
    { ParamId::gate, "GATE" }, { ParamId::transpose, "TRANSPOSE" },
};
inline constexpr hdui::Field clock[] = {
    { ParamId::clockDiv, "CLOCK DIV" }, { ParamId::swing, "SWING" }, { ParamId::reset, "RESET" },
    { hdui::noParam, "THEME" },
};
inline constexpr hdui::Group groups[] = {
    { "PATTERN", nullptr, 0 }, { "VOICE", voice, int (std::size (voice)) }, { "TONE", tone, int (std::size (tone)) }, { "SEQUENCER", sequencer, 13 }, { "CLOCK", clock, int (std::size (clock)) },
    { "STEP EDIT", nullptr, 0 },
};
} // namespace slink::layout
