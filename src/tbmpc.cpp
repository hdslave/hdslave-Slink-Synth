// Slink: a TB-303-style bass synthesizer played by a port of TB-3PO, the random acid sequencer of the
// Ornament & Crime module's Hemisphere firmware, as a CLAP plug-in made for the Akai MPC Sample.
// This file is the CLAP side: the factory, ports, parameters, state, presets and the process call, which cuts the
// block at each event so every change lands on its frame. The sequencer is in tb3po.h, the sound in voice.h, the
// clock between them in engine.h.
#include "engine.h"
#include "params.h"
#include "presets.h"
#include "screen.h"
#include "melodee_screen.h"
#ifdef TBMPC_SP16
#include "sp16_panel.h"
#include "sp16_selector_pointer.h"
#endif

#include <clap/clap.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <string_view>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

namespace tbmpc
{
namespace
{
const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

const clap_plugin_descriptor descriptor {
    CLAP_VERSION, "com.hdslave.tb-mpc-3-p-0", "hdslave Slink", "hdslave", "https://github.com/hdslave/hdslave-Slink-Synth",
    "", "", TBMPC_VERSION,
    "An acid-style bass voice (saw or square, diode ladder, accent and slide) played by a generative random acid "
    "sequencer, in time with the host",
    features,
};

#ifndef TBMPC_SP16
// The pads as Melodee reads them from a plug-in's library: with this, hdslaveOS plays a plug-in track on Slink as
// Drums, pads A01 - A16 sending notes 36 - 51 (steps 1 - 16) whatever the track's octave, key or scale, names them
// on the Keys page, and - / + move the bank (B = 52 - 67: in Mode: Sequence an octave up, params.h, padOf; in Mode:
// Notes the keys' own pitches). Kept in the binary by
// padsJson(), called from pluginInit. Not on SP-16, whose step pads start at 60.
[[gnu::used]] const char padMapJson[] =
    "{\"pad_layout\":\"drums\",\"name\":\"hdslave Slink\",\"levels\":{"
    "\"s1\":{\"name\":\"Step 1\",\"note\":36},\"s2\":{\"name\":\"Step 2\",\"note\":37},"
    "\"s3\":{\"name\":\"Step 3\",\"note\":38},\"s4\":{\"name\":\"Step 4\",\"note\":39},"
    "\"s5\":{\"name\":\"Step 5\",\"note\":40},\"s6\":{\"name\":\"Step 6\",\"note\":41},"
    "\"s7\":{\"name\":\"Step 7\",\"note\":42},\"s8\":{\"name\":\"Step 8\",\"note\":43},"
    "\"s9\":{\"name\":\"Step 9\",\"note\":44},\"s10\":{\"name\":\"Step 10\",\"note\":45},"
    "\"s11\":{\"name\":\"Step 11\",\"note\":46},\"s12\":{\"name\":\"Step 12\",\"note\":47},"
    "\"s13\":{\"name\":\"Step 13\",\"note\":48},\"s14\":{\"name\":\"Step 14\",\"note\":49},"
    "\"s15\":{\"name\":\"Step 15\",\"note\":50},\"s16\":{\"name\":\"Step 16\",\"note\":51}}}";
const char* padsJson()
{
    const char* volatile json = padMapJson;
    return json;
}
#endif

#ifdef TBMPC_SP16
constexpr std::array<uint32_t,7> scoreParameters {ParamId::seed,ParamId::density,ParamId::scale,
    ParamId::root,ParamId::octave,ParamId::transpose,ParamId::steps};
#endif

struct Plugin
{
    clap_plugin clap {};
    const clap_host* host = nullptr;
    // Every parameter's value. The audio thread writes it from events; the main thread reads it, and writes it when
    // a state is loaded. The engine notices those at the next block.
    std::atomic<float> values[paramCount];
    std::atomic<bool> mainChanged { false }; // the main thread wrote values (a state, a preset, a flush): look at them
    std::atomic<bool> settleWanted { false }; // a state or preset was loaded: settle the glides at the next block
    float applied[paramCount] {};
    // Process and flush own these bits. A preset recall cancels retries from the previous sound.
    uint64_t engineOutgoing = 0;
    uint32_t engineOutgoingRecall = 0;
    std::atomic<uint32_t> recallSerial {1};
    Engine engine;
    bool active = false;
    // Cutoff's text reads by Filter, Resonance and Peak Spread: when one of them moves, the host is asked (from the
    // main thread) to read the texts again.
    std::atomic<bool> textStale { false };
    const clap_host_params* hostParams = nullptr;
    // Melodee's screen (melodee_screen.h): the page, the pattern the audio thread shows it, and what the page changed.
    // Values it sets are told to the host from the next process or flush (outgoing, a bit a row); buttons it presses
    // act at the next block (presses).
    const melodee_screen_host_t* hostScreen = nullptr;
    PatternState patternState;
#ifdef TBMPC_SP16
    const clap_host_remote_controls_t* hostRemote = nullptr;
    const sixteen_host_screen_t* hostScreen16 = nullptr;
    const clap_host_timer_support_t* hostTimer = nullptr;
    clap_id screenTimerId = CLAP_INVALID_ID;
    std::atomic<bool> redraw16Pending { false };
    std::atomic<bool> remoteStale { false };
    enum class ScreenEvKind : uint8_t { GestureBegin, ParamValue, GestureEnd };
    struct ScreenEv { ScreenEvKind kind; uint32_t paramId; float value; uint32_t recall; };
    static constexpr uint32_t screenQueueMask = 255;
    ScreenEv screenQueue[screenQueueMask + 1] {};
    std::atomic<uint32_t> screenQueueHead { 0 }, screenQueueTail { 0 };
    // Main-thread spill for a host that postpones or refuses event delivery. Each parameter
    // needs at most a begin, its last value and an end while none of them can be delivered.
    std::array<ScreenEv, 3 * paramCount> deferredScreen {};
    size_t deferredCount = 0;
    std::atomic<bool> hasDeferredScreen {false}, screenServiceRequested {false};
    int openGestureCount = 0;
    uint32_t openGestures[2] = { hdui::noParam, hdui::noParam };
    sp16::Panel panel;
    std::array<uint32_t,sp16::stepParamSlots> defaultStepBits {};
    sp16::StepEdits manual; // main thread
    // Host encoder events arrive on the audio thread. Each stable step/lane id has a
    // mailbox for its latest absolute value, which the main thread merges with touch edits.
    std::array<std::atomic<uint64_t>, sp16::stepParamCount> stepRequests {};
    std::atomic<bool> stepRequestsPending { false };
    sp16::StepEditExchange stepExchange;
    uint32_t audioEditVersion = 0;
    std::atomic<bool> panelOpen { false };
    std::atomic<bool> showEnvelope { false };
    std::atomic<unsigned> envelopeLevel { 0 };
    std::atomic<bool> previewRequested { false };
    // A recalled score can be drawn on the UI thread before the host runs another audio block.
    std::atomic<uint32_t> publishedRecall {0};
    bool recallDirty = true; // UI thread
    PatternView recalledPattern {};
    std::array<float,scoreParameters.size()> recalledInputs {};
    std::atomic<bool> stepValuesStale { false };
    bool processing = false; // audio lifecycle and flush callbacks are serialized
    bool previewRunning = false; // audio thread only
    int shownPendingDensity = -1; // 0..14 for a stopped audition preview, -1 for the live score
    std::atomic<int> touchedStep { -1 };
    std::atomic<uint64_t> touchedAt { 0 };
#endif
    // The screen callbacks are serialized by the host. A background instance only publishes its pattern.
    std::unique_ptr<Screen> screen;
    Screen* openScreen()
    {
        if (!screen) screen.reset (new (std::nothrow) Screen (values, patternState));
        return screen.get();
    }
    std::atomic<uint64_t> outgoing { 0 }, presses { 0 };
    std::atomic<uint64_t> pressedAt { 0 }; // when the page last pressed (steady ms): a press kept waiting is dropped
    std::atomic<bool> screenAnimating { false };
    bool valuesMoved = false; // the host moved a value in this block (audio thread): the page is painted again
    PatternView shownPattern {};
    uint32_t shownRevision = 0xffffffffu; // the sequencer revision shownPattern's pitches were worked out at
};
static_assert (paramCount <= 64, "the screen keeps a bit a row");

Plugin& of (const clap_plugin* p) { return *static_cast<Plugin*> (p->plugin_data); }

// A steady clock in ms, for the age of the page's presses.
uint64_t steadyMs()
{
    return (uint64_t) std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now().time_since_epoch()).count();
}
// A press on the page acts at the next block. A host may not run a plug-in for a while (Melodee puts a silent
// instrument to sleep, and nothing but MIDI wakes it): a press older than this is dropped rather than acted on late.
constexpr uint64_t pressFreshMs = 500;

float valueOf (const Plugin& p, uint32_t id) { return p.values[paramIndex (id)].load (std::memory_order_relaxed); }

TextContext contextOf (const Plugin& p)
{
    TextContext c;
    c.resonance = valueOf (p, ParamId::resonance);
    c.filter = valueOf (p, ParamId::filter);
    c.spread = valueOf (p, ParamId::peakSpread);
    return c;
}

#ifdef TBMPC_SP16
void askRedraw16 (Plugin& p)
{
    if (p.hostScreen16 == nullptr || p.hostScreen16->request_redraw == nullptr)
        return;
    if (! p.redraw16Pending.exchange (true, std::memory_order_seq_cst))
        p.hostScreen16->request_redraw (p.host);
}

void clearRedraw16 (Plugin& p)
{
    p.redraw16Pending.store (false, std::memory_order_seq_cst);
}

bool enqueueScreenEvent(Plugin& p, const Plugin::ScreenEv& event)
{
    const uint32_t tail = p.screenQueueTail.load(std::memory_order_relaxed);
    const uint32_t head = p.screenQueueHead.load(std::memory_order_acquire);
    if (tail - head > Plugin::screenQueueMask) return false;
    p.screenQueue[tail & Plugin::screenQueueMask] = event;
    p.screenQueueTail.store(tail + 1, std::memory_order_release);
    return true;
}

void requestScreenService(Plugin& p)
{
    if (!p.screenServiceRequested.exchange(true,std::memory_order_acq_rel))
        p.host->request_callback(p.host);
}

void pushScreenEvent(Plugin& p, Plugin::ScreenEvKind kind, uint32_t paramId, float value = 0.0f)
{
    using Kind = Plugin::ScreenEvKind;
    const Plugin::ScreenEv event {kind,paramId,value,p.recallSerial.load(std::memory_order_relaxed)};
    const bool firstDeferred = p.deferredCount == 0;
    if (firstDeferred && enqueueScreenEvent(p,event)) return;

    // Under back-pressure merge adjacent gestures of the same parameter. Move a replaced
    // value to the tail so retained events still arrive in the order the user made them.
    auto first = p.deferredScreen.begin();
    const auto last = first + p.deferredCount;
    if (kind != Kind::GestureEnd)
    {
        const auto remove = kind == Kind::ParamValue ? Kind::ParamValue : Kind::GestureEnd;
        const auto prior = std::find_if(first,last,[&](const auto& e) {
            return e.paramId == paramId && e.kind == remove;
        });
        if (prior != last)
        {
            std::move(prior+1,last,prior);
            --p.deferredCount;
            if (kind == Kind::GestureBegin)
            {
                if (!p.deferredCount) p.hasDeferredScreen.store(false,std::memory_order_release);
                return; // the host's previous gesture stays open
            }
        }
    }
    p.deferredScreen[p.deferredCount++] = event;
    if (firstDeferred)
    {
        p.hasDeferredScreen.store(true,std::memory_order_release);
        requestScreenService(p);
    }
}

void serviceScreenQueue(Plugin& p)
{
    if (!p.screenServiceRequested.exchange(false,std::memory_order_acq_rel)) return;
    size_t sent = 0;
    while (sent < p.deferredCount && enqueueScreenEvent(p,p.deferredScreen[sent])) ++sent;
    if (sent)
    {
        auto first = p.deferredScreen.begin();
        std::move(first+sent,first+p.deferredCount,first);
        p.deferredCount -= sent;
        p.hasDeferredScreen.store(p.deferredCount != 0,std::memory_order_release);
    }
    if (p.hostParams && p.hostParams->request_flush) p.hostParams->request_flush(p.host);
    else p.host->request_process(p.host);
}
#endif

// A value that another's text (or SP-16 remote-controls enablement) depends on moved (any thread).
void textMoved (Plugin& p, uint32_t id)
{
    bool ask = false;
    if (id == ParamId::resonance || id == ParamId::filter || id == ParamId::peakSpread)
        ask |= ! p.textStale.exchange (true, std::memory_order_acq_rel);
#ifdef TBMPC_SP16
    if (id == ParamId::filter || id == ParamId::glide || id == ParamId::mode)
        ask |= ! p.remoteStale.exchange (true, std::memory_order_acq_rel);
#endif
    if (ask && p.host != nullptr && p.host->request_callback != nullptr)
        p.host->request_callback (p.host); // once until the main thread has read them again
}

// The values and gestures the screen's page set, told to the host (so its own copy, its automation and its knobs follow).
void tellHost (Plugin& p, const clap_output_events* out, uint32_t time)
{
    if (out == nullptr)
        return;
#ifdef TBMPC_SP16
    uint32_t head = p.screenQueueHead.load (std::memory_order_relaxed);
    const uint32_t tail = p.screenQueueTail.load (std::memory_order_acquire);
    const uint32_t before = head;
    while (head != tail)
    {
        const auto& ev = p.screenQueue[head & Plugin::screenQueueMask];
        bool ok = true;
        if (ev.kind == Plugin::ScreenEvKind::ParamValue)
        {
            // The host has already rescanned this parameter if a newer preset was recalled.
            // Keep the old gesture boundaries paired, but never announce a superseded value.
            if (ev.recall != p.recallSerial.load(std::memory_order_acquire)) { ++head; continue; }
            clap_event_param_value e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
            e.param_id = ev.paramId;
            e.note_id = e.port_index = e.channel = e.key = -1;
            e.value = ev.value;
            ok = out->try_push (out, &e.header);
        }
        else
        {
            clap_event_param_gesture e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID,
                         ev.kind == Plugin::ScreenEvKind::GestureBegin ? (uint16_t) CLAP_EVENT_PARAM_GESTURE_BEGIN
                                                                       : (uint16_t) CLAP_EVENT_PARAM_GESTURE_END, 0 };
            e.param_id = ev.paramId;
            ok = out->try_push (out, &e.header);
        }
        if (! ok)
            break;
        ++head;
    }
    p.screenQueueHead.store (head, std::memory_order_release);
    if (head != tail || (head != before && p.hasDeferredScreen.load(std::memory_order_acquire)))
        requestScreenService(p);
#endif
    if (p.outgoing.load (std::memory_order_relaxed) == 0)
        return;
    uint64_t rows = p.outgoing.exchange (0, std::memory_order_acquire);
    for (uint32_t i = 0; rows != 0; ++i, rows >>= 1)
    {
        if ((rows & 1u) == 0)
            continue;
        clap_event_param_value e {};
        e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param_id = paramTable[i].id;
        e.note_id = e.port_index = e.channel = e.key = -1;
        e.value = p.values[i].load (std::memory_order_relaxed);
        if (! out->try_push (out, &e.header))
            p.outgoing.fetch_or (1ull << i, std::memory_order_relaxed); // again next time
    }
}

