// Slink: a TB-303-style bass synthesizer played by a port of TB-3PO, the random acid sequencer of the
// Ornament & Crime module's Hemisphere firmware, as a CLAP plug-in made for the Akai MPC Sample.
// This file is the CLAP side: the factory, ports, parameters, state, presets and the process call, which cuts the
// block at each event so every change lands on its frame. The sequencer is in tb3po.h, the sound in voice.h, the
// clock between them in engine.h.
#include "engine.h"
#include "params.h"
#include "presets.h"
#include "screen.h"
#ifdef SLINK_SP16
#include "sp16_panel.h"
#include "sp16_selector_pointer.h"
#include <sixteen/transpose.h>
#else
#include "melodee_screen.h"
#include "mpc_host.h"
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
#include <thread>
#include <utility>

namespace slink
{
namespace
{
const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

#ifdef SLINK_SP16
#define SLINK_CLAP_ID "com.hdslave.slink"
#else
#define SLINK_CLAP_ID "com.hdslave.tb-mpc-3-p-0"
#endif

const clap_plugin_descriptor descriptor {
    CLAP_VERSION, SLINK_CLAP_ID, "hdslave Slink", "hdslave", "https://github.com/hdslave/hdslave-Slink-Synth",
    "", "", SLINK_VERSION,
    "An acid-style bass voice (saw or square, diode ladder, accent and slide) played by a generative random acid "
    "sequencer, in time with the host",
    features,
};

#ifndef SLINK_SP16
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

constexpr std::array<uint32_t,7> scoreParameters {ParamId::seed,ParamId::density,ParamId::scale,
    ParamId::root,ParamId::octave,ParamId::transpose,ParamId::steps};

struct Plugin
{
    // --- Group 1: Audio-thread hot state (packed onto two 32 B cache lines = 64 B) ---
    clap_plugin clap {};
    const clap_host* host = nullptr;
    uint64_t engineOutgoing = 0;
    uint32_t appliedRecall = 2; // generation whose knob glides have settled on the audio thread
    uint32_t stepEditsRevision = 0; // cached projectRevision of stepEdits.audio()
    uint32_t seenStepEditSeq = 0; // cached StepEditProject::editSequence()
    uint32_t shownRevision = 0xffffffffu; // the sequencer revision shownPattern's pitches were worked out at
    int16_t shownSteps = -1;
    uint16_t shownSeed = 0;
    int8_t shownPendingDensity = -1; // 0..14 for a stopped audition preview, -1 for the live score
    uint8_t shownCurrent = 0;
    bool shownRunning = false;
    bool processing = false; // audio lifecycle and flush callbacks are serialized
    bool valuesMoved = false; // the host moved a value in this block (audio thread): the page is painted again
#ifdef SLINK_SP16
    bool previewRunning = false; // audio thread only
#endif
    alignas(32) Engine engine;

    // --- Group 2: Audio-written, UI-read atomics (isolated 32 B Cortex-A9 cache line) ---
    alignas(32) std::atomic<uint32_t> publishedRecall {0};
#ifdef SLINK_SP16
    std::atomic<unsigned> envelopeLevel { 0 };
    std::atomic<uint32_t> screenQueueHead { 0 };
    std::atomic<uint32_t> keyUse { 0 }; // the host's last key in Mode: Sequence, counted (sp16::KeyUse)
#endif
    PatternState patternState;

    // --- Group 3: UI/Main-written, Audio-read atomics (isolated 32 B cache line, zero false sharing) ---
    alignas(32) std::atomic<uint32_t> recallSerial {2};
    std::atomic<uint32_t> presses { 0 };
    std::atomic<int> touchedStep { -1 };
#ifdef SLINK_SP16
    std::atomic<uint32_t> screenQueueTail { 0 };
#else
    std::atomic<uint64_t> outgoing { 0 };
#endif
    std::atomic<bool> mainChanged { false }; // the main thread wrote values (a state, a preset, a flush): look at them
#ifdef SLINK_SP16
    std::atomic<bool> panelOpen { false };
    std::atomic<bool> showEnvelope { false };
    std::atomic<bool> previewRequested { false };
    std::atomic<bool> hasDeferredScreen {false};
#else
    std::atomic<bool> screenAnimating { false };
#endif

    // --- Group 4: Cold / shared parameter tables, step edits, queues, and UI state ---
    // stepEdits.middle + editSeq pack onto the tail of Group 3's cache line on SP-16.
    sp16::StepEditProject stepEdits;
    uint32_t engineOutgoingRecall = 0;
    bool active = false;
    PatternView shownPattern {};
    float applied[paramCount] {};
    // Every parameter's value. The audio thread writes it from events; the main thread reads it, and writes it when
    // a state is loaded. The engine notices those at the next block.
    ParameterValue values[paramCount];
    // Cutoff's text reads by Filter, Resonance and Peak Spread: when one of them moves, the host is asked (from the
    // main thread) to read the texts again.
    std::atomic<bool> textStale { false };
    std::atomic<bool> stepValuesStale { false };
    const clap_host_params* hostParams = nullptr;
    // Press/audition age in RENDERED frames (the audio thread counts framesDone; the page stamps the
    // count): a host asleep between press and block ages it not at all, unlike a wall clock. -1: none.
    std::atomic<int64_t> pressedFrame { -1 }, touchedFrame { -1 };
    std::atomic<uint64_t> framesDone { 0 };
    double sampleRate = 44100.0; // activate's rate: half a second of frames for the freshness window
    std::array<uint32_t,sp16::stepParamSlots> defaultStepBits {};
    // Step edits that came while the page saved a mutated pattern, a bit a parameter [audio thread] (makeStepsLater).
    struct { uint64_t rows[2] {}; uint16_t seed = 0; int16_t value[sp16::stepParamCount] {}; } stepsLater;
    PatternView uiPattern {};
    uint32_t uiPatternVersion = 1; // published versions are even
    bool recallDirty = true; // UI thread
    PatternView recalledPattern {};
    std::array<float,scoreParameters.size()> recalledInputs {};
#ifndef SLINK_SP16
    const melodee_screen_host_t* hostScreen = nullptr;
    PageKeys keys;
    // The screen callbacks are serialized by the host. A background instance only publishes its pattern.
    std::unique_ptr<Screen> screen;
    Screen* openScreen()
    {
        if (!screen) screen.reset (new (std::nothrow) Screen (values, patternState));
        return screen.get();
    }
#endif
#ifdef SLINK_SP16
    const clap_host_remote_controls_t* hostRemote = nullptr;
    const sixteen_host_screen_t* hostScreen16 = nullptr;
    const clap_host_timer_support_t* hostTimer = nullptr;
    const clap_host_state* hostState = nullptr;
    clap_id screenTimerId = CLAP_INVALID_ID;
    std::atomic<bool> redraw16Pending { false };
    std::atomic<bool> remoteStale { false };
    std::atomic<bool> screenServiceRequested {false};
    enum class ScreenEvKind : uint8_t { GestureBegin, ParamValue, GestureEnd };
    // hostSets: how many host values its parameter had had when the page set this one (see hostRows).
    struct ScreenEv { ScreenEvKind kind; uint32_t paramId; float value; uint32_t recall; uint32_t hostSets; };
    static constexpr uint32_t screenQueueMask = 255;
    ScreenEv screenQueue[screenQueueMask + 1] {};
    // Main-thread spill for a host that postpones or refuses event delivery. Each parameter
    // needs at most a begin, its last value and an end while none of them can be delivered.
    std::array<ScreenEv, 3 * paramCount> deferredScreen {};
    size_t deferredCount = 0;
    // Host values seen per row while panel values waited (audio thread writes, the page reads when it queues one).
    std::atomic<uint32_t> hostSets[paramCount] {};
    int openGestureCount = 0;
    uint32_t openGestures[2] = { hdui::noParam, hdui::noParam };
    // A value the page changed or a key it pressed, not yet reported to the host's clap.state (main thread).
    bool pageEdited = false;
    sp16::Panel panel;
#endif
};
static_assert (paramCount <= 64, "the screen keeps a bit a row");
static_assert (indexOfId.row[ParamId::regen] < 32 && indexOfId.row[ParamId::seedBack] < 32, "buttons fit in 32-bit presses");

Plugin& of (const clap_plugin* p) { return *static_cast<Plugin*> (p->plugin_data); }

// A press on the page acts at the next block. Its age is counted in rendered frames (framesDone), never
// wall time: a press queued while the host sleeps the plug-in still fires on waking (no frames rendered
// in between), and one queued-then-blocked for half a second of audio is dropped rather than acted on late.
bool pressFresh (const Plugin& p, int64_t stamp)
{
    if (stamp < 0)
        return false;
    const uint64_t grace = uint64_t (p.sampleRate * 0.5);
    const int64_t now = int64_t (p.framesDone.load (std::memory_order_relaxed));
    return stamp <= now && uint64_t (now - stamp) <= grace;
}

float valueOf (const Plugin& p, uint32_t id) { return p.values[paramIndex (id)].load (std::memory_order_relaxed); }

TextContext contextOf (const Plugin& p)
{
    TextContext c;
    c.resonance = valueOf (p, ParamId::resonance);
    c.filter = valueOf (p, ParamId::filter);
    c.spread = valueOf (p, ParamId::peakSpread);
    return c;
}

#ifdef SLINK_SP16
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
    const int row = paramIndex (paramId);
    const uint32_t seen = row >= 0 ? p.hostSets[row].load (std::memory_order_relaxed) : 0;
    const Plugin::ScreenEv event {kind,paramId,value,p.recallSerial.load(std::memory_order_relaxed),seen};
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
#ifdef SLINK_SP16
    if (id == ParamId::filter || id == ParamId::glide || id == ParamId::mode)
        ask |= ! p.remoteStale.exchange (true, std::memory_order_acq_rel);
#endif
    if (ask && p.host != nullptr && p.host->request_callback != nullptr)
        p.host->request_callback (p.host); // once until the main thread has read them again
}

// A report the host refused waits for its next callback: ask for one, since a host may not run a sleeping instrument.
void askToReport (Plugin& p)
{
    if (p.active) p.host->request_process (p.host);
    else if (p.hostParams && p.hostParams->request_flush) p.hostParams->request_flush (p.host);
}

#ifdef SLINK_SP16
// The host set a row's value (process or flush, which never overlap: a load and a store do, and the page only reads).
inline void countHostSet (Plugin& p, int row)
{
    p.hostSets[row].store (p.hostSets[row].load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}
#endif

// A value the host sets in this block or flush is newer than one the page set before it, so the host's wins: the page's
// report of that parameter is dropped. Told to the host first, the page's older value would leave the host's copy on it
// while the engine plays the host's. These are the rows the host sets in `in` (SP-16 counts them, as handle() does):
// tellHost leaves them out of a block's reports, and a flush drops them at its start.
__attribute__ ((noinline)) uint64_t hostRows ([[maybe_unused]] Plugin& p, const clap_input_events* in)
{
    uint64_t rows = 0;
    const uint32_t count = in->size (in);
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* e = in->get (in, i);
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
            continue;
        const int row = paramIndex (reinterpret_cast<const clap_event_param_value*> (e)->param_id);
        if (row < 0)
            continue;
        rows |= 1ull << row;
#ifdef SLINK_SP16
        countHostSet (p, row);
#endif
    }
    return rows;
}

#ifdef SLINK_SP16
// Whether a panel value may wait, given the queue's end as read: the spill flag is read first, since the main thread
// moves spilled events into the queue before it clears the flag.
inline bool panelWaits (Plugin& p, uint32_t& tail)
{
    const bool spilled = p.hasDeferredScreen.load (std::memory_order_acquire);
    tail = p.screenQueueTail.load (std::memory_order_relaxed);
    if (! spilled && p.screenQueueHead.load (std::memory_order_relaxed) == tail)
        return false;
    std::atomic_thread_fence (std::memory_order_acquire);
    return true;
}
#endif

// Only when a report waits (a flush, before it takes the host's values; a block yields in tellHost).
inline void yieldToHost (Plugin& p, const clap_input_events* in)
{
#ifdef SLINK_SP16
    uint32_t tail;
    if (panelWaits (p, tail) && in != nullptr)
        (void) hostRows (p, in);
#else
    if (p.outgoing.load (std::memory_order_relaxed) != 0 && in != nullptr)
        if (const uint64_t rows = hostRows (p, in); rows != 0)
            p.outgoing.fetch_and (~rows, std::memory_order_relaxed);
#endif
}

#ifdef SLINK_SP16
[[gnu::noinline]] void tellHostSlow (Plugin& p, const clap_output_events* out, const clap_input_events* in, uint32_t time, uint32_t tail)
{
    if (in != nullptr)
        (void) hostRows (p, in);
    if (out == nullptr)
        return;
    uint32_t head = p.screenQueueHead.load (std::memory_order_relaxed);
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
            // Nor one the host has set itself since the panel did: the host's value is the newer one.
            if (const int row = paramIndex (ev.paramId); row >= 0
                && p.hostSets[row].load (std::memory_order_relaxed) != ev.hostSets) { ++head; continue; }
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
}
#endif

// The values and gestures the screen's page set, told to the host (so its own copy, its automation and its knobs follow).
// `in`: the host's events still to come in this block, whose values win over the page's (see hostRows).
inline void tellHost (Plugin& p, const clap_output_events* out, const clap_input_events* in, uint32_t time)
{
#ifdef SLINK_SP16
    // Sent only up to the queue's end as read here, before this block's host values are counted: a panel value queued
    // after it is judged by the next call, once handle() has counted them too.
    uint32_t tail;
    if (! panelWaits (p, tail))
        return;
    tellHostSlow (p, out, in, time, tail);
#else
    if (p.outgoing.load (std::memory_order_relaxed) == 0)
        return;
    if (out == nullptr)
    {
        yieldToHost (p, in);
        return;
    }
    // Taken before the host's rows are left out: a page edit made after this waits for the next call, which judges it by
    // that call's values. (Dropping the host's rows from `outgoing` first, an edit made between that and this would be
    // told here while the host's value later in this block wins.)
    uint64_t rows = p.outgoing.exchange (0, std::memory_order_acquire);
    if (in != nullptr)
        rows &= ~hostRows (p, in);
    bool refused = false;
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
        {
            p.outgoing.fetch_or (1ull << i, std::memory_order_relaxed); // again next time
            refused = true;
        }
    }
    if (refused)
        askToReport (p);
#endif
}

