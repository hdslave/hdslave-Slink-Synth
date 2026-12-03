#pragma once
#include "params.h"
#include "tb3po.h"

namespace tbmpc::sp16
{
constexpr uint32_t stepParamBase = 0x1600;
constexpr int stepParamSlots = 4;
constexpr int stepParamCount = Tb3po::maxSteps * stepParamSlots;
constexpr const char* stepParamNames[] = {"Pitch", "Gate", "Accent", "Slide"};

inline int stepParamIndex(uint32_t id)
{
    return id >= stepParamBase && id < stepParamBase + stepParamCount ? int(id - stepParamBase) : -1;
}
inline int pitchSemitone(int cv) { return (cv + (cv < 0 ? -64 : 64)) / 128; }
inline void formatStepNote(int cv, char* text, unsigned size)
{
    const int note = pitchSemitone(cv) + 36;
    const int pitchClass = (note%12+12)%12;
    std::snprintf(text,size,"%s%d",rootChoices[pitchClass],(note-pitchClass)/12-1);
}
}