// The sequencer updates Seed and Seed Mode itself. Deliver the latest value once the host
// has room, even when the next callback is a parameter flush with no audio output.
void tellEngineChanges(Plugin& p, const clap_output_events* out, uint32_t time, uint32_t serial)
{
    if (p.engineOutgoing && p.engineOutgoingRecall != serial) p.engineOutgoing = 0;
    uint32_t id = 0;
    float value = 0;
    while (p.engine.takeChange(id,value))
    {
        if (p.recallSerial.load(std::memory_order_acquire) != serial) continue;
        const int index = paramIndex(id);
        p.values[index].store(value,std::memory_order_relaxed);
        p.applied[index] = value;
        p.engineOutgoing |= 1ull << index;
        p.engineOutgoingRecall = serial;
    }
    if (!out || !p.engineOutgoing) return;
    uint64_t rows = p.engineOutgoing;
    for (uint32_t i=0; rows; ++i, rows >>= 1)
    {
        if (!(rows & 1u)) continue;
        clap_event_param_value event {};
        event.header = {sizeof(event),time,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_PARAM_VALUE,CLAP_EVENT_DONT_RECORD};
        event.param_id = paramTable[i].id;
        event.note_id = event.port_index = event.channel = event.key = -1;
        event.value = p.values[i].load(std::memory_order_relaxed);
        if (p.recallSerial.load(std::memory_order_acquire) != serial) { p.engineOutgoing = 0; return; }
        if (!out->try_push(out,&event.header))
        {
            if (p.active) p.host->request_process(p.host);
            else if (p.hostParams && p.hostParams->request_flush) p.hostParams->request_flush(p.host);
            return;
        }
        p.engineOutgoing &= ~(1ull << i);
    }
}

// Parameters --------------------------------------------------------------------------------------------------

#ifdef TBMPC_SP16
int stepLane (int index) { return index % sp16::stepParamSlots; }
int stepNumber (int index) { return index / sp16::stepParamSlots; }

uint32_t stepBits (const PatternView& score, sp16::StepLane lane)
{
    if (lane == sp16::StepLane::gate) return score.gates;
    if (lane == sp16::StepLane::accent) return score.accents;
    return score.slides;
}

PatternView panelPattern(Plugin& p);
bool refreshPattern(Plugin& p);

int stepParamValue (Plugin& p, int index)
{
    const int step = stepNumber(index);
    const auto score = panelPattern(p);
    const uint16_t cell = p.manual.seed == score.seed ? p.manual.cells[step] : 0;
    const auto lane = sp16::StepLane(int(sp16::StepLane::pitch) + stepLane(index));
    return lane == sp16::StepLane::pitch ? sp16::StepEdits::pitch(cell)
        : sp16::StepEdits::flag(cell, lane, (stepBits(score, lane) >> step) & 1u);
}

void queueStepParam (Plugin& p, int index, double value)
{
    if (!std::isfinite(value)) return;
    const bool isPitch = stepLane(index) == 0;
    const int next = int(std::round(std::clamp(value, isPitch ? -127. : 0., isPitch ? 127. : 1.)));
    const uint64_t recall = p.recallSerial.load(std::memory_order_acquire);
    const uint32_t seed = uint16_t(valueOf(p, ParamId::seed));
    // The low byte is 1..255, leaving zero for an empty mailbox.
    const uint64_t request = (recall << 32) | (seed << 8) | uint32_t(next + 128);
    p.stepRequests[index].store(request, std::memory_order_release);
    if (!p.stepRequestsPending.exchange(true, std::memory_order_acq_rel))
        p.host->request_callback(p.host);
}

void applyStepRequests (Plugin& p);
void rescanStepValues (Plugin& p)
{
    if (p.hostParams != nullptr && p.hostParams->rescan != nullptr)
        p.hostParams->rescan(p.host, CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT);
}
#endif

uint32_t paramsCount (const clap_plugin*)
{
#ifdef TBMPC_SP16
    return paramCount + sp16::stepParamCount;
#else
    return paramCount;
#endif
}

bool paramsInfo ([[maybe_unused]] const clap_plugin* plugin, uint32_t index, clap_param_info* info)
{
    if (index >= paramCount)
    {
#ifdef TBMPC_SP16
        if (index >= paramCount + sp16::stepParamCount) return false;
        const int stepIndex = int(index - paramCount);
        const int lane = stepLane(stepIndex);
        *info = {};
        info->id = sp16::stepParamBase + stepIndex;
        info->flags = CLAP_PARAM_IS_STEPPED | (lane == 0 ? 0u : uint32_t(CLAP_PARAM_IS_ENUM));
        std::snprintf(info->name, sizeof(info->name), "%s", sp16::stepParamNames[lane]);
        std::snprintf(info->module, sizeof(info->module), "Pattern/Step %02d", stepNumber(stepIndex) + 1);
        info->min_value = lane == 0 ? -127 : 0;
        info->max_value = lane == 0 ? 127 : 1;
        info->default_value = (of(plugin).defaultStepBits[lane] >> stepNumber(stepIndex)) & 1u;
        return true;
#else
        return false;
#endif
    }
    const auto& p = paramTable[index];
    *info = {};
    info->id = p.id;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE | (p.kind != Kind::continuous ? (uint32_t) CLAP_PARAM_IS_STEPPED : 0u)
                | (p.kind == Kind::choice || p.kind == Kind::button ? (uint32_t) CLAP_PARAM_IS_ENUM : 0u);
    std::snprintf (info->name, sizeof (info->name), "%s", p.name);
    std::snprintf (info->module, sizeof (info->module), "%s", p.module);
    info->min_value = p.min;
    info->max_value = p.max;
    info->default_value = p.def;
    return true;
}

bool paramsValue (const clap_plugin* plugin, clap_id id, double* value)
{
#ifdef TBMPC_SP16
    if (const int stepIndex = sp16::stepParamIndex(id); stepIndex >= 0)
    {
        *value = stepParamValue(of(plugin), stepIndex);
        return true;
    }
#endif
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    *value = of (plugin).values[index].load (std::memory_order_relaxed);
    return true;
}

bool paramsToText (const clap_plugin* plugin, clap_id id, double value, char* text, uint32_t size)
{
#ifdef TBMPC_SP16
    if (const int stepIndex = sp16::stepParamIndex(id); stepIndex >= 0)
    {
        if (size == 0 || !std::isfinite(value)) return false;
        if (stepLane(stepIndex) == 0)
        {
            const int pitch = panelPattern(of(plugin)).generatedPitch[stepNumber(stepIndex)];
            const int semitones = int(std::round(std::clamp(value,-127.,127.)));
            sp16::formatStepNote(std::clamp(pitch+128*semitones,-32768,32767),text,size);
        }
        else
            std::snprintf(text, size, "%s", value >= 0.5 ? "On" : "Off");
        return true;
    }
#endif
    const int index = paramIndex (id);
    if (index < 0 || size == 0)
        return false;
    formatParam (paramTable[index], (float) value, text, size, contextOf (of (plugin)));
    return true;
}

bool paramsFromText (const clap_plugin* plugin, clap_id id, const char* text, double* value)
{
#ifdef TBMPC_SP16
    if (const int stepIndex = sp16::stepParamIndex(id); stepIndex >= 0)
    {
        std::string_view input(text);
        if (stepLane(stepIndex) != 0)
        {
            if (input != "On" && input != "Off" && input != "0" && input != "1") return false;
            *value = input == "On" || input == "1";
            return true;
        }
        if (!input.empty() && input.front()>='A' && input.front()<='G')
        {
            const size_t nameLength = input.size()>1 && input[1]=='#' ? 2 : 1;
            const auto name = input.substr(0,nameLength);
            const auto* pc = std::find(std::begin(rootChoices),std::end(rootChoices),name);
            input.remove_prefix(nameLength);
            int octave = 0;
            const auto parsed = std::from_chars(input.data(),input.data()+input.size(),octave);
            if (pc==std::end(rootChoices) || parsed.ec!=std::errc{} || parsed.ptr!=input.data()+input.size()
                || octave < -20 || octave > 23)
                return false;
            const int cv = panelPattern(of(plugin)).generatedPitch[stepNumber(stepIndex)];
            const int target = (octave+1)*12+int(pc-std::begin(rootChoices))-36;
            const int estimate = target-sp16::pitchSemitone(cv);
            // Half-semitone values round away from zero on the same ruler used by the grid.
            for (const int offset : {estimate,estimate-1,estimate+1})
                if (offset>=-127 && offset<=127
                    && sp16::pitchSemitone(std::clamp(cv+128*offset,-32768,32767))==target)
                {
                    *value = offset;
                    return true;
                }
            return false;
        }
        if (!input.empty() && input.front() == '+') input.remove_prefix(1);
        if (input.size() > 3 && input.substr(input.size()-3) == " st") input.remove_suffix(3);
        int semitones = 0;
        const auto parsed = std::from_chars(input.data(), input.data()+input.size(), semitones);
        if (parsed.ec != std::errc{} || parsed.ptr != input.data()+input.size() || semitones < -127 || semitones > 127)
            return false;
        *value = semitones;
        return true;
    }
#endif
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    float v = 0.0f;
    if (! parseParam (paramTable[index], text, v, contextOf (of (plugin))))
        return false;
    *value = v;
    return true;
}