// Keep a final parameter report for the current project until the host can receive it.
void queueEngineReport(Plugin& p, int index, uint32_t serial)
{
    if (p.engineOutgoingRecall != serial) p.engineOutgoing = 0;
    p.engineOutgoingRecall = serial;
    p.engineOutgoing |= 1ull << index;
}

[[gnu::noinline]] void tellEngineChangesSlow(Plugin& p, const clap_output_events* out, uint32_t time, uint32_t serial)
{
    if (p.engineOutgoing && p.engineOutgoingRecall != serial) p.engineOutgoing = 0;
    uint32_t id = 0;
    float value = 0;
    while (p.engine.takeChange(id,value))
    {
        const int index = paramIndex(id);
        p.applied[index] = value; // track what the engine did even if recall superseded its host notification
        if (p.recallSerial.load(std::memory_order_acquire) != serial || !p.values[index].publish(value,serial))
        {
            p.mainChanged.store(true,std::memory_order_release);
            continue;
        }
        queueEngineReport(p,index,serial);
    }
    if (!p.engineOutgoing) return;
    uint64_t rows = p.engineOutgoing;
    for (uint32_t i=0; rows; ++i, rows >>= 1)
    {
        if (!(rows & 1u)) continue;
        clap_event_param_value event {};
        const uint32_t flags = paramTable[i].kind == Kind::button ? 0u : uint32_t(CLAP_EVENT_DONT_RECORD);
        event.header = {sizeof(event),time,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_PARAM_VALUE,flags};
        event.param_id = paramTable[i].id;
        event.note_id = event.port_index = event.channel = event.key = -1;
        event.value = p.values[i].load(std::memory_order_relaxed);
        if (p.recallSerial.load(std::memory_order_acquire) != serial) { p.engineOutgoing = 0; return; }
        if (!out || !out->try_push(out,&event.header))
        {
            // With no queue at all, an inactive flush asks for nothing: a host that answered with another such flush
            // would loop. The next flush with a queue, or the next block, sends it.
            if (out || p.active) askToReport(p);
            return;
        }
        p.engineOutgoing &= ~(1ull << i);
    }
}

inline void tellEngineChanges(Plugin& p, const clap_output_events* out, uint32_t time, uint32_t serial)
{
    if (!p.engineOutgoing && !p.engine.hasChanges()) return;
    tellEngineChangesSlow(p, out, time, serial);
}

// Parameters --------------------------------------------------------------------------------------------------

int stepLane (int index) { return index % sp16::stepParamSlots; }
int stepNumber (int index) { return index / sp16::stepParamSlots; }

uint32_t stepBits (const PatternView& score, sp16::StepLane lane)
{
    if (lane == sp16::StepLane::gate) return score.gates;
    if (lane == sp16::StepLane::accent) return score.accents;
    return score.slides;
}

const PatternView& panelPattern(Plugin& p);
const PatternView& editTargetPattern(Plugin& p);
#ifndef SLINK_SP16
PatternView mpcScreenPattern(Plugin& p, const Screen& screen);
#endif
inline bool refreshPattern(Plugin& p);

// A step's edits. A mutated pattern not edited yet has none saved: it reads as the ones its first edit will save.
uint16_t stepCell (const sp16::SeedEdits& bank, const PatternView& score, int step)
{
    return bank.kept(score.mix) ? bank.cell(uint16_t(score.seed),step) : score.mixCells[step];
}

// Before a step is edited: a mutated pattern is saved whole, so the edit leaves the other steps as they play. False: the
// other thread is saving one now, every step of it.
bool tryKeepMix (sp16::SeedEdits& bank, const PatternView& score)
{
    return bank.kept(score.mix) || bank.keep(score.mix,uint16_t(score.seed),score.mixCells);
}
// [main thread] The audio thread's save is 32 stores long: waited for.
void keepMix (sp16::SeedEdits& bank, const PatternView& score)
{
    while (!tryKeepMix(bank,score)) std::this_thread::yield();
}

int stepParamValue (Plugin& p, int index)
{
    const int step = stepNumber(index);
    const auto lane = sp16::StepLane(int(sp16::StepLane::pitch) + stepLane(index));
    const uint16_t cell = stepCell(p.stepEdits.editor(),editTargetPattern(p),step);
    if (lane==sp16::StepLane::pitch) return sp16::StepEdits::pitch(cell);
    const unsigned pair = cell >> sp16::StepEdits::flagShift(lane);
    if (pair & 2u) return pair & 1u;
    return (stepBits(editTargetPattern(p),lane) >> step) & 1u;
}

