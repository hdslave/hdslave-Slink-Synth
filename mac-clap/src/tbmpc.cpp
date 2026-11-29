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
#include "../../src/sp16_panel.h"
#include "../desktop/slink_panel_access.h"

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <new>

namespace tbmpc
{
namespace
{
const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

const clap_plugin_descriptor descriptor {
    CLAP_VERSION, "com.hdslave.tb-mpc-3-p-0", "hdslave Slink", "hdslave", "https://github.com/hdslave/hdslave-Slink-Synth",
    "", "", TBMPC_VERSION,
    "A 303-style bass voice (saw or square, diode ladder, accent and slide) played by a port of the TB-3PO random acid "
    "sequencer, in time with the host",
    features,
};

struct Plugin
{
    clap_plugin clap {};
    const clap_host* host = nullptr;
    // Every parameter's value. The audio thread writes it from events; the main thread reads it, and writes it when
    // a state is loaded. The engine notices those at the next block.
    std::atomic<float> values[paramCount];
    std::atomic<bool> mainChanged { false }; // the main thread wrote values (a state, a preset, a flush): look at them
    std::atomic<uint32_t> bulkRevision {0};
    std::atomic<bool> bulkIsPreset {false};
    uint32_t appliedRevision = 0;
    // Audio-thread state for the short ramp when a sounding patch is replaced.
    int rampLength = 1, rampRemaining = 0;
    float lastSample[2] {}, rampStart[2] {};
    float applied[paramCount] {};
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
    sp16::Panel panel;
    sp16::StepEdits manual; // main thread
    sp16::StepEditExchange stepExchange;
    uint32_t audioEditVersion = 0;
    std::atomic<bool> panelOpen { false };
    std::atomic<bool> previewRequested { false };
    bool previewRunning = false; // audio thread only
    std::atomic<int> touchedStep { -1 };
    std::atomic<uint64_t> touchedAt { 0 };
    Screen screen { values, patternState };
    std::atomic<uint64_t> outgoing { 0 }, presses { 0 };
    std::atomic<uint64_t> pressedAt { 0 }; // when the page last pressed (steady ms): a press kept waiting is dropped
    std::atomic<bool> screenAnimating { false };
    bool valuesMoved = false; // the host moved a value in this block (audio thread): the page is painted again
    PatternView shownPattern {};
    uint32_t shownRevision = 0xffffffffu;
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

// A value that another's text depends on moved (any thread): the texts are read again from the main thread.
void textMoved (Plugin& p, uint32_t id)
{
    if (id != ParamId::resonance && id != ParamId::filter && id != ParamId::peakSpread)
        return;
    if (! p.textStale.exchange (true, std::memory_order_acq_rel) && p.host != nullptr && p.host->request_callback != nullptr)
        p.host->request_callback (p.host); // once until the main thread has read them again
}

// The values the screen's page set, told to the host (so its own copy, its automation and its knobs follow).
void tellHost (Plugin& p, const clap_output_events* out, uint32_t time)
{
    if (out == nullptr || p.outgoing.load (std::memory_order_relaxed) == 0)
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

// Parameters --------------------------------------------------------------------------------------------------

uint32_t paramsCount (const clap_plugin*) { return paramCount; }

bool paramsInfo (const clap_plugin*, uint32_t index, clap_param_info* info)
{
    if (index >= paramCount)
        return false;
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
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    *value = of (plugin).values[index].load (std::memory_order_relaxed);
    return true;
}

bool paramsToText (const clap_plugin* plugin, clap_id id, double value, char* text, uint32_t size)
{
    const int index = paramIndex (id);
    if (index < 0 || size == 0)
        return false;
    formatParam (paramTable[index], (float) value, text, size, contextOf (of (plugin)));
    return true;
}

bool paramsFromText (const clap_plugin* plugin, clap_id id, const char* text, double* value)
{
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    float v = 0.0f;
    if (! parseParam (paramTable[index], text, v, contextOf (of (plugin))))
        return false;
    *value = v;
    return true;
}

// One event: parameter values go to the engine at once; notes transpose the pattern. A button's release is sent back
// stamped no later than `lastFrame` (an event stamped past the block is applied at its end).
void handle (Plugin& p, const clap_event_header* e, const clap_output_events* out, uint32_t lastFrame)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (e->type)
    {
        case CLAP_EVENT_PARAM_VALUE:
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
            const int index = paramIndex (v->param_id);
            if (index < 0)
                break;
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
            // TB-3PO: a note transposes the pattern (its CV 1), C4 (60) as it is. Notes: it plays.
            const auto* n = reinterpret_cast<const clap_event_note*> (e);
            if (n->key >= 0 && n->key < 128)
            {
                if (n->velocity > 0.0)
                    p.engine.note (n->key, (float) n->velocity, n->note_id);
                else
                    p.engine.noteOff (n->key, n->note_id);
            }
            break;
        }
        case CLAP_EVENT_NOTE_OFF:
        {
            // Matched by key, and by note id when the host gives one (key -1: that id's note, or with no id every key).
            const auto* n = reinterpret_cast<const clap_event_note*> (e);
            if (n->key >= 0 && n->key < 128)
                p.engine.noteOff (n->key, n->note_id);
            else if (n->key == -1 && n->note_id >= 0)
                p.engine.noteOff (-1, n->note_id);
            else if (n->key == -1)
                for (int k = 0; k < 128; ++k)
                    p.engine.noteOff (k);
            break;
        }
        case CLAP_EVENT_NOTE_CHOKE:
        {
            const auto* n = reinterpret_cast<const clap_event_note*> (e);
            if (n->key >= -1 && n->key < 128)
                p.engine.choke (n->key, n->note_id);
            break;
        }
        case CLAP_EVENT_MIDI:
        {
            const auto* m = reinterpret_cast<const clap_event_midi*> (e);
            const int status = m->data[0] & 0xf0, key = m->data[1] & 0x7f, velocity = m->data[2] & 0x7f;
            if (status == 0x90 && velocity > 0)
                p.engine.note (key, (float) velocity / 127.0f);
            else if (status == 0x80 || status == 0x90)
                p.engine.noteOff (key);
            else
                p.engine.midi (status, key, velocity); // pitch bend, the mod wheel, all notes off
            break;
        }
        default: break;
    }
}

// Called by the thread that currently owns the engine. The editor reads only the published copy.
bool publishPattern (Plugin& p)
{
    const auto& live=p.engine.sequencer();
    const bool running=p.engine.running();
    PatternView v=p.shownPattern;
    v.running=running;
    v.current=live.currentStep();
    if (live.revision()!=p.shownRevision || running!=bool(p.shownPattern.running))
    {
        // Preview changes to seed/density/scale while stopped. Don't replace the
        // previous played pattern: Mutate can still use it at a real reset.
        const Tb3po* seq=&live;
        Tb3po next;
        if (!running && live.patternWaiting())
        {
            next=live;
            next.regenerate();
            seq=&next;
        }
        p.shownRevision=live.revision();
        v.steps=seq->stepCount();
        v.seed=seq->playingSeed();
        v.gates=v.accents=v.slides=0;
        for (int i=0;i<32;++i)
        {
            v.pitch[i]=int16_t(std::clamp(seq->pitchOfStep(i),-32768,32767));
            v.gates|=uint32_t(seq->gated(i))<<i;
            v.accents|=uint32_t(seq->accented(i))<<i;
            v.slides|=uint32_t(seq->slid(i))<<i;
        }
    }
    if (v == p.shownPattern) return false;
    p.shownPattern = v;
    p.patternState.write (v);
    return true;
}

void paramsFlush (const clap_plugin* plugin, const clap_input_events* in, const clap_output_events* out)
{
    auto& p = of (plugin);
    const uint32_t count = in ? in->size (in) : 0;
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
            // Notes and controllers too: a VST3 host can hand them over in a call with no audio, and a note's off
            // that waited for nothing would leave it sounding. The engine takes them as at the next block's start.
            else if (e->space_id == CLAP_CORE_EVENT_SPACE_ID
                     && (e->type == CLAP_EVENT_MIDI || e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF
                         || e->type == CLAP_EVENT_NOTE_CHOKE))
                handle (p, e, out, 0);
            continue;
        }
        // Not active, the engine is not running: only values are kept (buttons do nothing).
        if (e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
            const int index = paramIndex (v->param_id);
            if (index >= 0 && paramTable[index].kind != Kind::button)
            {
                p.values[index].store (clampParam (paramTable[index], (float) v->value), std::memory_order_relaxed);
                p.mainChanged.store (true, std::memory_order_release);
                textMoved (p, v->param_id);
                if (p.hostScreen != nullptr)
                    p.hostScreen->redraw (p.host, 0);
            }
        }
    }
    if (p.active && count && p.hostScreen && publishPattern (p)) p.hostScreen->redraw (p.host, 0);
    tellHost (p, out, 0);
}