// One event: parameter values go to the engine at once; notes play steps or transpose the pattern. A button's
// release is sent back stamped no later than `lastFrame` (an event stamped past the block is applied at its end).
void handle (Plugin& p, const clap_event_header* e, const clap_output_events* out, uint32_t lastFrame)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (e->type)
    {
        case CLAP_EVENT_PARAM_VALUE:
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
#ifdef TBMPC_SP16
            if (const int stepIndex = sp16::stepParamIndex(v->param_id); stepIndex >= 0)
            {
                queueStepParam(p, stepIndex, v->value);
                break;
            }
#endif
            const int index = paramIndex (v->param_id);
            if (index < 0)
                break;
            if (p.engineOutgoing) p.engineOutgoing &= ~(1ull << index); // host input supersedes a retry
            const auto& info = paramTable[index];
            const float value = clampParam (info, (float) v->value);
            if (info.kind == Kind::button)
            {
                // A press acts once; the button then reports itself released.
                if (value >= 0.5f)
                {
                    p.engine.press (info.id);
                    if (out != nullptr)
                    {
                        clap_event_param_value back {};
                        back.header = { sizeof (back), std::min (e->time, lastFrame), CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
                        back.param_id = info.id;
                        back.note_id = back.port_index = back.channel = back.key = -1;
                        back.value = 0.0;
                        out->try_push (out, &back.header);
                    }
                }
                p.values[index].store (0.0f, std::memory_order_relaxed);
                p.applied[index] = 0.0f;
                break;
            }
            const bool moved = p.applied[index] != value;
            p.values[index].store (value, std::memory_order_relaxed);
            p.applied[index] = value;
            p.engine.set (info.id, value);
            if (moved)
                textMoved (p, info.id), p.valuesMoved = true;
            break;
        }
        case CLAP_EVENT_NOTE_ON:
        {
            const auto* n = reinterpret_cast<const clap_event_note*> (e);
            if (n->port_index == 0 && n->note_id >= -1 && n->channel >= 0 && n->channel < 16 && n->key >= 0 && n->key < 128)
                p.engine.note (n->key, (float) n->velocity, n->channel, n->note_id);
            break;
        }
        case CLAP_EVENT_NOTE_OFF:
        case CLAP_EVENT_NOTE_CHOKE:
        {
            const auto* n = reinterpret_cast<const clap_event_note*> (e);
            if ((n->port_index != 0 && n->port_index != -1) || n->channel < -1 || n->channel >= 16
                || n->key < -1 || n->key >= 128 || n->note_id < -1)
                break;
            if (e->type == CLAP_EVENT_NOTE_OFF)
                p.engine.noteOff (n->key, n->channel, n->note_id);
            else
                p.engine.choke (n->key, n->channel, n->note_id);
            break;
        }
        case CLAP_EVENT_MIDI:
        {
            const auto* m = reinterpret_cast<const clap_event_midi*> (e);
            if (m->port_index != 0) break;
            const int channel = m->data[0] & 15;
            const int status = m->data[0] & 0xf0, key = m->data[1] & 0x7f, velocity = m->data[2] & 0x7f;
            if (status == 0x90 && velocity > 0)
                p.engine.note (key, (float) velocity / 127.0f, channel);
            else if (status == 0x80 || status == 0x90)
                p.engine.noteOff (key, channel);
            else
                p.engine.midi (status, key, velocity, channel); // pitch bend, the mod wheel, all notes off
            break;
        }
        default: break;
    }
}

// Called by process or by a serialized flush. Apply recalls before later events in that call.
void applyPendingValues(Plugin& p)
{
#ifdef TBMPC_SP16
    sp16::StepEdits edits;
    if (p.stepExchange.readIfChanged(p.audioEditVersion,edits)) p.engine.setStepEdits(edits);
#endif
    // Values the main thread changed (a state loaded while playing): looked through only when it wrote some.
    if (p.mainChanged.exchange (false, std::memory_order_acquire))
        for (uint32_t i = 0; i < paramCount; ++i)
        {
            const float v = p.values[i].load (std::memory_order_relaxed);
            if (v != p.applied[i] && paramTable[i].kind != Kind::button)
                p.applied[i] = v, p.engine.set (paramTable[i].id, v);
        }
    if (p.settleWanted.exchange (false, std::memory_order_acquire))
        p.engine.settle(); // a state or preset landed over whatever was sounding: no easing sweep
}

void paramsFlush (const clap_plugin* plugin, const clap_input_events* in, const clap_output_events* out)
{
    auto& p = of (plugin);
    const uint32_t count = in != nullptr ? in->size (in) : 0;
    const auto serial = p.recallSerial.load(std::memory_order_acquire);
    if (p.active) applyPendingValues(p);
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* e = in->get (in, i);
        // Active, a flush comes on the audio thread in place of a process call: the engine takes it as it would
        // there (buttons too).
        if (p.active)
        {
            if (e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE)
            {
                handle (p, e, out, 0);
                if (p.hostScreen != nullptr)
                    p.hostScreen->redraw (p.host, 0);
            }
            continue;
        }
        // Not active, the engine is not running: only values are kept (buttons do nothing).
        if (e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
#ifdef TBMPC_SP16
            if (const int stepIndex = sp16::stepParamIndex(v->param_id); stepIndex >= 0)
            {
                queueStepParam(p, stepIndex, v->value);
                continue;
            }
#endif
            const int index = paramIndex (v->param_id);
            if (index >= 0 && paramTable[index].kind != Kind::button)
            {
                if (p.engineOutgoing) p.engineOutgoing &= ~(1ull << index);
                p.values[index].store(clampParam(paramTable[index],(float)v->value),std::memory_order_relaxed);
                p.mainChanged.store (true, std::memory_order_release);
                textMoved (p, v->param_id);
                if (p.hostScreen != nullptr)
                    p.hostScreen->redraw (p.host, 0);
            }
        }
    }
#ifdef TBMPC_SP16
    // A host can flush while stopped or inactive and never submit another audio block.
    // Use the live sequencer so its held MIDI transpose and mutated pattern survive idle edits.
    if (!p.active) applyPendingValues(p);
    const bool updated = refreshPattern(p);
    p.publishedRecall.store(serial,std::memory_order_release);
    if ((updated || count != 0) && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
#endif
    tellHost (p, out, 0);
    tellEngineChanges(p,out,0,serial);
}

const clap_plugin_params paramsExtension { paramsCount, paramsInfo, paramsValue, paramsToText, paramsFromText, paramsFlush };

// State: "TB3P", a version, the number of values, then (id, value) pairs; unknown ids are skipped, missing ones keep
// their defaults, so a state saved by another version still loads.
constexpr char stateTag[4] = { 'T', 'B', '3', 'P' };
// Version 2 (0.4): Cutoff calibrated over 7 octaves; a version 1 state's Cutoff is moved to the same frequency.
constexpr uint32_t stateVersion = 2;
#ifdef TBMPC_SP16
constexpr uint32_t stepRecord = 0x534c0000; // private state IDs, skipped by older readers
#endif

bool writeAll (const clap_ostream* s, const void* data, uint64_t size)
{
    const auto* at = static_cast<const uint8_t*> (data);
    while (size > 0)
    {
        const int64_t n = s->write (s, at, size);
        if (n <= 0)
            return false;
        at += n;
        size -= (uint64_t) n;
    }
    return true;
}

bool readAll (const clap_istream* s, void* data, uint64_t size)
{
    auto* at = static_cast<uint8_t*> (data);
    while (size > 0)
    {
        const int64_t n = s->read (s, at, size);
        if (n <= 0)
            return false;
        at += n;
        size -= (uint64_t) n;
    }
    return true;
}

PatternView scoreOf(const Tb3po& seq)
{
    PatternView score {};
    score.steps = seq.stepCount();
    score.current = seq.currentStep();
    score.seed = seq.playingSeed();
    for (int s=0; s<Tb3po::maxSteps; ++s)
    {
#ifdef TBMPC_SP16
        int32_t generated;
        score.pitch[s] = int16_t(seq.pitchOfStep(s,&generated));
        score.generatedPitch[s] = int16_t(generated);
#else
        score.pitch[s] = int16_t(std::clamp<int32_t>(seq.pitchOfStep(s),-32768,32767));
#endif
        score.gates |= uint32_t(seq.gated(s)) << s;
        score.slides |= uint32_t(seq.slid(s)) << s;
        score.accents |= uint32_t(seq.accented(s)) << s;
    }
    return score;
}

// Publish the score when its content or transport position changes. SP-16 hosts can read the
// step parameters even when the plug-in panel has never opened.
bool refreshPattern(Plugin& p)
{
    const Tb3po& seq = p.engine.sequencer();
    bool running = p.engine.running();
#ifdef TBMPC_SP16
    running &= p.processing;
#endif
    bool rebuild = seq.revision()!=p.shownRevision || seq.stepCount()!=p.shownPattern.steps;
    p.shownRevision = seq.revision();
#ifdef TBMPC_SP16
    const int pendingDensity = !running && seq.patternWaiting()
        ? int(p.applied[paramIndex(ParamId::density)]) + 7 : -1;
    rebuild |= pendingDensity != p.shownPendingDensity
            || (pendingDensity >= 0 && seq.currentSeed() != p.shownPattern.seed);
    p.shownPendingDensity = pendingDensity;
#endif
    if (!rebuild && seq.currentStep()==p.shownPattern.current && running==bool(p.shownPattern.running))
        return false;

    if (rebuild)
    {
        PatternView next;
#ifdef TBMPC_SP16
        if (pendingDensity >= 0)
        {
            // Stopped pads audition the pending pattern without advancing the live sequencer.
            auto audition = seq;
            audition.regenerate();
            next = scoreOf(audition);
        }
        else
#endif
            next = scoreOf(seq);
        next.current = seq.currentStep();
        next.running = running;
        if (next == p.shownPattern) return false;
        p.shownPattern = next;
    }
    else
    {
        p.shownPattern.current = seq.currentStep();
        p.shownPattern.running = running;
    }
    p.patternState.write(p.shownPattern);
#ifdef TBMPC_SP16
    if (rebuild && !p.panelOpen.load(std::memory_order_relaxed) && p.hostParams
        && !p.stepValuesStale.exchange(true,std::memory_order_acq_rel))
        p.host->request_callback(p.host);
#endif
    return true;
}

// Every value at once, from the main thread (a state or a preset loaded).
void setAll (Plugin& p, const float* values)
{
    // The screen and recall share the main thread. Retire its old actions before
    // publishing any recalled values to the audio thread; a later press stays queued.
    p.presses.store(0,std::memory_order_release);
#ifdef TBMPC_SP16
    p.touchedStep.store(-1,std::memory_order_release);
#endif
    for (uint32_t i = 0; i < paramCount; ++i)
        p.values[i].store (values[i], std::memory_order_relaxed);
    p.mainChanged.store (true, std::memory_order_release);
    if (! p.active) // not processing: the engine takes them now, settled; otherwise at the next block
    {
        for (uint32_t i = 0; i < paramCount; ++i)
            p.applied[i] = values[i], p.engine.set (paramTable[i].id, values[i]);
        p.engine.settle();
    }
    else
        p.settleWanted.store (true, std::memory_order_release);
#ifdef TBMPC_SP16
    p.recallDirty = true;
#endif
    p.recallSerial.fetch_add(1,std::memory_order_release);
#ifdef TBMPC_SP16
    p.remoteStale.store(true,std::memory_order_release);
    if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
#endif
    // Cutoff's text may read differently now, and the screen shows the new values.
    p.textStale.store (true, std::memory_order_release);
    if (p.host != nullptr && p.host->request_callback != nullptr)
        p.host->request_callback (p.host);
    if (p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, 0);
}