// The pattern the next clock plays: one that waits to be made again (Density turned while stopped) from a copy, as a step
// pad plays it (Engine::playPad).
[[gnu::noinline]] Tb3po::Pattern patternToPlay (const Tb3po& seq)
{
    if (!seq.patternWaiting()) return seq.pattern();
    Tb3po next=seq;
    next.regenerate();
    return next.pattern();
}

void setStepParam(Plugin& p,int index,double value,uint32_t recall,bool fromAudio)
{
    if (!std::isfinite(value)) return;
    auto& bank = fromAudio ? p.stepEdits.audio() : p.stepEdits.editor();
    if (bank.projectRevision!=recall) return;
    const auto& seq = p.engine.sequencer();
    const int step=stepNumber(index);
    if (step >= (fromAudio ? seq.stepCount() : int(valueOf(p,ParamId::steps)))) return;
    const auto seed=fromAudio ? seq.currentSeed() : uint16_t(valueOf(p,ParamId::seed));
    const auto lane=sp16::StepLane(int(sp16::StepLane::pitch)+stepLane(index));
    const bool pitch=lane==sp16::StepLane::pitch;
    const int next=int(std::round(std::clamp(value,pitch ? -127. : 0.,pitch ? 127. : 1.)));
    auto& later = p.stepsLater;
    const uint64_t row=1ull << (index&63);
    if (fromAudio) later.rows[index>>6] &= ~row; // this one is the newer
    PatternView playing {};
    if (fromAudio)
    {
        playing.seed=seed;
        playing.mix=seq.mutated();
        if (!bank.kept(playing.mix)) seq.asEdits(playing.mixCells,playing.seedPitch);
    }
    const auto& score=fromAudio ? playing : editTargetPattern(p);
    const uint16_t cell=stepCell(bank,score,step);
    if (pitch)
    {
        if (sp16::StepEdits::pitch(cell)==next) return;
    }
    else
    {
        uint32_t flags;
        if (fromAudio)
        {
            const auto generated=patternToPlay(seq);
            flags=lane==sp16::StepLane::gate ? generated.gates :
                  lane==sp16::StepLane::accent ? generated.accents : generated.slides;
        }
        else
            flags=stepBits(score,lane);
        if (sp16::StepEdits::flag(cell,lane,(flags>>step)&1u)==(next!=0)) return;
    }
    if (!fromAudio) keepMix(bank,score);
    else if (!tryKeepMix(bank,score))
    {
        // The page is saving this pattern: made at the next block (applyPendingValues), or its save could cover it.
        if (later.seed!=seed) later.rows[0]=later.rows[1]=0, later.seed=seed;
        later.rows[index>>6] |= row;
        later.value[index]=int16_t(next);
        if (p.host->request_process) p.host->request_process(p.host);
        return;
    }
    if (!bank.set(seed,step,lane,next)) return;
    if (fromAudio) p.engine.useStepEdits(bank);
    if (bank.notification.exchange(seed,std::memory_order_acq_rel)<0)
        p.host->request_callback(p.host);
}

// [audio thread] The edits put off while the page saved a mutated pattern.
[[gnu::noinline, gnu::cold]] void makeStepsLater (Plugin& p)
{
    auto& later = p.stepsLater;
    const bool stands = p.engine.sequencer().currentSeed()==later.seed;
    for (int word=0; word<2; ++word)
        for (uint64_t rows=std::exchange(later.rows[word],0); stands && rows!=0; rows&=rows-1)
        {
            const int index=word*64+__builtin_ctzll(rows);
            setStepParam(p,index,later.value[index],p.stepEditsRevision,true);
        }
}

void notifyPendingStepEdit (Plugin& p);
void rescanStepValues (Plugin& p)
{
    if (p.hostParams != nullptr && p.hostParams->rescan != nullptr)
        p.hostParams->rescan(p.host, CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT);
}

uint32_t paramsCount (const clap_plugin*)
{
    return paramCount + sp16::stepParamCount;
}

bool paramsInfo ([[maybe_unused]] const clap_plugin* plugin, uint32_t index, clap_param_info* info)
{
    if (index >= paramCount)
    {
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
    if (const int stepIndex = sp16::stepParamIndex(id); stepIndex >= 0)
    {
        *value = stepParamValue(of(plugin), stepIndex);
        return true;
    }
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    *value = of (plugin).values[index].load (std::memory_order_relaxed);
    return true;
}

bool paramsToText (const clap_plugin* plugin, clap_id id, double value, char* text, uint32_t size)
{
    if (const int stepIndex = sp16::stepParamIndex(id); stepIndex >= 0)
    {
        if (size == 0 || !std::isfinite(value)) return false;
        if (stepLane(stepIndex) == 0)
        {
            const int pitch = editTargetPattern(of(plugin)).seedPitch[stepNumber(stepIndex)];
            const int semitones = int(std::round(std::clamp(value,-127.,127.)));
            sp16::formatStepNote(std::clamp(pitch+128*semitones,-32768,32767),text,size);
        }
        else
            std::snprintf(text, size, "%s", value >= 0.5 ? "On" : "Off");
        return true;
    }
    const int index = paramIndex (id);
    if (index < 0 || size == 0)
        return false;
    formatParam (paramTable[index], (float) value, text, size, contextOf (of (plugin)));
    return true;
}

bool paramsFromText (const clap_plugin* plugin, clap_id id, const char* text, double* value)
{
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
            const int cv = editTargetPattern(of(plugin)).seedPitch[stepNumber(stepIndex)];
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
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    float v = 0.0f;
    if (! parseParam (paramTable[index], text, v, contextOf (of (plugin))))
        return false;
    *value = v;
    return true;
}

// The host's note-on. SP-16: a key that did not play its own pitch is shown at the panel's Sequence | Notes switch.
inline void playNote (Plugin& p, int key, float velocity, int channel, int32_t noteId)
{
#ifdef SLINK_SP16
    if (! p.engine.isNotesMode() && p.panelOpen.load (std::memory_order_relaxed))
    {
        const int step = p.engine.stepOfKey (key);
        p.keyUse.store (sp16::KeyUse::after (p.keyUse.load (std::memory_order_relaxed), step, key - 60), std::memory_order_relaxed);
        askRedraw16 (p);
    }
#endif
    p.engine.note (key, velocity, channel, noteId);
}

// One event: parameter values go to the engine at once; notes play steps or transpose the pattern. A button's
// release is sent back stamped no later than `lastFrame` (an event stamped past the block is applied at its end).
#if defined(SLINK_SP16) && defined(__arm__)
[[gnu::noinline, gnu::section(".text.hot.handle")]]
#else
[[gnu::noinline]]
#endif
void handle (Plugin& p, const clap_event_header* e, const clap_output_events* out, uint32_t lastFrame, uint32_t serial)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (e->type)
    {
        case CLAP_EVENT_PARAM_VALUE:
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
            if (const int stepIndex = sp16::stepParamIndex(v->param_id); stepIndex >= 0)
            {
                setStepParam(p,stepIndex,v->value,serial,true);
                break;
            }
            const int index = paramIndex (v->param_id);
            if (index < 0)
                break;
#ifdef SLINK_SP16
            // Counted again as it lands: a panel value queued while this block ran, before this frame, is older too.
            countHostSet (p, index);
#endif
            if (p.engineOutgoing) p.engineOutgoing &= ~(1ull << index); // host input supersedes a retry
            const auto& info = paramTable[index];
            const float value = clampParam (info, (float) v->value);
            if (!p.values[index].publish(info.kind == Kind::button ? 0.f : value,serial)) break;
            if (info.kind == Kind::button)
            {
                // A press acts once; the button then reports itself released.
                if (value >= 0.5f)
                {
                    p.engine.press (info.id);
                    clap_event_param_value back {};
                    back.header = { sizeof (back), std::min (e->time, lastFrame), CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
                    back.param_id = info.id;
                    back.note_id = back.port_index = back.channel = back.key = -1;
                    back.value = 0.0;
                    if (!out || !out->try_push(out,&back.header))
                        queueEngineReport(p,index,serial);
                }
                p.applied[index] = 0.0f;
                break;
            }
            const bool moved = p.applied[index] != value;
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
                playNote (p, n->key, (float) n->velocity, n->channel, n->note_id);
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
        case CLAP_EVENT_NOTE_EXPRESSION:
        {
            // A host that speaks CLAP notes sends the pitch wheel so (SPEC 4.8): Tuning of the whole channel.
            const auto* x = reinterpret_cast<const clap_event_note_expression*> (e);
            if (x->expression_id == CLAP_NOTE_EXPRESSION_TUNING && x->port_index <= 0 && x->key == -1 && x->note_id == -1
                && std::isfinite (x->value))
                p.engine.bendTo ((float) std::clamp (x->value, -120.0, 120.0));
            break;
        }
        case CLAP_EVENT_MIDI:
        {
            const auto* m = reinterpret_cast<const clap_event_midi*> (e);
            if (m->port_index != 0) break;
            const int channel = m->data[0] & 15;
            const int status = m->data[0] & 0xf0, key = m->data[1] & 0x7f, velocity = m->data[2] & 0x7f;
            if (status == 0x90 && velocity > 0)
                playNote (p, key, (float) velocity / 127.0f, channel, -1);
            else if (status == 0x80 || status == 0x90)
                p.engine.noteOff (key, channel);
            else
                p.engine.midi (status, key, velocity, channel); // pitch bend, the mod wheel, all notes off
            break;
        }
        default: break;
    }
}

[[gnu::noinline]] void applyPendingValuesSlow(Plugin& p, const sp16::SeedEdits& bank, uint32_t serial)
{
    std::array<float,paramCount> snapshot;
    const bool current=p.recallSerial.load(std::memory_order_acquire)==serial;
    if (current)
        for (uint32_t i=0; i<paramCount; ++i) snapshot[i]=p.values[i].load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (!current || p.recallSerial.load(std::memory_order_relaxed)!=serial)
    {
        p.mainChanged.store(true,std::memory_order_release);
        if (p.appliedRecall==serial) return;
        // A second recall can start before this block finishes. The bank carries
        // its own parameter snapshot so each callback plays one complete project.
        snapshot=bank.recallValues;
    }
    for (uint32_t i=0; i<paramCount; ++i)
        if (snapshot[i]!=p.applied[i] && paramTable[i].kind!=Kind::button)
        {
            p.applied[i]=snapshot[i];
            p.engine.set(paramTable[i].id,snapshot[i]);
        }
    if (p.appliedRecall != serial)
    {
        p.engine.settle();
        p.appliedRecall = serial;
    }
}

// Called by process or by a serialized flush. Apply recalls before later events in that call.
inline void applyPendingValues(Plugin& p)
{
    const bool switched = p.stepEdits.receive();
    const uint32_t editSeq = p.stepEdits.editSequence();
    if (__builtin_expect (switched, 0))
    {
        const auto& bank = p.stepEdits.audio();
        p.engine.useStepEdits(bank);
        p.stepEditsRevision = bank.projectRevision;
        p.seenStepEditSeq = editSeq;
        p.stepsLater.rows[0] = p.stepsLater.rows[1] = 0; // of the project before
    }
    else if (__builtin_expect (editSeq != p.seenStepEditSeq, 0))
    {
        std::atomic_thread_fence(std::memory_order_acquire); // with the count, the edits it counted
        p.seenStepEditSeq = editSeq;
        p.engine.refreshStepEdits();
        if ((p.stepsLater.rows[0] | p.stepsLater.rows[1]) != 0) makeStepsLater(p); // the save they waited for was counted
    }
    const bool moved = p.mainChanged.load(std::memory_order_relaxed)
                    && p.mainChanged.exchange(false,std::memory_order_acquire);
    if (__builtin_expect (!moved && p.appliedRecall == p.stepEditsRevision, 1))
        return;
    applyPendingValuesSlow(p, p.stepEdits.audio(), p.stepEditsRevision);
}

void paramsFlush (const clap_plugin* plugin, const clap_input_events* in, const clap_output_events* out)
{
    auto& p = of (plugin);
    const uint32_t count = in != nullptr ? in->size (in) : 0;
    const auto serial = p.recallSerial.load(std::memory_order_acquire);
    yieldToHost (p, in);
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
                handle (p, e, out, 0, serial);
#ifndef SLINK_SP16
                if (p.hostScreen != nullptr)
                    p.hostScreen->redraw (p.host, 0);
#endif
            }
            continue;
        }
        // Not active, the engine is not running: only values are kept (buttons do nothing).
        if (e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
            if (const int stepIndex = sp16::stepParamIndex(v->param_id); stepIndex >= 0)
            {
                setStepParam(p,stepIndex,v->value,serial,false);
                continue;
            }
            const int index = paramIndex (v->param_id);
#ifdef SLINK_SP16
            if (index >= 0) countHostSet (p, index); // as handle() does
#endif
            if (index >= 0 && paramTable[index].kind == Kind::button)
            {
                // A press does nothing here, but the button still reports itself released, as it does when active,
                // so the host's copy does not stay pressed.
                if (p.engineOutgoing) p.engineOutgoing &= ~(1ull << index);
                if (clampParam (paramTable[index], (float) v->value) >= 0.5f)
                    queueEngineReport (p, index, serial);
            }
            else if (index >= 0)
            {
                if (p.engineOutgoing) p.engineOutgoing &= ~(1ull << index);
                p.values[index].exchange(clampParam(paramTable[index],(float)v->value),std::memory_order_relaxed);
                p.mainChanged.store (true, std::memory_order_release);
                textMoved (p, v->param_id);
#ifndef SLINK_SP16
                if (p.hostScreen != nullptr)
                    p.hostScreen->redraw (p.host, 0);
#endif
            }
        }
    }
    // A host can flush while stopped or inactive and never submit another audio block.
    // Use the live sequencer so its held MIDI transpose and mutated pattern survive idle edits.
    if (!p.active) applyPendingValues(p);
    const bool updated = refreshPattern(p);
    p.publishedRecall.store(p.appliedRecall,std::memory_order_release);