const clap_plugin_params paramsExtension { paramsCount, paramsInfo, paramsValue, paramsToText, paramsFromText, paramsFlush };

// State: "ANVL", a version, the number of values, then (id, value) pairs; unknown ids are skipped, missing ones keep
// their defaults, so a state saved by another version still loads.
constexpr char stateTag[4] = { 'T', 'B', '3', 'P' };
// Version 2 (0.4): Cutoff calibrated over 7 octaves; a version 1 state's Cutoff is moved to the same frequency.
constexpr uint32_t stateVersion = 2;
constexpr uint32_t stepRecord = 0x534c0000; // SP-16-compatible private state IDs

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

// Every value at once, from the main thread (a state or a preset loaded).
void setAll (Plugin& p, const float* values, bool preset=false)
{
    ++p.bulkRevision;
    p.bulkIsPreset.store(preset);
    for (uint32_t i = 0; i < paramCount; ++i)
        p.values[i].store(values[i]);
    ++p.bulkRevision;
    p.mainChanged.store (true, std::memory_order_release);
    if (! p.active) // not processing: the engine takes them now; otherwise at the next block
    {
        for (uint32_t i = 0; i < paramCount; ++i)
            p.applied[i] = values[i], p.engine.set (paramTable[i].id, values[i]);
        p.engine.setStepEdits(p.manual);
        publishPattern (p);
    }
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
    const bool edited = std::any_of(p.manual.cells.begin(),p.manual.cells.end(),[](uint16_t w){ return w != 0; });
    if (edited) records += 33;
    const uint32_t header[2] = { stateVersion, records };
    if (! writeAll (stream, stateTag, 4) || ! writeAll (stream, header, sizeof (header)))
        return false;
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        const struct { uint32_t id; float value; } pair { paramTable[i].id, p.values[i].load (std::memory_order_relaxed) };
        if (! writeAll (stream, &pair, sizeof (pair)))
            return false;
    }
    if (edited)
    {
        for (int i=-1; i<32; ++i)
        {
            const struct { uint32_t id; float value; } pair {
                stepRecord + uint32_t(i+1), float(i<0 ? p.manual.seed : p.manual.cells[i]) };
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
        || header[0] == 0 || header[1] > 4096)
        return false;
    sp16::StepEdits edits;
    float loaded[paramCount];
    for (uint32_t i = 0; i < paramCount; ++i)
        loaded[i] = paramTable[i].def;
    for (uint32_t i = 0; i < header[1]; ++i)
    {
        struct { uint32_t id; float value; } pair {};
        if (! readAll (stream, &pair, sizeof (pair)))
            return false;
        if (pair.id >= stepRecord && pair.id <= stepRecord+32)
        {
            const bool owner = pair.id == stepRecord;
            if (!std::isfinite(pair.value) || pair.value != std::floor(pair.value)
                || pair.value < 0 || pair.value > (owner ? 65535 : 16383)) return false;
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
    }
    p.manual = edits;
    p.stepExchange.publish(edits);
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
    p.manual = {};
    p.stepExchange.publish(p.manual);
    setAll (p, values, true);
    if (p.active && p.host->request_process) p.host->request_process(p.host);
    if (const auto* hostParams = static_cast<const clap_host_params*> (p.host->get_extension (p.host, CLAP_EXT_PARAMS)))
        if (hostParams->rescan != nullptr)
            hostParams->rescan (p.host, CLAP_PARAM_RESCAN_VALUES);
    if (hostPresets != nullptr && hostPresets->loaded != nullptr)
        hostPresets->loaded (p.host, kind, nullptr, key);
    return true;
}

const clap_plugin_preset_load presetExtension { presetFromLocation };

// Ports: no audio in, one stereo out (the same signal both sides: Melodee plays a mono port on the left only), one
// note input: it transposes the pattern, or in Mode: Notes plays the voice.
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
    p.hostParams = static_cast<const clap_host_params*> (p.host->get_extension (p.host, CLAP_EXT_PARAMS));
    p.hostScreen = static_cast<const melodee_screen_host_t*> (p.host->get_extension (p.host, MELODEE_SCREEN_CLAP_HOST));
    publishPattern (p);
    return true;
}