bool stateSave (const clap_plugin* plugin, const clap_ostream* stream)
{
    auto& p = of (plugin);
    uint32_t records = paramCount;
#ifdef TBMPC_SP16
    applyStepRequests(p);
    const bool edited = std::any_of(p.manual.cells.begin(), p.manual.cells.end(), [](uint16_t w){ return w != 0; });
    if (edited) records += 33;
#endif
    const uint32_t header[2] = { stateVersion, records };
    if (! writeAll (stream, stateTag, 4) || ! writeAll (stream, header, sizeof (header)))
        return false;
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        const struct { uint32_t id; float value; } pair { paramTable[i].id, p.values[i].load (std::memory_order_relaxed) };
        if (! writeAll (stream, &pair, sizeof (pair)))
            return false;
    }
#ifdef TBMPC_SP16
    if (edited)
    {
        for (int i=-1; i<32; ++i)
        {
            const struct { uint32_t id; float value; } pair {
                stepRecord + uint32_t(i+1), float(i<0 ? p.manual.seed : p.manual.cells[i]) };
            if (!writeAll(stream,&pair,sizeof(pair))) return false;
        }
    }
#endif
    return true;
}

bool stateLoad (const clap_plugin* plugin, const clap_istream* stream)
{
    auto& p = of (plugin);
    char tag[4] = {};
    uint32_t header[2] = {};
    if (! readAll (stream, tag, 4) || std::memcmp (tag, stateTag, 4) != 0 || ! readAll (stream, header, sizeof (header))
        || header[0] == 0 || header[0] > stateVersion || header[1] > 4096)
        return false;
#ifdef TBMPC_SP16
    sp16::StepEdits edits;
#endif
    float loaded[paramCount];
    for (uint32_t i = 0; i < paramCount; ++i)
        loaded[i] = paramTable[i].def;
    for (uint32_t i = 0; i < header[1]; ++i)
    {
        struct { uint32_t id; float value; } pair {};
        if (! readAll (stream, &pair, sizeof (pair)))
            return false;
#ifdef TBMPC_SP16
        if (pair.id >= stepRecord && pair.id <= stepRecord+32)
        {
            const bool owner = pair.id == stepRecord;
            if (!std::isfinite(pair.value) || pair.value != std::floor(pair.value)
                || pair.value < 0 || pair.value > (owner ? 65535 : 16383)) return false;
            if (owner) edits.seed = uint16_t(pair.value);
            else edits.cells[pair.id-stepRecord-1] = uint16_t(pair.value);
            continue;
        }
#endif
        const int index = paramIndex (pair.id);
        if (index < 0 || paramTable[index].kind == Kind::button)
            continue;
        if (pair.id == ParamId::cutoff && header[0] < 2)
            pair.value = cutoffFromVersion1 (pair.value);
        loaded[index] = clampParam (paramTable[index], pair.value);
    }
#ifdef TBMPC_SP16
    p.manual = edits;
    p.stepExchange.publish(edits);
#endif
    setAll (p, loaded);
    return true;
}

const clap_plugin_state stateExtension { stateSave, stateLoad };

// Presets (presets.h): inside the plug-in, listed by the preset-discovery factory below and loaded by their key.
// A preset sets every value, as a state does; then the host is told the values moved.
bool presetFromLocation (const clap_plugin* plugin, uint32_t kind, const char*, const char* key)
{
    auto& p = of (plugin);
    const Preset* preset = kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN ? findPreset (key) : nullptr;
    const auto* hostPresets = static_cast<const clap_host_preset_load*> (p.host->get_extension (p.host, CLAP_EXT_PRESET_LOAD));
    if (preset == nullptr)
    {
        if (hostPresets != nullptr && hostPresets->on_error != nullptr)
            hostPresets->on_error (p.host, kind, nullptr, key, 0, "no such preset");
        return false;
    }
    float values[paramCount];
    presetValuesOf (*preset, values);
#ifdef TBMPC_SP16
    p.manual = {};
    p.stepExchange.publish(p.manual);
#endif
    setAll (p, values);
    if (const auto* hostParams = static_cast<const clap_host_params*> (p.host->get_extension (p.host, CLAP_EXT_PARAMS)))
        if (hostParams->rescan != nullptr)
            hostParams->rescan (p.host, CLAP_PARAM_RESCAN_VALUES);
    if (hostPresets != nullptr && hostPresets->loaded != nullptr)
        hostPresets->loaded (p.host, kind, nullptr, key);
    return true;
}

const clap_plugin_preset_load presetExtension { presetFromLocation };