#ifdef SLINK_SP16
    if ((updated || count != 0) && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
#else
    if (updated && p.hostScreen) p.hostScreen->redraw(p.host,0);
#endif
    tellHost (p, out, nullptr, 0); // this flush yielded to its own values at its start
    tellEngineChanges(p,out,0,serial);
}

const clap_plugin_params paramsExtension { paramsCount, paramsInfo, paramsValue, paramsToText, paramsFromText, paramsFlush };

// State: "TB3P", a version, the number of values, then (id, value) pairs; unknown ids are skipped, missing ones keep
// their defaults, so a state saved by another version still loads.
constexpr char stateTag[4] = { 'T', 'B', '3', 'P' };
// Version 2 (0.4): Cutoff calibrated over 7 octaves; a version 1 state's Cutoff is moved to the same frequency.
// Read version 3 as used in development. Write version 2 with an optional minor scale record.
constexpr uint32_t stateVersion = 3;
constexpr uint32_t seedCellRecord = 0x60000000; // seed * 32 + step, for additional edited seeds
constexpr uint32_t stepRecord = 0x534c0000; // private state IDs, skipped by older readers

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
        int32_t generated;
        score.pitch[s] = int16_t(seq.pitchOfStep(s,&generated));
        score.generatedPitch[s] = int16_t(generated);
        score.gates |= uint32_t(seq.gated(s)) << s;
        score.slides |= uint32_t(seq.slid(s)) << s;
        score.accents |= uint32_t(seq.accented(s)) << s;
    }
    std::copy_n(score.generatedPitch,Tb3po::maxSteps,score.seedPitch);
    score.mix = seq.mutated();
    if (score.mix) seq.asEdits(score.mixCells,score.seedPitch);
    return score;
}

[[gnu::noinline]] bool refreshPatternWrite(Plugin& p, bool rebuild, int pendingDensity, bool running)
{
    const Tb3po& seq = p.engine.sequencer();
    if (rebuild)
    {
        PatternView next;
        if (pendingDensity >= 0)
        {
            // Stopped pads audition the pending pattern without advancing the live sequencer.
            auto audition = seq;
            audition.regenerate();
            next = scoreOf(audition);
        }
        else
            next = scoreOf(seq);
        next.current = seq.currentStep();
        next.running = running;
        if (next == p.shownPattern) return false;
        p.shownPattern = next;
        p.shownSteps = int16_t(next.steps);
        p.shownSeed = next.seed;
        p.shownCurrent = next.current;
        p.shownRunning = next.running;
    }
    else
    {
        p.shownPattern.current = seq.currentStep();
        p.shownPattern.running = running;
        p.shownCurrent = p.shownPattern.current;
        p.shownRunning = running;
    }
    p.patternState.write(p.shownPattern);
    if (rebuild && p.hostParams
#ifdef SLINK_SP16
        && !p.panelOpen.load(std::memory_order_relaxed)
#endif
        && !p.stepValuesStale.exchange(true,std::memory_order_acq_rel))
        p.host->request_callback(p.host);
    return true;
}

// Publish the score when its content or transport position changes. SP-16 hosts can read the
// step parameters even when the plug-in panel has never opened.
inline bool refreshPattern(Plugin& p)
{
    const Tb3po& seq = p.engine.sequencer();
    bool running = p.engine.running();
    running &= p.processing;
    bool rebuild = seq.revision()!=p.shownRevision || seq.stepCount()!=p.shownSteps;
    p.shownRevision = seq.revision();
    const int pendingDensity = !running && seq.patternWaiting()
        ? int(p.applied[paramIndex(ParamId::density)]) + 7 : -1;
    rebuild |= pendingDensity != p.shownPendingDensity
            || (pendingDensity >= 0 && seq.currentSeed() != p.shownSeed);
    p.shownPendingDensity = int8_t(pendingDensity);
    if (!rebuild && seq.currentStep()==p.shownCurrent && running==p.shownRunning)
        return false;
    return refreshPatternWrite(p, rebuild, pendingDensity, running);
}

// Every value at once, from the main thread (a state or a preset loaded).
void setAll (Plugin& p, const float* values)
{
    // The screen and recall share the main thread. Retire its old actions before
    // publishing any recalled values to the audio thread; a later press stays queued.
    p.presses.store(0,std::memory_order_release);
    p.touchedStep.store(-1,std::memory_order_release);
#ifdef SLINK_SP16
    if (p.panel.gesture==sp16::Panel::Gesture::steps) p.panel.release();
#else
    p.outgoing.store(0,std::memory_order_release);
#endif
    const uint32_t revision = p.recallSerial.fetch_add(1) + 2;
    for (uint32_t i = 0; i < paramCount; ++i)
        p.values[i].recall(values[i],revision);
    p.stepEdits.publish();
    if (! p.active) // not processing: the engine takes them now, settled; otherwise at the next block
    {
        p.stepEdits.receive();
        const auto& bank = p.stepEdits.audio();
        p.engine.useStepEdits(bank);
        p.stepEditsRevision = bank.projectRevision;
        p.stepsLater.rows[0] = p.stepsLater.rows[1] = 0;
        for (uint32_t i = 0; i < paramCount; ++i)
            p.applied[i] = values[i], p.engine.set (paramTable[i].id, values[i]);
        p.engine.settle();
        p.appliedRecall = revision;
    }
    p.recallDirty = true;
    p.recallSerial.store(revision);
    p.mainChanged.store(true,std::memory_order_release);
#ifdef SLINK_SP16
    p.remoteStale.store(true,std::memory_order_release);
    if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
#endif
    // Cutoff's text may read differently now, and the screen shows the new values.
    p.textStale.store (true, std::memory_order_release);
    if (p.host != nullptr && p.host->request_callback != nullptr)
        p.host->request_callback (p.host);
#ifndef SLINK_SP16
    if (p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, 0);
#endif
}