void pluginDestroy (const clap_plugin* plugin)
{
    auto* p = &of (plugin);
    p->~Plugin();
    ::operator delete (p, std::align_val_t (64));
}

bool pluginActivate (const clap_plugin* plugin, double rate, uint32_t, uint32_t maxFrames)
{
    auto& p = of (plugin);
    p.engine.prepare (rate, maxFrames);
    p.rampLength=std::max(1,int(std::lround(rate*.003)));
    p.rampRemaining=0;
    p.lastSample[0]=p.lastSample[1]=0;
    p.active = true;
    return true;
}

void pluginDeactivate (const clap_plugin* plugin)
{
    auto& p=of(plugin);
    p.active=false;
    p.previewRequested.store(false,std::memory_order_release);
    p.previewRunning=false;
    p.touchedStep.store(-1,std::memory_order_release);
}
bool pluginStart (const clap_plugin*) { return true; }
void pluginStop (const clap_plugin*) {}
void pluginReset (const clap_plugin* plugin)
{
    auto& p=of(plugin);
    p.engine.reset();
    p.rampRemaining=0;
    p.lastSample[0]=p.lastSample[1]=0;
    p.previewRequested.store(false,std::memory_order_release);
    p.previewRunning=false;
    p.touchedStep.store(-1,std::memory_order_release);
}