// Ports: no audio in, one stereo out (the same signal both sides: Melodee plays a mono port on the left only), one
// note input: its step pads play the pattern's steps and its other notes transpose it, or in Mode: Notes it plays the
// voice.
uint32_t audioCount (const clap_plugin*, bool input) { return input ? 0 : 1; }
bool audioGet (const clap_plugin*, uint32_t index, bool input, clap_audio_port_info* info)
{
    if (input || index != 0)
        return false;
    *info = {};
    info->id = 0;
    std::snprintf (info->name, sizeof (info->name), "Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports audioExtension { audioCount, audioGet };

uint32_t noteCount (const clap_plugin*, bool input) { return input ? 1 : 0; }
bool noteGet (const clap_plugin*, uint32_t index, bool input, clap_note_port_info* info)
{
    if (! input || index != 0)
        return false;
    *info = {};
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf (info->name, sizeof (info->name), "Notes");
    return true;
}
const clap_plugin_note_ports noteExtension { noteCount, noteGet };

// The plug-in -------------------------------------------------------------------------------------------------

bool pluginInit (const clap_plugin* plugin)
{
    auto& p = of (plugin);
    float defaults[paramCount];
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        defaults[i] = paramTable[i].def;
        p.values[i].store (paramTable[i].def, std::memory_order_relaxed);
        p.applied[i] = paramTable[i].def;
    }
    p.engine.start (defaults);
#ifdef TBMPC_SP16
    const auto pattern = p.engine.sequencer().pattern();
    p.defaultStepBits = {0,pattern.gates,pattern.accents,pattern.slides};
#else
    (void) padsJson();
#endif
    p.hostParams = static_cast<const clap_host_params*> (p.host->get_extension (p.host, CLAP_EXT_PARAMS));
    p.hostScreen = static_cast<const melodee_screen_host_t*> (p.host->get_extension (p.host, MELODEE_SCREEN_CLAP_HOST));
#ifdef TBMPC_SP16
    p.hostRemote = static_cast<const clap_host_remote_controls_t*> (p.host->get_extension (p.host, CLAP_EXT_REMOTE_CONTROLS));
    if (p.hostRemote == nullptr)
        p.hostRemote = static_cast<const clap_host_remote_controls_t*> (p.host->get_extension (p.host, CLAP_EXT_REMOTE_CONTROLS_COMPAT));
    const auto* s16 = static_cast<const sixteen_host_screen_t*> (p.host->get_extension (p.host, SIXTEEN_EXT_SCREEN_HOST));
    if (s16 != nullptr && s16->struct_size >= sizeof (sixteen_host_screen_t) && s16->version >= SIXTEEN_SCREEN_VERSION)
        p.hostScreen16 = s16;
    p.hostTimer = static_cast<const clap_host_timer_support_t*> (p.host->get_extension (p.host, CLAP_EXT_TIMER_SUPPORT));
#endif
    p.shownPattern.steps = -1; // nothing shown yet
    return true;
}

void pluginDestroy (const clap_plugin* plugin)
{
    auto* p = &of (plugin);
#ifdef TBMPC_SP16
    if (p->screenTimerId != CLAP_INVALID_ID && p->hostTimer != nullptr && p->hostTimer->unregister_timer != nullptr)
    {
        p->hostTimer->unregister_timer (p->host, p->screenTimerId);
        p->screenTimerId = CLAP_INVALID_ID;
    }
#endif
    p->~Plugin();
    ::operator delete (p, std::align_val_t (64));
}

bool pluginActivate (const clap_plugin* plugin, double rate, uint32_t, uint32_t maxFrames)
{
    auto& p = of (plugin);
    p.engine.prepare (rate, maxFrames);
    p.active = true;
    return true;
}

void pluginDeactivate (const clap_plugin* plugin)
{
    auto& p=of(plugin);
    p.active=false;
#ifdef TBMPC_SP16
    p.previewRequested.store(false, std::memory_order_release);
    p.previewRunning=false;
#endif
}
bool pluginStart ([[maybe_unused]] const clap_plugin* plugin)
{
#ifdef TBMPC_SP16
    of(plugin).processing = true;
#endif
    return true;
}
void pluginStop ([[maybe_unused]] const clap_plugin* plugin)
{
#ifdef TBMPC_SP16
    of(plugin).processing = false;
#endif
}
void pluginReset (const clap_plugin* plugin)
{
    auto& p=of(plugin);
#ifdef TBMPC_SP16
    p.previewRequested.store(false, std::memory_order_release);
    p.previewRunning=false;
#endif
    p.engine.reset();
}

// Denormals: flush them to zero for the block (the filter and envelopes decay into them), as the FPU had it after.
struct FlushDenormals
{
#if defined(__aarch64__)
    uint64_t saved;
    FlushDenormals() { asm volatile ("mrs %0, fpcr" : "=r"(saved)); asm volatile ("msr fpcr, %0" ::"r"(saved | (1ull << 24))); }
    ~FlushDenormals() { asm volatile ("msr fpcr, %0" ::"r"(saved)); }
#elif defined(__arm__) && defined(TBMPC_SP16)
    unsigned saved;
    FlushDenormals() { asm volatile ("vmrs %0, fpscr" : "=r"(saved)); asm volatile ("vmsr fpscr, %0" :: "r"(saved | (1u << 24))); }
    ~FlushDenormals() { asm volatile ("vmsr fpscr, %0" :: "r"(saved)); }
#elif defined(__SSE__)
    unsigned saved;
    FlushDenormals() { saved = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr (saved | 0x8040); }
    ~FlushDenormals() { __builtin_ia32_ldmxcsr (saved); }
#endif
};

clap_process_status pluginProcess (const clap_plugin* plugin, const clap_process* process)
{
    auto& p = of (plugin);
    FlushDenormals flush;
    const auto recallSerial = p.recallSerial.load(std::memory_order_acquire);
    const uint32_t frames = process->frames_count;
    if (process->audio_outputs_count < 1 || process->audio_outputs[0].channel_count < 1)
        return CLAP_PROCESS_ERROR;
    float* left = process->audio_outputs[0].data32[0];
    float* right = process->audio_outputs[0].channel_count > 1 ? process->audio_outputs[0].data32[1] : nullptr;

    applyPendingValues(p);
    // The values the screen's page set are told to the host first, at the frame the engine takes them (and before any
    // event this block sends back, so they stay in time order).
    tellHost (p, process->out_events, 0);

    // Events at the block's first frame come first, the transport after them: a setting the host sends with Play is
    // in place for what Play does (the sequencer's reset at Play, its first step).
    const auto* in = process->in_events;
    const uint32_t count = in != nullptr ? in->size (in) : 0;
    uint32_t next = 0;
    const uint32_t lastFrame = frames > 0 ? frames - 1 : 0;
    for (; next < count && in->get (in, next)->time == 0; ++next)
        handle (p, in->get (in, next), process->out_events, lastFrame);
    // The screen's buttons (Regen, Seed Back), at the block's first frame (if they are fresh).
    if (p.presses.load (std::memory_order_relaxed) != 0)
    {
        uint64_t rows = p.presses.exchange (0, std::memory_order_acquire);
        if (steadyMs() - p.pressedAt.load (std::memory_order_acquire) <= pressFreshMs)
            for (uint32_t i = 0; rows != 0; ++i, rows >>= 1)
                if (rows & 1u)
                    p.engine.press (paramTable[i].id);
    }

#ifdef TBMPC_SP16
    const int audition = p.touchedStep.exchange(-1, std::memory_order_acquire);
    if (audition >= 0 && audition < p.engine.sequencer().stepCount() && p.applied[paramIndex(ParamId::mode)] < 0.5f
        && steadyMs() - p.touchedAt.load(std::memory_order_acquire) <= pressFreshMs)
        p.engine.note(firstStepPad + audition, 0.72f);
#endif
    // Use the host's beat position when supplied. Otherwise the engine counts from Play.
    const auto* transport = process->transport;
    bool playing = transport && (transport->flags & CLAP_TRANSPORT_IS_PLAYING);
    const bool placed = transport && (transport->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE);
    double beats = placed ? double(transport->song_pos_beats) / CLAP_BEATTIME_FACTOR
                          : transport ? p.engine.ownPosition() : 0.0;
    const double bpm = transport && (transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && transport->tempo>0
                       ? transport->tempo : 120.0;
    double bar = 4.0;
    if (transport && (transport->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE)
        && transport->tsig_num>0 && transport->tsig_denom>0)
        bar = 4.0 * transport->tsig_num / transport->tsig_denom;

#ifdef TBMPC_SP16
    // Local Play uses the same sample clock as the host. A host start ends the
    // preview and relocates immediately, including when both start at beat zero.
    if (playing || p.applied[paramIndex(ParamId::mode)] >= .5f)
        p.previewRequested.store(false, std::memory_order_release);
    const bool preview = !playing && p.previewRequested.load(std::memory_order_acquire);
    if (playing && p.previewRunning)
        p.engine.transport(false, 0, bpm, bar, frames);
    if (preview)
    {
        playing=true;
        beats=p.previewRunning ? p.engine.ownPosition() : 0.0;
    }
    p.previewRunning=preview;
#endif
    p.engine.transport(playing, beats, bpm, bar, frames);

    uint32_t done = 0;
    while (done < frames)
    {
        // Every event due by now, then sound up to the next one.
        while (next < count)
        {
            const auto* e = in->get (in, next);
            if (e->time > done)
                break;
            handle (p, e, process->out_events, lastFrame);
            ++next;
        }
        uint32_t until = frames;
        if (next < count)
            until = std::min<uint32_t> (frames, std::max<uint32_t> (in->get (in, next)->time, done + 1));
        p.engine.render (left + done, right ? right + done : nullptr, until - done);
        done = until;
    }
    for (; next < count; ++next) // events stamped past the block (a host's mistake): applied at its end
        handle (p, in->get (in, next), process->out_events, lastFrame);
    tellEngineChanges(p,process->out_events,lastFrame,recallSerial);
    bool patternChanged = false;
#ifdef TBMPC_SP16
    patternChanged = refreshPattern(p);
    if (p.publishedRecall.load(std::memory_order_relaxed)!=recallSerial)
        p.publishedRecall.store(recallSerial,std::memory_order_release);
    if (p.showEnvelope.load(std::memory_order_relaxed))
    {
        const auto level = unsigned(std::clamp(p.engine.filterEnvelope(),0.f,1.f)*63.f + .5f);
        if (p.envelopeLevel.exchange(level,std::memory_order_relaxed) != level)
            askRedraw16(p);
    }
    if ((patternChanged || p.valuesMoved) && p.panelOpen.load(std::memory_order_relaxed))
        askRedraw16(p);
#else
    if (p.hostScreen) patternChanged = refreshPattern(p);
#endif
    if (p.hostScreen && (patternChanged || p.valuesMoved || p.screenAnimating.load(std::memory_order_relaxed)))
        p.hostScreen->redraw(p.host,0);
    p.valuesMoved = false;
#ifdef TBMPC_SP16
    // Keep the sequencer clock advancing across long rests under either transport.
    if (p.engine.running())
        p.host->request_process(p.host);
#endif
    // Never "sleep": the sequencer must hear the next Play, which is no event. (Melodee puts an idle instrument to
    // sleep itself, and the voice skips its own work while the VCA is closed.)
    return CLAP_PROCESS_CONTINUE;
}

// Melodee's screen ---------------------------------------------------------------------------------------------

hdui::Host hostOf (const melodee_screen_frame_t* f)
{
    hdui::Host h;
    h.nowMs = f->time_ms;
    h.accent = 0xff000000u | (f->colour & 0x00ffffffu);
    h.shift = f->shift != 0;
    h.playing = f->playing != 0;
    for (int k = 0; k < 3; ++k)
        h.pot[k] = f->pots[k], h.engaged[k] = f->pots_live[k] != 0;
    return h;
}

bool screenDraw (const void* plugin, const melodee_screen_frame_t* f)
{
    if (plugin == nullptr || f == nullptr || f->pixels == nullptr
        || f->area != MELODEE_SCREEN_PAGE
        || f->width != (uint32_t) hdui::width || f->height != (uint32_t) hdui::height
        || f->stride < f->width)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    auto* screen = p.openScreen();
    if (!screen) return false;
    const hdui::Host h = hostOf (f);
    screen->update (h.nowMs);
    const bool drew = screen->paint (h, f->pixels, (int) f->stride, f->redraw_all != 0);
    const bool moving = screen->animating (h);
    p.screenAnimating.store (moving, std::memory_order_relaxed);
    // Still moving (a step lighting): the next paint is asked for from here too, not only from process(), which a
    // host may not be running (Melodee's sleeping instrument).
    if (moving && p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, 0);
    return drew;
}

bool applyScreenEdits (Plugin& p, const hdui::Edits& edits)
{
    bool changed = false, pressed = false;
    auto set = [&](int index, float value) {
        const auto& param = paramTable[index];
        value = clampParam (param, value);
        if (p.values[index].exchange (value, std::memory_order_relaxed) == value) return;
        p.outgoing.fetch_or (1ull << index, std::memory_order_release);
        p.mainChanged.store (true, std::memory_order_release);
        textMoved (p, param.id);
        changed = true;
    };
    for (int i = 0; i < edits.count; ++i)
    {
        const auto& edit = edits.list[i];
        const int index = paramIndex (edit.id);
        if (index < 0)
            continue;
        if (edit.press)
        {
            if (edit.id == ParamId::regen && valueOf(p, ParamId::seedMode) >= .5f)
                set(paramIndex(ParamId::seed), nextPanelSeed(uint16_t(valueOf(p, ParamId::seed))));
            p.pressedAt.store (steadyMs(), std::memory_order_release);
            p.presses.fetch_or (1ull << index, std::memory_order_release);
            pressed = true;
        }
        else set(index, edit.value);
    }
    // The host's own copy of the values: read again now (this is a main-thread call), since a host may not run the
    // plug-in soon enough to hear them from process() (Melodee does not run a sleeping instrument, and its
    // request_flush waits for the next block). The output events still follow for hosts that record them.
    if (changed && p.hostParams != nullptr)
    {
        if (p.hostParams->rescan != nullptr)
            p.hostParams->rescan (p.host, CLAP_PARAM_RESCAN_VALUES);
        if (p.hostParams->request_flush != nullptr)
            p.hostParams->request_flush (p.host);
    }
    // A press, or a value the engine should take: ask to be run (a host that put the plug-in to sleep wakes it).
    if ((changed || pressed) && p.host != nullptr && p.host->request_process != nullptr)
        p.host->request_process (p.host);
    return changed || pressed;
}

bool screenInput (const void* plugin, const melodee_screen_input_t* e)
{
    if (plugin == nullptr || e == nullptr || e->kind > MELODEE_SCREEN_STEP)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    hdui::Edits edits;
    auto* screen = p.openScreen();
    if (!screen) return false;
    const bool used = screen->input ((hdui::Key) e->kind, e->value, e->shift != 0, edits);
    const bool active = applyScreenEdits (p, edits);
    if (used && p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, active ? MELODEE_SCREEN_RUN : 0);
    return used;
}

void screenControls (const void* plugin, uint32_t ids[3])
{
    if (plugin == nullptr || ids == nullptr)
        return;
    uint32_t chosen[3] { hdui::noParam, hdui::noParam, hdui::noParam };
    if (auto* screen = of (static_cast<const clap_plugin*> (plugin)).openScreen())
        screen->knobs (chosen);
    for (int k = 0; k < 3; ++k)
        ids[k] = chosen[k] == hdui::noParam ? MELODEE_SCREEN_NO_CONTROL : chosen[k];
}

const melodee_screen_t screenExtension { screenDraw, screenInput, screenControls };

#ifdef TBMPC_SP16
Plugin& panelPlugin(const void* plugin) { return of(static_cast<const clap_plugin*>(plugin)); }
void wakePanel(Plugin& p)
{
    if (p.host != nullptr && p.host->request_process) p.host->request_process(p.host);
}

bool hasGesture16 (const Plugin& p, uint32_t id)
{
    for (int i = 0; i < p.openGestureCount; ++i)
        if (p.openGestures[i] == id)
            return true;
    return false;
}

bool listHas16 (const uint32_t* ids, int count, uint32_t id)
{
    for (int i = 0; i < count; ++i)
        if (ids[i] == id)
            return true;
    return false;
}

void syncPanelGestures (Plugin& p, const uint32_t nextIds[2], int nextCount, const hdui::Edits& edits)
{
    bool changed = false, pressed = false, gestureChanged = false;
    if (nextCount > 0)
    {
        int kept = 0;
        for (int i = 0; i < p.openGestureCount; ++i)
        {
            if (listHas16 (nextIds, nextCount, p.openGestures[i]))
                p.openGestures[kept++] = p.openGestures[i];
            else
            {
                pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, p.openGestures[i]);
                gestureChanged = true;
            }
        }
        p.openGestureCount = kept;
        for (int i = 0; i < nextCount; ++i)
        {
            if (! hasGesture16 (p, nextIds[i]) && p.openGestureCount < 2)
            {
                pushScreenEvent (p, Plugin::ScreenEvKind::GestureBegin, nextIds[i]);
                p.openGestures[p.openGestureCount++] = nextIds[i];
                gestureChanged = true;
            }
        }
    }
    auto set = [&] (int index, float value) {
        const auto& param = paramTable[index];
        value = clampParam (param, value);
        if (p.values[index].exchange (value, std::memory_order_relaxed) == value)
            return;
        p.mainChanged.store (true, std::memory_order_release);
        textMoved (p, param.id);
        const bool standalone = ! hasGesture16 (p, param.id);
        if (standalone)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureBegin, param.id);
        pushScreenEvent (p, Plugin::ScreenEvKind::ParamValue, param.id, value);
        if (standalone)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, param.id);
        changed = true;
    };
    for (int i = 0; i < edits.count; ++i)
    {
        const auto& edit = edits.list[i];
        const int index = paramIndex (edit.id);
        if (index < 0)
            continue;
        if (edit.press)
        {
            if (edit.id == ParamId::regen && valueOf (p, ParamId::seedMode) >= .5f)
                set (paramIndex (ParamId::seed), nextPanelSeed (uint16_t (valueOf (p, ParamId::seed))));
            p.pressedAt.store (steadyMs(), std::memory_order_release);
            p.presses.fetch_or (1ull << index, std::memory_order_release);
            pressed = true;
        }
        else
            set (index, edit.value);
    }
    if (nextCount == 0 && p.openGestureCount > 0)
    {
        for (int i = 0; i < p.openGestureCount; ++i)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, p.openGestures[i]);
        p.openGestureCount = 0;
        gestureChanged = true;
    }
    if ((changed || gestureChanged) && p.hostParams != nullptr)
    {
        if (changed && p.hostParams->rescan != nullptr)
            p.hostParams->rescan (p.host, CLAP_PARAM_RESCAN_VALUES);
        if (p.hostParams->request_flush != nullptr)
            p.hostParams->request_flush (p.host);
    }
    if ((changed || pressed || gestureChanged) && p.host != nullptr && p.host->request_process != nullptr)
        p.host->request_process (p.host);
}