bool stateSave (const clap_plugin* plugin, const clap_ostream* stream)
{
    auto& p = of (plugin);
    const int scale = int (valueOf (p, ParamId::scale));
    const bool minor = isAddedMinorScale (scale);
    uint32_t records = paramCount + (minor ? 1u : 0u);
    notifyPendingStepEdit(p);
    const auto seeds=p.stepEdits.editor().records();
    // Keep the original one-seed record readable by previous versions.
    auto legacy=seeds.find(uint16_t(valueOf(p,ParamId::seed)));
    if (legacy==seeds.end()) legacy=seeds.begin();
    for (auto it=seeds.begin(); it!=seeds.end(); ++it)
        records += it==legacy ? 33u : uint32_t(std::count_if(it->second.cells.begin(),it->second.cells.end(),
            [](uint16_t cell){ return cell!=0; }));
    const uint32_t header[2] = { 2u, records };
    if (! writeAll (stream, stateTag, 4) || ! writeAll (stream, header, sizeof (header)))
        return false;
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        const uint32_t id = paramTable[i].id;
        const float value = id == ParamId::scale ? float (scaleForVersion2 (scale)) : p.values[i].load (std::memory_order_relaxed);
        const struct { uint32_t id; float value; } pair { id, value };
        if (! writeAll (stream, &pair, sizeof (pair)))
            return false;
    }
    if (minor)
    {
        const struct { uint32_t id; float value; } pair { minorScaleRecord, float (scale) };
        if (! writeAll (stream, &pair, sizeof (pair)))
            return false;
    }
    for (auto it=seeds.begin(); it!=seeds.end(); ++it)
    {
        const auto& edits=it->second;
        if (it==legacy)
        {
            const struct {uint32_t id; float value;} owner{stepRecord,float(edits.seed)};
            if (!writeAll(stream,&owner,sizeof(owner))) return false;
        }
        for (uint32_t step=0; step<edits.cells.size(); ++step)
        {
            if (it!=legacy && edits.cells[step]==0) continue;
            const uint32_t id=it==legacy ? stepRecord+1+step : seedCellRecord+32u*edits.seed+step;
            const struct {uint32_t id; float value;} pair{id,float(edits.cells[step])};
            if (!writeAll(stream,&pair,sizeof(pair))) return false;
        }
    }
    return true;
}

bool stateLoad (const clap_plugin* plugin, const clap_istream* stream)
{
    auto& p = of (plugin);
    char tag[4] = {};
    uint32_t header[2] = {};
    if (! readAll (stream, tag, 4) || std::memcmp (tag, stateTag, 4) != 0 || ! readAll (stream, header, sizeof (header))
        || header[0] == 0 || header[0] > stateVersion || header[1] > 4096u + 65536u*32u)
        return false;
    sp16::StepEdits edits;
    sp16::SeedEdits::Records seeds;
    int minorScale = -1;
    float loaded[paramCount];
    for (uint32_t i = 0; i < paramCount; ++i)
        loaded[i] = paramTable[i].def;
    // A project from before Accent From names no value for it, and its notes were accented from this velocity.
    loaded[paramIndex (ParamId::accentFrom)] = fixedAccentVelocity;
    for (uint32_t i = 0; i < header[1]; ++i)
    {
        struct { uint32_t id; float value; } pair {};
        if (! readAll (stream, &pair, sizeof (pair)))
            return false;
        if (pair.id == minorScaleRecord)
        {
            if (pair.value != harmonicMinorScale && pair.value != ascendingMelodicMinorScale)
                return false;
            minorScale = int (pair.value);
            continue;
        }
        if (pair.id>=seedCellRecord && pair.id<seedCellRecord+65536u*32u)
        {
            if (!std::isfinite(pair.value) || pair.value!=std::floor(pair.value)
                || pair.value<1 || pair.value>16383 || !sp16::StepEdits::valid(uint16_t(pair.value))) return false;
            const uint32_t address=pair.id-seedCellRecord;
            const auto seed=uint16_t(address/32);
            auto& row=seeds[seed];
            row.seed=seed;
            row.cells[address%32]=uint16_t(pair.value);
            continue;
        }
        if (pair.id >= stepRecord && pair.id <= stepRecord+32)
        {
            const bool owner = pair.id == stepRecord;
            if (!std::isfinite(pair.value) || pair.value != std::floor(pair.value)
                || pair.value < 0 || pair.value > (owner ? 65535 : 16383)
                || (!owner && !sp16::StepEdits::valid(uint16_t(pair.value)))) return false;
            if (owner) edits.seed = uint16_t(pair.value);
            else edits.cells[pair.id-stepRecord-1] = uint16_t(pair.value);
            continue;
        }
        const int index = paramIndex (pair.id);
        if (index < 0 || paramTable[index].kind == Kind::button)
            continue;
        if (pair.id == ParamId::cutoff && header[0] < 2)
            pair.value = cutoffFromVersion1 (pair.value);
        loaded[index] = clampParam (paramTable[index], pair.value);
        if (pair.id == ParamId::scale && header[0] < 3)
            loaded[index] = float (scaleFromVersion2 (int (loaded[index])));
    }
    if (minorScale >= 0)
        loaded[paramIndex (ParamId::scale)] = float (minorScale);
    if (!edits.empty()) seeds[edits.seed]=edits;
    if (!p.stepEdits.stage(seeds,p.recallSerial.load()+2,loaded)) return false;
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
    if (!p.stepEdits.stage({},p.recallSerial.load()+2,values)) return false;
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
        p.values[i].recall(paramTable[i].def,p.recallSerial.load(std::memory_order_relaxed));
        p.applied[i] = paramTable[i].def;
    }
    if (!p.stepEdits.initialize(p.recallSerial.load())) return false;
    p.engine.start (defaults);
    p.engine.useStepEdits(p.stepEdits.audio());
    p.stepEditsRevision = p.stepEdits.audio().projectRevision;
    const auto pattern = p.engine.sequencer().pattern();
    p.defaultStepBits = {0,pattern.gates,pattern.accents,pattern.slides};
#ifndef SLINK_SP16
    (void) padsJson();
#endif
    p.hostParams = static_cast<const clap_host_params*> (p.host->get_extension (p.host, CLAP_EXT_PARAMS));
#ifndef SLINK_SP16
    p.hostScreen = static_cast<const melodee_screen_host_t*> (screenHostOf (p.host));
    p.keys.find (p.host);
#endif
#ifdef SLINK_SP16
    p.hostRemote = static_cast<const clap_host_remote_controls_t*> (p.host->get_extension (p.host, CLAP_EXT_REMOTE_CONTROLS));
    if (p.hostRemote == nullptr)
        p.hostRemote = static_cast<const clap_host_remote_controls_t*> (p.host->get_extension (p.host, CLAP_EXT_REMOTE_CONTROLS_COMPAT));
    const auto* s16 = static_cast<const sixteen_host_screen_t*> (p.host->get_extension (p.host, SIXTEEN_EXT_SCREEN_HOST));
    if (s16 != nullptr && s16->struct_size >= sizeof (sixteen_host_screen_t) && s16->version >= SIXTEEN_SCREEN_VERSION)
        p.hostScreen16 = s16;
    p.hostTimer = static_cast<const clap_host_timer_support_t*> (p.host->get_extension (p.host, CLAP_EXT_TIMER_SUPPORT));
    p.hostState = static_cast<const clap_host_state*> (p.host->get_extension (p.host, CLAP_EXT_STATE));
#endif
    p.shownPattern.steps = -1; // nothing shown yet
    p.shownSteps = -1;
    return true;
}

void pluginDestroy (const clap_plugin* plugin)
{
    auto* p = &of (plugin);
#ifdef SLINK_SP16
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
    p.sampleRate = std::isfinite (rate) && rate > 0.0 ? rate : 44100.0;
    p.framesDone.store (0, std::memory_order_relaxed); // press stamps restart with the count
    p.pressedFrame.store (-1, std::memory_order_relaxed);
    p.touchedFrame.store (-1, std::memory_order_relaxed);
    p.engine.prepare (rate, maxFrames);
    p.active = true;
    return true;
}