// Denormals: flush them to zero for the block (the filter and envelopes decay into them), as the FPU had it after.
struct FlushDenormals
{
#if defined(__aarch64__)
    uint64_t saved;
    FlushDenormals() { asm volatile ("mrs %0, fpcr" : "=r"(saved)); asm volatile ("msr fpcr, %0" ::"r"(saved | (1ull << 24))); }
    ~FlushDenormals() { asm volatile ("msr fpcr, %0" ::"r"(saved)); }
#elif defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    // MSVC targeting x64 does not define __SSE__, so the flush has to key off _M_X64 as well.
    unsigned saved;
    FlushDenormals() { saved = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr (saved | 0x8040); }
    ~FlushDenormals() { __builtin_ia32_ldmxcsr (saved); }
#endif
};

clap_process_status pluginProcess (const clap_plugin* plugin, const clap_process* process)
{
    auto& p = of (plugin);
    FlushDenormals flush;
    sp16::StepEdits edits;
    if (p.stepExchange.readIfChanged(p.audioEditVersion,edits)) p.engine.setStepEdits(edits);
    const uint32_t frames = process->frames_count;
    if (process->audio_outputs_count < 1 || process->audio_outputs[0].channel_count < 1)
        return CLAP_PROCESS_ERROR;
    float* left = process->audio_outputs[0].data32[0];
    float* right = process->audio_outputs[0].channel_count > 1 ? process->audio_outputs[0].data32[1] : nullptr;

    // Values the main thread changed (a state loaded while playing): looked through only when it wrote some.
    if (p.mainChanged.exchange(false,std::memory_order_acquire))
    {
        // A newer recall may already be publishing while this callback takes the
        // previous one. Keep playing the current patch until a whole table is ready.
        const auto revision=p.bulkRevision.load();
        float snapshot[paramCount];
        for (uint32_t i=0;i<paramCount;++i) snapshot[i]=p.values[i].load();
        const bool preset=p.bulkIsPreset.load();
        if ((revision&1u) || revision!=p.bulkRevision.load())
            p.mainChanged.store(true,std::memory_order_release);
        else
        {
            bool changed=false;
            for (uint32_t i=0;i<paramCount;++i)
                if (snapshot[i]!=p.applied[i] && paramTable[i].kind!=Kind::button)
                {
                    p.applied[i]=snapshot[i];
                    p.engine.set(paramTable[i].id,snapshot[i]);
                    changed=true;
                }
            if (changed && preset && revision!=p.appliedRevision &&
                (std::abs(p.lastSample[0])>1.e-6f || std::abs(p.lastSample[1])>1.e-6f))
            {
                std::copy_n(p.lastSample,2,p.rampStart);
                p.rampRemaining=p.rampLength;
            }
            p.appliedRevision=revision;
        }
    }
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

    const int audition=p.touchedStep.exchange(-1,std::memory_order_acquire);
    if (audition>=0 && steadyMs()-p.touchedAt.load(std::memory_order_acquire)<=pressFreshMs)
        p.engine.audition(audition);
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

    // Local Play uses the same sample clock as the host. A host start ends the
    // preview and relocates immediately, including when both start at beat zero.
    // Notes mode suspends the local sequence. Only a real host start takes playback away.
    if (playing)
        p.previewRequested.store(false, std::memory_order_release);
    const bool preview = !playing && p.applied[paramIndex(ParamId::mode)] < .5f && p.previewRequested.load(std::memory_order_acquire);
    if (playing && p.previewRunning)
        p.engine.transport(false, 0, bpm, bar, frames);
    if (preview)
    {
        playing=true;
        beats=p.previewRunning ? p.engine.ownPosition() : 0.0;
    }
    p.previewRunning=preview;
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
    // Join a live recall to the actual last output sample, including a second
    // recall that arrives before the first ramp has finished.
    for (uint32_t i=0;i<frames && p.rampRemaining>0;++i,--p.rampRemaining)
    {
        const float t=1.f-float(p.rampRemaining)/p.rampLength;
        left[i]=p.rampStart[0]+t*(left[i]-p.rampStart[0]);
        if (right) right[i]=p.rampStart[1]+t*(right[i]-p.rampStart[1]);
    }
    if (frames)
    {
        p.lastSample[0]=left[frames-1];
        p.lastSample[1]=right?right[frames-1]:p.lastSample[0];
    }
    for (; next < count; ++next) // events stamped past the block (a host's mistake): applied at its end
        handle (p, in->get (in, next), process->out_events, lastFrame);
    // Values the engine set itself (a reset's new seed in Seed Mode: Random; the seed and Seed Mode from Seed Back):
    // the parameters show them, and a saved state keeps them.
    uint32_t changedId = 0;
    float changedValue = 0.0f;
    while (p.engine.takeChange (changedId, changedValue))
    {
        const int index = paramIndex (changedId);
        p.values[index].store (changedValue, std::memory_order_relaxed);
        p.applied[index] = changedValue;
        if (process->out_events != nullptr)
        {
            clap_event_param_value back {};
            back.header = { sizeof (back), frames > 0 ? frames - 1 : 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
            back.param_id = changedId;
            back.note_id = back.port_index = back.channel = back.key = -1;
            back.value = changedValue;
            process->out_events->try_push (process->out_events, &back.header);
        }
    }
    // The screen: the pattern, where it is, the seed; a paint when that changed or a step is still lighting.
    if (p.hostScreen != nullptr)
    {
        if (publishPattern (p) || p.valuesMoved || p.screenAnimating.load (std::memory_order_relaxed))
            p.hostScreen->redraw (p.host, 0);
    }
    p.valuesMoved = false;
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
    const hdui::Host h = hostOf (f);
    p.screen.update (h.nowMs);
    const bool drew = p.screen.paint (h, f->pixels, (int) f->stride, f->redraw_all != 0);
    const bool moving = p.screen.animating (h);
    p.screenAnimating.store (moving, std::memory_order_relaxed);
    // Still moving (a step lighting): the next paint is asked for from here too, not only from process(), which a
    // host may not be running (Melodee's sleeping instrument).
    if (moving && p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, 0);
    return drew;
}

#include "../../src/ui/apply_edits.h"

bool screenInput (const void* plugin, const melodee_screen_input_t* e)
{
    if (!plugin || !e || e->kind>MELODEE_SCREEN_STEP) return false;
    auto& p=of(static_cast<const clap_plugin*>(plugin));
    hdui::Edits edits;
    const bool used=p.screen.input((hdui::Key)e->kind,e->value,e->shift!=0,edits);
    const bool changed=applyScreenEdits(p,edits);
    if (used && p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, changed ? MELODEE_SCREEN_RUN : 0);
    return used;
}

void screenControls (const void* plugin, uint32_t ids[3])
{
    if (plugin == nullptr || ids == nullptr)
        return;
    uint32_t chosen[3];
    of (static_cast<const clap_plugin*> (plugin)).screen.knobs (chosen);
    for (int k = 0; k < 3; ++k)
        ids[k] = chosen[k] == hdui::noParam ? MELODEE_SCREEN_NO_CONTROL : chosen[k];
}

const melodee_screen_t screenExtension { screenDraw, screenInput, screenControls };

} // namespace
} // namespace tbmpc