int panelSteps (const Plugin& p) { return int(valueOf(p, ParamId::steps)); }

void notifyStepBank (Plugin& p)
{
    if (p.hostRemote != nullptr && p.hostRemote->changed != nullptr)
        p.hostRemote->changed(p.host);
}

void suggestPanelPage (Plugin& p, int previousKnobPage)
{
    if (p.panel.knobPage() != previousKnobPage && p.hostRemote != nullptr && p.hostRemote->suggest_page != nullptr)
        p.hostRemote->suggest_page (p.host, (clap_id) p.panel.knobPage());
}

void updateStepReadbacks (Plugin& p, const PatternView& previous)
{
    const auto& now = p.panel.shown;
    if (previous.seed != now.seed || previous.gates != now.gates
        || previous.accents != now.accents || previous.slides != now.slides
        || !std::equal(std::begin(previous.generatedPitch),std::end(previous.generatedPitch),
                       std::begin(now.generatedPitch)))
        rescanStepValues(p);
    if (previous.steps != now.steps) notifyStepBank(p);
}

void panelCloseCommon (Plugin& p)
{
    p.panelOpen.store(false, std::memory_order_release);
    p.showEnvelope.store(false,std::memory_order_relaxed);
    p.envelopeLevel.store(0,std::memory_order_relaxed);
    p.panel.close();
    p.panel.performPitchEdit = false;
    if (p.panel.patternSetup)
    {
        p.panel.patternSetup = false;
        notifyStepBank(p);
    }
    p.previewRequested.store(false, std::memory_order_release);
    p.touchedStep.store(-1, std::memory_order_release);
    if (p.openGestureCount > 0)
    {
        for (int i = 0; i < p.openGestureCount; ++i)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, p.openGestures[i]);
        p.openGestureCount = 0;
        if (p.hostParams != nullptr && p.hostParams->request_flush != nullptr)
            p.hostParams->request_flush (p.host);
        if (p.active)
            wakePanel (p);
    }
}

void panelOpen(const void* plugin)
{
    if (plugin == nullptr) return;
    auto& p = panelPlugin(plugin);
    p.panel.dirty = true;
    p.panelOpen.store(true, std::memory_order_release);
    wakePanel(p);
}
void panelClose(const void* plugin)
{
    if (plugin == nullptr) return;
    panelCloseCommon(panelPlugin(plugin));
}
// Before the first block of a recalled or pending seed, generate it without advancing the live clock.
PatternView requestedPattern(Plugin& p)
{
    std::array<float,scoreParameters.size()> inputs;
    for (size_t i=0; i<inputs.size(); ++i)
        inputs[i] = valueOf(p,scoreParameters[i]);
    if (!p.recallDirty && inputs == p.recalledInputs) return p.recalledPattern;

    float values[paramCount];
    for (uint32_t i=0; i<paramCount; ++i)
        values[i] = p.values[i].load(std::memory_order_relaxed);
    Engine preview;
    preview.start(values);
    preview.setStepEdits(p.manual);
    p.recallDirty = false;
    p.recalledInputs = inputs;
    p.recalledPattern = scoreOf(preview.sequencer());
    return p.recalledPattern;
}
PatternView panelPattern(Plugin& p)
{
    const uint32_t serial = p.recallSerial.load(std::memory_order_relaxed);
    if (p.publishedRecall.load(std::memory_order_acquire)==serial)
        return p.patternState.read();
    return requestedPattern(p);
}
bool panelRender(const void* plugin, const sixteen_screen_surface_v1_t* s, bool full)
{
    if (!plugin || !s || !s->pixels || s->width != SIXTEEN_SCREEN_V1_WIDTH || s->height != SIXTEEN_SCREEN_V1_HEIGHT || s->stride < s->width)
        return false;
    auto& p = panelPlugin(plugin);
    const bool preview=p.previewRequested.load(std::memory_order_acquire);
    p.panel.dirty |= preview!=p.panel.localPlay;
    p.panel.localPlay=preview;
    const auto before = p.panel.shown;
    p.showEnvelope.store(p.panel.bank == sp16::performPage,std::memory_order_relaxed);
    const bool painted = p.panel.render(*s, full, panelPattern(p), p.values,
                                        p.envelopeLevel.load(std::memory_order_relaxed));
    updateStepReadbacks(p, before);
    return painted;
}
bool panelControlEnabled(const Plugin& p,uint32_t id)
{
    return sp16::controlEnabled(id,int(valueOf(p,ParamId::filter)),int(valueOf(p,ParamId::glide)),int(valueOf(p,ParamId::mode)));
}
bool panelKnobs(const void* plugin, uint32_t ids[6], char label[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE])
{
    if (plugin == nullptr || ids == nullptr || label == nullptr) return false;
    const auto& p=panelPlugin(plugin);
    const int page = p.panel.knobPage();
    const auto knobs = p.panel.knobIds(page, panelSteps(p));
    for (std::size_t i=0; i<knobs.size(); ++i)
        ids[i]=panelControlEnabled(p,knobs[i]) ? knobs[i] : SIXTEEN_SCREEN_V1_INVALID_PARAM_ID;
    std::snprintf(label, SIXTEEN_SCREEN_V1_TAB_NAME_SIZE, "%s", p.panel.knobPageName(page));
    return true;
}

// clap.remote-controls (SPEC 6.2): all 6 SP-16 banks, slots 7-8 unbound.
uint32_t remoteControlsCount (const clap_plugin*) { return (uint32_t) std::size (sp16::banks); }
bool remoteControlsGet (const clap_plugin* plugin, uint32_t index, clap_remote_controls_page_t* page)
{
    if (plugin == nullptr || page == nullptr || index >= std::size (sp16::banks))
        return false;
    const auto& p = of (plugin);
    const auto knobs = p.panel.knobIds(int(index), panelSteps(p));
    *page = {};
    std::snprintf (page->section_name, sizeof (page->section_name), "SLINK");
    page->page_id = index;
    std::snprintf (page->page_name, sizeof (page->page_name), "%s", p.panel.knobPageName(int(index)));
    for (std::size_t i = 0; i < 6; ++i)
    {
        const uint32_t id = knobs[i];
        page->param_ids[i] = (id != SIXTEEN_SCREEN_V1_INVALID_PARAM_ID && panelControlEnabled (p, id)) ? id : CLAP_INVALID_ID;
    }
    page->param_ids[6] = CLAP_INVALID_ID;
    page->param_ids[7] = CLAP_INVALID_ID;
    page->is_for_preset = false;
    return true;
}
const clap_plugin_remote_controls_t remoteControlsExtension { remoteControlsCount, remoteControlsGet };

// clap.timer-support: drives the 60 Hz Thorn crest/face/storm motion under screen/2.
void pluginOnTimer (const clap_plugin* plugin, clap_id timerId)
{
    auto& p = of (plugin);
    if (timerId == p.screenTimerId && p.panelOpen.load (std::memory_order_relaxed))
        askRedraw16 (p);
}
const clap_plugin_timer_support_t timerExtension { pluginOnTimer };

void publishStepEdit (Plugin& p);

bool panelTurnCommon(const void* plugin, int32_t delta, bool suggest)
{
    if (plugin == nullptr) return false;
    auto& p = panelPlugin(plugin);
    auto& panel = p.panel;
    if (panel.performPitchEdit && delta != 0)
    {
        const auto& score = panel.shown;
        if (panel.gesture != sp16::Panel::Gesture::none || score.steps == 0) return true;
        applyStepRequests(p);
        const int step = panel.thorn.selectedStep(score);
        const uint16_t seed = uint16_t(score.seed);
        const int before = p.manual.seed == seed ? sp16::StepEdits::pitch(p.manual.cells[step]) : 0;
        const int after = int(std::clamp<int64_t>(int64_t(before)+delta,-127,127));
        if (before != after)
        {
            if (p.manual.seed != seed) p.manual = {};
            p.manual.seed = seed;
            p.manual.setPitch(step,after);
            publishStepEdit(p);
        }
        return true;
    }
    const int selected = panel.thorn.selected;
    const bool used = panel.turn(delta, panelSteps(p));
    if (used && selected != p.panel.thorn.selected)
    {
        if (suggest && p.panel.bank == sp16::patternPage && !p.panel.patternSetup)
            notifyStepBank(p);
        if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
    }
    return used;
}
void auditionPanelStep(Plugin& p, int step)
{
    if (valueOf(p,ParamId::mode)>=.5f) return;
    p.touchedAt.store(steadyMs(),std::memory_order_release);
    p.touchedStep.store(step,std::memory_order_release);
    wakePanel(p);
}
bool panelPushCommon(const void* plugin, bool suggest, int target = -1)
{
    if (plugin == nullptr) return false;
    auto& p = panelPlugin(plugin);
    auto& panel = p.panel;
    const int previousKnobPage = panel.knobPage();
    const int prevBank = panel.bank, previous = panel.thorn.selectedStep(panel.shown);
    const bool newStep = target >= 0 && target != previous;
    if (prevBank == sp16::patternPage)
    {
        if (newStep)
        {
            panel.release();
            panel.thorn.selected = target;
            if (suggest && !panel.patternSetup) notifyStepBank(p);
        }
        if (!panel.shown.running)
            auditionPanelStep(p,std::clamp(panel.thorn.selected,0,panelSteps(p)-1));
        if (!newStep) return true;
    }
    else if (prevBank == sp16::performPage)
    {
        if (newStep)
            panel.thorn.selected = target;
        panel.setPerformPitchEdit(newStep || !panel.performPitchEdit);
    }
    else
        panel.select((prevBank+1) % std::size(sp16::banks));
    uint32_t ids[2] = { hdui::noParam, hdui::noParam };
    hdui::Edits none;
    syncPanelGestures(p, ids, p.panel.activeDragParams(ids), none);
    if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
    if (suggest) suggestPanelPage(p, previousKnobPage);
    return true;
}
bool panelTurn(const void* plugin, int32_t delta) { return panelTurnCommon(plugin, delta, false); }
bool panelPush(const void* plugin) { return panelPushCommon(plugin, false); }
void publishStepEdit(Plugin& p)
{
    // Commit an edited random pattern to its displayed seed, including during playback.
    if (valueOf(p,ParamId::seedMode)<.5f)
    {
        hdui::Edits lock;
        lock.set(ParamId::seed,float(p.manual.seed));
        lock.set(ParamId::seedMode,1);
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        syncPanelGestures(p, ids, p.panel.activeDragParams(ids), lock);
    }
    p.stepExchange.publish(p.manual);
    p.recallDirty = true;
    rescanStepValues(p);
    const auto* state=static_cast<const clap_host_state*>(p.host->get_extension(p.host,CLAP_EXT_STATE));
    if (state && state->mark_dirty) state->mark_dirty(p.host);
    wakePanel(p);
}

void applyStepRequests (Plugin& p)
{
    if (!p.stepRequestsPending.exchange(false, std::memory_order_acq_rel)) return;
    auto score = panelPattern(p);
    // Encoder events carry the host's seed. Between clocks the live sequencer may still
    // be playing the previous one. Bind the edit to its requested seed before a save.
    if (score.seed != int(valueOf(p,ParamId::seed)) || score.steps != int(valueOf(p,ParamId::steps)))
        score = requestedPattern(p);
    const uint32_t recall = p.recallSerial.load(std::memory_order_acquire);
    auto edited = p.manual.seed == score.seed ? p.manual : sp16::StepEdits {};
    edited.seed = uint16_t(score.seed);
    bool changed = false;
    for (int i = 0; i < sp16::stepParamCount; ++i)
    {
        const uint64_t request = p.stepRequests[i].exchange(0, std::memory_order_acq_rel);
        if (!request) continue;
        const int step = stepNumber(i), next = int(request & 255u) - 128;
        if (uint32_t(request >> 32) != recall || uint16_t(request >> 8) != score.seed || step >= score.steps)
            continue;
        const auto lane = sp16::StepLane(int(sp16::StepLane::pitch) + stepLane(i));
        const uint16_t cell = edited.cells[step];
        if (lane == sp16::StepLane::pitch)
            edited.setPitch(step, next);
        else if (sp16::StepEdits::flag(cell, lane, (stepBits(score, lane) >> step) & 1u) != (next != 0))
            edited.setFlag(step, lane, next != 0);
        changed |= cell != edited.cells[step];
    }
    if (changed)
    {
        p.manual = edited;
        publishStepEdit(p);
    }
    else
        rescanStepValues(p); // discard stale host values when the displayed pattern has already changed
}