void pluginDeactivate (const clap_plugin* plugin)
{
    auto& p=of(plugin);
    p.active=false;
    // A press/touch queued before deactivation does not fire after reactivation (its freshness is frame-
    // counted below, and no frames render while inactive). Queued screen reports stay: they are values
    // the page already set, told at the next flush/process, not actions.
    p.presses.store(0, std::memory_order_release);
    p.touchedStep.store(-1, std::memory_order_release);
#ifdef SLINK_SP16
    p.previewRequested.store(false, std::memory_order_release);
    p.previewRunning=false;
#endif
}
bool pluginStart ([[maybe_unused]] const clap_plugin* plugin)
{
    of(plugin).processing = true;
    return true;
}
void pluginStop ([[maybe_unused]] const clap_plugin* plugin)
{
    of(plugin).processing = false;
}
void pluginReset (const clap_plugin* plugin)
{
    auto& p=of(plugin);
    // Pending page presses/auditions die with the reset (as on deactivate): they must not fire into the
    // reset engine at the next block.
    p.presses.store(0, std::memory_order_release);
    p.touchedStep.store(-1, std::memory_order_release);
#ifdef SLINK_SP16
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
#elif defined(__arm__) && defined(SLINK_SP16)
    unsigned saved;
    bool neonSafe() const { return (saved & (3u << 22)) == 0; }
    FlushDenormals()
    {
        asm volatile ("vmrs %0, fpscr" : "=r"(saved));
        if ((saved & (1u << 24)) == 0)
            asm volatile ("vmsr fpscr, %0" :: "r"(saved | (1u << 24)));
    }
    ~FlushDenormals()
    {
        if ((saved & (1u << 24)) == 0)
            asm volatile ("vmsr fpscr, %0" :: "r"(saved));
    }
#elif defined(__SSE__)
    unsigned saved;
    FlushDenormals() { saved = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr (saved | 0x8040); }
    ~FlushDenormals() { __builtin_ia32_ldmxcsr (saved); }
#endif
};

[[gnu::noinline, gnu::cold]] void handlePanelPresses(Plugin& p)
{
    uint32_t rows = p.presses.exchange (0, std::memory_order_acquire);
    if (pressFresh (p, p.pressedFrame.exchange (-1, std::memory_order_acquire)))
        for (uint32_t i = 0; rows != 0; ++i, rows >>= 1)
            if (rows & 1u)
                p.engine.press (paramTable[i].id);
}

[[gnu::noinline, gnu::cold]] void handlePanelAudition(Plugin& p)
{
    const int audition = p.touchedStep.exchange(-1, std::memory_order_acquire);
    if (audition >= 0 && audition < p.engine.sequencer().stepCount() && !p.engine.isNotesMode()
        && pressFresh (p, p.touchedFrame.exchange (-1, std::memory_order_acquire)))
    {
#ifdef SLINK_SP16
        p.engine.note(firstStepPad + audition, 0.72f);
#else
        p.engine.auditionStep(audition);
#endif
    }
}

#ifdef SLINK_SP16
[[gnu::noinline, gnu::cold]] void handlePreviewTransport(Plugin& p, bool& playing, double& beats, double bpm, double bar, uint32_t frames)
{
    if (playing || p.engine.isNotesMode())
        if (p.previewRequested.load(std::memory_order_relaxed))
            p.previewRequested.store(false, std::memory_order_relaxed);
    const bool preview = !playing && p.previewRequested.load(std::memory_order_relaxed);
    if (playing && p.previewRunning)
        p.engine.transport(false, 0, bpm, bar, frames);
    if (preview)
    {
        playing=true;
        beats=p.previewRunning ? p.engine.ownPosition() : 0.0;
    }
    p.previewRunning=preview;
}

[[gnu::noinline, gnu::cold]] void publishEnvelopeLevel(Plugin& p)
{
    const auto level = unsigned(std::clamp(p.engine.filterEnvelope(),0.f,1.f)*63.f + .5f);
    if (p.envelopeLevel.load(std::memory_order_relaxed) != level)
    {
        p.envelopeLevel.store(level, std::memory_order_relaxed);
        askRedraw16(p);
    }
}
#endif

#if defined(SLINK_SP16) && defined(__arm__)
[[gnu::section(".text.hot.process")]]
#endif
clap_process_status pluginProcess (const clap_plugin* plugin, const clap_process* process)
{
    auto& p = of (plugin);
    FlushDenormals flush;
    const uint32_t frames = process->frames_count;
    if (process->audio_outputs_count < 1 || process->audio_outputs == nullptr
        || process->audio_outputs[0].channel_count < 1 || process->audio_outputs[0].data32 == nullptr
        || process->audio_outputs[0].data32[0] == nullptr
        || (process->audio_outputs[0].channel_count > 1 && process->audio_outputs[0].data32[1] == nullptr))
        return CLAP_PROCESS_ERROR;
    float* left = process->audio_outputs[0].data32[0];
    float* right = process->audio_outputs[0].channel_count > 1 ? process->audio_outputs[0].data32[1] : nullptr;

    p.framesDone.fetch_add (frames, std::memory_order_relaxed);
    applyPendingValues(p);
    // The values the screen's page set are told to the host first, at the frame the engine takes them (and before any
    // event this block sends back, so they stay in time order), except those the host sets again in this block.
    tellHost (p, process->out_events, process->in_events, 0);

    // Events at the block's first frame come first, the transport after them: a setting the host sends with Play is
    // in place for what Play does (the sequencer's reset at Play, its first step).
    const auto* in = process->in_events;
    const uint32_t count = in != nullptr ? in->size (in) : 0;
    const uint32_t recallSerial = __builtin_expect (count == 0, 1)
                                ? 0u : p.recallSerial.load (std::memory_order_acquire);
    uint32_t next = 0;
    const uint32_t lastFrame = frames > 0 ? frames - 1 : 0;
    for (; next < count && in->get (in, next)->time == 0; ++next)
        handle (p, in->get (in, next), process->out_events, lastFrame, recallSerial);
    // The screen's buttons (Regen, Seed Back), at the block's first frame (if they are fresh).
    if (__builtin_expect (p.presses.load (std::memory_order_relaxed) != 0, 0))
        handlePanelPresses (p);

    if (__builtin_expect (p.touchedStep.load (std::memory_order_relaxed) >= 0, 0))
        handlePanelAudition (p);
    // Use the host's beat position when supplied. Otherwise the engine counts from Play.
    const auto* transport = process->transport;
    bool playing = transport && (transport->flags & CLAP_TRANSPORT_IS_PLAYING);
    double beats = 0.0;
    if (playing)
    {
        const bool placed = (transport->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0;
        if (placed)
        {
#if defined(SLINK_SP16) && defined(__arm__)
            const int64_t raw = transport->song_pos_beats;
            const int64_t whole = raw >> 31;
            if (whole >= -(1 << 21) && whole < (1 << 21))
                beats = double(int32_t(whole)) + double(uint32_t(raw) & 0x7fffffffu) * (1.0 / double(CLAP_BEATTIME_FACTOR));
            else
                beats = double(raw) / CLAP_BEATTIME_FACTOR;
#else
            beats = double(transport->song_pos_beats) / CLAP_BEATTIME_FACTOR;
#endif
        }
        else
            beats = p.engine.ownPosition();
    }
    const double bpm = transport && (transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && transport->tempo>0
                       ? transport->tempo : 120.0;
    double bar = 4.0;
#ifdef SLINK_SP16
    // Local Play uses the same sample clock as the host. A host start ends the
    // preview and relocates immediately, including when both start at beat zero.
    if (__builtin_expect (p.previewRunning || p.previewRequested.load(std::memory_order_relaxed), 0))
        handlePreviewTransport(p, playing, beats, bpm, bar, frames);
#endif
    if (playing && transport && (transport->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE)
        && transport->tsig_num>0 && transport->tsig_denom>0 && transport->tsig_num != transport->tsig_denom)
        bar = 4.0 * transport->tsig_num / transport->tsig_denom;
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
            handle (p, e, process->out_events, lastFrame, recallSerial);
            ++next;
        }
        uint32_t until = frames;
        if (next < count)
            until = std::min<uint32_t> (frames, std::max<uint32_t> (in->get (in, next)->time, done + 1));
#if defined(__arm__) && defined(SLINK_SP16)
        if (__builtin_expect (flush.neonSafe(), 1))
            p.engine.render (left + done, right ? right + done : nullptr, until - done);
        else
            p.engine.renderScalar (left + done, right ? right + done : nullptr, until - done);
#else
        p.engine.render (left + done, right ? right + done : nullptr, until - done);
#endif
        done = until;
    }
    for (; next < count; ++next) // events stamped past the block (a host's mistake): applied at its end
        handle (p, in->get (in, next), process->out_events, lastFrame, recallSerial);
    if (__builtin_expect (p.engineOutgoing != 0 || p.engine.hasChanges(), 0))
        tellEngineChangesSlow (p, process->out_events, lastFrame,
                               count != 0 ? recallSerial : p.recallSerial.load (std::memory_order_acquire));
    const bool patternChanged = refreshPattern(p);
    if (__builtin_expect (p.publishedRecall.load(std::memory_order_relaxed)!=p.appliedRecall, 0))
        p.publishedRecall.store(p.appliedRecall,std::memory_order_release);
#ifdef SLINK_SP16
    if (__builtin_expect (p.showEnvelope.load(std::memory_order_relaxed), 0))
        publishEnvelopeLevel(p);
    if (__builtin_expect ((patternChanged || p.valuesMoved) && p.panelOpen.load(std::memory_order_relaxed), 0))
        askRedraw16(p);
#else
    if (p.hostScreen && (patternChanged || p.valuesMoved || p.screenAnimating.load(std::memory_order_relaxed)))
        p.hostScreen->redraw(p.host,0);
#endif
    p.valuesMoved = false;
    // Keep the sequencer clock advancing across long rests under either transport.
    if (p.engine.running() && p.host->request_process)
        p.host->request_process(p.host);
    // Never "sleep": the sequencer must hear the next Play, which is no event. (Melodee puts an idle instrument to
    // sleep itself, and the voice skips its own work while the VCA is closed.)
    return CLAP_PROCESS_CONTINUE;
}