#include "tiles.h"

namespace tbmpc
{
namespace
{

#include "../../src/sp16_panel_callbacks.h"

void holdPanelMotion(const clap_plugin_t* plug, bool hold) { of(plug).panel.thorn.heldMotion=hold; }
bool panelLocalPlay(const clap_plugin_t* plug) { return of(plug).previewRequested.load(std::memory_order_acquire); }
PatternView readDesktopPattern(const clap_plugin_t* plug)
{
    auto& p=of(plug);
    p.panel.shown=p.patternState.read();
    return p.panel.shown;
}
bool renderDesktopArt(const clap_plugin_t* plug,const sixteen_screen_surface_t& surface,bool full,int selected,int seed,int button,int& cameraFrame,int& smileyPosition)
{
    auto& p=of(plug);
    auto& panel=p.panel;
    panel.thorn.selected=selected;
    sp16::Raster raster{surface.pixels,surface.stride,surface.height};
    // The desktop draws the full-width storm directly from its own film.
    const bool changed=panel.thorn.draw(raster,panel.shown,surface.now_ms,full,seed,button,false,false);
    cameraFrame=panel.thorn.cameraFrame();
    smileyPosition=panel.thorn.smileyPosition();
    return changed;
}
void desktopPitchTile(uint32_t* pixels,int cv,uint32_t background,bool active)
{
    std::fill_n(pixels,thorn::pitch.w*thorn::pitch.h,background);
    sp16::Raster tile{pixels,thorn::pitch.w,thorn::pitch.h};
    sp16::ThornPage::pitchLabel(tile,cv,active,0,0);
}
void desktopCamera(const clap_plugin_t* plug,bool cut)
{
    auto& art=of(plug).panel.thorn;
    if (cut) art.nextCameraCut();
    else art.heldCamera=!art.heldCamera;
}
void toggleDesktopPlay(const clap_plugin_t* plug)
{
    auto& p=of(plug);
    const bool local=panelLocalPlay(plug);
    if ((!local && p.panel.shown.running) || valueOf(p,ParamId::mode)>=.5f) return;
    p.previewRequested.store(!local,std::memory_order_release);
    wakePanel(p);
}
void desktopPress(const clap_plugin_t* plug,clap_id id)
{
    hdui::Edits edits;
    edits.press(id);
    applyScreenEdits(of(plug),edits);
}
bool desktopBeginStep(const clap_plugin_t* plug,int step,sp16::StepLane lane)
{
    auto& p=of(plug);
    p.panel.release();
    return beginStepGesture(p,step,lane);
}
void desktopMoveStep(const clap_plugin_t* plug,int step,int semitones)
{
    auto& p=of(plug);
    if (p.panel.gesture==sp16::Panel::Gesture::steps)
        applyStepGesture(p,step,semitones,false);
}
void desktopEndStep(const clap_plugin_t* plug) { of(plug).panel.release(); }
const DesktopPanelAccess panelAccess {panelOpen,panelClose,readDesktopPattern,renderDesktopArt,desktopPitchTile,holdPanelMotion,
                                      desktopCamera,panelLocalPlay,toggleDesktopPlay,desktopPress,
                                      desktopBeginStep,desktopMoveStep,desktopEndStep};

const void* pluginExtension (const clap_plugin*, const char* id)
{
    if (std::strcmp (id, desktopPanelAccessId) == 0) return &panelAccess;
    if (std::strcmp (id, MELODEE_SCREEN_CLAP) == 0) return &screenExtension;
    if (std::strcmp (id, CLAP_EXT_HDSLAVE_TILES) == 0) return &tilesExtension;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &paramsExtension;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0) return &stateExtension;
    if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0) return &audioExtension;
    if (std::strcmp (id, CLAP_EXT_NOTE_PORTS) == 0) return &noteExtension;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0) return &presetExtension;
    return nullptr;
}

// The host's call back to the main thread (asked for by textMoved): Cutoff's text changed with Filter, Resonance or
// Peak Spread.
void pluginMainThread (const clap_plugin* plugin)
{
    auto& p = of (plugin);
    if (p.textStale.exchange (false, std::memory_order_acquire) && p.hostParams != nullptr && p.hostParams->rescan != nullptr)
        p.hostParams->rescan (p.host, CLAP_PARAM_RESCAN_TEXT);
}

// Factory -----------------------------------------------------------------------------------------------------

uint32_t factoryCount (const clap_plugin_factory*) { return 1; }
const clap_plugin_descriptor* factoryDescriptor (const clap_plugin_factory*, uint32_t index) { return index == 0 ? &descriptor : nullptr; }

const clap_plugin* factoryCreate (const clap_plugin_factory*, const clap_host* host, const char* id)
{
    if (! clap_version_is_compatible (host->clap_version) || std::strcmp (id, descriptor.id) != 0)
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

extern "C" const clap_plugin_entry clap_entry { CLAP_VERSION, tbmpc::entryInit, tbmpc::entryDeinit, tbmpc::entryFactory };