bool dragStep(Plugin& p,int x,int y,bool down,bool suggest)
{
    auto& panel=p.panel;
    if (panel.shown.seed!=panel.gestureSeed) { panel.release(); return false; }
    const auto lane=panel.lane;
    // Keep the original lane and bank while the finger crosses a cell edge.
    const int step=lane==sp16::StepLane::pitch ? panel.startStep : panel.stepAt(x,panel.startY);
    if (step<0 || step>=panel.shown.steps) return true;
    // A scrub auditions cells only while the finger stays in the original row.
    if (lane==sp16::StepLane::number && !down && !panel.stepHeaderContains(step,y))
        return true;
    const int previous=panel.finger;
    panel.finger=step;
    const bool rebind = suggest && panel.thorn.selected != step && panel.bank == sp16::patternPage && !panel.patternSetup;
    panel.thorn.selected=step;
    if (rebind) notifyStepBank(p);
    if (panel.bank != sp16::patternPage && panel.bank != sp16::performPage)
        panel.dirty |= previous!=step;
    if (lane==sp16::StepLane::number)
    {
        if (down || previous!=step)
            auditionPanelStep(p,step);
        return true;
    }
    const int offset=std::clamp(panel.startOffset+int(std::round((panel.startY-y)/7.0)),-127,127);
    if (lane==sp16::StepLane::pitch && (down || (offset==panel.startOffset && panel.gestureSeed!=p.manual.seed)))
        return true;
    if (p.manual.seed!=panel.gestureSeed)
    {
        p.manual={};
        p.manual.seed=panel.gestureSeed;
    }
    if (lane==sp16::StepLane::pitch)
    {
        if (sp16::StepEdits::pitch(p.manual.cells[step])==offset) return true;
        p.manual.setPitch(step,offset);
    }
    else
    {
        if (!down && previous==step) return true;
        const int from=previous<0 ? step : previous;
        for (int i=std::min(from,step);i<=std::max(from,step);++i)
            p.manual.setFlag(i,lane,panel.paintOn);
    }
    publishStepEdit(p);
    return true;
}

bool dragControl(Plugin& p,int x,int y)
{
    using Panel=sp16::Panel;
    using namespace ParamId;
    auto& panel=p.panel;
    hdui::Edits edits;
    if (panel.gesture==Panel::Gesture::filterXY)
    {
        edits.set(cutoff,float(std::clamp(x,Panel::plotLeft,Panel::plotRight)-Panel::plotLeft)/(Panel::plotRight-Panel::plotLeft));
        edits.set(resonance,float(Panel::plotBottom-std::clamp(y,Panel::plotTop,Panel::plotBottom))/(Panel::plotBottom-Panel::plotTop));
    }
    else if (panel.gesture==Panel::Gesture::performXY)
    {
        const int pad = panel.performLane;
        const auto bounds = Panel::performPad(pad);
        const int horizontal = std::clamp(x,bounds.x,bounds.x+bounds.w-1)-bounds.x;
        const int vertical = bounds.y+bounds.h-1-std::clamp(y,bounds.y,bounds.y+bounds.h-1);
        edits.set(Panel::performAxes[pad][0],float(horizontal)/(bounds.w-1));
        edits.set(Panel::performAxes[pad][1],float(vertical)/(bounds.h-1));
    }
    else if (panel.gesture==Panel::Gesture::lfoXY)
    {
        const int lane=panel.lfoLane, left=Panel::padLeft(lane), right=Panel::padLeft(lane+1)-1;
        constexpr float rateRange = lfoMaxRate / lfoMinRate;
        constexpr int height = Panel::lfoBottom - Panel::lfoTop;
        constexpr float fine = .25f;
        const auto& locks = panel.lfoLocks[lane];
        if (!locks.rate)
        {
            const float rate = locks.depth
                ? panel.lfoStartRate * std::pow(rateRange, fine * (std::clamp(x,left,right)-panel.startX) / (right-left))
                : lfoMinRate * std::pow(rateRange, float(std::clamp(x,left,right)-left) / (right-left));
            edits.set(Panel::lfoRateParam(lane),rate);
        }
        if (!locks.depth)
        {
            const float depth = locks.rate ? panel.lfoStartDepth + fine * (panel.startY-std::clamp(y,Panel::lfoTop,Panel::lfoBottom)) / height
                : float(Panel::lfoBottom-std::clamp(y,Panel::lfoTop,Panel::lfoBottom)) / height;
            edits.set(Panel::lfoDepthParam(lane),depth);
        }
    }
    else if (panel.gesture==Panel::Gesture::parameter)
    {
        if (!panelControlEnabled(p,panel.dragParam)) return false;
        const auto& param=paramTable[paramIndex(panel.dragParam)];
        const int dx=x-panel.startX, dy=panel.startY-y;
        const int distance=std::abs(dx)>std::abs(dy) ? dx : dy;
        const float delta=param.kind==Kind::continuous ? distance*(param.max-param.min)/140.f : std::round(distance/8.f);
        edits.set(param.id,panel.startValue+delta);
    }
    else return false;
    uint32_t ids[2] = { hdui::noParam, hdui::noParam };
    syncPanelGestures(p, ids, panel.activeDragParams(ids), edits);
    return true;
}