// Melodee's screen ---------------------------------------------------------------------------------------------
#ifndef SLINK_SP16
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
    screen->setView(mpcScreenPattern(p,*screen));
    const bool drew = screen->paint (h, f->pixels, (int) f->stride, f->redraw_all != 0);
    p.keys.offer (p.host, screen->takes());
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
            p.pressedFrame.store (int64_t (p.framesDone.load (std::memory_order_relaxed)), std::memory_order_release);
            p.presses.fetch_or (1u << index, std::memory_order_release);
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
    if (plugin == nullptr || e == nullptr || e->kind > SAMPLE_SCREEN_ERASE)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    hdui::Edits edits;
    auto* screen = p.openScreen();
    if (!screen) return false;
    if (e->kind > SAMPLE_SCREEN_STEP && ! p.keys.takes (screen->takes(), e->kind)) return false;
    screen->setView(mpcScreenPattern(p,*screen));
    const bool used = screen->input ((hdui::Key) e->kind, e->value, e->shift != 0, edits);
    p.keys.offer (p.host, screen->takes());
    bool active = applyScreenEdits (p, edits);
    if (edits.toggleGate >= 0 || edits.pitchStep >= 0 || edits.clearStep >= 0)
    {
        notifyPendingStepEdit(p);
        const auto serial = p.recallSerial.load(std::memory_order_relaxed);
        const auto score = mpcScreenPattern(p,*screen);
        if (edits.toggleGate >= 0)
            setStepParam(p,edits.toggleGate*sp16::stepParamSlots+1,1-((score.gates>>edits.toggleGate)&1u),serial,false);
        else if (edits.clearStep >= 0) // a rest: no gate, accent or slide, at the pitch the seed gave it
            for (int lane = 0; lane < sp16::stepParamSlots; ++lane)
                setStepParam(p,edits.clearStep*sp16::stepParamSlots+lane,0,serial,false);
        else
        {
            const int offset = sp16::StepEdits::pitch(stepCell(p.stepEdits.editor(),score,edits.pitchStep));
            setStepParam(p,edits.pitchStep*sp16::stepParamSlots,double(offset)+edits.pitchDelta,serial,false);
        }
        notifyPendingStepEdit(p);
        active = true;
    }
    if (edits.audition >= 0 && !panelPattern(p).running && valueOf(p,ParamId::mode) < .5f)
    {
        p.touchedFrame.store (int64_t (p.framesDone.load (std::memory_order_relaxed)), std::memory_order_release);
        p.touchedStep.store(edits.audition,std::memory_order_release);
        if (p.host->request_process) p.host->request_process(p.host);
        active = true;
    }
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
#endif

#ifdef SLINK_SP16
void syncPanelGestures(Plugin&, const uint32_t[2], int, const hdui::Edits&);
#endif

// Before the first block of a recalled or pending seed, generate it without advancing the live clock.
const PatternView& requestedPattern(Plugin& p)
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
    preview.useStepEdits(p.stepEdits.editor());
    p.recallDirty = false;
    p.recalledInputs = inputs;
    p.recalledPattern = scoreOf(preview.sequencer());
    return p.recalledPattern;
}
const PatternView& panelPattern(Plugin& p)
{
    const uint32_t serial = p.recallSerial.load(std::memory_order_relaxed);
    if (p.publishedRecall.load(std::memory_order_acquire)==serial)
    {
        p.patternState.readIfChanged(p.uiPatternVersion,p.uiPattern);
        return p.uiPattern;
    }
    return requestedPattern(p);
}
// Between clocks the requested seed or length can be ahead of the sounding score.
const PatternView& editTargetPattern(Plugin& p)
{
    const auto& score=panelPattern(p);
    if (score.seed!=int(valueOf(p,ParamId::seed)) || score.steps!=int(valueOf(p,ParamId::steps)))
        return requestedPattern(p);
    return score;
}

#ifndef SLINK_SP16
PatternView mpcScreenPattern(Plugin& p, const Screen& screen)
{
    if (!screen.editingSteps()) return panelPattern(p);
    auto score = editTargetPattern(p);
    if (!p.stepEdits.editor().kept(score.mix)) return score; // mutated, not edited yet: as it plays
    const auto edits=p.stepEdits.editor().forSeed(uint16_t(score.seed));
    for (int i=0; i<score.steps; ++i)
    {
        const uint16_t edit = edits.cells[i];
        score.pitch[i] = int16_t(std::clamp(score.seedPitch[i] + 128*sp16::StepEdits::pitch(edit),-32768,32767));
        if (!edit) continue;
        const uint32_t mask = 1u<<i;
        auto apply = [&](uint32_t& flags, sp16::StepLane lane) {
            if (sp16::StepEdits::flag(edit,lane,(flags & mask)!=0)) flags |= mask;
            else flags &= ~mask;
        };
        apply(score.gates,sp16::StepLane::gate);
        apply(score.accents,sp16::StepLane::accent);
        apply(score.slides,sp16::StepLane::slide);
    }
    return score;
}
#endif

void notifyStepEdit(Plugin& p,uint16_t seed)
{
    // Commit an edited random pattern to its displayed seed, including during playback.
    if (valueOf(p,ParamId::seedMode)<.5f && uint16_t(valueOf(p,ParamId::seed))==seed)
    {
        hdui::Edits lock;
        lock.set(ParamId::seed,float(seed));
        lock.set(ParamId::seedMode,1);
#ifdef SLINK_SP16
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        syncPanelGestures(p, ids, p.panel.activeDragParams(ids), lock);
#else
        applyScreenEdits(p,lock);
#endif
    }
    p.recallDirty = true;
    rescanStepValues(p);
    const auto* state=static_cast<const clap_host_state*>(p.host->get_extension(p.host,CLAP_EXT_STATE));
    if (state && state->mark_dirty) state->mark_dirty(p.host);
    if (p.host->request_process) p.host->request_process(p.host);
}

void notifyPendingStepEdit (Plugin& p)
{
    const int seed=p.stepEdits.editor().notification.exchange(-1,std::memory_order_acq_rel);
    if (seed>=0) notifyStepEdit(p,uint16_t(seed));
}

#ifdef SLINK_SP16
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
            p.pressedFrame.store (int64_t (p.framesDone.load (std::memory_order_relaxed)), std::memory_order_release);
            p.presses.fetch_or (1u << index, std::memory_order_release);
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
    // A host that keeps this plug-in's own state may save only a state marked dirty, without counting the page's
    // value reports as a change. Mark it once the page lets go: a drag at its end, not at every move.
    p.pageEdited |= changed || pressed;
    if (p.pageEdited && p.openGestureCount == 0)
    {
        p.pageEdited = false;
        if (p.hostState != nullptr && p.hostState->mark_dirty != nullptr)
            p.hostState->mark_dirty (p.host);
    }
}

int panelSteps (const Plugin& p) { return int(valueOf(p, ParamId::steps)); }

void notifyStepBank (Plugin& p)
{
    if (p.hostRemote != nullptr && p.hostRemote->changed != nullptr)
        p.hostRemote->changed(p.host);
}

// A tapped tab is suggested even when it is the one shown: the host's own page may have moved since.
void suggestPanelPage (Plugin& p, int previousKnobPage, bool tapped = false)
{
    const int page=p.panel.knobPage();
    if (page==previousKnobPage && !tapped) return;
    // The host caches remote pages, including Pattern while a different step is picked on Perform.
    if (page!=previousKnobPage && page==sp16::patternPage && !p.panel.patternSetup) notifyStepBank(p);
    if (p.hostRemote && p.hostRemote->suggest_page) p.hostRemote->suggest_page(p.host,clap_id(page));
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
bool panelRender(const void* plugin, const sixteen_screen_surface_v1_t* s, bool full)
{
    if (!plugin || !s || !s->pixels || s->width != SIXTEEN_SCREEN_V1_WIDTH || s->height != SIXTEEN_SCREEN_V1_HEIGHT || s->stride < s->width)
        return false;
    auto& p = panelPlugin(plugin);
    const bool preview=p.previewRequested.load(std::memory_order_acquire);
    p.panel.dirty |= preview!=p.panel.localPlay;
    p.panel.localPlay=preview;
    p.panel.keyUse=p.keyUse.load(std::memory_order_relaxed);
    const auto before = p.panel.shown;
    p.showEnvelope.store(p.panel.bank == sp16::performPage,std::memory_order_relaxed);
    const bool painted = p.panel.render(*s, full, panelPattern(p), p.values,
                                        p.envelopeLevel.load(std::memory_order_relaxed));
    updateStepReadbacks(p, before);
    return painted;
}
// Whether an encoder or a finger has the control at all. (A control that is only unheard in this mode looks dormant and
// still turns: sp16::controlHeard.)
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

bool panelTurnCommon(const void* plugin, int32_t delta, bool suggest)
{
    if (plugin == nullptr) return false;
    auto& p = panelPlugin(plugin);
    auto& panel = p.panel;
    if (panel.performPitchEdit && delta != 0)
    {
        const auto score = editTargetPattern(p);
        if (panel.gesture != sp16::Panel::Gesture::none || score.steps == 0) return true;
        notifyPendingStepEdit(p);
        const int step = panel.thorn.selectedStep(score);
        const uint16_t seed = uint16_t(score.seed);
        auto& edits=p.stepEdits.editor();
        const int before=sp16::StepEdits::pitch(stepCell(edits,score,step));
        const int after = int(std::clamp<int64_t>(int64_t(before)+delta,-127,127));
        if (after == before) return true;
        keepMix(edits,score);
        if (edits.set(seed,step,sp16::StepLane::pitch,after)) notifyStepEdit(p,seed);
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
    p.touchedFrame.store (int64_t (p.framesDone.load (std::memory_order_relaxed)), std::memory_order_release);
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
bool dragStep(Plugin& p,int x,int y,bool down,bool suggest)
{
    auto& panel=p.panel;
    if (panel.shown.seed!=panel.gestureSeed || uint16_t(valueOf(p,ParamId::seed))!=panel.gestureSeed) { panel.release(); return false; }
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
        if (panel.bank==sp16::performPage || (panel.bank==sp16::patternPage && down)) return true;
        if (down || previous!=step)
            auditionPanelStep(p,step);
        return true;
    }
    const int offset=std::clamp(panel.startOffset+int(std::round((panel.startY-y)/7.0)),-127,127);
    if (lane==sp16::StepLane::pitch && down) return true;
    auto& edits=p.stepEdits.editor();
    bool changed=false;
    if (lane==sp16::StepLane::pitch)
    {
        if (offset!=sp16::StepEdits::pitch(stepCell(edits,panel.shown,step)))
        {
            keepMix(edits,panel.shown);
            changed=edits.set(panel.gestureSeed,step,lane,offset);
        }
    }
    else
    {
        if (!down && previous==step) return true;
        const int from=previous<0 ? step : previous;
        keepMix(edits,panel.shown);
        for (int i=std::min(from,step);i<=std::max(from,step);++i)
            changed |= edits.set(panel.gestureSeed,i,lane,panel.paintOn);
    }
    if (changed) notifyStepEdit(p,panel.gestureSeed);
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
        const int top=panel.plotTop();
        edits.set(resonance,float(Panel::plotBottom-std::clamp(y,top,Panel::plotBottom))/(Panel::plotBottom-top));
    }
    else if (panel.gesture==Panel::Gesture::performXY)
    {
        const int pad = panel.performLane;
        const auto bounds = panel.performPad(pad);
        const int horizontal = std::clamp(x,bounds.x,bounds.x+bounds.w-1)-bounds.x;
        const int vertical = bounds.y+bounds.h-1-std::clamp(y,bounds.y,bounds.y+bounds.h-1);
        edits.set(Panel::performAxes[pad][0],float(horizontal)/(bounds.w-1));
        edits.set(Panel::performAxes[pad][1],float(vertical)/(bounds.h-1));
    }
    else if (panel.gesture==Panel::Gesture::lfoXY)
    {
        const int lane=panel.lfoLane, left=Panel::padLeft(lane), right=Panel::padLeft(lane+1)-1;
        constexpr float rateRange = lfoMaxRate / lfoMinRate;
        const int top = panel.lfoTop(), height = Panel::lfoBottom - top;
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
            const float depth = locks.rate ? panel.lfoStartDepth + fine * (panel.startY-std::clamp(y,top,Panel::lfoBottom)) / height
                : float(Panel::lfoBottom-std::clamp(y,top,Panel::lfoBottom)) / height;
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
    bool tabTapped = false;
    auto finalize = [&] (bool used) {
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        hdui::Edits none;
        syncPanelGestures(p, ids, panel.activeDragParams(ids), none);
        if (used && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        if (suggest) suggestPanelPage(p, previousKnobPage, tabTapped);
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
    notifyPendingStepEdit(p);
    panel.release();
    panel.startX=x;
    panel.startY=y;
    if (x < 0 || x >= SIXTEEN_SCREEN_DEFAULT_WIDTH || y < 0 || y >= SIXTEEN_SCREEN_DEFAULT_HEIGHT)
        return finalize(false);
    const int tab = sp16::Panel::tabAt(x,y);
    if (tab >= 0)
    {
        panel.select(tab);
        tabTapped = true;
        return finalize(true);
    }
    if (const int choice = Panel::playModeAt(x,y); choice >= 0)
    {
        hdui::Edits edits;
        edits.set(ParamId::mode,float(choice));
        uint32_t ids[2] = { hdui::noParam, hdui::noParam };
        syncPanelGestures(p, ids, 0, edits);
        if (p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return true;
    }
    using Header = Panel::Header;
    const auto header = panel.headerAt(x,y);
    if (header == Header::face)
    {
        // The smiley folds the artwork away, or brings it back.
        panel.setCompact(!panel.compact);
        return finalize(true);
    }
    if (header == Header::crest)
    {
        panel.thorn.heldCamera=!panel.thorn.heldCamera;
        return finalize(true);
    }
    if (header == Header::edit)
    {
        panel.patternSetup = !panel.patternSetup;
        panel.dirty = true;
        notifyStepBank(p);
        return finalize(true);
    }
    if (panel.bank==sp16::patternPage && header == Header::counter && panel.shown.steps>16)
    {
        panel.thorn.selected=panel.thorn.selected>=16?0:16;
        if (suggest && !panel.patternSetup) notifyStepBank(p);
        return finalize(true);
    }
    if (header == Header::transport)
    {
        const bool preview=p.previewRequested.load(std::memory_order_acquire);
        if ((panel.shown.running && !preview) || valueOf(p,ParamId::mode)>=.5f) return finalize(false);
        p.previewRequested.store(!preview,std::memory_order_release);
        wakePanel(p);
        return finalize(true);
    }
    const bool regen = header == Header::regen;
    const bool back = header == Header::seedBack;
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
    if (header == Header::seed) return captureParam(ParamId::seed);
    if (x>=sp16::gridLeft && x<sp16::gridLeft+sp16::controls::scaleKey.w && y>=252 && y<279) return captureParam(x<37 ? ParamId::root : ParamId::scale);
    if (panel.bank==sp16::performPage)
    {
        const int pad = panel.performPadAt(x,y);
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
        if (x<Panel::plotLeft || x>Panel::plotRight || y<panel.plotTop() || y>Panel::plotBottom) return finalize(false);
        panel.gesture=Panel::Gesture::filterXY;
        const bool used = dragControl(p,x,y);
        if (used && p.panelOpen.load(std::memory_order_relaxed)) askRedraw16(p);
        return used;
    }
    if (panel.bank==sp16::lfoPage)
    {
        const int lane=x>=Panel::padLeft(1);
        const int left=Panel::padLeft(lane);
        if (x<left || x>=Panel::padLeft(lane+1) || y<panel.top()+3 || y>=244) return finalize(false);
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
        if (y<panel.lfoTop())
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
    if (panel.bank==sp16::performPage) panel.setPerformPitchEdit(true);
    panel.lane=panel.bank==sp16::patternPage ? panel.patternLane(y)
        : panel.stepHeaderContains(step,y) ? sp16::StepLane::number : sp16::StepLane::pitch;
    if (panel.lane==sp16::StepLane::number && valueOf(p,ParamId::mode)>=.5f
        && panel.bank!=sp16::patternPage && panel.bank!=sp16::performPage)
        return finalize(false);
    panel.gesture=Panel::Gesture::steps;
    panel.startStep=step;
    panel.gestureSeed=uint16_t(panel.shown.seed);
    const auto cell=stepCell(p.stepEdits.editor(),panel.shown,step);
    panel.startOffset=sp16::StepEdits::pitch(cell);
    panel.thorn.capturedBank=step/16*16;
    const auto bits=panel.lane==sp16::StepLane::gate ? panel.shown.gates :
                    panel.lane==sp16::StepLane::accent ? panel.shown.accents : panel.shown.slides;
    // A second gesture can arrive before the next audio block publishes its view.
    const bool generated=(bits>>step)&1;
    panel.paintOn=!generated;
    if (panel.lane>=sp16::StepLane::gate)
        panel.paintOn=!sp16::StepEdits::flag(cell,panel.lane,generated);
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
    p.panel.keyUse = p.keyUse.load(std::memory_order_relaxed);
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

// org.sixteen.transpose/1 (SPEC 4.10): the host's track transpose moves what the keys start, not which step they pick.
void setTranspose (const clap_plugin* plugin, int32_t semitones)
{
    if (plugin != nullptr) of (plugin).engine.transposeBy (semitones);
}
const sixteen_plugin_transpose_t transposeExtension { sizeof (sixteen_plugin_transpose_t), SIXTEEN_TRANSPOSE_VERSION, setTranspose };
#endif

const void* pluginExtension (const clap_plugin*, const char* id)
{
#ifdef SLINK_SP16
    if (std::strcmp(id, SIXTEEN_EXT_SCREEN) == 0) return &panelV2Extension;
    if (std::strcmp(id, SIXTEEN_EXT_SCREEN_V1) == 0) return &panelExtension;
    if (std::strcmp(id, slinkSelectorPointerExt) == 0) return &selectorPointerExtension;
    if (std::strcmp(id, SIXTEEN_EXT_TRANSPOSE) == 0) return &transposeExtension;
    if (std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS) == 0 || std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT) == 0)
        return &remoteControlsExtension;
    if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) return &timerExtension;
#else
    // The Sample Plugin SDK's ID for the same table, for a host that knows only that one.
    if (std::strcmp (id, MELODEE_SCREEN_CLAP) == 0 || std::strcmp (id, SAMPLE_SCREEN_CLAP) == 0) return &screenExtension;
#endif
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
#ifdef SLINK_SP16
    serviceScreenQueue(p);
#endif
    if (p.stepValuesStale.exchange(false,std::memory_order_acquire)) rescanStepValues(p);
    notifyPendingStepEdit(p);
#ifdef SLINK_SP16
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
const clap_preset_discovery_provider_descriptor presetProviderDescriptor { CLAP_VERSION, SLINK_CLAP_ID ".presets",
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
} // namespace slink

extern "C" CLAP_EXPORT const clap_plugin_entry clap_entry { CLAP_VERSION, slink::entryInit, slink::entryDeinit, slink::entryFactory };