bool panelTouchCommon(const void* plugin, int32_t phase, int32_t x, int32_t y, bool suggest)
{
    if (plugin == nullptr) return false;
    using Panel=sp16::Panel;
    auto& p = panelPlugin(plugin);
    auto& panel = p.panel;
    const int previousKnobPage = panel.knobPage();
    auto finalize = [&] (bool used) {
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        hdui::Edits none;
        syncPanelGestures(p, ids, panel.activeDragParams(ids), none);
        if (used && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        if (suggest) suggestPanelPage(p, previousKnobPage);
        return used;
    };
    if (phase == SIXTEEN_TOUCH_UP)
    {
        const bool held=panel.gesture!=Panel::Gesture::none;
        const bool partialStep = panel.gesture==Panel::Gesture::steps
            && (panel.bank==sp16::patternPage || panel.bank==sp16::performPage);
        panel.release();
        panel.dirty |= held && !partialStep;
        return finalize(held);
    }
    if (phase==SIXTEEN_TOUCH_MOVE)
    {
        const bool used = panel.gesture==Panel::Gesture::steps ? dragStep(p,x,y,false,suggest) : dragControl(p,x,y);
        if (used && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return used;
    }
    if (phase!=SIXTEEN_TOUCH_DOWN) return false;
    applyStepRequests(p);
    panel.release();
    panel.startX=x;
    panel.startY=y;
    if (x < 0 || x >= SIXTEEN_SCREEN_DEFAULT_WIDTH || y < 0 || y >= SIXTEEN_SCREEN_DEFAULT_HEIGHT)
        return finalize(false);
    const int tab = sp16::Panel::tabAt(x,y);
    if (tab >= 0)
    {
        panel.select(tab);
        return finalize(true);
    }
    if (x>=186 && x<518 && y>=6 && y<96)
    {
        panel.thorn.heldCamera=!panel.thorn.heldCamera;
        return finalize(true);
    }
    if (sp16::patternSetupButton.contains(x,y))
    {
        panel.patternSetup = !panel.patternSetup;
        panel.dirty = true;
        notifyStepBank(p);
        return finalize(true);
    }
    if (panel.bank==sp16::patternPage && x>=528 && x<620 && y>=6 && y<96 && panel.shown.steps>16)
    {
        panel.thorn.selected=panel.thorn.selected>=16?0:16;
        if (suggest && !panel.patternSetup) notifyStepBank(p);
        return finalize(true);
    }
    if (sp16::transportButton.contains(x,y))
    {
        const bool preview=p.previewRequested.load(std::memory_order_acquire);
        if ((panel.shown.running && !preview) || valueOf(p,ParamId::mode)>=.5f) return finalize(false);
        p.previewRequested.store(!preview,std::memory_order_release);
        wakePanel(p);
        return finalize(true);
    }
    const bool regen = sp16::regenButton.contains(x,y);
    const bool back = x>=7 && x<72 && y>=50 && y<96;
    if (regen || back)
    {
        hdui::Edits edits;
        edits.press(regen ? ParamId::regen : ParamId::seedBack);
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        syncPanelGestures(p, ids, 0, edits);
        if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return true;
    }
    auto captureParam=[&](uint32_t id) {
        if (!panelControlEnabled(p,id)) return finalize(false);
        panel.gesture=Panel::Gesture::parameter;
        panel.dragParam=id;
        panel.startValue=valueOf(p,id);
        return finalize(true);
    };
    if (x>=72 && x<179 && y>=50 && y<96) return captureParam(ParamId::seed);
    if (x>=sp16::gridLeft && x<sp16::gridLeft+sp16::controls::scaleKey.w && y>=252 && y<279) return captureParam(x<37 ? ParamId::root : ParamId::scale);
    if (panel.bank==sp16::performPage)
    {
        const int pad = Panel::performPadAt(x,y);
        if (pad>=0)
        {
            panel.gesture = Panel::Gesture::performXY;
            panel.performLane = pad;
            panel.dirty = true;
            return finalize(dragControl(p,x,y));
        }
    }
    if (panel.bank==sp16::voicePage)
    {
        const int card = panel.ribbonColumnAt(x,y);
        if (card>=0) return captureParam(sp16::voiceControls[card]);
        if (x<Panel::plotLeft || x>Panel::plotRight || y<Panel::plotTop || y>Panel::plotBottom) return finalize(false);
        panel.gesture=Panel::Gesture::filterXY;
        const bool used = dragControl(p,x,y);
        if (used && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return used;
    }
    if (panel.bank==sp16::lfoPage)
    {
        const int lane=x>=Panel::padLeft(1);
        const int left=Panel::padLeft(lane);
        if (x<left || x>=Panel::padLeft(lane+1) || y<103 || y>=244) return finalize(false);
        auto& locks = panel.lfoLocks[lane];
        if (Panel::lfoLockCell(lane,0).contains(x,y) || Panel::lfoLockCell(lane,1).contains(x,y))
        {
            bool& locked = Panel::lfoLockCell(lane,0).contains(x,y) ? locks.rate : locks.depth;
            locked = !locked;
            panel.dirty = true;
            return finalize(true);
        }
        for (int i=0; i<int(LfoShape::count); ++i)
            if (Panel::lfoShapeCell(lane,i).contains(x,y))
            {
                hdui::Edits edits;
                edits.set(Panel::lfoShapeParam(lane),float(i));
                uint32_t ids[2] = { hdui::noParam, hdui::noParam };
                syncPanelGestures(p, ids, 0, edits);
                return finalize(true);
            }
        if (y<Panel::lfoTop)
            return captureParam(x<left+242 ? Panel::lfoRateParam(lane) : Panel::lfoDepthParam(lane));
        if (y>Panel::lfoBottom)
            return finalize(false);
        if (locks.rate && locks.depth) return finalize(true);
        panel.gesture=Panel::Gesture::lfoXY;
        panel.lfoLane=lane;
        if (locks.rate || locks.depth)
        {
            panel.lfoStartRate = valueOf(p,Panel::lfoRateParam(lane));
            panel.lfoStartDepth = valueOf(p,Panel::lfoDepthParam(lane));
            return finalize(true);
        }
        const bool used = dragControl(p,x,y);
        if (used && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return used;
    }
    if (const int choice = panel.slideChoiceAt(x,y); choice >= 0)
    {
        hdui::Edits edits;
        edits.set(ParamId::glide,float(choice));
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        syncPanelGestures(p, ids, 0, edits);
        if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return true;
    }
    const int ribbonColumn = panel.ribbonColumnAt(x,y);
    if (ribbonColumn >= 0 && (panel.bank != sp16::slidePage || ribbonColumn > 0))
        return captureParam(sp16::banks[panel.bank].ids[ribbonColumn]);
    const int step=panel.stepAt(x,y);
    if (step<0) return finalize(false);
    panel.lane=panel.bank==sp16::patternPage ? Panel::patternLane(y)
        : panel.stepHeaderContains(step,y) ? sp16::StepLane::number : sp16::StepLane::pitch;
    if (panel.lane==sp16::StepLane::number && valueOf(p,ParamId::mode)>=.5f
        && panel.bank!=sp16::patternPage && panel.bank!=sp16::performPage)
        return finalize(false);
    panel.gesture=Panel::Gesture::steps;
    panel.startStep=step;
    panel.gestureSeed=uint16_t(panel.shown.seed);
    panel.startOffset=p.manual.seed==panel.gestureSeed ? sp16::StepEdits::pitch(p.manual.cells[step]) : 0;
    panel.thorn.capturedBank=step/16*16;
    const auto bits=panel.lane==sp16::StepLane::gate ? panel.shown.gates :
                    panel.lane==sp16::StepLane::accent ? panel.shown.accents : panel.shown.slides;
    // A second gesture can arrive before the next audio block publishes its view.
    const bool generated=(bits>>step)&1;
    panel.paintOn=!generated;
    if (panel.lane>=sp16::StepLane::gate && p.manual.seed==panel.gestureSeed)
        panel.paintOn=!sp16::StepEdits::flag(p.manual.cells[step],panel.lane,generated);
    const bool used = dragStep(p,x,y,true,suggest);
    return finalize(used);
}
bool panelTouch(const void* plugin, int32_t phase, int32_t x, int32_t y) { return panelTouchCommon(plugin, phase, x, y, false); }

// org.sixteen.screen/2 (SPEC 9.1)
bool panelV2PreferredSize (const void*, uint16_t* w, uint16_t* h)
{
    if (w == nullptr || h == nullptr) return false;
    *w = SIXTEEN_SCREEN_DEFAULT_WIDTH;
    *h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    return true;
}
void panelV2Open (const void* plugin, uint16_t, uint16_t)
{
    if (plugin == nullptr) return;
    auto& p = panelPlugin(plugin);
    p.panel.dirty = true;
    p.panelOpen.store(true, std::memory_order_release);
    clearRedraw16(p);
    if (p.screenTimerId == CLAP_INVALID_ID && p.hostTimer != nullptr && p.hostTimer->register_timer != nullptr)
    {
        clap_id id = CLAP_INVALID_ID;
        if (p.hostTimer->register_timer (p.host, 40u, &id))
            p.screenTimerId = id;
    }
    if (p.hostRemote != nullptr && p.hostRemote->suggest_page != nullptr)
        p.hostRemote->suggest_page (p.host, (clap_id) p.panel.knobPage());
    wakePanel(p);
    askRedraw16(p);
}
void panelV2Close (const void* plugin)
{
    if (plugin == nullptr) return;
    auto& p = panelPlugin(plugin);
    if (p.screenTimerId != CLAP_INVALID_ID && p.hostTimer != nullptr && p.hostTimer->unregister_timer != nullptr)
    {
        p.hostTimer->unregister_timer (p.host, p.screenTimerId);
        p.screenTimerId = CLAP_INVALID_ID;
    }
    panelCloseCommon(p);
}
uint32_t panelV2Render (const void* plugin, const sixteen_screen_surface_t* s, bool full,
                        sixteen_screen_rect_t* dirty, uint32_t maxDirty)
{
    if (!plugin || !s || !s->pixels
        || s->struct_size < offsetof (sixteen_screen_surface_t, now_ms) + sizeof (s->now_ms)
        || s->version != SIXTEEN_SCREEN_VERSION || s->stride < s->width)
        return 0;
    auto& p = panelPlugin(plugin);
    clearRedraw16(p);
    const bool preview = p.previewRequested.load(std::memory_order_acquire);
    p.panel.dirty |= preview != p.panel.localPlay;
    p.panel.localPlay = preview;
    const auto before = p.panel.shown;
    p.showEnvelope.store(p.panel.bank == sp16::performPage,std::memory_order_relaxed);
    const uint32_t painted = p.panel.renderV2(s->pixels, s->width, s->height, s->stride, s->now_ms, full,
                                             panelPattern(p), p.values,
                                             p.envelopeLevel.load(std::memory_order_relaxed), dirty, maxDirty);
    if (p.panel.envelopeAnimating()) askRedraw16(p);
    updateStepReadbacks(p, before);
    return painted;
}
bool panelV2Touch (const void* plugin, int32_t phase, int32_t x, int32_t y) { return panelTouchCommon(plugin, phase, x, y, true); }
bool panelV2Turn (const void* plugin, int32_t delta) { return panelTurnCommon(plugin, delta, true); }
bool panelV2Push (const void* plugin) { return panelPushCommon(plugin, true); }
bool panelPushAt(const void* plugin, int32_t x, int32_t y)
{
    if (!plugin) return false;
    const auto& panel = panelPlugin(plugin).panel;
    if (panel.bank != sp16::patternPage && panel.bank != sp16::performPage) return false;
    const int step = panel.stepAt(x,y);
    return step >= 0 && panelPushCommon(plugin,true,step);
}

const SlinkSelectorPointer selectorPointerExtension {panelPushAt};
const sixteen_plugin_screen_t panelV2Extension { sizeof (sixteen_plugin_screen_t),
                                                 SIXTEEN_SCREEN_VERSION,
                                                 panelV2PreferredSize,
                                                 panelV2Open,
                                                 panelV2Close,
                                                 panelV2Render,
                                                 panelV2Touch,
                                                 panelV2Turn,
                                                 panelV2Push };
const sixteen_plugin_screen_v1_t panelExtension {panelOpen, panelClose, panelRender, panelTouch, panelTurn, panelPush, panelKnobs};
#endif

const void* pluginExtension (const clap_plugin*, const char* id)
{
#ifdef TBMPC_SP16
    if (std::strcmp(id, SIXTEEN_EXT_SCREEN) == 0) return &panelV2Extension;
    if (std::strcmp(id, SIXTEEN_EXT_SCREEN_V1) == 0) return &panelExtension;
    if (std::strcmp(id, slinkSelectorPointerExt) == 0) return &selectorPointerExtension;
    if (std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS) == 0 || std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT) == 0)
        return &remoteControlsExtension;
    if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) return &timerExtension;
#endif
    if (std::strcmp (id, MELODEE_SCREEN_CLAP) == 0) return &screenExtension;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &paramsExtension;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0) return &stateExtension;
    if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0) return &audioExtension;
    if (std::strcmp (id, CLAP_EXT_NOTE_PORTS) == 0) return &noteExtension;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0) return &presetExtension;
    return nullptr;
}

// The host's call back to the main thread (asked for by textMoved): Cutoff's text changed with Filter, Resonance or
// Peak Spread, or SP-16 remote-controls enablement changed with Filter, Glide or Mode.
void pluginMainThread (const clap_plugin* plugin)
{
    auto& p = of (plugin);
    if (p.textStale.exchange (false, std::memory_order_acquire) && p.hostParams != nullptr && p.hostParams->rescan != nullptr)
        p.hostParams->rescan (p.host, CLAP_PARAM_RESCAN_TEXT);
#ifdef TBMPC_SP16
    serviceScreenQueue(p);
    if (p.stepValuesStale.exchange(false,std::memory_order_acquire)) rescanStepValues(p);
    applyStepRequests(p);
    if (p.remoteStale.exchange (false, std::memory_order_acquire) && p.hostRemote != nullptr && p.hostRemote->changed != nullptr)
        p.hostRemote->changed (p.host);
#endif
}

// Factory -----------------------------------------------------------------------------------------------------

uint32_t factoryCount (const clap_plugin_factory*) { return 1; }
const clap_plugin_descriptor* factoryDescriptor (const clap_plugin_factory*, uint32_t index) { return index == 0 ? &descriptor : nullptr; }

const clap_plugin* factoryCreate (const clap_plugin_factory*, const clap_host* host, const char* id)
{
    if (host == nullptr || id == nullptr || ! clap_version_is_compatible (host->clap_version) || std::strcmp (id, descriptor.id) != 0)
        return nullptr;
    void* memory = ::operator new (sizeof (Plugin), std::align_val_t (64), std::nothrow);
    if (memory == nullptr)
        return nullptr;
    auto* p = new (memory) Plugin();
    p->host = host;
    p->clap = { &descriptor, p, pluginInit, pluginDestroy, pluginActivate, pluginDeactivate, pluginStart, pluginStop,
                pluginReset, pluginProcess, pluginExtension, pluginMainThread };
    return &p->clap;
}

const clap_plugin_factory factory { factoryCount, factoryDescriptor, factoryCreate };

// Preset discovery: one provider, one location inside the plug-in, the presets of presets.h. Nothing to allocate:
// the provider is a constant.
const clap_preset_discovery_provider_descriptor presetProviderDescriptor { CLAP_VERSION, "com.hdslave.tb-mpc-3-p-0.presets",
                                                                           "hdslave Slink presets", "hdslave" };

bool providerInit (const clap_preset_discovery_provider* provider)
{
    const auto* indexer = static_cast<const clap_preset_discovery_indexer*> (provider->provider_data);
    const clap_preset_discovery_location location { CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Factory",
                                                    CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr };
    return indexer->declare_location (indexer, &location);
}

void providerDestroy (const clap_preset_discovery_provider* provider) { delete provider; }

bool providerMetadata (const clap_preset_discovery_provider*, uint32_t kind, const char*, const clap_preset_discovery_metadata_receiver* r)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
        return false;
    const clap_universal_plugin_id plugin { "clap", descriptor.id };
    for (const auto& preset : presetTable)
    {
        if (! r->begin_preset (r, preset.name, preset.key))
            break;
        r->add_plugin_id (r, &plugin);
        r->set_flags (r, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
        r->add_creator (r, "hdslave");
    }
    return true;
}

const void* providerExtension (const clap_preset_discovery_provider*, const char*) { return nullptr; }

uint32_t presetFactoryCount (const clap_preset_discovery_factory*) { return 1; }
const clap_preset_discovery_provider_descriptor* presetFactoryDescriptor (const clap_preset_discovery_factory*, uint32_t index)
{
    return index == 0 ? &presetProviderDescriptor : nullptr;
}
const clap_preset_discovery_provider* presetFactoryCreate (const clap_preset_discovery_factory*, const clap_preset_discovery_indexer* indexer,
                                                           const char* id)
{
    if (indexer == nullptr || id == nullptr || std::strcmp (id, presetProviderDescriptor.id) != 0)
        return nullptr;
    // provider_data holds the indexer, which init() declares the location to.
    return new (std::nothrow) clap_preset_discovery_provider { &presetProviderDescriptor, const_cast<clap_preset_discovery_indexer*> (indexer),
                                                               providerInit, providerDestroy, providerMetadata, providerExtension };
}

const clap_preset_discovery_factory presetFactory { presetFactoryCount, presetFactoryDescriptor, presetFactoryCreate };

bool entryInit (const char*) { return true; }
void entryDeinit() {}
const void* entryFactory (const char* id)
{
    if (std::strcmp (id, CLAP_PLUGIN_FACTORY_ID) == 0) return &factory;
    if (std::strcmp (id, CLAP_PRESET_DISCOVERY_FACTORY_ID) == 0 || std::strcmp (id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == 0)
        return &presetFactory;
    return nullptr;
}
} // namespace
} // namespace tbmpc

extern "C" CLAP_EXPORT const clap_plugin_entry clap_entry { CLAP_VERSION, tbmpc::entryInit, tbmpc::entryDeinit, tbmpc::entryFactory };
