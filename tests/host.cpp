// Loads Slink.clap as a host does and checks it: description and ports, parameters, state, presets, the
// sequencer against the host's transport (each note where the pattern puts it, gates half a step long, stop, restart,
// a jump), the same output whatever the block size, the seed (Random and Locked, Regen, a new seed while playing),
// transposing by MIDI note or knob, the step pads, the accent, both slides and bounded output at extreme settings.
// Writes demo renders as WAV files into the output folder. tests/reference.cpp checks the sequencer against the
// applet itself; this test uses the same port (src/tb3po.h) to know where the notes must be.
//   host Slink.clap OUT_FOLDER
#include "wav.h"
#include "png.h"
#include "melodee_screen.h"
#include "sample_screen.h"
#include <sixteen/screen.h>
#include <sixteen/screen-v1.h>
#include <sixteen/transpose.h>
#include "sp16_selector_pointer.h"
#include "params.h"
#include "tb3po.h"
#include "step_controls.h"
#include "pattern_model.h"

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (! (c)) { ++failures; std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

const clap_plugin_entry* entry = nullptr;
const clap_plugin_factory* factory = nullptr;

// The host side: log, and the two a preset load tells (counted); the plug-in must cope without the rest.
bool freescreenHost = false;
int rescans = 0, textRescans = 0, callbacks = 0, flushes = 0, paints = 0, processRequests = 0, presetsLoaded = 0, presetErrors = 0;
int redraw16Requests = 0, remoteChangedCount = 0, dirtyMarks = 0;
std::vector<clap_id> suggestedPages;
clap_id nextTimerId = 100;
std::vector<std::pair<clap_id, uint32_t>> registeredTimers;
std::vector<clap_id> unregisteredTimers;
// A host with the MPC's printed keys to hand over (sample_screen.h), while testPageKeys plays one.
const char* expectedPluginId = "com.hdslave.tb-mpc-3-p-0";
bool mpcHost = false;
uint32_t pageKeys = 0;
const void* hostExtension (const clap_host*, const char* id)
{
    static const sample_screen_host_2_t mpc { [] (const void*, uint32_t) {}, [] (const void*, uint32_t keys) { pageKeys = keys; }, nullptr };
    if (mpcHost && std::strcmp (id, SAMPLE_SCREEN_CLAP_HOST_2) == 0) return &mpc;
    static const clap_host_log log { [] (const clap_host*, clap_log_severity s, const char* m) { std::printf ("  [plug-in log %d] %s\n", (int) s, m); } };
    static const clap_host_params params { [] (const clap_host*, clap_param_rescan_flags f) {
                                               rescans += (f & CLAP_PARAM_RESCAN_VALUES) != 0;
                                               textRescans += (f & CLAP_PARAM_RESCAN_TEXT) != 0;
                                           },
                                           [] (const clap_host*, clap_id, clap_param_clear_flags) {}, [] (const clap_host*) { ++flushes; } };
    static const melodee_screen_host_t screen { [] (const void*, uint32_t) { ++paints; } };
    if (!freescreenHost && std::strcmp (id, MELODEE_SCREEN_CLAP_HOST) == 0) return &screen;
    static const sixteen_host_screen_t screen16 { sizeof (sixteen_host_screen_t), SIXTEEN_SCREEN_VERSION,
                                                  [] (const void*) { ++redraw16Requests; } };
    static const clap_host_remote_controls_t remote {
        [] (const clap_host*) { ++remoteChangedCount; },
        [] (const clap_host*, clap_id pageId) { suggestedPages.push_back (pageId); },
    };
    static const clap_host_timer_support_t timer {
        [] (const clap_host*, uint32_t periodMs, clap_id* timerId) {
            if (timerId == nullptr) return false;
            *timerId = nextTimerId++;
            registeredTimers.push_back ({ *timerId, periodMs });
            return true;
        },
        [] (const clap_host*, clap_id timerId) {
            unregisteredTimers.push_back (timerId);
            return true;
        },
    };
    if (freescreenHost && std::strcmp (id, SIXTEEN_EXT_SCREEN_HOST) == 0) return &screen16;
    if (freescreenHost && (std::strcmp (id, CLAP_EXT_REMOTE_CONTROLS) == 0 || std::strcmp (id, CLAP_EXT_REMOTE_CONTROLS_COMPAT) == 0))
        return &remote;
    if (freescreenHost && std::strcmp (id, CLAP_EXT_TIMER_SUPPORT) == 0) return &timer;
    // freesp16 and hdslaveOS-SP16 save a plug-in's own state only once it is marked dirty.
    static const clap_host_state state { [] (const clap_host*) { ++dirtyMarks; } };
    if (freescreenHost && std::strcmp (id, CLAP_EXT_STATE) == 0) return &state;
    static const clap_host_preset_load presetLoad {
        [] (const clap_host*, uint32_t, const char*, const char*, int32_t, const char*) { ++presetErrors; },
        [] (const clap_host*, uint32_t, const char*, const char*) { ++presetsLoaded; },
    };
    if (std::strcmp (id, CLAP_EXT_LOG) == 0) return &log;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &params;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0) return &presetLoad;
    return nullptr;
}

clap_host host {
    CLAP_VERSION, nullptr, "Slink test host", "tests", "", "1",
    hostExtension, [] (const clap_host*) {}, [] (const clap_host*) { ++processRequests; }, [] (const clap_host*) { ++callbacks; },
};

// Input events for one process call, in time order.
struct Events
{
    struct Any { union { clap_event_header header; clap_event_param_value param; clap_event_note note; clap_event_midi midi;
                         clap_event_note_expression expression; }; };
    void midiMessage (uint32_t time, uint8_t status, uint8_t data1, uint8_t data2)
    {
        Any a {};
        a.midi.header = { sizeof (clap_event_midi), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
        a.midi.port_index = 0;
        a.midi.data[0] = status, a.midi.data[1] = data1, a.midi.data[2] = data2;
        list.push_back (a);
    }
    std::vector<Any> list;
    clap_input_events in { this, [] (const clap_input_events* e) { return (uint32_t) static_cast<const Events*> (e->ctx)->list.size(); },
                           [] (const clap_input_events* e, uint32_t i) { return &static_cast<const Events*> (e->ctx)->list[i].header; } };
    void param (uint32_t time, clap_id id, double value)
    {
        Any a {};
        a.param = { { sizeof (clap_event_param_value), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 }, id, nullptr, -1, -1, -1, -1, value };
        list.push_back (a);
    }
    void note (uint32_t time, uint16_t type, int16_t key, double velocity, int32_t id = -1,
               int16_t channel = 0, int16_t port = 0)
    {
        Any a {};
        a.note = { { sizeof (clap_event_note), time, CLAP_CORE_EVENT_SPACE_ID, type, 0 }, id, port, channel, key, velocity };
        list.push_back (a);
    }
    void tuning (uint32_t time, double semitones, int16_t key = -1)
    {
        Any a {};
        a.expression = { { sizeof (clap_event_note_expression), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0 },
                         CLAP_NOTE_EXPRESSION_TUNING, -1, 0, 0, key, semitones };
        list.push_back (a);
    }
    void sort() { std::stable_sort (list.begin(), list.end(), [] (const Any& a, const Any& b) { return a.header.time < b.header.time; }); }
};

// What the plug-in sends back: parameter values and gestures it changed itself.
struct OutEvents
{
    struct StreamEvent { uint16_t type; clap_id id; double value; };
    std::vector<std::pair<clap_id, double>> values;
    std::vector<uint32_t> times; // each value's frame in its block
    std::vector<uint32_t> flags; // and its event flags
    std::vector<StreamEvent> stream;
    clap_id rejectedParam = CLAP_INVALID_ID;
    clap_output_events out { this, [] (const clap_output_events* o, const clap_event_header* h) {
        auto* self = static_cast<OutEvents*> (o->ctx);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (h);
            if (v->param_id == self->rejectedParam) return false;
            self->values.push_back ({ v->param_id, v->value });
            self->times.push_back (h->time);
            self->flags.push_back (h->flags);
            self->stream.push_back ({ h->type, v->param_id, v->value });
        }
        else if (h->space_id == CLAP_CORE_EVENT_SPACE_ID
                 && (h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || h->type == CLAP_EVENT_PARAM_GESTURE_END))
        {
            const auto* g = reinterpret_cast<const clap_event_param_gesture*> (h);
            self->stream.push_back ({ h->type, g->param_id, 0.0 });
        }
        return true;
    } };
};

// The transport a block hears: Melodee's way, the place at the block's start counted on by its frames.
struct Transport
{
    bool playing = true;
    double bpm = 120.0, beats = 0.0;
};

struct Instance
{
    const clap_plugin* plugin = nullptr;
    const clap_plugin_params* params = nullptr;
    const clap_plugin_state* state = nullptr;
    const clap_plugin_preset_load* presets = nullptr;
    std::map<std::string, clap_id> ids;
    double rate = 48000.0;

    explicit Instance (double sampleRate = 48000.0, uint32_t maxFrames = 4096) : rate (sampleRate)
    {
        const auto* d = factory->get_plugin_descriptor (factory, 0);
        plugin = factory->create_plugin (factory, &host, d->id);
        CHECK (plugin != nullptr && plugin->init (plugin));
        params = static_cast<const clap_plugin_params*> (plugin->get_extension (plugin, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state*> (plugin->get_extension (plugin, CLAP_EXT_STATE));
        presets = static_cast<const clap_plugin_preset_load*> (plugin->get_extension (plugin, CLAP_EXT_PRESET_LOAD));
        for (uint32_t i = 0; params && i < params->count (plugin); ++i)
        {
            clap_param_info info {};
            params->get_info (plugin, i, &info);
            if (std::strncmp(info.module, "Pattern/Step ", 13) != 0)
                ids[info.name] = info.id;
        }
        CHECK (plugin->activate (plugin, rate, 1, maxFrames));
        CHECK (plugin->start_processing (plugin));
    }
    ~Instance()
    {
        plugin->stop_processing (plugin);
        plugin->deactivate (plugin);
        plugin->destroy (plugin);
    }
    clap_id id (const std::string& name)
    {
        const auto it = ids.find (name);
        if (it == ids.end())
        {
            std::printf ("FAIL no parameter named \"%s\"\n", name.c_str());
            ++failures;
            return CLAP_INVALID_ID;
        }
        return it->second;
    }
    // A factory preset by its load key, as a host's preset browser loads it.
    bool loadPreset (const char* key)
    {
        return presets != nullptr && presets->from_location (plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
    }
    double value (const std::string& name)
    {
        double v = 0.0;
        params->get_value (plugin, id (name), &v);
        return v;
    }
    // The value whose text is `text` (a choice by its name).
    double valueOf (const std::string& name, const std::string& text)
    {
        double v = 0.0;
        CHECK (params->text_to_value (plugin, id (name), text.c_str(), &v));
        return v;
    }

    // Renders `frames` in blocks of `block`, with `events(frame, list)` adding events for the block starting at
    // `frame`; the transport is asked for each block.
    void render (uint32_t frames, uint32_t block, std::vector<float>& left, std::vector<float>& right,
                 const std::function<Transport (uint64_t)>& transport, const std::function<void (uint64_t, uint32_t, Events&)>& events = {},
                 OutEvents* out = nullptr)
    {
        left.assign (frames, 0.0f);
        right.assign (frames, 0.0f);
        OutEvents ignored;
        for (uint64_t at = 0; at < frames; at += block)
        {
            const uint32_t n = (uint32_t) std::min<uint64_t> (block, frames - at);
            const auto t = transport (at);
            clap_event_transport tr {};
            tr.header = { sizeof (clap_event_transport), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
            tr.flags = CLAP_TRANSPORT_HAS_TEMPO | (t.beats >= 0.0 ? CLAP_TRANSPORT_HAS_BEATS_TIMELINE : 0) | (t.playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
            tr.tempo = t.bpm;
            tr.song_pos_beats = (clap_beattime) std::llround (t.beats * (double) CLAP_BEATTIME_FACTOR);
            Events e;
            if (events)
                events (at, n, e);
            e.sort();
            float* outs[2] = { left.data() + at, right.data() + at };
            clap_audio_buffer buffer {};
            buffer.data32 = outs;
            buffer.channel_count = 2;
            clap_process p {};
            p.steady_time = (int64_t) at;
            p.frames_count = n;
            p.transport = &tr;
            p.audio_outputs = &buffer;
            p.audio_outputs_count = 1;
            p.in_events = &e.in;
            p.out_events = out ? &out->out : &ignored.out;
            CHECK (plugin->process (plugin, &p) != CLAP_PROCESS_ERROR);
        }
    }
    void set (Events& e, const std::string& name, double value) { e.param (0, id (name), value); }
    // Parameter changes before anything plays: one silent, stopped block.
    void setup (const std::vector<std::pair<std::string, double>>& values)
    {
        std::vector<float> l, r;
        render (1, 1, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 0)
                for (auto& [name, v] : values)
                    set (e, name, v);
        });
    }
};

// Sample positions where a hit starts: where the signal passes `threshold`, in a rise that began after at least
// `gap` samples below `quiet`.
std::vector<long> onsets (const std::vector<float>& x, float threshold = 1e-3f, float quiet = 1e-4f, long gap = 96)
{
    std::vector<long> found;
    long silent = gap;      // samples below quiet so far
    bool armed = true;      // this rise began after a long enough quiet
    bool counted = false;   // and has been counted
    for (long i = 0; i < (long) x.size(); ++i)
    {
        const float a = std::fabs (x[(size_t) i]);
        if (a < quiet)
        {
            ++silent;
            continue;
        }
        if (silent > 0) // a rise starts here
            armed = silent >= gap, counted = false;
        silent = 0;
        if (armed && ! counted && a > threshold)
            found.push_back (i), counted = true;
    }
    return found;
}

Transport playingFrom (double startBeats, double bpm, double rate, uint64_t at)
{
    return { true, bpm, startBeats + (double) at * bpm / 60.0 / rate };
}

// The factory presets: listed by preset discovery as a host's browser reads them, loaded by key through
// preset-load, each setting every value (the demos check each one's values and sound).
struct Listed { std::string name, key; bool ours = false; uint32_t flags = 0; };
std::vector<Listed> listPresets (int& locations)
{
    std::vector<Listed> out;
    locations = -1;
    const auto* f = static_cast<const clap_preset_discovery_factory*> (entry->get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID));
    CHECK (f != nullptr && entry->get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == (const void*) f);
    if (f == nullptr || f->count (f) != 1)
        return out;
    const auto* d = f->get_descriptor (f, 0);
    CHECK (d != nullptr && f->get_descriptor (f, 1) == nullptr);
    struct Index
    {
        std::vector<clap_preset_discovery_location> found;
        clap_preset_discovery_indexer indexer {};
    } index;
    index.indexer = { CLAP_VERSION, "tests", "", "", "1", &index,
                      [] (const clap_preset_discovery_indexer*, const clap_preset_discovery_filetype*) { return true; },
                      [] (const clap_preset_discovery_indexer* i, const clap_preset_discovery_location* l) {
                          static_cast<Index*> (i->indexer_data)->found.push_back (*l);
                          return true;
                      },
                      [] (const clap_preset_discovery_indexer*, const clap_preset_discovery_soundpack*) { return true; },
                      [] (const clap_preset_discovery_indexer*, const char*) -> const void* { return nullptr; } };
    CHECK (f->create (f, &index.indexer, "com.example.other") == nullptr);
    const auto* provider = f->create (f, &index.indexer, d->id);
    CHECK (provider != nullptr && provider->init (provider));
    if (provider == nullptr)
        return out;
    locations = (int) index.found.size();
    CHECK (locations == 1 && index.found[0].kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && index.found[0].location == nullptr);
    struct Receive
    {
        clap_preset_discovery_metadata_receiver r {};
        static std::vector<Listed>& of (const clap_preset_discovery_metadata_receiver* r) { return *static_cast<std::vector<Listed>*> (r->receiver_data); }
    } receive;
    using R = Receive;
    receive.r.receiver_data = &out;
    receive.r.on_error = [] (const clap_preset_discovery_metadata_receiver*, int32_t, const char*) { CHECK (false); };
    receive.r.begin_preset = [] (const clap_preset_discovery_metadata_receiver* r, const char* name, const char* key) {
        R::of (r).push_back ({ name ? name : "", key ? key : "" });
        return true;
    };
    receive.r.add_plugin_id = [] (const clap_preset_discovery_metadata_receiver* r, const clap_universal_plugin_id* id) {
        R::of (r).back().ours = std::string (id->abi) == "clap" && std::string (id->id) == expectedPluginId;
    };
    receive.r.set_soundpack_id = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    receive.r.set_flags = [] (const clap_preset_discovery_metadata_receiver* r, uint32_t flags) { R::of (r).back().flags = flags; };
    receive.r.add_creator = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    receive.r.set_description = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    receive.r.set_timestamps = [] (const clap_preset_discovery_metadata_receiver*, clap_timestamp, clap_timestamp) {};
    receive.r.add_feature = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    receive.r.add_extra_info = [] (const clap_preset_discovery_metadata_receiver*, const char*, const char*) {};
    CHECK (! provider->get_metadata (provider, CLAP_PRESET_DISCOVERY_LOCATION_FILE, "/nowhere.preset", &receive.r));
    CHECK (out.empty());
    CHECK (provider->get_metadata (provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &receive.r));
    provider->destroy (provider);
    return out;
}

constexpr double rate48 = 48000.0;

// Where the notes of a locked pattern start (frames), as the plug-in must play it from the top at `bpm` in steps of
// `stepFrames`: a note starts where the gate opens after being shut (a step after a slide is legato: no new note).
std::vector<long> expectedNotes (uint16_t seed, int density, int scale, int steps, double stepFrames, int clocks, double swing = 0.5)
{
    // Swung, each odd clock comes at its pair's start plus Swing's share of the pair.
    auto frameOf = [&] (int k) { return (k & 1) && swing != 0.5 ? (k - 1) * stepFrames + 2.0 * stepFrames * (double) (float) swing : k * stepFrames; };
    slink::Tb3po t;
    t.start (1);
    t.setScale (scale);
    t.setDensity (density + 7);
    t.setSteps (steps);
    t.setSeed (seed);
    t.setLocked (true);
    t.reset (0);
    std::vector<long> out;
    int32_t gate = 0;
    for (int k = 0; k < clocks; ++k)
    {
        t.clock();
        if (t.gateCv > 0 && gate == 0)
            out.push_back (std::lround (frameOf (k)));
        if (t.opened)
            t.halfStepPassed();
        gate = t.gateCv;
    }
    return out;
}

// A patch for timing: an open filter without resonance, so a note sounds from its first samples.
std::vector<std::pair<std::string, double>> timingPatch (uint16_t seed)
{
    return { { "Seed Mode", 1.0 }, { "Seed", seed }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 },
             { "Volume", 1.0 } };
}

void testDescription()
{
    CHECK (factory->get_plugin_count (factory) == 1);
    const auto* d = factory->get_plugin_descriptor (factory, 0);
    CHECK (d != nullptr && std::string (d->name) == "hdslave Slink" && std::string (d->id) == expectedPluginId);
    bool instrument = false;
    for (const char* const* f = d->features; f && *f; ++f)
        instrument |= std::strcmp (*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0;
    CHECK (instrument);

    Instance a;
    const auto* audio = static_cast<const clap_plugin_audio_ports*> (a.plugin->get_extension (a.plugin, CLAP_EXT_AUDIO_PORTS));
    const auto* notes = static_cast<const clap_plugin_note_ports*> (a.plugin->get_extension (a.plugin, CLAP_EXT_NOTE_PORTS));
    CHECK (audio && audio->count (a.plugin, true) == 0 && audio->count (a.plugin, false) == 1);
    clap_audio_port_info port {};
    CHECK (audio && audio->get (a.plugin, 0, false, &port) && port.channel_count == 2);
    CHECK (notes && notes->count (a.plugin, true) == 1 && notes->count (a.plugin, false) == 0);
}

void testParameters()
{
    Instance a;
    const uint32_t count = a.params->count (a.plugin);
    CHECK (count == 37 + 32 * 4);
    std::map<clap_id, int> seen;
    for (uint32_t i = 0; i < count; ++i)
    {
        clap_param_info info {};
        CHECK (a.params->get_info (a.plugin, i, &info));
        CHECK (++seen[info.id] == 1);
        CHECK (info.min_value <= info.default_value && info.default_value <= info.max_value);
        double v = 0.0;
        CHECK (a.params->get_value (a.plugin, info.id, &v) && v == info.default_value);
        char text[64] = {};
        CHECK (a.params->value_to_text (a.plugin, info.id, v, text, sizeof (text)) && text[0] != 0);
        double back = -1e9;
        CHECK (a.params->text_to_value (a.plugin, info.id, text, &back));
        CHECK (std::fabs (back - v) <= 0.02 * (info.max_value - info.min_value) + 1e-9);
    }
    for (const char* name : { "Tuning", "Cutoff", "Resonance", "Env Mod", "Decay", "Accent", "Waveform", "Volume", "Slide", "Seed Mode",
                              "Seed", "Regen", "Density", "Scale", "Root", "Octave", "Steps", "Transpose", "Clock Div", "Reset", "Mode", "Seed Back", "Swing", "Gate", "Mutate",
                              "Drive", "Slide Time", "Accent Decay", "Filter", "Peak Spread",
                              "Pitch LFO Amount", "Pitch LFO Speed", "Cutoff LFO Amt", "Cutoff LFO Speed" })
        CHECK (a.ids.count (name) == 1);
    for (const char* name : { "Pitch LFO Speed", "Cutoff LFO Speed" })
    {
        for (const auto& d : slink::lfoDetents)
        {
            const double value = a.valueOf (name, d.label);
            CHECK (std::fabs (value - d.cyclesPerBeat) < 1.0e-6);
            // The nearest position on a real 7-bit pot also locks to this ratio.
            const double steps = std::round ((value - slink::lfoMinRate) * 127.0 / (slink::lfoMaxRate - slink::lfoMinRate));
            const double potValue = slink::lfoMinRate + steps * (slink::lfoMaxRate - slink::lfoMinRate) / 127.0;
            char label[32];
            CHECK (a.params->value_to_text (a.plugin, a.id (name), potValue, label, sizeof (label)));
            CHECK (std::string (label) == d.label);
        }
        CHECK (std::fabs (a.valueOf (name, "0.625 beat") - 1.6) < 1.0e-6);
    }
    char text[64] = {};
    CHECK (a.params->value_to_text (a.plugin, a.id ("Slide"), 0, text, sizeof (text)));
    CHECK (std::string (text) == "TB-3PO");
    CHECK (a.params->value_to_text (a.plugin, a.id ("Slide"), 1, text, sizeof (text)));
    CHECK (std::string (text) == "303");
    CHECK (a.valueOf ("Slide", "TB-3PO") == 0 && a.valueOf ("Slide", "303") == 1);
    CHECK (a.valueOf ("Slide", "Tick") == 0 && a.valueOf ("Slide", "Glide") == 1);
    // The seed reads as the module shows it, four hex digits; density as -7..+7; the applet's first scale.
    a.params->value_to_text (a.plugin, a.id ("Seed"), 0xbeef, text, sizeof (text));
    CHECK (std::string (text) == "beef");
    CHECK (a.valueOf ("Seed", "a3f0") == 0xa3f0);
    a.params->value_to_text (a.plugin, a.id ("Density"), -3, text, sizeof (text));
    CHECK (std::string (text) == "-3");
    a.params->value_to_text (a.plugin, a.id ("Scale"), a.value ("Scale"), text, sizeof (text));
    CHECK (std::string (text) == "Gunakri");
    CHECK (a.valueOf ("Scale", "Aeolian") == 6 && a.valueOf ("Scale", "Semitone") == 0);
    CHECK (a.valueOf ("Scale", "Harmonic Minor") == a.valueOf ("Scale", "Pentatonic min") + 1);
    CHECK (a.valueOf ("Scale", "Melodic Minor Asc") == a.valueOf ("Scale", "Harmonic Minor") + 1);
    CHECK (a.valueOf ("Scale", "6-ED2") == a.valueOf ("Scale", "Whole tone"));
    CHECK (a.valueOf ("Scale", "Bohlen-Pierce =") == a.valueOf ("Scale", "13-ED (2 or 3)"));
    double unknown = 0.0;
    CHECK (!a.params->text_to_value (a.plugin, a.id ("Scale"), "6-unknown", &unknown));
    for (int scale = 0; scale < 128; ++scale)
    {
        CHECK (a.params->value_to_text (a.plugin, a.id ("Scale"), scale, text, sizeof (text)));
        CHECK (std::strcmp (text, "6-ED2") != 0 && std::strcmp (text, "Bohlen-Pierce =") != 0);
    }
    CHECK (a.value ("Seed Mode") == a.valueOf ("Seed Mode", "Locked") && a.value ("Reset") == a.valueOf ("Reset", "Play"));
}

std::vector<uint8_t> writeState(Instance& a)
{
    std::vector<uint8_t> data;
    clap_ostream out{&data,[](const clap_ostream* stream,const void* src,uint64_t n)->int64_t{
        auto& bytes=*static_cast<std::vector<uint8_t>*>(stream->ctx);
        const auto* ptr=static_cast<const uint8_t*>(src);
        bytes.insert(bytes.end(),ptr,ptr+n);
        return n;
    }};
    CHECK(a.state->save(a.plugin,&out));
    return data;
}

bool readState (Instance& a, const std::vector<uint8_t>& data)
{
    struct Reader { const std::vector<uint8_t>* from; size_t at; } reader { &data, 0 };
    clap_istream in { &reader, [] (const clap_istream* stream, void* to, uint64_t n) -> int64_t {
        auto* r = static_cast<Reader*> (stream->ctx);
        const size_t k = std::min<size_t> ((size_t) n, r->from->size() - r->at);
        std::memcpy (to, r->from->data() + r->at, k);
        r->at += k;
        return (int64_t) k;
    } };
    return a.state->load (a.plugin, &in);
}

void testState()
{
    std::vector<float> l1, r1, l2, r2;
    Instance a;
    a.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x1234 }, { "Cutoff", 0.31 }, { "Resonance", 0.9 }, { "Density", -2 }, { "Scale", 3 },
               { "Waveform", 1.0 }, { "Steps", 11 }, { "Transpose", 4 }, { "Slide", 1.0 },
               { "Pitch LFO Amount", 0.3 }, { "Pitch LFO Speed", 2 }, { "Cutoff LFO Amt", 0.7 }, { "Cutoff LFO Speed", 3 } });
    a.setup({{"Pitch LFO Shape", 2}, {"Cutoff LFO Shape", 4}, {"Accent From", 80}});
    std::vector<uint8_t> saved;
    clap_ostream os { &saved, [] (const clap_ostream* s, const void* d, uint64_t n) -> int64_t {
        auto* v = static_cast<std::vector<uint8_t>*> (s->ctx);
        v->insert (v->end(), (const uint8_t*) d, (const uint8_t*) d + n);
        return (int64_t) n;
    } };
    CHECK (a.state->save (a.plugin, &os));
    Instance b;
    struct Reader { const std::vector<uint8_t>* v; size_t at; } reader { &saved, 0 };
    clap_istream is { &reader, [] (const clap_istream* s, void* to, uint64_t n) -> int64_t {
        auto* r = static_cast<Reader*> (s->ctx);
        const size_t k = std::min<size_t> ((size_t) n, r->v->size() - r->at);
        std::memcpy (to, r->v->data() + r->at, k);
        r->at += k;
        return (int64_t) k;
    } };
    CHECK (b.state->load (b.plugin, &is));
    for (auto& [name, id] : a.ids)
        CHECK (a.value (name) == b.value (name));
    b.setup ({});
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    a.render (48000 * 2, 128, l1, r1, t);
    b.render (48000 * 2, 128, l2, r2, t);
    CHECK (l1 == l2 && r1 == r2);
    {
        // The two appended shape records are absent in projects saved before waveform selection.
        auto old = saved;
        old.resize(old.size() - 16);
        const uint32_t oldCount = 34;
        std::memcpy(old.data() + 8, &oldCount, sizeof(oldCount));
        Reader oldReader { &old, 0 };
        clap_istream oldStream { &oldReader, is.read };
        CHECK(b.state->load(b.plugin, &oldStream));
        CHECK(b.value("Pitch LFO Shape") == 0 && b.value("Cutoff LFO Shape") == 0);
        CHECK(b.value("Seed") == a.value("Seed") && b.value("Pitch LFO Amount") == a.value("Pitch LFO Amount"));
    }
    constexpr struct { uint32_t version; float choice; const char* name; float olderChoice; } scaleCases[] = {
        {2, 12, "Folk", 12}, {2, 13, "Japanese", 13}, {2, 87, "Whole tone", 18}, {2, 115, "13-ED (2 or 3)", 81},
        {3, 12, "Harmonic Minor", 6}, {3, 13, "Melodic Minor Asc", 2},
    };
    for (const auto& [version, choice, name, olderChoice] : scaleCases)
    {
        const uint32_t scaleId = a.id ("Scale"), count = 1;
        std::vector<uint8_t> bytes {'T', 'B', '3', 'P'};
        const auto append = [&bytes](const auto& item) {
            const auto* first = reinterpret_cast<const uint8_t*>(&item);
            bytes.insert (bytes.end(), first, first + sizeof (item));
        };
        append (version);
        append (count);
        append (scaleId);
        append (choice);
        Reader scaleReader { &bytes, 0 };
        clap_istream scaleStream { &scaleReader, is.read };
        CHECK (b.state->load (b.plugin, &scaleStream));
        CHECK (b.value ("Scale") == b.valueOf ("Scale", name));
        const auto resaved = writeState(b);
        uint32_t savedVersion = 0;
        std::memcpy (&savedVersion, resaved.data() + 4, sizeof (savedVersion));
        CHECK (savedVersion == 2);
        float baseChoice = -1;
        for (size_t at = 12; at + 8 <= resaved.size(); at += 8)
        {
            uint32_t id = 0;
            std::memcpy (&id, resaved.data() + at, sizeof (id));
            if (id == scaleId)
                std::memcpy (&baseChoice, resaved.data() + at + 4, sizeof (baseChoice));
        }
        CHECK (baseChoice == olderChoice);
        Reader resavedReader { &resaved, 0 };
        clap_istream resavedStream { &resavedReader, is.read };
        CHECK (a.state->load (a.plugin, &resavedStream) && a.value ("Scale") == a.valueOf ("Scale", name));
    }
    std::vector<uint8_t> junk { 'J', 'U', 'N', 'K' };
    Reader bad { &junk, 0 };
    clap_istream isBad { &bad, is.read };
    CHECK (! b.state->load (b.plugin, &isBad));
}

void testPresets()
{
    int locations = 0;
    const auto listed = listPresets (locations);
    std::vector<std::string> names, keys;
    for (const auto& p : listed)
    {
        names.push_back (p.name), keys.push_back (p.key);
        CHECK (p.ours && (p.flags & CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT) != 0);
    }
    CHECK ((names == std::vector<std::string> { "Default", "Acid Line", "Root Pulse", "Square Lead", "Dub Steps", "Note Bass", "Velvet Saw Alt", "Wire Square Alt" }));
    CHECK ((keys == std::vector<std::string> { "default", "acid-line", "root-pulse", "square-lead", "dub-steps", "note-bass", "velvet-saw", "wire-square" }));

    Instance a;
    CHECK (a.presets != nullptr);
    const int errors = presetErrors;
    CHECK (! a.loadPreset ("no-such-preset") && ! a.loadPreset (nullptr));
    CHECK (! a.presets->from_location (a.plugin, CLAP_PRESET_DISCOVERY_LOCATION_FILE, "/nowhere", "acid-line"));
    CHECK (presetErrors == errors + 3);
    a.setup ({ { "Volume", 0.1 }, { "Cutoff", 0.2 }, { "Waveform", 1.0 }, { "Seed", 77 }, { "Clock Div", 7.0 } });
    const int rescanned = rescans, loaded = presetsLoaded;
    CHECK (a.loadPreset ("default"));
    CHECK (rescans == rescanned + 1 && presetsLoaded == loaded + 1);
    for (uint32_t i = 0; i < a.params->count (a.plugin); ++i)
    {
        clap_param_info info {};
        a.params->get_info (a.plugin, i, &info);
        double v = -1.0;
        a.params->get_value (a.plugin, info.id, &v);
        CHECK (v == info.default_value);
    }
    // Loaded while playing: the next block plays it.
    std::vector<float> l, r;
    Instance b;
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    b.render (128, 128, l, r, t);
    CHECK (b.loadPreset ("square-lead") && b.value ("Waveform") == b.valueOf ("Waveform", "Square"));
    b.render (48000, 128, l, r, t);
    bool finite = true;
    for (float s : l)
        finite &= std::isfinite (s);
    CHECK (finite);
}

void testTiming()
{
    // Every note where the pattern puts it, at 120 BPM in sixteenths (6,000 frames a step), at 90 BPM, and at other
    // rates; a note lasts half a step and then its release.
    struct Case { uint16_t seed; int density; int scale; int steps; double bpm; double rate; const char* div; double beats; };
    const Case cases[] = {
        { 0x303, 5, slink::appletDefaultScale, 16, 120.0, 48000.0, "1/16", 0.25 },
        { 0xbeef, -7, 0, 16, 120.0, 48000.0, "1/16", 0.25 },
        { 0x1d0b, 2, 6, 13, 90.0, 48000.0, "1/8", 0.5 },
        { 0x5a17, 6, 1, 32, 128.0, 44100.0, "1/16", 0.25 },
        { 0x0042, 4, 3, 16, 140.0, 96000.0, "1/16", 0.25 },
    };
    for (const auto& c : cases)
    {
        Instance a (c.rate);
        auto patch = timingPatch (c.seed);
        patch.push_back ({ "Density", c.density });
        patch.push_back ({ "Scale", c.scale });
        patch.push_back ({ "Steps", c.steps });
        patch.push_back ({ "Clock Div", a.valueOf ("Clock Div", c.div) });
        a.setup (patch);
        std::vector<float> l, r;
        const uint32_t frames = (uint32_t) (c.rate * 6);
        a.render (frames, 128, l, r, [&c] (uint64_t at) { return playingFrom (0.0, c.bpm, c.rate, at); });
        const double stepFrames = c.beats * 60.0 / c.bpm * c.rate;
        auto expect = expectedNotes (c.seed, c.density, c.scale, c.steps, stepFrames, (int) std::ceil (frames / stepFrames - 1e-9));
        auto found = onsets (l, 1e-3f, 1e-4f, (long) (c.rate / 500));
        if (std::getenv ("SLINK_DEBUG"))
        {
            std::printf ("debug seed %04x: expected %zu, found %zu:", c.seed, expect.size(), found.size());
            for (size_t i = 0; i < found.size(); ++i) std::printf (" %ld/%ld", found[i], i < expect.size() ? expect[i] : -1);
            std::printf ("\n");
        }
        CHECK (expect.size() >= 6);
        CHECK (found.size() == expect.size());
        bool near = found.size() == expect.size();
        for (size_t i = 0; near && i < found.size(); ++i)
            near = found[i] >= expect[i] && found[i] < expect[i] + (long) (c.rate / 1000);
        CHECK (near);
        CHECK (l == r);
    }

    // A gate lasts half a step: with all steps gated and none sliding the note is loud until half way, then silent
    // well before the next.
    Instance b;
    b.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x303 }, { "Density", -7 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 },
               { "Accent", 0.0 } });
    std::vector<float> l, r;
    b.render (48000 * 4, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
    slink::Tb3po t;
    t.start (1);
    t.setDensity (0);
    t.setSeed (0x303);
    t.setLocked (true);
    t.reset (0);
    int checked = 0;
    for (int k = 0; k < 30; ++k)
    {
        const int prev = t.currentStep();
        t.clock();
        if (k < 1 || t.slid (t.currentStep()) || t.slid (prev))
            continue; // not a plain note
        auto peak = [&] (long from, long to) { float m = 0; for (long i = from; i < to; ++i) m = std::max (m, std::fabs (l[(size_t) i])); return m; };
        const long at = k * 6000;
        CHECK (peak (at + 2700, at + 2990) > 0.01f);  // still sounding just before half a step
        CHECK (peak (at + 4600, at + 6000) < 1e-4f);  // released and silent before the next
        ++checked;
    }
    CHECK (checked >= 5);
}

void testStopRestartJump()
{
    std::vector<float> l, r;
    // Plays 2 s, stops 1 s, plays from the top: silent while stopped, then the same notes again (Reset: Play).
    Instance a;
    a.setup (timingPatch (0x303));
    a.render (48000 * 6, 128, l, r, [] (uint64_t at) {
        if (at < 96000) return playingFrom (0.0, 120.0, rate48, at);
        if (at < 144000) return Transport { false, 120.0, 4.0 };
        return playingFrom (0.0, 120.0, rate48, at - 144000);
    });
    float stoppedPeak = 0.0f;
    for (size_t i = 96000 + 4800; i < 144000; ++i)
        stoppedPeak = std::max (stoppedPeak, std::fabs (l[i]));
    CHECK (stoppedPeak == 0.0f);
    auto hits = onsets (l, 1e-3f, 1e-4f, 96);
    std::vector<long> first, again;
    for (long h : hits)
        (h < 96000 ? first : again).push_back (h < 96000 ? h : h - 144000);
    if (std::getenv ("SLINK_DEBUG"))
    {
        std::printf ("debug restart: first");
        for (long h : first) std::printf (" %ld", h);
        std::printf ("\ndebug restart: again");
        for (long h : again) std::printf (" %ld", h);
        std::printf ("\n");
    }
    again.resize (std::min (again.size(), first.size()));
    first.resize (again.size());
    // (within 1 ms: the oscillator runs on from where it was, so a note's first loud sample moves a little)
    CHECK (first.size() > 8 && std::equal (first.begin(), first.end(), again.begin(), [] (long x, long y) { return std::labs (x - y) <= 48; }));

    // A jump into the middle of a step waits for the next clock.
    Instance b;
    b.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x303 }, { "Density", -7 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 } });
    constexpr uint64_t jump = 128 * 100;
    b.render (48000 * 2, 128, l, r, [] (uint64_t at) {
        if (at < jump) return playingFrom (0.0, 120.0, rate48, at);
        return playingFrom (3.3, 120.0, rate48, at - jump); // the next clock is at beat 3.5: 0.2 beat on
    });
    hits = onsets (l, 1e-3f, 1e-4f, 96);
    const long expected = (long) jump + 4800;
    CHECK (std::find_if (hits.begin(), hits.end(), [&] (long h) { return h > (long) jump + 3000 && h < expected - 10; }) == hits.end());
}

// Where the notes of a locked pattern start (frames) when clock k comes at frame frameOf (k): as expectedNotes, for a
// clock that changes pace (a tempo or a Clock Div change) or runs on through a loop.
std::vector<long> expectedNotesAt (uint16_t seed, int density, int scale, int steps, int clocks, const std::function<double (int)>& frameOf)
{
    slink::Tb3po t;
    t.start (1);
    t.setScale (scale);
    t.setDensity (density + 7);
    t.setSteps (steps);
    t.setSeed (seed);
    t.setLocked (true);
    t.reset (0);
    std::vector<long> out;
    int32_t gate = 0;
    for (int k = 0; k < clocks; ++k)
    {
        t.clock();
        if (t.gateCv > 0 && gate == 0)
            out.push_back (std::lround (frameOf (k)));
        if (t.opened)
            t.halfStepPassed();
        gate = t.gateCv;
    }
    return out;
}

// Each note found where expected: its onset within a millisecond after.
bool notesAt (const std::vector<long>& found, const std::vector<long>& expect, double rate)
{
    if (std::getenv ("SLINK_DEBUG"))
    {
        std::printf ("debug notes: expected %zu, found %zu:", expect.size(), found.size());
        for (size_t i = 0; i < found.size() || i < expect.size(); ++i)
            std::printf (" %ld/%ld", i < found.size() ? found[i] : -1, i < expect.size() ? expect[i] : -1);
        std::printf ("\n");
    }
    if (found.size() != expect.size() || expect.size() < 6)
        return false;
    for (size_t i = 0; i < found.size(); ++i)
        if (found[i] < expect[i] || found[i] >= expect[i] + (long) (rate / 1000))
            return false;
    return true;
}

void testLoopsAndClockChanges()
{
    std::vector<float> l, r, lb, rb;
    // A 4-beat loop at 110 BPM whose end falls inside a block (frame 104,727.3), the host telling of the wrap only at
    // the next block as Melodee does (in its own blocks of 128, also when it plays the plug-in in parts of 32): the
    // clocks run on to the loop's end, which is its start. With Reset at Play the pattern runs on through the loop
    // (13 steps over 16 clocks), so every note lands where a song with no loop puts it: the clock at the loop's end is
    // not played twice (the pattern would step twice). And the sound is the very sound of a host that tells the wrap on
    // its frame (blocks of one frame), with Reset at Play and every bar.
    constexpr double perFrame = 110.0 / 60.0 / rate48, loopEnd = 4.0 / perFrame, step = 0.25 / perFrame;
    auto told = [] (uint64_t at) {
        const uint64_t block = at / 128 * 128; // Melodee's block: the place at its start, counted on through it
        return Transport { true, 110.0, std::fmod ((double) block * perFrame, 4.0) + (double) (at - block) * perFrame };
    };
    auto exact = [] (uint64_t at) { return Transport { true, 110.0, std::fmod ((double) at * perFrame, 4.0) }; };
    const uint32_t frames = (uint32_t) (loopEnd + 2.0 * rate48);
    for (const char* reset : { "Play", "1 Bar" })
    {
        auto patch = [&] (Instance& a) {
            auto p = timingPatch (0x5a17);
            p.push_back ({ "Density", 5 });
            p.push_back ({ "Steps", 13 });
            p.push_back ({ "Reset", a.valueOf ("Reset", reset) });
            return p;
        };
        Instance b;
        b.setup (patch (b));
        b.render (frames, 1, lb, rb, exact);
        for (uint32_t part : { 128u, 32u })
        {
            Instance a;
            a.setup (patch (a));
            a.render (frames, part, l, r, told);
            CHECK (l == lb);
            if (std::string (reset) == "Play")
                CHECK (notesAt (onsets (l, 1e-3f, 1e-4f, 96), expectedNotesAt (0x5a17, 5, slink::appletDefaultScale, 13, (int) std::ceil (frames / step - 1e-9),
                                                                            [=] (int k) { return k * step; }), rate48));
        }
    }
    // Drift: a tempo change inside a block (120 to 125 BPM at frame 24,000, 64 frames before the next block) moves the
    // host's place a few frames from where the clocks counted: the clock played 64 frames ago is not played again, and
    // the notes go on at the new tempo, the pattern in step.
    {
        Instance a;
        auto p = timingPatch (0x5a17);
        p.push_back ({ "Density", 5 });
        a.setup (p);
        a.render (96000, 128, l, r, [] (uint64_t at) {
            if (at < 24064) return playingFrom (0.0, 120.0, rate48, at);
            return Transport { true, 125.0, 1.0 + (double) (at - 24000) * 125.0 / 60.0 / rate48 };
        });
        CHECK (notesAt (onsets (l, 1e-3f, 1e-4f, 96), expectedNotesAt (0x5a17, 5, slink::appletDefaultScale, 16, 4 + (int) ((96000 - 24000) / 5760.0 + 1),
                                                                    [] (int k) { return k <= 4 ? k * 6000.0 : 24000.0 + (k - 4) * 5760.0; }), rate48));
    }
    // Clock Div changed on a downbeat while playing (1/16 to 1/8 at beat 2): that downbeat's clock still comes.
    {
        Instance a;
        auto p = timingPatch (0x5a17);
        p.push_back ({ "Density", 5 });
        a.setup (p);
        a.render (96000, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 48000) a.set (e, "Clock Div", a.valueOf ("Clock Div", "1/8"));
        });
        CHECK (notesAt (onsets (l, 1e-3f, 1e-4f, 96), expectedNotesAt (0x5a17, 5, slink::appletDefaultScale, 16, 12,
                                                                    [] (int k) { return k < 8 ? k * 6000.0 : 48000.0 + (k - 8) * 12000.0; }), rate48));
    }
    // A flush while active (the host's way between process calls) takes a button too: Regen acts and returns to 0. A
    // press stamped past its block (a host's mistake) is answered inside the block.
    {
        Instance a;
        a.setup (timingPatch (0x5a17));
        Events e;
        e.param (0, a.id ("Regen"), 1.0);
        OutEvents out;
        a.params->flush (a.plugin, &e.in, &out.out);
        CHECK (std::find (out.values.begin(), out.values.end(), std::pair<clap_id, double> { a.id ("Regen"), 0.0 }) != out.values.end());
        OutEvents late;
        a.render (1280, 128, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; }, [&] (uint64_t at, uint32_t, Events& ev) {
            if (at == 128 * 5) ev.param (135, a.id ("Regen"), 1.0);
        }, &late);
        bool inside = ! late.times.empty();
        for (uint32_t t : late.times)
            inside &= t <= 127;
        CHECK (inside);
    }
}

// --- The song's place a little off its line ------------------------------------------------------------------------
// hdslaveOS tells the place only at its own 128-frame blocks, worked out from its ticks, and it is not quite a straight
// line from block to block: a swung tick moves it by up to 0.2 tick (0.0021 of a quarter at swing 60), a tick on a
// block's edge and MTC's speed trim by less, and a plug-in two tracks play is run twice a block (its second call told a
// block on, the next block's first call a block back). None of that is a locate: no step may play twice, none be lost.

// One process call: its frames, the place it is told, and where its output goes in the song (from its frame).
struct Call
{
    uint32_t frames;
    double beats;
    uint64_t at;
};

// The calls hdslaveOS makes over `blocks` of its blocks at `bpm` and `rate`: each block told the place `place (frame)`
// at its start, counted on through it. `cut (block)` in 1..127 plays a block in two calls split there (an instrument
// is played in parts, split where a note falls); `twice` runs every block twice (a plug-in two tracks share).
std::vector<Call> hostCalls (uint64_t blocks, double bpm, double rate, const std::function<double (uint64_t)>& place,
                             const std::function<uint32_t (uint64_t)>& cut = {}, bool twice = false)
{
    const double perFrame = bpm / 60.0 / rate;
    std::vector<Call> calls;
    for (uint64_t b = 0; b < blocks; ++b)
    {
        const uint64_t at = b * 128;
        for (int run = 0; run < (twice ? 2 : 1); ++run)
        {
            const double told = place (at) + run * 128 * perFrame;
            const uint32_t s = cut ? cut (b) : 0;
            if (s > 0 && s < 128)
            {
                calls.push_back ({ s, told, at });
                calls.push_back ({ 128 - s, told + s * perFrame, at + s });
            }
            else
                calls.push_back ({ 128, told, at });
        }
    }
    return calls;
}

// Plays the calls, the song playing throughout; each call's output is added where it goes. `events (k, list)` adds
// events to call k.
std::vector<float> playCalls (Instance& a, const std::vector<Call>& calls, double bpm, const std::function<void (size_t, Events&)>& events = {})
{
    std::vector<float> l (calls.empty() ? 0 : calls.back().at + calls.back().frames, 0.0f), cl (128), cr (128);
    OutEvents ignored;
    int64_t steady = 0;
    for (size_t k = 0; k < calls.size(); ++k)
    {
        const auto& c = calls[k];
        Events none;
        if (events)
            events (k, none);
        clap_event_transport tr {};
        tr.header = { sizeof (clap_event_transport), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_IS_PLAYING;
        tr.tempo = bpm;
        tr.song_pos_beats = (clap_beattime) std::llround (c.beats * (double) CLAP_BEATTIME_FACTOR);
        std::fill (cl.begin(), cl.end(), 0.0f);
        std::fill (cr.begin(), cr.end(), 0.0f);
        float* outs[2] = { cl.data(), cr.data() };
        clap_audio_buffer buffer {};
        buffer.data32 = outs;
        buffer.channel_count = 2;
        clap_process p {};
        p.steady_time = steady;
        p.frames_count = c.frames;
        p.transport = &tr;
        p.audio_outputs = &buffer;
        p.audio_outputs_count = 1;
        p.in_events = &none.in;
        p.out_events = &ignored.out;
        CHECK (a.plugin->process (a.plugin, &p) != CLAP_PROCESS_ERROR);
        steady += c.frames;
        for (uint32_t i = 0; i < c.frames; ++i)
            l[(size_t) (c.at + i)] += cl[i];
    }
    return l;
}

// hdslaveOS's place at a frame with the sequencer's swing (`swing` %): its ticks (96 a quarter) are swing/50 of their
// length in the first sixteenth of each eighth and (100 - swing)/50 in the second, and the place is the next tick's
// number less the frames still to it in plain ticks (EngineHost: song = (tick_now - until_tick / tick_length) / 96).
// So it stands 0.2 tick back at each long tick's start (swing 60), 0.2 on at each short one's; never before the top.
struct SwungPlace
{
    double base;   // frames a plain tick
    double swing;
    std::vector<double> starts { 0.0 }; // each tick's first frame
    size_t from = 0;                    // the tick the last frame asked for was in
    SwungPlace (double bpm, double rate, double swingPercent) : base (rate * 60.0 / bpm / 96.0), swing (swingPercent) {}
    double length (size_t k) const { return (k % 48) < 24 ? base * swing / 50.0 : base * (100.0 - swing) / 50.0; }
    // The first frame of tick k.
    double tickAt (size_t k)
    {
        while (starts.size() <= k + 1)
            starts.push_back (starts.back() + length (starts.size() - 1));
        return starts[k];
    }
    double operator() (uint64_t frame)
    {
        size_t k = tickAt (from) <= (double) frame ? from : 0;
        while (tickAt (k + 1) <= (double) frame)
            ++k;
        from = k;
        return std::max (0.0, ((double) k + 1.0 - (tickAt (k + 1) - (double) frame) / base) / 96.0);
    }
};


// Where notes start: the first frame above `threshold` after at least `gap` frames below `quiet`. A dip inside a note
// (a zero crossing as it starts) neither starts another nor disarms the one starting.
std::vector<long> noteStarts (const std::vector<float>& x, float threshold = 1e-3f, float quiet = 1e-4f, long gap = 96)
{
    std::vector<long> found;
    long silent = gap;
    bool armed = true;
    for (long i = 0; i < (long) x.size(); ++i)
    {
        const float a = std::fabs (x[(size_t) i]);
        if (a < quiet)
        {
            if (++silent >= gap)
                armed = true;
            continue;
        }
        silent = 0;
        if (armed && a > threshold)
            found.push_back (i), armed = false;
    }
    return found;
}

// Each note found near where expected: its onset from `before` frames early to a millisecond and `after` frames late.
bool notesNear (const std::vector<long>& found, const std::vector<long>& expect, double rate, long before, long after, const char* what)
{
    bool ok = found.size() == expect.size() && expect.size() >= 6;
    long worst = 0;
    for (size_t i = 0; ok && i < found.size(); ++i)
    {
        ok = found[i] >= expect[i] - before && found[i] < expect[i] + (long) (rate / 1000) + after;
        worst = std::max (worst, std::labs (found[i] - expect[i]));
    }
    if (std::getenv ("SLINK_DEBUG"))
    {
        size_t same = 0; // notes where expected, from the start
        while (same < found.size() && same < expect.size() && found[same] >= expect[same] - before
               && found[same] < expect[same] + (long) (rate / 1000) + after)
            ++same;
        std::printf ("debug jitter %s: expected %zu notes, found %zu, the first %zu in place, worst %ld frames\n", what,
                     expect.size(), found.size(), same, ok ? worst : -1L);
    }
    return ok;
}

void testPositionJitter()
{
    // A locked pattern (Density 5, 16 steps) in sixteenths at 44.1 kHz: its notes, found in the output, against where
    // the TB-3PO model puts them for the clocks the song's place makes. A clock played twice steps the pattern on (every
    // later note out of place), one lost holds it back.
    const double rate = 44100.0;
    const uint16_t seed = 0x5a17;
    for (double bpm : { 127.0, 40.0 })
    {
        const double perFrame = bpm / 60.0 / rate, step = 0.25 / perFrame;
        const double beats = bpm > 100.0 ? 64.0 : 24.0;
        const uint64_t blocks = (uint64_t) (beats / perFrame / 128.0);
        const uint64_t frames = blocks * 128;
        const int clocks = (int) std::ceil ((double) frames / step - 1e-9);
        const long offBy = (long) (0.003 / perFrame) + 2; // the place's own error
        // Only the notes up to half a step before the song's last clock count: the place told near its end may bring
        // the next clock in early.
        const long limit = (long) ((std::floor ((double) (frames - 1) / step) - 0.5) * step);
        auto before = [&] (std::vector<long> v) {
            v.erase (std::lower_bound (v.begin(), v.end(), limit), v.end());
            return v;
        };
        auto song = [&] (const std::vector<Call>& calls) {
            Instance a (rate);
            auto p = timingPatch (seed);
            p.push_back ({ "Density", 5 });
            a.setup (p);
            return before (noteStarts (playCalls (a, calls, bpm)));
        };
        auto expect = [&] (const std::function<double (int)>& frameOf) {
            return before (expectedNotesAt (seed, 5, slink::appletDefaultScale, 16, clocks + 1, frameOf));
        };
        char name[64];
        auto named = [&] (const char* what) { std::snprintf (name, sizeof (name), "%.0f BPM %s", bpm, what); return name; };
        const auto straightAt = expect ([&] (int k) { return k * step; });
        CHECK (notesNear (song (hostCalls (blocks, bpm, rate, [&] (uint64_t at) { return (double) at * perFrame; })), straightAt, rate, 0, 0,
                          named ("straight")));

        // Up to 0.002 quarter off the line, either way, block by block; then each block played in two parts split
        // where a note falls.
        std::mt19937 random (7);
        std::vector<double> off (blocks + 1);
        for (auto& o : off)
            o = std::uniform_real_distribution<double> (-0.002, 0.002) (random);
        auto jittered = [&] (uint64_t at) { return std::max (0.0, (double) at * perFrame + off[at / 128]); };
        CHECK (notesNear (song (hostCalls (blocks, bpm, rate, jittered)), straightAt, rate, offBy, offBy, named ("off 0.002")));
        std::vector<uint32_t> cuts (blocks);
        for (auto& c : cuts)
            c = 1 + (uint32_t) (random() % 127);
        CHECK (notesNear (song (hostCalls (blocks, bpm, rate, jittered, [&] (uint64_t b) { return cuts[b]; })), straightAt, rate, offBy, offBy,
                          named ("off 0.002, in parts")));

        // The sequencer's swing at 60 %: the clocks fall where the swung ticks put them.
        SwungPlace swung (bpm, rate, 60.0);
        const auto swungAt = expect ([&] (int k) { return swung.tickAt ((size_t) k * 24); });
        CHECK (notesNear (song (hostCalls (blocks, bpm, rate, [&] (uint64_t at) { return swung (at); })), swungAt, rate, offBy, offBy,
                          named ("swing 60")));

        // Run twice a block (two tracks play it): each clock comes once, in the run told its place first (a block early).
        const auto earlyAt = expect ([&] (int k) { return k == 0 ? 0.0 : k * step - 128.0; });
        CHECK (notesNear (song (hostCalls (blocks, bpm, rate, [&] (uint64_t at) { return (double) at * perFrame; }, {}, true)), earlyAt, rate, 2,
                          2, named ("run twice")));
    }
    // A real locate still counts: the place moved back across a clock by more than a 64th note plays that clock again
    // when the song reaches it (the pattern steps once more); by less, the clock is held. 127 BPM, the place moved back
    // 0.03 quarter after the clock at beat 1 (clock 4).
    {
        const double bpm = 127.0, perFrame = bpm / 60.0 / rate, step = 0.25 / perFrame;
        const uint64_t blocks = (uint64_t) (8.0 / perFrame / 128.0), at = (uint64_t) (1.03 / perFrame / 128.0) * 128;
        for (double by : { 0.05, 0.08 })
        {
            Instance a (rate);
            auto p = timingPatch (seed);
            p.push_back ({ "Density", 5 });
            a.setup (p);
            const auto found = noteStarts (playCalls (a, hostCalls (blocks, bpm, rate, [&] (uint64_t f) { return (double) f * perFrame - (f >= at ? by : 0.0); }), bpm));
            const bool again = by >= 1.0 / 16.0;
            const auto expect = expectedNotesAt (seed, 5, slink::appletDefaultScale, 16, again ? 33 : 32, [&] (int k) {
                if (k <= 4)
                    return k * step;
                return ((k - (again ? 1 : 0)) * 0.25 + by) / perFrame; // clock 4 again, then 5 on; or 5 on, later
            });
            CHECK (notesNear (found, expect, rate, 2, 2, again ? "locate back 0.08" : "locate back 0.05"));
        }
    }
}

// The edges of a jump: the locked pattern (0x5a17, Density 5) at 127 BPM (44.1 kHz), the song from beat 0 in
// hdslaveOS's blocks of 128, every note against the TB-3PO model for the clocks the song's place makes.
void testJumpEdges()
{
    const double rate = 44100.0, bpm = 127.0, perFrame = bpm / 60.0 / rate;
    const uint16_t seed = 0x5a17;
    auto pattern = [&] (Instance& a, std::vector<std::pair<std::string, double>> more = {}) {
        auto p = timingPatch (seed);
        p.push_back ({ "Density", 5 });
        p.insert (p.end(), more.begin(), more.end());
        a.setup (p);
    };
    auto notes = [&] (int clocks, const std::function<double (int)>& frameOf) {
        return expectedNotesAt (seed, 5, slink::appletDefaultScale, 16, clocks, frameOf);
    };
    auto before7 = [&] (std::vector<long> v) { // the notes before beat 7, well inside each song here
        v.erase (std::lower_bound (v.begin(), v.end(), (long) (7.0 / perFrame)), v.end());
        return v;
    };
    // A place told exactly a 64th note behind where the last block's frames led is no jump, as hdslaveOS has it (a move
    // of more than a 64th is one): the clock played (beat 1, in sixteenths) is held, whatever the block before was told.
    // Before, the CLAP rounding of the two places decided, so the same move was a jump after one block (the pattern
    // stepping once more) and not after another.
    {
        const double step = 0.25 / perFrame;
        const uint64_t blocks = (uint64_t) (8.0 / perFrame / 128.0), at = (uint64_t) (1.02 / perFrame / 128.0) * 128;
        int wrong = 0;
        for (double off : { 0.001, -0.001, 0.0013, -0.0007, 0.0002, -0.0019, 0.0, 0.0017 })
        {
            Instance a (rate);
            pattern (a);
            const double before = (double) (at - 128) * perFrame + off; // the block before, told `off` off its line
            const auto found = before7 (noteStarts (playCalls (a, hostCalls (blocks, bpm, rate, [&] (uint64_t f) {
                if (f < at - 128)
                    return (double) f * perFrame;
                if (f < at)
                    return before;
                return before + (double) (f - at + 128) * perFrame - 1.0 / 16.0;
            }), bpm)));
            // Held: the clocks after beat 1 come a 64th later, less `off`. The notes before beat 7 count.
            const auto expect = before7 (notes (32, [&] (int k) { return k <= 4 ? k * step : (k * 0.25 + 1.0 / 16.0 - off) / perFrame; }));
            char what[64];
            std::snprintf (what, sizeof (what), "exactly a 64th back after %+.4f", off);
            wrong += notesNear (found, expect, rate, 2, (long) (0.002 / perFrame) + 2, what) ? 0 : 1;
        }
        CHECK (wrong == 0);
    }
    // A move on by less than a 64th note that passes two clocks (Swing 75 at 1/64 puts a late clock 1/128 before the
    // next one: a locate on, a MIDI clock catching up) is a jump, as it was: the clock the song landed on comes at once
    // and the pattern steps once, not twice on one frame. At 40 BPM with Gate 20 % (so 1/64's notes can be told apart)
    // the place goes from just before clock 17 (a late one) to 0.001 quarter past clock 18 at a block's start.
    {
        const double slow = 40.0, perSlow = slow / 60.0 / rate, grid = 0.0625;
        auto clockAt = [&] (int k) { return (k & 1) ? ((k - 1) + 1.5) * grid : k * grid; };
        const uint64_t at = (uint64_t) (clockAt (17) / perSlow / 128.0) * 128, blocks = (uint64_t) (4.0 / perSlow / 128.0);
        const double landed = clockAt (18) + 0.001; // 66 frames past it: inside a block, so it comes at once
        Instance a (rate);
        pattern (a, { { "Swing", 0.75 }, { "Gate", 0.2 }, { "Clock Div", a.valueOf ("Clock Div", "1/64") } });
        const auto found = noteStarts (playCalls (a, hostCalls (blocks, slow, rate, [&] (uint64_t f) {
            return f < at ? (double) f * perSlow : landed + (double) (f - at) * perSlow; }), slow));
        // Clocks 0-16 where they fall, then 18 at the jump, then 19 on after it.
        auto song = [&] (int k) { return k <= 16 ? clockAt (k) / perSlow : k == 17 ? (double) at : (double) at + (clockAt (k + 1) - landed) / perSlow; };
        auto expect = expectedNotesAt (seed, 5, slink::appletDefaultScale, 16, 70, song);
        expect.erase (std::lower_bound (expect.begin(), expect.end(), (long) ((double) blocks * 128.0 - 6000.0)), expect.end());
        auto got = found;
        got.erase (std::lower_bound (got.begin(), got.end(), (long) ((double) blocks * 128.0 - 6000.0)), got.end());
        CHECK (notesNear (got, expect, rate, 2, 2, "two clocks passed"));
    }
    // Clock Div changed while the place is held behind a clock that lies on both grids: the new grid counts on from where
    // the clocks got to, not from the place told, so that clock is not played again (the pattern would step once more).
    // 1/16 to 1/8 at the first block after beat 1 (0.0014 quarter after it), the place told 0.01 behind from there.
    {
        const double step = 0.25 / perFrame;
        const uint64_t at = (uint64_t) std::ceil (1.0 / perFrame / 128.0) * 128, blocks = (uint64_t) (8.0 / perFrame / 128.0);
        Instance a (rate);
        pattern (a);
        const double toEighths = a.valueOf ("Clock Div", "1/8");
        const auto found = before7 (noteStarts (playCalls (a, hostCalls (blocks, bpm, rate, [&] (uint64_t f) {
            return (double) f * perFrame - (f >= at ? 0.01 : 0.0); }), bpm, [&] (size_t k, Events& e) {
            if (k == at / 128) a.set (e, "Clock Div", toEighths); })));
        const auto expect = before7 (notes (20, [&] (int k) { return k <= 4 ? k * step : (1.0 + (k - 4) * 0.5 + 0.01) / perFrame; }));
        CHECK (notesNear (found, expect, rate, 2, 2, "regrid while held"));
    }
}


void testBlockSizes()
{
    // The same transport and events in blocks of 128, 37, 1 and 4096 frames: the same output, to the bit (with knobs
    // moving, slides of both kinds, a MIDI note and a Regen inside blocks).
    std::vector<float> l128, r128, l, r;
    auto patch = [] () {
        return std::vector<std::pair<std::string, double>> { { "Seed Mode", 1.0 }, { "Seed", 0x5a17 }, { "Resonance", 0.85 }, { "Env Mod", 0.7 },
                                                             { "Accent", 0.9 }, { "Density", 6 } };
    };
    auto events = [] (Instance* a) {
        return [a] (uint64_t at, uint32_t n, Events& e) {
            auto in = [&] (uint64_t when) { return when >= at && when < at + n; };
            if (in (30001)) e.param ((uint32_t) (30001 - at), a->id ("Cutoff"), 0.6);
            if (in (50003)) e.note ((uint32_t) (50003 - at), CLAP_EVENT_NOTE_ON, 67, 1.0);
            if (in (70007)) e.param ((uint32_t) (70007 - at), a->id ("Slide"), 1.0);
            if (in (90011)) e.param ((uint32_t) (90011 - at), a->id ("Regen"), 1.0);
            if (in (110013)) e.param ((uint32_t) (110013 - at), a->id ("Tuning"), 3.5);
        };
    };
    auto t = [] (uint64_t at) { return playingFrom (0.0, 133.0, rate48, at); };
    {
        Instance a;
        a.setup (patch());
        a.render (48000 * 3, 128, l128, r128, t, events (&a));
    }
    for (uint32_t block : { 37u, 1u, 4096u })
    {
        Instance a;
        a.setup (patch());
        a.render (48000 * 3, block, l, r, t, events (&a));
        CHECK (l == l128 && r == r128);
    }
}

void testSeed()
{
    std::vector<float> l, r;
    // Random: each Play is a reset with a new seed, which the host hears as the Seed parameter's value.
    Instance a;
    a.setup ({{"Seed Mode", 0.0}});
    OutEvents out;
    const double before = a.value ("Seed");
    a.render (48000, 128, l, r, [] (uint64_t at) {
        if (at < 24000) return playingFrom (0.0, 120.0, rate48, at);
        if (at < 30000) return Transport { false, 120.0, 0.0 };
        return playingFrom (0.0, 120.0, rate48, at - 30000);
    }, {}, &out);
    std::vector<double> seeds;
    for (auto& [id, v] : out.values)
        if (id == a.id ("Seed"))
            seeds.push_back (v);
    CHECK (seeds.size() == 2 && seeds[0] != before && seeds[0] != seeds[1]);
    CHECK (! seeds.empty() && a.value ("Seed") == seeds.back());
    // Locked: Play keeps it.
    Instance b;
    b.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x1234 } });
    OutEvents outB;
    b.render (48000, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }, {}, &outB);
    CHECK (outB.values.empty() && b.value ("Seed") == 0x1234);
    // Regen: a reset now; it returns to 0, and in Random mode picks a new seed.
    Instance c;
    c.setup ({{"Seed Mode", 0.0}});
    OutEvents outC;
    c.render (48000, 128, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; }, [&] (uint64_t at, uint32_t, Events& e) {
        if (at == 128 * 10) c.set (e, "Regen", 1.0);
    }, &outC);
    bool returned = false, newSeed = false;
    for (auto& [id, v] : outC.values)
        returned |= id == c.id ("Regen") && v == 0.0, newSeed |= id == c.id ("Seed");
    CHECK (returned && newSeed && c.value ("Regen") == 0.0);
    // A new seed while playing (locked) plays its pattern from the next clock: until then the output is the same as
    // without the change, and afterwards it is the new seed's.
    std::vector<float> l1, r1, l2, r2;
    Instance d, e;
    d.setup (timingPatch (0x303));
    e.setup (timingPatch (0x303));
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    d.render (48000 * 3, 128, l1, r1, t);
    e.render (48000 * 3, 128, l2, r2, t, [&] (uint64_t at, uint32_t, Events& ev) {
        if (at == 128 * 300) e.set (ev, "Seed", 0x4321); // frame 38,400: in step 6, the next clock at 42,000
    });
    CHECK (std::equal (l1.begin(), l1.begin() + 42000, l2.begin()));
    CHECK (! std::equal (l1.begin() + 42000, l1.end(), l2.begin() + 42000));
}

// Rising zero crossings (with a little hysteresis) in [from, to).
long crossings (const std::vector<float>& x, size_t from, size_t to, float hysteresis = 0.002f)
{
    long n = 0;
    bool high = x[from] > 0.0f;
    for (size_t i = from; i < to; ++i)
    {
        if (! high && x[i] > hysteresis) high = true, ++n;
        else if (high && x[i] < -hysteresis) high = false;
    }
    return n;
}

void testTranspose()
{
    // The Transpose knob at +12: in Semitone, 12 steps up is an octave. (A MIDI note transposed so before 0.9; on
    // hdslaveOS every key in Mode: Sequence is now a step pad: testStepPads.)
    auto patch = [] () {
        return std::vector<std::pair<std::string, double>> { { "Seed Mode", 1.0 }, { "Seed", 0x303 }, { "Scale", 0 }, { "Density", -7 },
                                                             { "Octave", 2 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 },
                                                             { "Accent", 0.0 } };
    };
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    std::vector<float> plain, l, r, byKnob;
    {
        Instance a;
        a.setup (patch());
        a.render (48000 * 2, 128, plain, r, t);
    }
    {
        Instance a;
        auto p = patch();
        p.push_back ({ "Transpose", 12 });
        a.setup (p);
        a.render (48000 * 2, 128, byKnob, r, t);
    }
    // Each plain step's note an octave up: twice the zero crossings over the gate's first part.
    slink::Tb3po s;
    s.start (1);
    s.setScale (0);
    s.setDensity (0);
    s.setOctave (2);
    s.setSeed (0x303);
    s.setLocked (true);
    s.reset (0);
    int compared = 0;
    for (int k = 0; k < 15; ++k)
    {
        const int prev = s.currentStep();
        s.clock();
        const bool note = s.opened && ! s.slid (prev);
        if (s.opened)
            s.halfStepPassed();
        if (! note)
            continue;
        const size_t from = (size_t) k * 6000 + 300, to = (size_t) k * 6000 + 2700;
        const long a = crossings (plain, from, to), b = crossings (byKnob, from, to);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug transpose step %d: %ld %ld\n", k, a, b);
        CHECK (a >= 6 && std::labs (b - 2 * a) <= 2);
        ++compared;
    }
    CHECK (compared >= 5);
}

void testVoice()
{
    std::vector<float> l, r;
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    auto render = [&] (std::vector<std::pair<std::string, double>> extra) {
        Instance a;
        std::vector<std::pair<std::string, double>> v { { "Seed Mode", 1.0 }, { "Seed", 0x5a17 }, { "Density", 6 } };
        v.insert (v.end(), extra.begin(), extra.end());
        a.setup (v);
        std::vector<float> out, rr;
        a.render (48000 * 4, 128, out, rr, t);
        return out;
    };
    // Accent: accented notes louder (the rest as they were); Cutoff opens the sound; the two waveforms and the two
    // slides differ.
    const auto noAccent = render ({ { "Accent", 0.0 } }), fullAccent = render ({ { "Accent", 1.0 } });
    slink::Tb3po p;
    p.start (1);
    p.setDensity (13);
    p.setSeed (0x5a17);
    p.setLocked (true);
    p.reset (0);
    auto stepRms = [] (const std::vector<float>& x, int k) { double s = 0; for (int i = k * 6000; i < k * 6000 + 3000; ++i) s += (double) x[(size_t) i] * x[(size_t) i]; return std::sqrt (s / 3000.0); };
    int accented = 0, plainSteps = 0;
    for (int k = 0; k < 30; ++k)
    {
        const int prev = p.currentStep();
        p.clock();
        const bool note = p.opened && ! p.slid (prev); // a new note (not a step slid into)
        if (p.opened)
            p.halfStepPassed();
        if (! note)
            continue;
        const double a = stepRms (noAccent, k), b = stepRms (fullAccent, k);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug accent step %d %s: %.4f -> %.4f\n", k, p.accented (p.currentStep()) ? "accented" : "plain", a, b);
        if (p.accented (p.currentStep()))
        {
            CHECK (b > a * 1.4);
            ++accented;
        }
        else
        {
            CHECK (b < a * 1.25 && b > a * 0.8);
            ++plainSteps;
        }
    }
    CHECK (accented >= 2 && plainSteps >= 5);
    // Brightness: the share of the signal's change from sample to sample (high frequencies) grows with Cutoff.
    auto brightness = [] (const std::vector<float>& x) {
        double d = 0, e = 0;
        for (size_t i = 1; i < x.size(); ++i)
            d += (double) (x[i] - x[i - 1]) * (x[i] - x[i - 1]), e += (double) x[i] * x[i];
        return std::sqrt (d / (e + 1e-30));
    };
    const auto dark = render ({ { "Cutoff", 0.1 }, { "Env Mod", 0.0 } }), bright = render ({ { "Cutoff", 0.8 }, { "Env Mod", 0.0 } });
    if (std::getenv ("SLINK_DEBUG"))
        std::printf ("debug brightness dark %.4f bright %.4f\n", brightness (dark), brightness (bright));
    CHECK (brightness (bright) > 2.0 * brightness (dark));
    CHECK (render ({ { "Waveform", 1.0 } }) != render ({ { "Waveform", 0.0 } }));
    CHECK (render ({ { "Slide", 1.0 } }) != render ({ { "Slide", 0.0 } }));
    // Stopped: silence, exactly.
    Instance s;
    s.render (48000, 128, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; });
    CHECK (std::all_of (l.begin(), l.end(), [] (float v) { return v == 0.0f; }));
}

void testSwing()
{
    // Swing 75 %: every note where the pattern puts it, the odd steps a quarter of a pair late; a swung step's gate is
    // half its own length. Sixteenths at 120 BPM: a pair is 12,000 frames, an even step 9,000, an odd one 3,000.
    for (double swing : { 0.62, 0.75 })
    {
        Instance a;
        auto patch = timingPatch (0x303);
        patch.push_back ({ "Density", 4 });
        patch.push_back ({ "Swing", swing });
        a.setup (patch);
        std::vector<float> l, r;
        a.render (48000 * 6, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
        const auto expect = expectedNotes (0x303, 4, slink::appletDefaultScale, 16, 6000.0, 48, swing);
        const auto found = onsets (l, 1e-3f, 1e-4f, 96);
        if (std::getenv ("SLINK_DEBUG"))
            for (size_t i = 0; i < std::max (found.size(), expect.size()); ++i)
                std::printf ("debug swing %.2f: %ld expected %ld\n", swing, i < found.size() ? found[i] : -1L, i < expect.size() ? (long) expect[i] : -1L);
        CHECK (expect.size() > 8 && found.size() == expect.size());
        bool near = found.size() == expect.size();
        for (size_t i = 0; near && i < found.size(); ++i)
            near = found[i] >= expect[i] && found[i] < expect[i] + 48;
        CHECK (near);
    }
    Instance b;
    b.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x303 }, { "Density", -7 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 },
               { "Accent", 0.0 }, { "Swing", 0.75 } });
    std::vector<float> l, r;
    b.render (48000 * 4, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
    slink::Tb3po t;
    t.start (1);
    t.setDensity (0);
    t.setSeed (0x303);
    t.setLocked (true);
    t.reset (0);
    auto peak = [&] (long from, long to) { float m = 0; for (long i = from; i < to; ++i) m = std::max (m, std::fabs (l[(size_t) i])); return m; };
    int even = 0, odd = 0;
    for (int k = 0; k < 30; ++k)
    {
        const int prev = t.currentStep();
        t.clock();
        if (k < 1 || t.slid (t.currentStep()) || t.slid (prev))
            continue; // not a plain note
        const long start = (k / 2) * 12000 + ((k & 1) ? 9000 : 0), length = (k & 1) ? 3000 : 9000;
        const float before = peak (start + length / 2 - 300, start + length / 2 - 10);
        CHECK (before > 0.01f);
        if (k & 1)
        {
            CHECK (peak (start + length - 300, start + length - 10) < 0.05f * before); // closed, and fading
            ++odd;
        }
        else
        {
            CHECK (peak (start + length / 2 + 2400, start + length - 10) < 1e-4f); // closed and silent
            ++even;
        }
    }
    CHECK (even >= 3 && odd >= 3);
}

// Every value the plug-in reported back for a parameter, in order.
std::vector<double> reported (OutEvents& out, clap_id id)
{
    std::vector<double> v;
    for (auto& [i, x] : out.values)
        if (i == id)
            v.push_back (x);
    return v;
}

void testSeedBack()
{
    std::vector<float> l, r, l2, r2;
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    // Locked: seed 0303 plays, then 1234; Seed Back (on a clock) goes back to 0303: from the next step the notes are
    // 0303's again, and the host hears Seed 0303 and Seed Mode Locked.
    {
        Instance a, ref;
        a.setup (timingPatch (0x303));
        ref.setup (timingPatch (0x303));
        OutEvents out;
        a.render (48000 * 8, 128, l, r, t, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 96000) a.set (e, "Seed", 0x1234);
            if (at == 192000) a.set (e, "Seed Back", 1.0);
        }, &out);
        ref.render (48000 * 8, 128, l2, r2, t);
        CHECK (a.value ("Seed") == 0x303 && a.value ("Seed Mode") == 1.0);
        CHECK ((reported (out, a.id ("Seed")) == std::vector<double> { 0x303 }) && (reported (out, a.id ("Seed Mode")) == std::vector<double> { 1.0 }));
        auto from = [] (const std::vector<long>& x, long at) { std::vector<long> y; for (long h : x) if (h >= at) y.push_back (h); return y; };
        const auto mine = from (onsets (l), 198000), theirs = from (onsets (l2), 198000);
        const auto middle = from (onsets (l), 102000), refMiddle = from (onsets (l2), 102000);
        CHECK (mine.size() > 8 && mine.size() == theirs.size());
        bool same = mine.size() == theirs.size();
        for (size_t i = 0; same && i < mine.size(); ++i)
            same = std::labs (mine[i] - theirs[i]) <= 48;
        CHECK (same);
        CHECK (middle != refMiddle); // 1234 played something else in between
    }
    // Random: each Play picks a seed; Seed Back gives the first Play's one back, locked. Twice: further back.
    {
        Instance a;
        a.setup ({{"Seed Mode", 0.0}});
        OutEvents out;
        a.render (48000 * 3, 128, l, r, [] (uint64_t at) {
            if (at < 24000) return playingFrom (0.0, 120.0, rate48, at);
            if (at < 30000) return Transport { false, 120.0, 0.0 };
            if (at < 54000) return playingFrom (0.0, 120.0, rate48, at - 30000);
            if (at < 60000) return Transport { false, 120.0, 0.0 };
            return playingFrom (0.0, 120.0, rate48, at - 60000);
        }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 128 * 600) a.set (e, "Seed Back", 1.0);
            if (at == 128 * 800) a.set (e, "Seed Back", 1.0);
        }, &out);
        const auto seeds = reported (out, a.id ("Seed"));
        // Three Plays (three seeds); Back at 76,800 (third playing): the second; Back at 102,400: the first.
        CHECK (seeds.size() == 5 && seeds[3] == seeds[1] && seeds[4] == seeds[0]);
        CHECK (a.value ("Seed Mode") == 1.0 && ! seeds.empty() && a.value ("Seed") == seeds.back());
    }
    // Nothing played yet: Seed Back does nothing.
    {
        Instance a;
        OutEvents out;
        a.render (4800, 128, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) a.set (e, "Seed Back", 1.0);
        }, &out);
        CHECK (reported (out, a.id ("Seed")).empty() && a.value ("Seed Mode") == 1.0);
    }
}

void testNotes()
{
    // Mode: Notes with the transport stopped, a clean saw: a note plays at once at its pitch (C3 = 130.8 Hz); one
    // played over it glides to G3 (196 Hz) without a new note; letting the top one go glides back; letting go of the
    // last closes the gate.
    auto patch = [] () {
        return std::vector<std::pair<std::string, double>> { { "Mode", 1.0 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 },
                                                             { "Accent", 0.0 } };
    };
    auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
    std::vector<float> l, r;
    Instance a;
    a.setup (patch());
    a.render (48000 * 2, 128, l, r, stopped, [] (uint64_t at, uint32_t n, Events& e) {
        auto in = [&] (uint64_t when) { return when >= at && when < at + n; };
        if (in (1000)) e.note ((uint32_t) (1000 - at), CLAP_EVENT_NOTE_ON, 48, 0.6);
        if (in (20000)) e.note ((uint32_t) (20000 - at), CLAP_EVENT_NOTE_OFF, 48, 0.0);
        if (in (30000)) e.note ((uint32_t) (30000 - at), CLAP_EVENT_NOTE_ON, 48, 0.6);
        if (in (40000)) e.note ((uint32_t) (40000 - at), CLAP_EVENT_NOTE_ON, 55, 0.6);
        if (in (52000)) e.note ((uint32_t) (52000 - at), CLAP_EVENT_NOTE_OFF, 55, 0.0);
        if (in (64000)) e.note ((uint32_t) (64000 - at), CLAP_EVENT_NOTE_OFF, 48, 0.0);
    });
    const auto hits = onsets (l, 1e-3f, 1e-4f, 96);
    if (std::getenv ("SLINK_DEBUG"))
    {
        std::printf ("debug notes:");
        for (long h : hits) std::printf (" %ld", h);
        std::printf ("\n");
    }
    CHECK (hits.size() == 2 && hits[0] >= 1000 && hits[0] < 1048 && hits[1] >= 30000 && hits[1] < 30048);
    auto hz = [&] (size_t from, size_t to) { return crossings (l, from, to) * 48000.0 / (double) (to - from); };
    auto peak = [&] (size_t from, size_t to) { float m = 0; for (size_t i = from; i < to; ++i) m = std::max (m, std::fabs (l[i])); return m; };
    CHECK (std::fabs (hz (4000, 16000) - 130.8) < 3.0);
    CHECK (peak (22000, 29000) < 1e-4f);
    CHECK (std::fabs (hz (44000, 51000) - 196.0) < 4.0);  // glided to G3
    CHECK (peak (40000, 44000) > 0.05f);                   // no gap: the gate stayed open
    CHECK (std::fabs (hz (56000, 63000) - 130.8) < 3.0);  // back to C3, still held
    CHECK (peak (66000, 96000) < 1e-4f);
    // Accent: velocity 100 and up, louder with Accent up.
    auto loud = [&] (double velocity) {
        Instance b;
        auto p = patch();
        p.push_back ({ "Accent", 1.0 });
        p.push_back ({ "Accent From", 100 });
        b.setup (p);
        std::vector<float> x, y;
        b.render (24000, 128, x, y, stopped, [velocity] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 48, velocity);
        });
        double sum = 0;
        for (size_t i = 0; i < 9600; ++i) sum += (double) x[i] * x[i];
        return std::sqrt (sum / 9600);
    };
    CHECK (loud (100.0 / 127.0) > loud (99.0 / 127.0) * 1.2);
    // Mode: Notes while the host plays and no note is held: TB-3PO is not heard.
    Instance c;
    c.setup (patch());
    c.render (48000, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
    CHECK (std::all_of (l.begin(), l.end(), [] (float v) { return v == 0.0f; }));
    // Back to TB-3PO with a key held: the note stops, and TB-3PO plays again on its clock.
    Instance d;
    d.setup (patch());
    d.render (48000 * 2, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }, [&] (uint64_t at, uint32_t, Events& e) {
        if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 60, 0.8);
        if (at == 128 * 200) d.set (e, "Mode", 0.0);
    });
    CHECK (peak (12000, 25000) > 0.05f && peak (25600 + 2400, 25600 + 2900) < 1e-3f);
    CHECK (peak (48000, 96000) > 0.01f);
}

void testGateAndMutate()
{
    // Gate 20 %: plain notes sound until a fifth of the step and are silent well before the next; 90 %: until nine
    // tenths (sixteenths at 120 BPM: 6,000 frames).
    for (double gate : { 0.2, 0.9 })
    {
        Instance b;
        b.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x303 }, { "Density", -7 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 },
                   { "Accent", 0.0 }, { "Gate", gate } });
        std::vector<float> l, r;
        b.render (48000 * 4, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
        slink::Tb3po t;
        t.start (1);
        t.setDensity (0);
        t.setSeed (0x303);
        t.setLocked (true);
        t.reset (0);
        auto peak = [&] (long from, long to) { float m = 0; for (long i = from; i < to; ++i) m = std::max (m, std::fabs (l[(size_t) i])); return m; };
        int plain = 0;
        for (int k = 0; k < 30; ++k)
        {
            const int prev = t.currentStep();
            t.clock();
            if (k < 1 || t.slid (t.currentStep()) || t.slid (prev))
                continue;
            const long at = k * 6000, open = (long) (6000 * gate);
            CHECK (peak (at + open - 300, at + open - 10) > 0.01f);
            if (gate < 0.5)
                CHECK (peak (at + open + 2400, at + 5990) < 1e-4f);
            ++plain;
        }
        CHECK (plain >= 5);
    }
    // Mutate on the sequencer itself: a Random reset with Mutate takes each step from the new seed's pattern or keeps
    // the old one's, as the new seed's own pick says; 0 % and 100 % are the new pattern whole; Locked changes nothing.
    auto same = [] (const slink::Tb3po& a, int sa, const slink::Tb3po& b, int sb) {
        return a.note (sa) == b.note (sb) && a.gated (sa) == b.gated (sb) && a.slid (sa) == b.slid (sb) && a.accented (sa) == b.accented (sb)
               && a.octaveUp (sa) == b.octaveUp (sb) && a.octaveDown (sa) == b.octaveDown (sb);
    };
    double taken = 0.0;
    int trials = 0;
    bool exact = true, whole = true, locked = true;
    for (uint32_t trial = 0; trial < 200; ++trial)
    {
        const float mutate = trial < 100 ? 0.25f : 0.6f;
        slink::Tb3po m;
        m.start (1);
        m.setSeed ((uint16_t) (trial * 977 + 3));
        m.setLocked (true);
        m.reset (0);
        slink::Tb3po old = m;
        m.setLocked (false);
        m.reset (trial * 7919 + 11, mutate);
        slink::Tb3po fresh;
        fresh.start (1);
        fresh.setSeed (m.currentSeed());
        fresh.setLocked (true);
        fresh.reset (0);
        slink::TeensyRandom pick;
        pick.randomSeed ((uint32_t) m.currentSeed() + 5u);
        int fromNew = 0;
        for (int s = 0; s < 32; ++s)
        {
            const bool takesNew = pick.between (0, 1000) < (int) std::lround (mutate * 1000.0f);
            exact &= takesNew ? same (m, s, fresh, s) : same (m, s, old, s);
            fromNew += takesNew;
        }
        if (trial < 100)
            taken += fromNew / 32.0, ++trials;
        // 0 % and 100 %: the new seed's pattern, whole.
        for (float all : { 0.0f, 1.0f })
        {
            slink::Tb3po w = old;
            w.reset (trial * 7919 + 11, all);
            slink::Tb3po f;
            f.start (1);
            f.setSeed (w.currentSeed());
            f.setLocked (true);
            f.reset (0);
            for (int s = 0; s < 32; ++s)
                whole &= same (w, s, f, s);
        }
        // Locked: the same pattern again, whatever Mutate says.
        slink::Tb3po k = old;
        k.setLocked (true);
        k.reset (trial * 31 + 1, 0.5f);
        for (int s = 0; s < 32; ++s)
            locked &= same (k, s, old, s);
    }
    CHECK (exact && whole && locked);
    CHECK (std::fabs (taken / trials - 0.25) < 0.05);
}

void testBendAndWheel()
{
    // Mode: Notes, a clean saw on C3 (130.8 Hz). Pitch bend and the mod wheel do what Tuning and Cutoff do: full bend
    // up (16383) is Tuning at +1.99976 semitones, the wheel at 127 is Cutoff 3 octaves up (of its 7), to the bit
    // once they have eased in (the note comes after). All notes off (CC 123) closes the gate.
    auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
    auto render = [&] (std::vector<std::pair<std::string, double>> extra, uint8_t status, uint8_t d1, uint8_t d2) {
        Instance a;
        std::vector<std::pair<std::string, double>> v { { "Mode", 1.0 }, { "Cutoff", 0.1 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 } };
        v.insert (v.end(), extra.begin(), extra.end());
        a.setup (v);
        std::vector<float> l, r;
        a.render (48000, 128, l, r, stopped, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 0 && status != 0) e.midiMessage (0, status, d1, d2);
            if (at == 128 * 40) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
        });
        return l;
    };
    const auto bent = render ({}, 0xe0, 0x7f, 0x7f), tuned = render ({ { "Tuning", 8191.0 * 2.0 / 8192.0 } }, 0, 0, 0);
    const auto wheeled = render ({}, 0xb0, 1, 127), opened = render ({ { "Cutoff", 0.1 + 3.0 / 7.0 } }, 0, 0, 0);
    const auto plain = render ({}, 0, 0, 0);
    auto rmsDiff = [] (const std::vector<float>& a, const std::vector<float>& b) {
        double d = 0, e = 0;
        for (size_t i = 0; i < a.size(); ++i) d += (double) (a[i] - b[i]) * (a[i] - b[i]), e += (double) b[i] * b[i];
        return std::sqrt (d / (e + 1e-30));
    };
    if (std::getenv ("SLINK_DEBUG"))
        std::printf ("debug bend/wheel: %.6f %.6f against plain %.3f %.3f\n", rmsDiff (bent, tuned), rmsDiff (wheeled, opened), rmsDiff (bent, plain), rmsDiff (wheeled, plain));
    CHECK (rmsDiff (bent, tuned) < 1e-4 && rmsDiff (wheeled, opened) < 1e-4);
    CHECK (rmsDiff (bent, plain) > 0.1 && rmsDiff (wheeled, plain) > 0.1);
    // Bent while the note plays: its pitch moves (130.8 -> 146.8 Hz).
    auto hz = [] (const std::vector<float>& x, size_t from, size_t to) { return crossings (x, from, to) * 48000.0 / (double) (to - from); };
    std::vector<float> l, r;
    Instance a;
    a.setup ({ { "Mode", 1.0 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 } });
    a.render (96000, 128, l, r, stopped, [] (uint64_t at, uint32_t, Events& e) {
        if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
        if (at == 128 * 200) e.midiMessage (0, 0xe0, 0x7f, 0x7f);
        if (at == 128 * 600) e.midiMessage (0, 0xb0, 123, 0);
    });
    CHECK (std::fabs (hz (l, 1000, 25000) - 130.8) < 2.0);
    CHECK (std::fabs (hz (l, 28000, 76000) - 146.8) < 2.0);
    float after = 0.0f;
    for (size_t i = 128 * 600 + 2400; i < l.size(); ++i)
        after = std::max (after, std::fabs (l[i]));
    CHECK (after < 1e-4f);
}

void testExtremes()
{
    // Random settings, every one in its range, at a fast tempo: the output stays a number and within full scale.
    std::mt19937 random (7);
    std::vector<float> l, r;
    for (int round = 0; round < 60; ++round)
    {
        Instance a;
        Events values;
        for (uint32_t i = 0; i < a.params->count (a.plugin); ++i)
        {
            clap_param_info info {};
            a.params->get_info (a.plugin, i, &info);
            if (std::string (info.name) == "Regen")
                continue;
            std::uniform_real_distribution<double> d (info.min_value, info.max_value);
            double v = round < 2 ? (round == 0 ? info.min_value : info.max_value) : d (random);
            if (info.flags & CLAP_PARAM_IS_STEPPED)
                v = std::round (v);
            values.param(0,info.id,v);
        }
        a.params->flush(a.plugin,&values.in,nullptr);
        a.plugin->on_main_thread(a.plugin);
        a.render (24000, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 170.0, rate48, at); }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 128 * 20) e.note (3, CLAP_EVENT_NOTE_ON, (int16_t) (random() % 128), 1.0);
        });
        bool finite = true;
        float peak = 0.0f;
        for (float s : l)
            finite &= std::isfinite (s), peak = std::max (peak, std::fabs (s));
        CHECK (finite && peak <= 1.0f);
    }
}

void demos (const std::string& folder)
{
    // 16 s of each factory preset at 120 BPM. Each preset (loaded by its key) must give exactly the values listed
    // here and the same sound. The files are rendered from the preset.
    struct Demo { const char* file; const char* preset; std::vector<std::pair<std::string, double>> values; bool notes = false; };
    std::vector<Demo> list {
        { "demo-acid-line.wav", "acid-line", { { "Seed Mode", 1 }, { "Seed", 0x5a17 }, { "Scale", 6 }, { "Density", 5 }, { "Cutoff", 0.465 },
                                               { "Resonance", 0.78 }, { "Env Mod", 0.62 }, { "Decay", 0.3 }, { "Accent", 0.8 } } },
        { "demo-root-pulse.wav", "root-pulse", { { "Seed Mode", 1 }, { "Seed", 0x0303 }, { "Scale", 0 }, { "Density", -7 }, { "Cutoff", 0.42 },
                                                 { "Resonance", 0.85 }, { "Env Mod", 0.7 }, { "Decay", 0.25 }, { "Accent", 1.0 } } },
        { "demo-square-lead.wav", "square-lead", { { "Seed Mode", 1 }, { "Seed", 0xbeef }, { "Scale", 3 }, { "Density", 6 }, { "Octave", 1 },
                                                   { "Waveform", 1 }, { "Slide", 1 }, { "Cutoff", 0.571 }, { "Resonance", 0.7 }, { "Env Mod", 0.45 },
                                                   { "Decay", 0.45 }, { "Accent", 0.5 } } },
        { "demo-dub-steps.wav", "dub-steps", { { "Seed Mode", 1 }, { "Seed", 0x1d0b }, { "Scale", 2 }, { "Density", 3 }, { "Steps", 12 },
                                               { "Octave", -1 }, { "Cutoff", 0.496 }, { "Resonance", 0.5 }, { "Env Mod", 0.35 }, { "Decay", 0.75 },
                                               { "Accent", 0.4 }, { "Volume", 0.8 } } },
        // Play all Notes presets with the same MIDI: a two-bar line, some held over the next (glides), some loud (accents).
        { "demo-note-bass.wav", "note-bass", { { "Mode", 1 }, { "Cutoff", 0.45 }, { "Resonance", 0.74 }, { "Env Mod", 0.62 }, { "Decay", 0.38 },
                                               { "Accent", 0.8 } }, true },
        { "demo-velvet-saw.wav", "velvet-saw", { { "Mode", 1 }, { "Cutoff", 0.48 }, { "Resonance", 0.075 }, { "Env Mod", 0.38 },
                                                { "Decay", 0.57 }, { "Accent", 0.72 } }, true },
        { "demo-wire-square.wav", "wire-square", { { "Mode", 1 }, { "Waveform", 1 }, { "Cutoff", 0.72 }, { "Resonance", 0.99 },
                                                  { "Env Mod", 0.575 }, { "Decay", 0.495 }, { "Accent", 0.645 }, { "Volume", 0.5 } }, true },
    };
    // The line: sixteenths at 120 BPM (6,000 frames), as (step, key, steps held, velocity); played on repeat.
    struct Note { int step, key, length; double velocity; };
    const Note line[] = { { 0, 36, 1, 1.0 }, { 2, 36, 1, 0.6 }, { 3, 48, 2, 0.6 }, { 4, 46, 1, 0.6 }, { 6, 39, 1, 1.0 }, { 8, 36, 1, 0.6 },
                          { 10, 41, 2, 0.6 }, { 11, 43, 1, 1.0 }, { 12, 36, 1, 0.6 }, { 14, 34, 1, 0.6 }, { 15, 36, 1, 1.0 },
                          { 16, 36, 1, 1.0 }, { 18, 48, 1, 0.6 }, { 19, 36, 2, 0.6 }, { 20, 39, 1, 1.0 }, { 22, 36, 1, 0.6 },
                          { 24, 41, 3, 0.6 }, { 26, 43, 1, 0.6 }, { 27, 46, 1, 1.0 }, { 28, 36, 1, 0.6 }, { 30, 48, 1, 0.6 } };
    auto lineEvents = [&line] (uint64_t at, uint32_t n, Events& e) {
        for (uint64_t loop = at / 192000; loop <= (at + n) / 192000; ++loop)
            for (const auto& x : line)
            {
                const uint64_t on = loop * 192000 + (uint64_t) x.step * 6000, off = on + (uint64_t) x.length * 6000 - 2400;
                if (on >= at && on < at + n) e.note ((uint32_t) (on - at), CLAP_EVENT_NOTE_ON, (int16_t) x.key, x.velocity);
                if (off >= at && off < at + n) e.note ((uint32_t) (off - at), CLAP_EVENT_NOTE_OFF, (int16_t) x.key, 0.0);
            }
    };
    for (auto& demo : list)
    {
        Instance a, b;
        a.setup (demo.values);
        CHECK (b.loadPreset (demo.preset));
        b.setup ({});
        for (auto& [name, id] : a.ids)
            CHECK (a.value (name) == b.value (name));
        std::vector<float> l, r, l2, r2;
        auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
        if (demo.notes)
        {
            a.render (48000 * 16, 128, l, r, t, lineEvents);
            b.render (48000 * 16, 128, l2, r2, t, lineEvents);
        }
        else
        {
            a.render (48000 * 16, 128, l, r, t);
            b.render (48000 * 16, 128, l2, r2, t);
        }
        CHECK (l == l2 && r == r2);
        float peak = 0.0f;
        for (float s : l2)
            peak = std::max (peak, std::fabs (s));
        std::printf ("  %s: peak %.3f\n", demo.file, peak);
        CHECK (peak > 0.1f && peak <= 1.0f);
        const auto path = folder + "/" + demo.file;
        CHECK (writeWav (path.c_str(), l2, r2, 48000));
    }
}
} // namespace

void testDriveSlideAccentDecay()
{
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
    auto rms = [] (const std::vector<float>& x, size_t from, size_t to) {
        double s = 0;
        for (size_t i = from; i < to; ++i) s += (double) x[i] * x[i];
        return std::sqrt (s / (double) (to - from));
    };
    auto brightness = [] (const std::vector<float>& x, size_t from, size_t to) {
        double d = 0, e = 0;
        for (size_t i = from + 1; i < to; ++i)
            d += (double) (x[i] - x[i - 1]) * (x[i] - x[i - 1]), e += (double) x[i] * x[i];
        return std::sqrt (d / (e + 1e-30));
    };
    // Drive: brighter (more harmonics) the further it turns, its level kept within a few dB of the dry voice, never
    // past full scale, and nothing at all at 0 (the fingerprints hold that to the bit).
    auto pattern = [&] (double drive, std::vector<std::pair<std::string, double>> extra = {}) {
        Instance a;
        std::vector<std::pair<std::string, double>> v { { "Seed Mode", 1.0 }, { "Seed", 0x5a17 }, { "Density", 6 }, { "Drive", drive } };
        v.insert (v.end(), extra.begin(), extra.end());
        a.setup (v);
        std::vector<float> l, r;
        a.render (48000 * 4, 128, l, r, t);
        return l;
    };
    double lastBright = 0.0;
    for (auto patch : std::vector<std::vector<std::pair<std::string, double>>> { {}, { { "Cutoff", 0.15 }, { "Resonance", 0.9 } }, { { "Waveform", 1.0 }, { "Cutoff", 0.7 } } })
    {
        // (Brightness counted from the first drive on: the anti-aliasing's half-sample average takes a little off the
        // very top, so a light drive is not brighter than none by this measure.)
        const auto dry = pattern (0.0, patch);
        lastBright = 0.0;
        for (double drive : { 0.25, 0.5, 0.75, 1.0 })
        {
            const auto wet = pattern (drive, patch);
            const double level = rms (wet, 0, wet.size()) / rms (dry, 0, dry.size()), bright = brightness (wet, 0, wet.size());
            float peak = 0.0f;
            for (float v : wet) peak = std::max (peak, std::fabs (v));
            if (std::getenv ("SLINK_DEBUG"))
                std::printf ("debug drive %.2f: level %+.2f dB, brightness %.4f, peak %.3f\n", drive, 20.0 * std::log10 (level), bright, peak);
            CHECK (level > 0.71 && level < 2.0); // -3 .. +6 dB
            CHECK (bright > lastBright);
            CHECK (std::isfinite (peak) && peak <= 1.0f);
            lastBright = bright;
        }
    }
    // Slide Time: a note held over another glides to it, there in about the time the knob reads. At 15 ms it has
    // arrived 100 ms on; at 600 ms it is still under half way.
    auto hz = [] (const std::vector<float>& x, size_t from, size_t to) { return crossings (x, from, to) * 48000.0 / (double) (to - from); };
    auto glide = [&] (double slideKnob) {
        Instance a;
        a.setup ({ { "Mode", 1.0 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 }, { "Slide Time", slideKnob } });
        std::vector<float> l, r;
        a.render (48000, 128, l, r, stopped, [] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
            if (at == 128 * 100) e.note (0, CLAP_EVENT_NOTE_ON, 60, 0.6); // an octave up, held over the first
        });
        return hz (l, 12800 + 4800, 12800 + 4800 + 2400); // 100 to 150 ms after the glide starts
    };
    double fast = 0, slow = 0, slideKnob = -1;
    Instance k;
    CHECK ((slideKnob = k.valueOf ("Slide Time", "15 ms")) >= 0.0 && (fast = glide (slideKnob)) > 0);
    CHECK ((slideKnob = k.valueOf ("Slide Time", "600 ms")) >= 0.0 && (slow = glide (slideKnob)) > 0);
    if (std::getenv ("SLINK_DEBUG"))
        std::printf ("debug slide: 15 ms %.1f Hz, 600 ms %.1f Hz (130.8 -> 261.6)\n", fast, slow);
    CHECK (std::fabs (fast - 261.6) < 6.0 && slow < 190.0);
    char text[64] = {};
    k.params->value_to_text (k.plugin, k.id ("Slide Time"), k.value ("Slide Time"), text, sizeof (text));
    CHECK (std::string (text) == "60 ms");
    // Accent Decay: an accented note's filter sweep falls more slowly the longer it is (its default, the shortest,
    // is the 303's).
    auto accented = [&] (double accentDecay) {
        Instance a;
        a.setup ({ { "Mode", 1.0 }, { "Cutoff", 0.25 }, { "Resonance", 0.3 }, { "Env Mod", 0.9 }, { "Accent", 1.0 }, { "Accent Decay", accentDecay } });
        std::vector<float> l, r;
        a.render (48000, 128, l, r, stopped, [] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 36, 1.0);
        });
        return brightness (l, 24000, 33600); // 500 to 700 ms in
    };
    const double shortest = accented (0.0), longest = accented (1.0);
    if (std::getenv ("SLINK_DEBUG"))
        std::printf ("debug accent decay: brightness 500-700 ms %.4f (200 ms) %.4f (2 s)\n", shortest, longest);
    CHECK (longest > 1.5 * shortest);
}

// The 802nd multiple of A1 lies 10 Hz above 44.1 kHz. Its folded
// sideband at 175 Hz must stay well below the wanted 165 Hz harmonic.
void testDrivenBass()
{
    constexpr int rate = 44100;
    auto tone = [] (int filter, int wave, uint32_t block, bool modulate = false) {
        Instance a (rate);
        a.setup ({ { "Mode", 1 }, { "Filter", filter }, { "Waveform", wave },
                   { "Cutoff", 0.32 }, { "Resonance", 0.6 }, { "Env Mod", 0 },
                   { "Accent", 0 }, { "Drive", 1 } });
        if (modulate)
            a.setup ({ { "Pitch LFO Amount", 0.85 }, { "Pitch LFO Speed", 3 } });
        std::vector<float> l, r;
        a.render (rate + rate / 4, block, l, r, [] (uint64_t) { return Transport { false, 120, 0 }; },
                  [] (uint64_t at, uint32_t, Events& e) { if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 33, 0.6); });
        CHECK (l == r);
        return l;
    };
    auto magnitude = [] (const std::vector<float>& x, int hz) {
        // A squared Hann window keeps leakage from the decaying note out of the adjacent bins.
        double re = 0, im = 0;
        for (int i = 0; i < rate; ++i)
        {
            const double phase = 2.0 * M_PI * i / rate;
            const double w = 0.5 - 0.5 * std::cos (phase);
            const double v = x[i + rate / 4] * w * w;
            re += v * std::cos (hz * phase);
            im += v * std::sin (hz * phase);
        }
        return std::sqrt (re * re + im * im) * (16.0 / (3.0 * rate));
    };
    for (int filter : { 0, 1, 2 })
        for (int wave : { 0, 1 })
        {
            const auto x = tone (filter, wave, 64);
            CHECK (x == tone (filter, wave, 37));
            if (freescreenHost)
            {
                // Three-frame calls always use the per-sample oscillator. Compare
                // four-lane groups with it at both steady and changing pitches.
                CHECK (x == tone (filter, wave, 3));
                const auto modulated = tone (filter, wave, 64, true);
                CHECK (modulated != x);
                CHECK (modulated == tone (filter, wave, 3, true));
            }
            CHECK (magnitude (x, 165) > 0.06);
            CHECK (magnitude (x, 175) < 0.00001);
        }
}

void testFilters()
{
    auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
    // A held C1 (32.7 Hz, as the 303's service notes play it), Env Mod and Accent at 0: Resonance full.
    auto held = [&] (std::vector<std::pair<std::string, double>> extra) {
        Instance a;
        std::vector<std::pair<std::string, double>> v { { "Mode", 1.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 }, { "Resonance", 1.0 } };
        v.insert (v.end(), extra.begin(), extra.end());
        a.setup (v);
        std::vector<float> l, r;
        a.render (48000, 128, l, r, stopped, [] (uint64_t at, uint32_t, Events& e) { if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 24, 0.6); });
        return l;
    };
    auto magnitude = [] (const std::vector<float>& x, size_t from, size_t to, double hz) {
        double re = 0, im = 0;
        for (size_t i = from; i < to; ++i)
        {
            const double ph = 2.0 * M_PI * hz * (double) i / 48000.0;
            re += x[i] * std::cos (ph), im += x[i] * std::sin (ph);
        }
        return std::sqrt (re * re + im * im) / (double) (to - from);
    };
    auto strongest = [&] (const std::vector<float>& x) {
        double best = 0, at = 0;
        for (double hz = 150.0; hz < 3000.0; hz += 2.0)
        {
            const double m = magnitude (x, 12000, 36000, hz);
            if (m > best) best = m, at = hz;
        }
        return at;
    };
    // The calibration: Cutoff at its middle, Resonance full, the peak at about 500 Hz in each filter (Twin Peak's
    // lower one: its upper is put 4 octaves away). The harmonics are 32.7 Hz apart.
    for (auto patch : std::vector<std::vector<std::pair<std::string, double>>> { { { "Filter", 0.0 } }, { { "Filter", 2.0 } }, { { "Filter", 1.0 }, { "Peak Spread", 4.0 } } })
    {
        patch.push_back ({ "Cutoff", 0.5 });
        const double at = strongest (held (patch));
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug filter %.0f: strongest at %.0f Hz\n", patch[0].second, at);
        CHECK (at > 450.0 && at < 550.0);
    }
    // Each filter sounds its own; Twin Peak's spread moves its upper peak.
    const auto f303 = held ({ { "Cutoff", 0.5 }, { "Resonance", 0.7 } }), twin = held ({ { "Cutoff", 0.5 }, { "Resonance", 0.7 }, { "Filter", 1.0 } });
    const auto eighteen = held ({ { "Cutoff", 0.5 }, { "Resonance", 0.7 }, { "Filter", 2.0 } });
    const auto wide = held ({ { "Cutoff", 0.5 }, { "Resonance", 0.7 }, { "Filter", 1.0 }, { "Peak Spread", 3.0 } });
    CHECK (f303 != twin && f303 != eighteen && twin != eighteen && twin != wide);
    // Twin Peak passes a band: little of the fundamental (32.7 Hz), unlike the low passes.
    CHECK (magnitude (twin, 12000, 36000, 32.7) < 0.25 * magnitude (f303, 12000, 36000, 32.7));
    // The patterns' level in each filter: within a few dB of the diode ladder's.
    auto t = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    auto pattern = [&] (double filter) {
        Instance a;
        a.setup ({ { "Seed Mode", 1.0 }, { "Seed", 0x5a17 }, { "Density", 6 }, { "Filter", filter } });
        std::vector<float> l, r;
        a.render (48000 * 4, 128, l, r, t);
        double e = 0;
        float peak = 0;
        for (float v : l) e += (double) v * v, peak = std::max (peak, std::fabs (v));
        CHECK (std::isfinite (peak) && peak <= 1.0f);
        return std::sqrt (e / (double) l.size());
    };
    const double level303 = pattern (0.0);
    for (double filter : { 1.0, 2.0 })
    {
        const double dB = 20.0 * std::log10 (pattern (filter) / level303);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug filter %.0f level against the 303's: %+.2f dB\n", filter, dB);
        CHECK (std::fabs (dB) < 4.0);
    }
    // Cutoff reads what is heard: the diode ladder's edge with no Resonance is a ninth of its nominal frequency
    // (430.5 Hz at the middle), near its peak from 10 % on; the text follows Filter too, and reads back.
    Instance a;
    char text[64] = {};
    auto cutoffText = [&] () {
        a.params->value_to_text (a.plugin, a.id ("Cutoff"), 0.5, text, sizeof (text));
        return std::atof (text);
    };
    a.setup ({ { "Resonance", 0.0 } });
    const double none = cutoffText();
    double back = -1;
    CHECK (a.params->text_to_value (a.plugin, a.id ("Cutoff"), text, &back) && std::fabs (back - 0.5) < 0.01);
    a.setup ({ { "Resonance", 0.6 } });
    const double some = cutoffText();
    a.setup ({ { "Filter", 2.0 }, { "Resonance", 0.0 } });
    const double three = cutoffText();
    if (std::getenv ("SLINK_DEBUG"))
        std::printf ("debug cutoff text at the middle: 303 %.0f Hz (Resonance 0), %.0f Hz (60 %%); 18 dB %.0f Hz (0)\n", none, some, three);
    CHECK (none > 45.0 && none < 57.0 && some > 450.0 && some < 520.0 && three > 135.0 && three < 152.0);
    // Moving Resonance asks the host (from its main thread) to read the texts again.
    a.plugin->on_main_thread (a.plugin); // what the host does after the setups above asked
    const int callbacksBefore = callbacks, textBefore = textRescans;
    std::vector<float> l, r;
    a.render (128, 128, l, r, stopped, [&] (uint64_t at, uint32_t, Events& e) { if (at == 0) e.param (0, a.id ("Resonance"), 0.3); });
    CHECK (callbacks > callbacksBefore);
    a.plugin->on_main_thread (a.plugin);
    CHECK (textRescans == textBefore + 1);
}

// Melodee's screen: the page draws, answers the wheel, Push and Minus / Plus, names K1-K3, sends what it changes to
// the host and the engine. Its pictures go to OUT_FOLDER/screen-*.png for a look.
void testScreen (const std::string& folder)
{
    Instance a;
    const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
    CHECK (screen != nullptr);
    if (screen == nullptr)
        return;
    std::vector<uint32_t> pixels (MELODEE_SCREEN_WIDTH * MELODEE_SCREEN_PAGE_HEIGHT, 0);
    melodee_screen_frame_t frame {};
    frame.pixels = pixels.data();
    frame.width = MELODEE_SCREEN_WIDTH, frame.height = MELODEE_SCREEN_PAGE_HEIGHT, frame.stride = MELODEE_SCREEN_WIDTH;
    frame.area = MELODEE_SCREEN_PAGE;
    frame.colour = 0x00c8f031u;
    for (int k = 0; k < 3; ++k)
        frame.pots[k] = -1, frame.pots_live[k] = 1;
    uint64_t now = 1000;
    auto paint = [&] (bool whole = false) { frame.redraw_all = whole ? 1u : 0u, frame.time_ms = now; return screen->draw (a.plugin, &frame); };
    auto shot = [&] (const char* name) { paint (true); CHECK (writePng ((folder + "/screen-" + name + ".png").c_str(), pixels.data(), 320, 218, 320, 2)); };
    auto in = [&] (uint32_t kind, int value, bool shift = false) { melodee_screen_input_t e { kind, value, shift ? 1u : 0u }; return screen->input (a.plugin, &e); };
    auto knobs = [&] () { std::vector<uint32_t> ids (3); screen->controls (a.plugin, ids.data()); return ids; };
    double beats = 0.0;
    auto play = [&] (uint32_t frames, bool playing, OutEvents* out = nullptr) {
        std::vector<float> l, r;
        const double from = beats;
        a.render (frames, 128, l, r, [&] (uint64_t at) { return playing ? playingFrom (from, 120.0, 48000.0, at) : Transport { false, 120.0, 0.0 }; }, {}, out);
        if (playing)
            beats += frames / 24000.0;
        now += frames * 1000 / 48000;
        return l;
    };

    CHECK (paint (true));
    CHECK (! paint());
    // A value moved from outside the page (a pot, automation, a preset) asks for a paint.
    int before = paints;
    a.setup ({ { "Cutoff", 0.3 } });
    CHECK (paints > before);
    before = paints;
    CHECK (a.loadPreset ("acid-line"));
    CHECK (paints > before);
    CHECK (a.loadPreset ("default"));
    // PATTERN: K1-K3 are Cutoff, Resonance, Env Mod. In Seed Mode Random, Push (Regen) brings a new seed.
    CHECK ((knobs() == std::vector<clap_id> { a.id ("Cutoff"), a.id ("Resonance"), a.id ("Env Mod") }));
    // It asks the host to run the plug-in; a press's age is counted in RENDERED frames, so one queued while the
    // host slept the plug-in (no frames rendered in between) still acts on waking. A press kept waiting over
    // half a second of AUDIO is dropped, not acted on late.
    a.setup ({ { "Seed Mode", 0.0 } });
    play (128, false);
    const double seedBefore = a.value ("Seed");
    const int processBefore = processRequests;
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    CHECK (processRequests > processBefore);
    // Sleeping in wall time renders no frames: the press is still fresh and fires at the next block.
    std::this_thread::sleep_for (std::chrono::milliseconds (600));
    play (128, false);
    CHECK (a.value ("Seed") != seedBefore);
    // Fresh again for the same check below: another press plays at once.
    const double seedAfterWake = a.value ("Seed");
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    play (128, false);
    CHECK (a.value ("Seed") != seedAfterWake);
    // The wheel dials the seed and locks it; the host hears both after the next block.
    const double seed = a.value ("Seed");
    const int flushesBefore = flushes, rescansBefore = rescans;
    CHECK (in (MELODEE_SCREEN_WHEEL, 3));
    CHECK (flushes > flushesBefore);
    CHECK (rescans > rescansBefore); // the host reads the values again at once, run or not
    CHECK (a.value ("Seed") == std::fmod (seed + 3.0, 65536.0) && a.value ("Seed Mode") == 1.0);
    OutEvents told;
    play (128, false, &told);
    CHECK (std::any_of (told.values.begin(), told.values.end(), [&] (auto& v) { return v.first == a.id ("Seed"); }));
    CHECK (std::any_of (told.values.begin(), told.values.end(), [&] (auto& v) { return v.first == a.id ("Seed Mode") && v.second == 1.0; }));
    // Playing: the page asks to be painted as the steps go by.
    a.setup ({ { "Seed", 0x5a17 }, { "Density", 5 }, { "Scale", 6 } });
    const int paintsBefore = paints;
    play (48000 * 2 + 3000, true);
    CHECK (paints > paintsBefore + 8);
    frame.playing = 1;
    const int paintsAsked = paints;
    CHECK (paint (true));
    CHECK (paints > paintsAsked); // a step lighting: the paint asks for the next one itself
    shot ("pattern");
    frame.shift = 1;
    shot ("pattern-shift");
    frame.shift = 0;
    // VOICE: Plus; K1-K3 follow the cursor; the filter's response beside.
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    CHECK ((knobs() == std::vector<uint32_t> { a.id ("Cutoff"), a.id ("Resonance"), a.id ("Env Mod") }));
    CHECK (in (MELODEE_SCREEN_WHEEL, 5));
    CHECK (knobs()[0] == a.id ("Accent Decay"));
    CHECK (in (MELODEE_SCREEN_WHEEL, 2));
    CHECK ((knobs() == std::vector<uint32_t> { a.id ("Tuning"), a.id ("Volume"), a.id ("Cutoff LFO Amt") }));
    CHECK (in (MELODEE_SCREEN_WHEEL, 2));
    CHECK ((knobs() == std::vector<uint32_t> { a.id ("Cutoff LFO Amt"), a.id ("Cutoff LFO Speed"), a.id ("Cutoff LFO Shape") }));
    shot ("voice");
    // TONE opens on Slide, with 303 Time beside it.
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    CHECK ((knobs() == std::vector<uint32_t> { a.id ("Slide"), a.id ("Slide Time"), a.id ("Filter") }));
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    CHECK (in (MELODEE_SCREEN_WHEEL, 1));
    CHECK (a.value ("Slide") == a.valueOf ("Slide", "303"));
    CHECK (in (MELODEE_SCREEN_WHEEL, -1));
    CHECK (a.value ("Slide") == a.valueOf ("Slide", "TB-3PO"));
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    CHECK (in (MELODEE_SCREEN_WHEEL, 2));
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    CHECK (in (MELODEE_SCREEN_WHEEL, 1));
    CHECK (a.value ("Filter") == a.valueOf ("Filter", "Twin Peak"));
    shot ("tone-twin-peak");
    CHECK (in (MELODEE_SCREEN_WHEEL, 1));
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    shot ("tone-18db");
    CHECK (in (MELODEE_SCREEN_WHEEL, 3));
    CHECK ((knobs() == std::vector<uint32_t> { a.id ("Pitch LFO Amount"), a.id ("Pitch LFO Speed"), a.id ("Pitch LFO Shape") }));
    shot ("tone-lfo");
    // TB-3PO: Regen is a button: no pot; Push presses it.
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    CHECK (in (MELODEE_SCREEN_WHEEL, 3));
    CHECK (knobs()[0] == MELODEE_SCREEN_NO_CONTROL);
    shot ("tb-3po");
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    shot ("clock");
}

Transport stoppedTransport (uint64_t) { return { false, 120.0, 0.0 }; }

// STEP EDIT: MUTE turns the step in hand off and on, ERASE leaves a plain rest; on other pages both are the host's.
void testPageKeys()
{
    { Instance without; CHECK (pageKeys == 0); }
    mpcHost = true;
    {
        Instance a;
        const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, SAMPLE_SCREEN_CLAP));
        CHECK (screen != nullptr && screen == a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
        const auto in = [&] (uint32_t kind, int value) { const melodee_screen_input_t e { kind, value, 0 }; return screen->input (a.plugin, &e); };
        std::vector<uint32_t> pixels (MELODEE_SCREEN_WIDTH * MELODEE_SCREEN_PAGE_HEIGHT, 0);
        melodee_screen_frame_t frame {};
        frame.pixels = pixels.data(), frame.redraw_all = 1;
        frame.width = frame.stride = MELODEE_SCREEN_WIDTH, frame.height = MELODEE_SCREEN_PAGE_HEIGHT;
        constexpr clap_id step = 0x1600 + 4 * 2; // step 3: pitch, gate, accent, slide
        const auto read = [&] (int lane) { double v = -1.0; CHECK (a.params->get_value (a.plugin, step + lane, &v)); return v; };
        a.setup ({ { "Seed Mode", 0 }, { "Seed", 0x1234 }, { "Steps", 16 }, { "Density", 7 } });
        CHECK (screen->draw (a.plugin, &frame) && pageKeys == 0 && ! in (SAMPLE_SCREEN_ERASE, 0) && ! in (SAMPLE_SCREEN_MUTE, 0));
        CHECK (in (SAMPLE_SCREEN_STEP, -1) && pageKeys == (SAMPLE_SCREEN_KEY_MUTE | SAMPLE_SCREEN_KEY_ERASE));
        CHECK (in (SAMPLE_SCREEN_WHEEL, 2));
        const double gate = read (1);
        CHECK (in (SAMPLE_SCREEN_MUTE, 0) && read (1) == 1.0 - gate && a.value ("Seed Mode") == 1.0);
        CHECK (in (SAMPLE_SCREEN_MUTE, 0) && read (1) == gate);
        Events turns;
        for (int lane = 0; lane < 4; ++lane) turns.param (0, step + lane, lane ? 1.0 : 5.0);
        a.params->flush (a.plugin, &turns.in, nullptr);
        CHECK (read (0) == 5.0 && read (1) == 1.0 && read (2) == 1.0 && read (3) == 1.0);
        CHECK (in (SAMPLE_SCREEN_ERASE, 0));
        CHECK (read (0) == 0.0 && read (1) == 0.0 && read (2) == 0.0 && read (3) == 0.0);
        CHECK (in (SAMPLE_SCREEN_STEP, 1) && pageKeys == 0);
    }
    mpcHost = false, pageKeys = 0;
}

// A mutated pattern (Seed Mode: Random, Mutate) is no seed's own. Its first step edit keeps the rest of what plays:
// at once, after Play makes the pattern again, and in a saved project; pads and pots go on from the same notes.
void testMutatedEdit (bool sp16)
{
    constexpr clap_id base = 0x1600;
    mpcHost = ! sp16;
    using Steps = std::vector<std::string>;
    auto readings = [] (Instance& a) {
        Steps rows;
        for (clap_id id = base; id < base + 32 * 4; id += 4)
        {
            char note[32] {};
            double v[4] {}, parsed = 0;
            for (int lane = 0; lane < 4; ++lane) CHECK (a.params->get_value (a.plugin, id + lane, &v[lane]));
            CHECK (a.params->value_to_text (a.plugin, id, v[0], note, sizeof (note)));
            CHECK (a.params->text_to_value (a.plugin, id, note, &parsed) && parsed == v[0]);
            rows.push_back (std::string (note) + (v[1] ? " on" : " off") + (v[2] ? " accent" : "") + (v[3] ? " slide" : ""));
        }
        return rows;
    };
    // How many of the other steps differ, and whether step s does.
    auto others = [] (const Steps& x, const Steps& y, int s) { int n = 0; for (int i = 0; i < 32; ++i) n += i != s && x[(size_t) i] != y[(size_t) i]; return n; };
    std::vector<float> l, r;
    auto play = [&] (Instance& a, double beats) {
        a.render ((uint32_t) (beats * 24000), 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
        a.plugin->on_main_thread (a.plugin);
    };
    auto stop = [&] (Instance& a) { a.render (128, 128, l, r, stoppedTransport); a.plugin->on_main_thread (a.plugin); };
    auto load = [] (Instance& a, const std::vector<uint8_t>& data) {
        struct Reader { const std::vector<uint8_t>& bytes; size_t pos; } reader { data, 0 };
        clap_istream in { &reader, [] (const clap_istream* s, void* to, uint64_t n) -> int64_t {
            auto& r = *static_cast<Reader*> (s->ctx);
            const size_t k = std::min<size_t> (n, r.bytes.size() - r.pos);
            std::memcpy (to, r.bytes.data() + r.pos, k);
            r.pos += k;
            return (int64_t) k;
        } };
        CHECK (a.state->load (a.plugin, &in));
    };
    enum Kind { gate, pitch, accent, erase, kinds };
    int mixed = 0;
    for (int trial = 0; trial < 24; ++trial)
    {
        const Kind kind = Kind (trial % kinds);
        const bool playing = (trial / kinds) % 2 != 0, saveFirst = trial / (2 * kinds) == 0;
        Instance a;
        const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
        const auto* panel = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
        CHECK (sp16 ? panel != nullptr : screen != nullptr);
        std::vector<uint32_t> pixels (size_t (SIXTEEN_SCREEN_DEFAULT_WIDTH) * SIXTEEN_SCREEN_DEFAULT_HEIGHT);
        melodee_screen_frame_t frame {};
        frame.pixels = pixels.data(), frame.redraw_all = 1;
        frame.width = frame.stride = MELODEE_SCREEN_WIDTH, frame.height = MELODEE_SCREEN_PAGE_HEIGHT;
        auto in = [&] (uint32_t key, int value) { const melodee_screen_input_t e { key, value, 0 }; CHECK (screen->input (a.plugin, &e)); };
        int s = (trial * 7) % 32;
        clap_id id = base + 4 * (clap_id) s;
        auto value = [&] (int lane) { double v = 0; CHECK (a.params->get_value (a.plugin, id + (clap_id) lane, &v)); return v; };
        auto turn = [&] (int lane, double v) {
            Events e;
            OutEvents out;
            e.param (0, id + (clap_id) lane, v);
            a.params->flush (a.plugin, &e.in, &out.out);
            a.plugin->on_main_thread (a.plugin);
        };
        a.setup ({ { "Seed Mode", 0 }, { "Mutate", 0.3 }, { "Steps", 32 }, { "Density", 3 } });
        if (! sp16) CHECK (screen->draw (a.plugin, &frame));
        for (int k = 0; k < 4; ++k) stop (a), play (a, 1.0);
        if (! playing) stop (a);
        const Steps before = readings (a);
        // What the seed's own pattern is: a mutated one differs from it (Mutate 30 %: about two steps of three).
        Instance own;
        own.setup ({ { "Seed Mode", 1 }, { "Seed", a.value ("Seed") }, { "Steps", 32 }, { "Density", 3 } });
        mixed += others (before, readings (own), -1) > 8;

        for (; kind == Kind::erase && value (1) == 0; id = base + 4 * (clap_id) s) s = (s + 1) % 32; // a step that plays
        const double semitones = value (0);
        turn (0, semitones), turn (1, value (1)); // the values it has: no edit
        CHECK (a.value ("Seed Mode") == 0.0 && readings (a) == before);
        int edited = s;
        if (kind == Kind::pitch)
            turn (0, semitones + 1);
        else if (kind == Kind::accent)
            turn (2, 1 - value (2));
        else if (sp16)
        {
            // The panel: a tap in Pattern's gate lane, a drag in its pitch lane, or Perform's pitch edit under SELECT.
            sixteen_screen_surface_t surface {};
            surface.struct_size = sizeof (surface), surface.version = SIXTEEN_SCREEN_VERSION;
            surface.width = surface.stride = SIXTEEN_SCREEN_DEFAULT_WIDTH, surface.height = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
            surface.pixels = pixels.data();
            sixteen_screen_rect_t rects[4] {};
            panel->on_open (a.plugin, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT);
            panel->render (a.plugin, &surface, true, rects, 4);
            auto touch = [&] (int32_t phase, int x, int y) { CHECK (panel->touch (a.plugin, phase, x, y)); };
            edited = s % 16;
            const int x = 86 + edited * 693 / 16 + edited / 4 * 5, y = kind == Kind::gate ? 188 : 150;
            if (kind == Kind::erase && playing)
            {
                edited = 0;
                touch (SIXTEEN_TOUCH_DOWN, 339, 264);
                panel->touch (a.plugin, SIXTEEN_TOUCH_UP, 339, 264);
                panel->render (a.plugin, &surface, false, rects, 4);
                CHECK (panel->selector_push (a.plugin) && panel->selector_turn (a.plugin, 2));
            }
            else
            {
                touch (SIXTEEN_TOUCH_DOWN, x, y);
                if (kind == Kind::erase) touch (SIXTEEN_TOUCH_MOVE, x, y - 14);
                touch (SIXTEEN_TOUCH_UP, x, kind == Kind::erase ? y - 14 : y);
            }
        }
        else
        {
            in (SAMPLE_SCREEN_STEP, -1);
            in (SAMPLE_SCREEN_WHEEL, s);
            in (kind == Kind::gate ? SAMPLE_SCREEN_PUSH : SAMPLE_SCREEN_ERASE, 0);
        }
        const auto saved = writeState (a);
        const Steps after = readings (a);
        CHECK (others (before, after, edited) == 0 && a.value ("Seed Mode") == 1.0);
        if (kind == Kind::pitch) CHECK (value (0) == semitones + 1);
        if (sp16 || kind != Kind::erase) CHECK (before[(size_t) edited] != after[(size_t) edited]);
        if (! sp16 && ! playing)
        {
            // STEP EDIT shows the same before a block has run and after.
            CHECK (screen->draw (a.plugin, &frame));
            const auto shown = pixels;
            stop (a);
            CHECK (screen->draw (a.plugin, &frame) && pixels == shown);
        }
        if (saveFirst && ! playing)
        {
            load (a, saved); // back into the plug-in that made it, over the mix it may still hold
            CHECK (readings (a) == after);
        }
        stop (a);
        CHECK (readings (a) == after);
        if (kind == Kind::pitch)
        {
            turn (0, value (0) + 1); // the pot turned on
            CHECK (value (0) == semitones + 2 && others (after, readings (a), s) == 0);
            turn (0, value (0) - 1);
        }
        play (a, 1.0);
        CHECK (readings (a) == after);
        Instance opened;
        load (opened, saved);
        CHECK (readings (opened) == after);
        play (opened, 1.0);
        CHECK (readings (opened) == after);
        // Back in Random, Mutate goes on from the edited pattern: a step or two of it change, in the saved project too.
        for (Instance* one : { &a, &opened })
        {
            stop (*one);
            one->setup ({ { "Seed Mode", 0 }, { "Mutate", 0.05 } });
            CHECK (readings (*one) == after);
            play (*one, 1.0);
            const int moved = others (after, readings (*one), -1);
            CHECK (moved <= 8);
            if (moved > 8) std::printf ("  Mutate 5 %% after an edit: %d of 32 steps changed\n", moved);
        }
        // The project loaded over a mix of the same seed: the pads and the page have its steps, and Mutate goes on from them.
        Instance over;
        over.setup ({ { "Seed Mode", 0 }, { "Mutate", 0.3 }, { "Steps", 32 }, { "Density", 3 } });
        for (int k = 0; k < 4; ++k) stop (over), play (over, 1.0);
        stop (over);
        const auto held = writeState (over); // its seed, no step edited
        Instance locked;
        load (locked, held);
        locked.setup ({ { "Seed Mode", 1 } });
        for (clap_id k = 0; k < 32; k += 5)
        {
            Events e;
            OutEvents out;
            e.param (0, base + 4 * k, 3.0), e.param (0, base + 4 * k + 2, 1.0);
            locked.params->flush (locked.plugin, &e.in, &out.out);
        }
        locked.plugin->on_main_thread (locked.plugin);
        const auto project = writeState (locked);
        Instance alone;
        load (alone, project), load (over, project);
        stop (alone), stop (over);
        const Steps its = readings (alone);
        CHECK (readings (over) == its);
        const int16_t pad = (int16_t) (36 + trial % 16);
        auto strike = [&] (Instance& one) {
            one.plugin->reset (one.plugin);
            one.render (4800, 128, l, r, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) { if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, pad, 1.0); });
            return l;
        };
        CHECK (strike (over) == strike (alone));
        over.setup ({ { "Seed Mode", 0 }, { "Mutate", 0.05 } });
        const Steps loaded = readings (over); // on SP-16 the key held transposes them
        play (over, 1.0);
        CHECK (others (loaded, readings (over), -1) <= 8);
    }
    CHECK (mixed >= 20);
    mpcHost = false, pageKeys = 0;

    // The sequencer alone, in every scale: what the edits play is the mix, a pitch between two semitones of the seed's
    // to the nearest; and the same once a locked reset makes the pattern again.
    bool pitches = true, flags = true, again = true;
    for (int scale = 0; scale < slink::scaleCount; ++scale)
    {
        slink::sp16::SeedEdits bank;
        CHECK (bank.prepare ({}, 0));
        slink::Tb3po t;
        t.start (1);
        t.useStepEdits (bank);
        t.setScale (scale);
        t.setSteps (32);
        t.setSeed ((uint16_t) (scale * 311 + 5));
        t.regenerate();
        t.reset ((uint32_t) scale * 7919 + 11, 0.4f);
        CHECK (t.mutated() != 0 && ! bank.kept (t.mutated()));
        const slink::Tb3po mix = t;
        uint16_t cells[32];
        int16_t own[32];
        t.asEdits (cells, own);
        bank.keep (t.mutated(), t.playingSeed(), cells);
        CHECK (bank.kept (t.mutated()));
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 0) t.refreshStepEdits();
            else t.setLocked (true), t.reset (0, 0.4f);
            CHECK (t.mutated() == 0);
            for (int s = 0; s < 32; ++s)
            {
                const int off = std::abs (t.pitchOfStep (s) - mix.pitchOfStep (s));
                (pass ? again : pitches) &= off <= 64;
                flags &= t.gated (s) == mix.gated (s) && t.accented (s) == mix.accented (s) && t.slid (s) == mix.slid (s);
            }
        }
    }
    CHECK (pitches && flags && again);

    // Reset after reset with edits between: each step is the one that played or the new seed's own with that seed's edits,
    // and saving such a mix changes nothing.
    bool keeps = true, takes = true, saves = true;
    for (uint32_t trial = 0; trial < 200; ++trial)
    {
        slink::sp16::SeedEdits bank;
        CHECK (bank.prepare ({}, 0));
        slink::Tb3po t;
        t.start (trial + 1);
        t.useStepEdits (bank);
        t.setScale (6); // Aeolian: whole semitones, so an edit moves no pitch
        t.setSteps (32);
        t.regenerate();
        auto same = [] (const slink::Tb3po& x, const slink::Tb3po& y, int s) {
            return x.pitchOfStep (s) == y.pitchOfStep (s) && x.gated (s) == y.gated (s) && x.accented (s) == y.accented (s) && x.slid (s) == y.slid (s);
        };
        for (uint32_t k = 0; k < 6; ++k)
        {
            const uint32_t entropy = trial * 1000 + k * 77 + 5;
            const float mutate = k % 2 ? 0.05f : 0.3f;
            slink::Tb3po next = t;
            next.reset (entropy, mutate);
            const uint16_t seed = next.playingSeed();
            for (int s = (int) k; k != 3 && s < 32; s += 3) // edits the next seed already has (k == 3: the mix goes on)
                bank.set (seed, s, slink::sp16::StepLane::gate, s & 1), bank.set (seed, s, slink::sp16::StepLane::pitch, s % 5);
            t.refreshStepEdits();
            const slink::Tb3po before = t;
            t.reset (entropy, mutate);
            slink::Tb3po own = t;
            own.regenerate();
            slink::TeensyRandom pick;
            pick.randomSeed (seed + 5u);
            for (int s = 0; s < 32; ++s)
                if (pick.between (0, 1000) >= (int) std::lround (mutate * 1000.0f)) keeps &= same (t, before, s);
                else takes &= same (t, own, s);
            const slink::Tb3po mix = t;
            uint16_t cells[32];
            int16_t pitches32[32];
            t.asEdits (cells, pitches32);
            if (k == 2) continue; // two resets running with no edit between
            bank.keep (t.mutated(), seed, cells);
            t.refreshStepEdits();
            CHECK (t.mutated() == 0);
            for (int s = 0; s < 32; ++s) saves &= same (t, mix, s);
        }
    }
    CHECK (keeps);
    CHECK (takes);
    CHECK (saves);
}

// A step edit from the host after Density was turned while stopped counts from the pattern that waits to play (the page and
// the pads have it already): each switch turned is taken, and the value it has is no edit.
void testEditWhileWaiting()
{
    int ignored = 0, made = 0, tried = 0;
    for (int seed = 0; seed < 6; ++seed)
        for (clap_id k = 1; k < 128; k += 5)
        {
            if (k % 4 == 0) continue; // pitch
            Instance a;
            std::vector<float> l, r;
            const clap_id id = 0x1600 + k;
            auto value = [&] { double v = 0; CHECK (a.params->get_value (a.plugin, id, &v)); return v; };
            auto stop = [&] (double v = -1) {
                a.render (128, 128, l, r, stoppedTransport, [&] (uint64_t, uint32_t, Events& e) { if (v >= 0) e.param (0, id, v); });
                a.plugin->on_main_thread (a.plugin);
            };
            a.setup ({ { "Seed Mode", 1 }, { "Seed", 1000 + seed * 37 }, { "Steps", 32 }, { "Density", 2 } });
            a.render (24000, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); });
            stop();
            a.setup ({ { "Density", 6 }, { "Seed Mode", 0 } });
            stop();
            const double was = value();
            const bool turned = tried++ % 2 == 0;
            stop (turned ? 1 - was : was);
            stop();
            if (turned) ignored += value() == was;
            else made += a.value ("Seed Mode") != 0.0; // an edit locks the seed
        }
    CHECK (ignored == 0);
    CHECK (made == 0);
    if (ignored || made) std::printf ("  Density turned while stopped, then a step switch: %d of %d ignored, %d edits of nothing\n", ignored, tried / 2, made);

    // Over a mix, that edit ends the mix: Density or Scale turned back, it still shows, and the next edit leaves it alone.
    int hidden = 0, lost = 0;
    std::vector<float> l, r;
    for (int trial = 0; trial < 60; ++trial)
    {
        Instance a;
        auto stop = [&] { a.render (128, 128, l, r, stoppedTransport); a.plugin->on_main_thread (a.plugin); };
        auto play = [&] { a.render (6000, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }); stop(); };
        auto gate = [&] (int s) { double v = 0; CHECK (a.params->get_value (a.plugin, 0x1601 + 4 * (clap_id) s, &v)); return v; };
        auto turn = [&] (int s) { a.render (128, 128, l, r, stoppedTransport, [&, v = 1 - gate (s)] (uint64_t, uint32_t, Events& e) { e.param (0, 0x1601 + 4 * (clap_id) s, v); }); stop(); };
        a.setup ({ { "Seed Mode", 0 }, { "Mutate", 0.3 }, { "Steps", 32 }, { "Density", 3 }, { "Scale", 6 } });
        for (int k = 0; k < 4; ++k) play();
        const char* turned = trial % 2 ? "Scale" : "Density";
        a.setup ({ { turned, trial % 2 ? 0 : 6 } }), stop();
        const int first = trial % 32;
        const double want = 1 - gate (first);
        turn (first);
        a.setup ({ { turned, trial % 2 ? 6 : 3 } }), stop();
        hidden += gate (first) != want;
        turn ((first + 7) % 32), play();
        lost += gate (first) != want;
    }
    CHECK (hidden == 0);
    CHECK (lost == 0);
    if (hidden || lost) std::printf ("  a step edited between two turns of Density or Scale over a mix: %d of 60 hidden, %d lost\n", hidden, lost);

    // A project just loaded waits so too: the values its steps have, sent back before a block has run, are no edits.
    Instance from;
    from.setup ({ { "Seed Mode", 0 }, { "Seed", 777 }, { "Steps", 32 } });
    const auto project = writeState (from);
    int locks = 0;
    for (clap_id k = 1; k < 128; k += 5)
    {
        if (k % 4 == 0) continue;
        struct Reader { const std::vector<uint8_t>& bytes; size_t pos; } reader { project, 0 };
        clap_istream in { &reader, [] (const clap_istream* s, void* to, uint64_t n) -> int64_t {
            auto& data = *static_cast<Reader*> (s->ctx);
            const size_t size = std::min<size_t> (n, data.bytes.size() - data.pos);
            std::memcpy (to, data.bytes.data() + data.pos, size);
            data.pos += size;
            return (int64_t) size;
        } };
        Instance a;
        CHECK (a.state->load (a.plugin, &in));
        double v = 0;
        CHECK (a.params->get_value (a.plugin, 0x1600 + k, &v));
        Events e;
        OutEvents out;
        e.param (0, 0x1600 + k, v);
        a.params->flush (a.plugin, &e.in, &out.out);
        a.plugin->on_main_thread (a.plugin);
        locks += a.value ("Seed Mode") != 0.0;
    }
    CHECK (locks == 0);
}

// Long random songs of all a player does to the pattern, each step held after every move against a plain model of it
// (pattern_model.h). A step is edited by its parameter, in a flush and in a block, and on the page: STEP EDIT on the MPC,
// the Pattern panel on SP-16.
struct SongPlayer final : pattern_model::Player
{
    static constexpr clap_id base = 0x1600;
    static constexpr double bpm = 480.0;
    static constexpr uint32_t step = 1500; // frames
    const bool sp16;
    std::unique_ptr<Instance> a;
    const melodee_screen_t* screen = nullptr;
    const sixteen_plugin_screen_t* panel = nullptr;
    std::vector<uint32_t> pixels = std::vector<uint32_t> (size_t (SIXTEEN_SCREEN_DEFAULT_WIDTH) * SIXTEEN_SCREEN_DEFAULT_HEIGHT);
    std::vector<float> l, r;
    bool playing = false;
    uint64_t place = 0;

    explicit SongPlayer (bool sp16Edition) : sp16 (sp16Edition) {}
    void open() override
    {
        a = std::make_unique<Instance>();
        playing = false;
        screen = static_cast<const melodee_screen_t*> (a->plugin->get_extension (a->plugin, MELODEE_SCREEN_CLAP));
        panel = static_cast<const sixteen_plugin_screen_t*> (a->plugin->get_extension (a->plugin, SIXTEEN_EXT_SCREEN));
        CHECK (sp16 ? panel != nullptr : screen != nullptr);
        if (sp16) panel->on_open (a->plugin, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT);
        else key (SAMPLE_SCREEN_STEP, -1);
    }
    void render (uint32_t frames, const std::function<void (uint64_t, uint32_t, Events&)>& events = {})
    {
        a->render (frames, 128, l, r, [this] (uint64_t at) { return playing ? playingFrom (0.0, bpm, rate48, place + at) : stoppedTransport (at); }, events);
        place += frames;
        a->plugin->on_main_thread (a->plugin);
    }
    void run (bool on, int steps) override
    {
        if (on && ! playing) place = 0;
        playing = on;
        render (steps > 0 ? (uint32_t) steps * step : 128);
    }
    void send (clap_id id, double value, bool inBlock)
    {
        if (inBlock) return render (128, [&] (uint64_t, uint32_t, Events& e) { e.param (37, id, value); });
        Events e;
        OutEvents out;
        e.param (0, id, value);
        a->params->flush (a->plugin, &e.in, &out.out);
        a->plugin->on_main_thread (a->plugin);
    }
    void set (const char* name, double value) override { send (a->id (name), value, false); }
    double value (const char* name) override { return a->value (name); }

    void key (uint32_t kind, int amount, bool shift = false)
    {
        const melodee_screen_input_t e { kind, amount, shift };
        screen->input (a->plugin, &e);
    }
    void edit (pattern_model::Model& model, int s, pattern_model::Lane lane, int value, unsigned way) override
    {
        const int was = model.read (s).value[lane];
        const bool page = way >= 2 && s < model.steps && value != was;
        if (page && ! sp16)
        {
            key (SAMPLE_SCREEN_WHEEL, -32), key (SAMPLE_SCREEN_WHEEL, s);
            if (lane == pattern_model::pitch) key (SAMPLE_SCREEN_WHEEL, value - was, true);
            else if (lane == pattern_model::gate) key (SAMPLE_SCREEN_PUSH, 0);
            else // accent and slide have knobs, which are the parameters; ERASE takes both off, the gate and the pitch too
            {
                key (SAMPLE_SCREEN_ERASE, 0);
                for (auto each : { pattern_model::pitch, pattern_model::gate, pattern_model::accent, pattern_model::slide }) model.edit (s, each, 0);
                return;
            }
        }
        else if (page && model.steps == 32 && s < 16 && lane <= pattern_model::gate)
        {
            sixteen_screen_surface_t surface {};
            surface.struct_size = sizeof (surface), surface.version = SIXTEEN_SCREEN_VERSION;
            surface.width = surface.stride = SIXTEEN_SCREEN_DEFAULT_WIDTH, surface.height = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
            surface.pixels = pixels.data();
            sixteen_screen_rect_t rects[4] {};
            panel->render (a->plugin, &surface, true, rects, 4);
            const int x = 86 + s * 693 / 16 + s / 4 * 5, y = lane == pattern_model::gate ? 188 : 150;
            const int to = lane == pattern_model::gate ? y : y - 7 * (value - was);
            panel->touch (a->plugin, SIXTEEN_TOUCH_DOWN, x, y);
            if (to != y) panel->touch (a->plugin, SIXTEEN_TOUCH_MOVE, x, to);
            panel->touch (a->plugin, SIXTEEN_TOUCH_UP, x, to);
        }
        else
            send (base + 4 * (clap_id) s + (clap_id) lane, value, way == 1);
        model.edit (s, lane, value);
    }
    std::vector<uint8_t> save() override { return writeState (*a); }
    void load (const std::vector<uint8_t>& data) override
    {
        struct Reader { const std::vector<uint8_t>& bytes; size_t pos; } reader { data, 0 };
        clap_istream in { &reader, [] (const clap_istream* s, void* to, uint64_t n) -> int64_t {
            auto& from = *static_cast<Reader*> (s->ctx);
            const size_t k = std::min<size_t> (n, from.bytes.size() - from.pos);
            std::memcpy (to, from.bytes.data() + from.pos, k);
            from.pos += k;
            return (int64_t) k;
        } };
        CHECK (a->state->load (a->plugin, &in));
        a->plugin->on_main_thread (a->plugin);
    }
    bool reads (int s, const pattern_model::Reading& wanted, bool settled) override
    {
        const clap_id id = base + 4 * (clap_id) s;
        bool same = true;
        double v = 0;
        for (clap_id lane = 0; lane < 4; ++lane)
            same &= a->params->get_value (a->plugin, id + lane, &v) && (int) v == wanted.value[lane];
        char note[32] {}, name[32] {};
        a->params->value_to_text (a->plugin, id, wanted.value[pattern_model::pitch], note, sizeof (note));
        slink::sp16::formatStepNote (wanted.savedPitch, name, sizeof (name));
        return same && (! settled || std::strcmp (note, name) == 0);
    }
    // The step struck here (its pad on SP-16, SHIFT + PUSH on the MPC's page, which reaches all 32), and in an instance
    // this project is opened in: the same sound to the bit.
    bool plays (int s) override
    {
        SongPlayer opened (sp16);
        opened.open(), opened.load (save());
        opened.render (128);
        auto strike = [&] (SongPlayer& one) {
            one.a->plugin->reset (one.a->plugin);
            if (! sp16) one.key (SAMPLE_SCREEN_WHEEL, -32), one.key (SAMPLE_SCREEN_WHEEL, s), one.key (SAMPLE_SCREEN_PUSH, 0, true);
            one.render (2400, [&] (uint64_t at, uint32_t, Events& e) { if (sp16 && at == 0) e.note (0, CLAP_EVENT_NOTE_ON, (int16_t) (60 + s), 1.0); });
            one.a->plugin->reset (one.a->plugin); // the key is let go
            return one.l;
        };
        const auto here = strike (*this);
        return here == strike (opened) && std::any_of (here.begin(), here.end(), [] (float x) { return std::fabs (x) > 1e-3f; });
    }
};

void testPatternSongs (bool sp16)
{
    mpcHost = ! sp16;
    SongPlayer player (sp16);
    const auto songs = pattern_model::playSongs (player, 200, 100);
    player.a.reset();
    mpcHost = false, pageKeys = 0;
    CHECK (songs.wrong == 0);
    if (songs.wrong) std::printf ("  %d of %d songs came to a wrong pattern\n", songs.wrong, songs.songs);
    // What the songs are for did happen: a mix edited, one under an edit made while Density or Scale waited, one back with
    // them turned back, one a waiting pattern was mutated over, projects opened, one set back to its seed's own.
    CHECK (songs.mixes >= 400 && songs.mixesEdited >= 100 && songs.editsOverMix >= 40 && songs.mixesBack >= 15 && songs.waitingMutated >= 20 && songs.loads >= 500);
    CHECK (songs.mixesUndone >= 1);
}

// An edit ends a mix even where it leaves the seed's saved edits as they were: a mix with one step's pitch of its own, set
// back to the seed's; and a step turned and turned back, no block between, while Density waits over a mix.
void testEditBackToSeed (bool sp16)
{
    mpcHost = ! sp16;
    SongPlayer player (sp16);
    int met = 0, stays = 0, back = 0;
    auto start = [&] (double mutate) {
        player.set ("Seed Mode", 0), player.set ("Mutate", mutate), player.set ("Density", 3);
        player.run (false, 0), player.run (true, 1), player.run (false, 0);
    };
    auto pitch = [&] (int s) { double v = 0; CHECK (player.a->params->get_value (player.a->plugin, SongPlayer::base + 4 * (clap_id) s, &v)); return (int) v; };
    player.open();
    player.set ("Steps", 32), player.set ("Scale", 6);
    for (int trial = 0; trial < 1500 && met < 12; ++trial)
    {
        start (0.96);
        slink::Tb3po own;
        own.start (1);
        own.setScale (6), own.setDensity (3 + 7), own.setSeed ((uint16_t) player.value ("Seed"));
        own.regenerate();
        int moved = 0, at = 0, others = 0;
        for (int s = 0; s < 32; ++s)
        {
            if (pitch (s) != 0) ++moved, at = s;
            const bool made[] { own.gated (s), own.accented (s), own.slid (s) };
            for (clap_id lane = 1; lane < 4; ++lane)
            {
                double v = 0;
                CHECK (player.a->params->get_value (player.a->plugin, SongPlayer::base + 4 * (clap_id) s + lane, &v));
                others += (v != 0) != made[lane - 1];
            }
        }
        if (moved != 1 || others != 0) continue;
        player.send (SongPlayer::base + 4 * (clap_id) at, 0, met++ % 2 != 0);
        player.run (false, 0);
        stays += ! player.plays (at);
    }
    CHECK (met == 12);
    CHECK (stays == 0);
    if (stays) std::printf ("  a mix's one pitch set back to the seed's: %d of %d play the mix's on\n", stays, met);
    for (int s = 0; s < 12; ++s)
    {
        start (0.3);
        player.set ("Density", 6), player.run (false, 0);
        pattern_model::Model model; // the pattern that waits, as the page shows it
        model.seed = (int) player.value ("Seed"), model.density = 6, model.scale = 6;
        model.open();
        player.edit (model, s, pattern_model::pitch, 2, 2), player.edit (model, s, pattern_model::pitch, 0, 2);
        CHECK (pitch (s) == 0 && player.value ("Seed Mode") == 1.0);
        player.set ("Density", 3), player.run (false, 0);
        int moved = 0;
        for (int k = 0; k < 32; ++k) moved += pitch (k) != 0;
        back += moved != 0; // the seed's own has none
    }
    CHECK (back == 0);
    if (back) std::printf ("  a step turned and turned back while Density waits: %d of 12 mixes are there again\n", back);
    player.a.reset();
    mpcHost = false, pageKeys = 0;
}

void testMpcStepPage(const std::string& folder)
{
    constexpr uint32_t base = 0x1600;
    Instance a;
    auto* screen = static_cast<const melodee_screen_t*>(a.plugin->get_extension(a.plugin,MELODEE_SCREEN_CLAP));
    auto input = [&](uint32_t kind,int delta,bool shift=false) {
        melodee_screen_input_t e {kind,delta,uint32_t(shift)};
        CHECK(screen->input(a.plugin,&e));
    };
    auto bindings = [&](int step) {
        uint32_t ids[3];
        screen->controls(a.plugin,ids);
        CHECK(ids[0]==base+4*step && ids[1]==ids[0]+2 && ids[2]==ids[0]+3);
    };
    auto read = [&](clap_id id) {
        double v=0;
        CHECK(a.params->get_value(a.plugin,id,&v));
        return v;
    };
    a.setup({{"Seed Mode",0},{"Seed",0x1234},{"Steps",32},{"Density",7}});
    input(MELODEE_SCREEN_STEP,-1);
    bindings(0);
    input(MELODEE_SCREEN_WHEEL,INT32_MAX);
    bindings(31);
    constexpr uint32_t pitch=base+4*31;
    const auto gate=read(pitch+1);
    input(MELODEE_SCREEN_PUSH,0);
    CHECK(read(pitch+1)==1-gate && a.value("Seed Mode")==1);
    input(MELODEE_SCREEN_PUSH,0);
    CHECK(read(pitch+1)==gate);
    input(MELODEE_SCREEN_STEP,-1,true);
    CHECK(read(pitch)==-1);
    input(MELODEE_SCREEN_WHEEL,8,true);
    CHECK(read(pitch)==7);
    char note[16]{};
    CHECK(a.params->value_to_text(a.plugin,pitch,7,note,sizeof(note)) && note[0]>='A' && note[0]<='G');

    Events turns;
    turns.param(0,pitch+2,1);
    turns.param(0,pitch+3,1);
    a.params->flush(a.plugin,&turns.in,nullptr);
    const auto saved=writeState(a); // save before the queued encoders reach the main thread
    CHECK(a.loadPreset("default"));
    bindings(15);
    struct Reader { const std::vector<uint8_t>& bytes; size_t pos=0; } reader{saved};
    clap_istream stream {&reader,[](const clap_istream* stream,void* dst,uint64_t n)->int64_t {
        auto& r=*static_cast<Reader*>(stream->ctx);
        const size_t count=std::min<size_t>(n,r.bytes.size()-r.pos);
        std::memcpy(dst,r.bytes.data()+r.pos,count);
        r.pos+=count;
        return count;
    }};
    CHECK(a.state->load(a.plugin,&stream));
    input(MELODEE_SCREEN_WHEEL,INT32_MAX);
    CHECK(read(pitch)==7 && read(pitch+2)==1 && read(pitch+3)==1);
    auto shot=[&](bool full,std::vector<uint32_t>& pixels) {
        melodee_screen_frame_t f{};
        f.width=320; f.height=218; f.stride=320; f.area=MELODEE_SCREEN_PAGE;
        f.redraw_all=full; f.pixels=pixels.data();
        return screen->draw(a.plugin,&f);
    };
    std::vector<uint32_t> image(320*218);
    CHECK(shot(true,image));
    CHECK(writePng((folder+"/screen-step-edit.png").c_str(),image.data(),320,218,320,2));
    const auto original=image;
    input(MELODEE_SCREEN_PUSH,0);
    CHECK(shot(false,image) && original!=image); // edit feedback before an audio callback
    const auto incremental=image;
    shot(true,image);
    CHECK(incremental==image);
    input(MELODEE_SCREEN_PUSH,0,true);
    std::vector<float> l,r;
    a.render(4096,64,l,r,stoppedTransport);
    CHECK(std::any_of(l.begin(),l.end(),[](float sample) { return std::fabs(sample)>.001f; }));
    a.setup({{"Steps",1}});
    bindings(0);
    input(MELODEE_SCREEN_STEP,1);
    uint32_t ids[3];
    screen->controls(a.plugin,ids);
    CHECK(ids[0]==a.id("Cutoff") && ids[2]==a.id("Env Mod"));

    // Change seed between two clocks. The knobs and their note labels must target the
    // same new score as the page, even before the next clock generates it for playback.
    Instance next;
    next.setup({{"Seed",0x1973},{"Density",3},{"Steps",32}});
    a.setup({{"Seed",0x303},{"Density",3},{"Steps",32}});
    a.render(64,64,l,r,[](uint64_t at) { return playingFrom(0,120,rate48,at); },
        [&](uint64_t,uint32_t,Events& e) { e.param(17,a.id("Seed"),0x1973); });
    input(MELODEE_SCREEN_STEP,-1);
    input(MELODEE_SCREEN_WHEEL,INT32_MAX);
    char expected[16]{};
    CHECK(next.params->value_to_text(next.plugin,pitch,5,expected,sizeof(expected)));
    CHECK(a.params->value_to_text(a.plugin,pitch,5,note,sizeof(note)) && std::strcmp(expected,note)==0);
    input(MELODEE_SCREEN_STEP,5,true);
    CHECK(read(pitch)==5);
    double nextGate=0;
    CHECK(next.params->get_value(next.plugin,pitch+1,&nextGate));
    input(MELODEE_SCREEN_PUSH,0);
    CHECK(read(pitch+1)==1-nextGate);

    // Both the physical pitch knob and a shifted panel turn belong to the seed they edited.
    a.setup({{"Seed",0x1234}});
    CHECK(read(pitch)==7);
    a.setup({{"Seed",0x1973}});
    CHECK(read(pitch)==5 && read(pitch+1)==1-nextGate);
    a.setup({{"Seed",0x8fa2}});
    CHECK(read(pitch)==0);
    Events knob;
    knob.param(0,pitch,-3);
    a.params->flush(a.plugin,&knob.in,nullptr);
    const auto bank=writeState(a);
    Instance restore;
    Reader bankReader{bank};
    clap_istream bankStream{&bankReader,stream.read};
    CHECK(restore.state->load(restore.plugin,&bankStream));
    for (const auto& [seed,adjustment] : std::vector<std::pair<int,int>>{{0x1234,7},{0x1973,5},{0x8fa2,-3},{0x1974,0}})
    {
        restore.setup({{"Seed",seed}});
        double semitones=0;
        CHECK(restore.params->get_value(restore.plugin,pitch,&semitones) && semitones==adjustment);
    }

    // Reverting the only edit shows the generated pitch even while the audio device is idle.
    a.setup({{"Seed",0x88cf},{"Steps",16}});
    input(MELODEE_SCREEN_WHEEL,INT32_MIN);
    CHECK(shot(true,image));
    const auto pristine=image;
    input(MELODEE_SCREEN_STEP,12,true);
    a.setup({});
    CHECK(shot(true,image) && image!=pristine);
    input(MELODEE_SCREEN_STEP,-12,true);
    CHECK(shot(true,image) && image==pristine);
}

void testReviewFixes()
{
    // A state saved by 0.1 - 0.3 (version 1, Cutoff over 5.3 octaves from 130 Hz) loads at the same frequency.
    {
        Instance a;
        std::vector<uint8_t> v1;
        auto put = [&] (const void* d, size_t n) { v1.insert (v1.end(), (const uint8_t*) d, (const uint8_t*) d + n); };
        const uint32_t header[2] = { 1, 2 };
        put ("TB3P", 4), put (header, sizeof (header));
        const struct { uint32_t id; float value; } pairs[2] = { { a.id ("Cutoff"), 0.35f }, { a.id ("Resonance"), 0.6f } };
        put (pairs, sizeof (pairs));
        struct Reader { const std::vector<uint8_t>* v; size_t at; } reader { &v1, 0 };
        clap_istream is { &reader, [] (const clap_istream* s, void* to, uint64_t n) -> int64_t {
            auto* r = static_cast<Reader*> (s->ctx);
            const size_t k = std::min<size_t> ((size_t) n, r->v->size() - r->at);
            std::memcpy (to, r->v->data() + r->at, k);
            r->at += k;
            return (int64_t) k;
        } };
        CHECK (a.state->load (a.plugin, &is));
        const double expected = 0.5 + (std::log2 (130.0 / 430.5) + 5.3 * 0.35) / 7.0; // 469 Hz nominal, as it was
        CHECK (std::fabs (a.value ("Cutoff") - expected) < 1e-4 && std::fabs (a.value ("Cutoff") - 0.518) < 0.002);
        // A state saved now loads as it was saved.
        std::vector<uint8_t> saved;
        clap_ostream os { &saved, [] (const clap_ostream* s, const void* d, uint64_t n) -> int64_t {
            auto* v = static_cast<std::vector<uint8_t>*> (s->ctx);
            v->insert (v->end(), (const uint8_t*) d, (const uint8_t*) d + n);
            return (int64_t) n;
        } };
        CHECK (a.state->save (a.plugin, &os));
        Instance b;
        Reader again { &saved, 0 };
        is.ctx = &again;
        CHECK (b.state->load (b.plugin, &is) && b.value ("Cutoff") == a.value ("Cutoff"));
    }
    // Twin Peak's Cutoff reading follows its lower peak smoothly, whichever peak is taller. (From 5 % of Resonance:
    // under it the knob's square-root taper itself moves the feedback fastest, and every filter's reading with it.)
    {
        double worst = 0.0;
        for (float spread : { 0.5f, 0.75f, 0.9f, 1.5f, 3.0f })
        {
            float last = slink::cutoffEdgeRatio (slink::filterTwinPeak, 0.05f, spread);
            for (int i = 11; i <= 200; ++i)
            {
                const float ratio = slink::cutoffEdgeRatio (slink::filterTwinPeak, (float) i / 200.0f, spread);
                worst = std::max (worst, (double) std::fabs (std::log2 (ratio / last)));
                CHECK (ratio < 1.05f); // at or under the lower peak, never past it into the band
                last = ratio;
            }
        }
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug twin peak reading: largest jump %.3f octaves a 0.5 %% turn\n", worst);
        CHECK (worst < 0.1);
    }
    // Twin Peak at the top: the band stays open, so an accent (opening the filter further) is still the louder.
    {
        auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
        auto note = [&] (double velocity) {
            Instance a;
            a.setup ({ { "Mode", 1.0 }, { "Filter", 1.0 }, { "Cutoff", 1.0 }, { "Env Mod", 0.5 }, { "Accent", 1.0 }, { "Resonance", 0.5 } });
            std::vector<float> l, r;
            a.render (2400, 128, l, r, stopped, [&] (uint64_t at, uint32_t, Events& e) { if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 36, velocity); });
            double s = 0;
            for (float v : l) s += (double) v * v;
            return std::sqrt (s / (double) l.size());
        };
        const double plain = note (0.6), accented = note (1.0);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug twin peak at the top: plain %.4f, accented %.4f\n", plain, accented);
        CHECK (accented > plain);
    }
    // Typed as "60 ms", Slide Time is its default exactly (the 303's glide, to the bit).
    {
        Instance a;
        CHECK (a.valueOf ("Slide Time", "60 ms") == a.value ("Slide Time"));
    }
}

// Notes for Mode: Notes, as Melodee sends them: each at the start of its block, in the order given.
struct Played { uint64_t frame; bool on; int key; double velocity; };
using Patch = std::vector<std::pair<std::string, double>>;

std::vector<float> playNotes (const Patch& patch, const std::vector<Played>& notes, uint32_t frames)
{
    Instance a;
    a.setup (patch);
    std::vector<float> l, r;
    a.render (frames, 128, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; }, [&] (uint64_t at, uint32_t n, Events& e) {
        for (const auto& p : notes)
            if (p.frame >= at && p.frame < at + n)
                e.note ((uint32_t) (p.frame - at), p.on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF, (int16_t) p.key, p.velocity);
    });
    return l;
}

// Accent From: the velocity a note in Mode: Notes is accented from. A new Slink on SP-16 leaves DriftOS's default velocity,
// 100, plain, so Decay is heard. The MPC's, and every project saved before the parameter, accent it as they always have.
void testAccentFrom (bool sp16)
{
    constexpr double hostDefault = 100.0 / 127.0;
    const Patch notes { { "Mode", 1.0 }, { "Accent", 1.0 }, { "Cutoff", 0.2 }, { "Env Mod", 0.9 } };
    auto with = [&] (Patch more) { more.insert (more.begin(), notes.begin(), notes.end()); return more; };
    auto play = [] (const Patch& patch, double velocity) {
        return playNotes (patch, { { 0, true, 48, velocity }, { 12000, false, 48, 0 } }, 19200);
    };
    const auto plain = play (notes, 0.01), accented = play (notes, 1.0);
    CHECK (plain != accented);
    {
        Instance fresh;
        CHECK (fresh.value ("Accent From") == (sp16 ? 101 : 100));
    }
    CHECK (play (notes, hostDefault) == (sp16 ? plain : accented));
    CHECK (play (notes, 99.0 / 127.0) == plain && play (notes, 101.0 / 127.0) == accented);
    CHECK ((play (with ({ { "Decay", 0.1 } }), hostDefault) != play (with ({ { "Decay", 0.9 } }), hostDefault)) == sp16);
    for (int from : { 1, 64, 100, 127 })
    {
        const Patch patch = with ({ { "Accent From", double (from) } });
        CHECK (play (patch, from / 127.0) == accented);
        CHECK (from == 1 || play (patch, (from - 1) / 127.0) == plain);
    }

    // The step pads are Mode: Sequence's, and are accented from 100 whatever this says.
    auto pad = [&] (double from) { return playNotes ({ { "Accent", 1.0 }, { "Accent From", from } }, { { 0, true, 60, hostDefault } }, 9600); };
    CHECK (pad (1) == pad (127));

    // A project from before the parameter: its state has no record of it. Its notes at 100 stay accented.
    Instance saved, old;
    saved.setup (notes);
    auto state = writeState (saved);
    uint32_t records = 0;
    std::memcpy (&records, state.data() + 8, sizeof (records));
    size_t found = 0;
    for (size_t at = 12; at < state.size() && ! found; at += 8)
    {
        uint32_t id = 0;
        std::memcpy (&id, state.data() + at, sizeof (id));
        if (id == slink::ParamId::accentFrom)
            found = at;
    }
    CHECK (found != 0);
    state.erase (state.begin() + (std::ptrdiff_t) found, state.begin() + (std::ptrdiff_t) found + 8);
    --records;
    std::memcpy (state.data() + 8, &records, sizeof (records));
    CHECK (readState (old, state) && old.value ("Accent From") == 100);
    std::vector<float> l, r;
    old.render (19200, 128, l, r, [] (uint64_t) { return Transport { false, 120.0, 0.0 }; }, [] (uint64_t at, uint32_t n, Events& e) {
        if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 48, hostDefault);
        if (at <= 12000 && 12000 < at + n) e.note ((uint32_t) (12000 - at), CLAP_EVENT_NOTE_OFF, 48, 0);
    });
    CHECK (l == accented);
}

// 0.4.4: a key played again while it is still held. Melodee retriggers a key whose note off is still to come by
// moving that off later: the plug-in hears on, on, then a single off. The second note strikes again, as the key let
// go and played again on that frame would (to the bit): both envelopes start over, at its own velocity, at its pitch
// at once. Before, it was taken for a legato note over itself: no new envelope, so repeats ran together.
void testRepeatedNotes()
{
    auto rms = [] (const std::vector<float>& x, size_t from, size_t to) {
        double s = 0;
        for (size_t i = from; i < to; ++i) s += (double) x[i] * x[i];
        return std::sqrt (s / (double) (to - from));
    };
    auto peak = [] (const std::vector<float>& x, size_t from, size_t to) {
        float m = 0;
        for (size_t i = from; i < to; ++i) m = std::max (m, std::fabs (x[i]));
        return m;
    };
    // The MEG heard: a low cutoff that Env Mod opens far, Decay 630 ms.
    const std::vector<std::pair<std::string, double>> patch { { "Mode", 1.0 }, { "Cutoff", 0.2 }, { "Resonance", 0.3 }, { "Env Mod", 0.9 },
                                                              { "Decay", 0.5 }, { "Accent", 1.0 } };
    const uint64_t again = 128 * 150; // 400 ms on
    for (double velocity : { 0.6, 1.0 }) // the second plain, then accented
    {
        const auto repeated = playNotes (patch, { { 0, true, 48, 0.6 }, { again, true, 48, velocity }, { 2 * again, false, 48, 0 } }, 48000);
        const auto struck = playNotes (patch, { { 0, true, 48, 0.6 }, { again, false, 48, 0 }, { again, true, 48, velocity }, { 2 * again, false, 48, 0 } }, 48000);
        const double before = rms (repeated, again - 2400, again), after = rms (repeated, again + 240, again + 2640);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug repeated note (velocity %.1f): rms %.4f before, %.4f after\n", velocity, before, after);
        CHECK (repeated == struck);
        CHECK (after > 1.5 * before);                              // a new attack: both envelopes again
        CHECK (peak (repeated, 2 * again + 4800, 48000) < 1e-4f); // the one note off lets it go
    }
    // A key played again while a glide to it is under way (the key it glided from let go): at its pitch at once,
    // not the rest of the glide.
    {
        const std::vector<std::pair<std::string, double>> clean { { "Mode", 1.0 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 },
                                                                  { "Accent", 0.0 }, { "Slide Time", 1.0 } };
        const std::vector<Played> line { { 0, true, 36, 0.6 }, { 4864, true, 48, 0.6 }, { 7168, false, 36, 0 }, { 9600, true, 48, 0.6 } };
        auto struckLine = line;
        struckLine.insert (struckLine.end() - 1, Played { 9600, false, 48, 0 });
        const auto repeated = playNotes (clean, line, 24000), struck = playNotes (clean, struckLine, 24000);
        const double hz = crossings (repeated, 9600 + 480, 9600 + 480 + 12000) * 48000.0 / 12000.0;
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug repeated note mid-glide: %.1f Hz (C3 130.8)\n", hz);
        CHECK (repeated == struck);
        CHECK (std::fabs (hz - 130.8) < 3.0);
    }
    // Unchanged: with another key held, a key played again glides as any note over a held one (no new envelope),
    // again as its note off and on would.
    {
        const std::vector<Played> line { { 0, true, 36, 0.6 }, { 4864, true, 48, 0.6 }, { 9600, true, 36, 0.6 } };
        auto struckLine = line;
        struckLine.insert (struckLine.end() - 1, Played { 9600, false, 36, 0 });
        CHECK (playNotes (patch, line, 24000) == playNotes (patch, struckLine, 24000));
    }
}

// 0.4.4: the MEG's decay is the step's own, Decay's or (accented) Accent Decay's, however the step was reached: a
// slide or a legato note from an accented step into a plain one falls at Decay's rate. Before, the decay chosen when
// the gate opened stayed until a knob moved, so a plain step after an accented slide fell at Accent Decay's, and any
// knob turned in it (one with nothing to do with the MEG) switched it to Decay's.
void testAccentDecayAcrossSlides()
{
    auto brightness = [] (const std::vector<float>& x, size_t from, size_t to) {
        double d = 0, e = 0;
        for (size_t i = from + 1; i < to; ++i)
            d += (double) (x[i] - x[i - 1]) * (x[i] - x[i - 1]), e += (double) x[i] * x[i];
        return std::sqrt (d / (e + 1e-30));
    };
    // Decay 2 s, Accent Decay 200 ms: far apart.
    const std::vector<std::pair<std::string, double>> patch { { "Cutoff", 0.5 }, { "Resonance", 0.3 }, { "Env Mod", 0.9 }, { "Decay", 1.0 },
                                                              { "Accent Decay", 0.0 }, { "Accent", 1.0 } };
    // Mode: Notes, 10 ms of an accented note, then a plain one played over it (legato): 300 to 500 ms into the plain
    // note the filter is about where it is after 10 ms of a plain note, the MEG falling at Decay's rate in both (a
    // little lower for its accented start: 0.89 as bright; falling at Accent Decay's, it was half).
    {
        auto notes = patch;
        notes.push_back ({ "Mode", 1.0 });
        auto plainAfter = [&] (double first) {
            const auto l = playNotes (notes, { { 0, true, 36, first }, { 512, true, 43, 0.6 } }, 512 + 24000);
            return brightness (l, 512 + 14400, 512 + 24000);
        };
        const double fromAccent = plainAfter (1.0), fromPlain = plainAfter (0.6);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug legato from an accent: brightness %.4f, from a plain note %.4f\n", fromAccent, fromPlain);
        CHECK (fromAccent > 0.75 * fromPlain);
    }
    // TB-3PO: a pattern whose accented step slides into a plain one (found with the port). Knobs that do nothing in
    // the 303 filter (Peak Spread is Twin Peak's) turned all through it leave the sound as it is, to the bit.
    {
        uint16_t seed = 0;
        int slideClock = -1;
        for (uint32_t s = 1; s < 4096 && slideClock < 0; ++s)
        {
            slink::Tb3po t;
            t.start (1);
            t.setScale (slink::appletDefaultScale);
            t.setDensity (5 + 7);
            t.setSteps (16);
            t.setSeed ((uint16_t) s);
            t.setLocked (true);
            t.reset (0);
            int32_t gate = 0;
            for (int k = 0; k < 12 && slideClock < 0; ++k)
            {
                t.clock();
                if (gate == slink::Tb3po::gateAccent && t.gateCv == slink::Tb3po::gateNormal)
                    seed = (uint16_t) s, slideClock = k;
                if (t.opened)
                    t.halfStepPassed();
                gate = t.gateCv;
            }
        }
        CHECK (slideClock >= 0);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug accent slide: seed %04x, into a plain step at clock %d\n", seed, slideClock);
        auto pattern = [&] (bool turned) {
            Instance a;
            auto v = patch;
            v.insert (v.end(), { { "Seed Mode", 1.0 }, { "Seed", (double) seed }, { "Density", 5.0 }, { "Steps", 16.0 } });
            a.setup (v);
            std::vector<float> l, r;
            a.render (6000 * 16, 128, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }, [&] (uint64_t at, uint32_t, Events& e) {
                if (turned && at % 640 == 0)
                    a.set (e, "Peak Spread", (at / 640) % 2 ? 3.0 : 1.0);
            });
            return l;
        };
        CHECK (pattern (false) == pattern (true));
    }
}

// 0.5.0: the step pads. In Mode: TB-3PO, notes 36 .. 36 + max (16, Steps) - 1 (hdslaveOS's pads A01 - A16 at its
// default octave and key) each play their step once, as the sequencer plays it, the host playing or not, without
// moving the play head; their note offs do nothing. Mode: Notes plays every note chromatically, as before. 0.9 (the
// bank rule): every key is a step pad, its slot's step an octave a bank (-2 .. +3), and no key transposes.
// A note, a choke, or a MIDI message (type CLAP_EVENT_MIDI, key = status << 16 | data1 << 8 | data2), at a frame.
struct Hit
{
    uint64_t frame;
    uint16_t type;
    int key;
    double velocity;
    int32_t id = -1;
    int16_t channel = 0, port = 0;
};
Hit noteOnAt (uint64_t frame, int key, double velocity = 0.6) { return { frame, CLAP_EVENT_NOTE_ON, key, velocity }; }
Hit noteOffAt (uint64_t frame, int key) { return { frame, CLAP_EVENT_NOTE_OFF, key, 0.0 }; }
Hit chokeAt (uint64_t frame, int key)
{
    const int16_t scope = key < 0 ? -1 : 0;
    return { frame, CLAP_EVENT_NOTE_CHOKE, key, 0.0, -1, scope, scope };
}
Hit midiAt (uint64_t frame, int status, int data1, int data2) { return { frame, CLAP_EVENT_MIDI, (status << 16) | (data1 << 8) | data2, 0.0 }; }

// The output of a patch (set up in one stopped frame) with these hits, in blocks of `block`.
std::vector<float> playHits (const Patch& patch, const std::vector<Hit>& hits, uint32_t frames,
                             const std::function<Transport (uint64_t)>& transport = stoppedTransport, uint32_t block = 128,
                             OutEvents* out = nullptr)
{
    Instance a;
    a.setup (patch);
    std::vector<float> l, r;
    a.render (frames, block, l, r, transport, [&] (uint64_t at, uint32_t n, Events& e) {
        for (const auto& h : hits)
            if (h.frame >= at && h.frame < at + n)
            {
                const auto t = (uint32_t) (h.frame - at);
                if (h.type == CLAP_EVENT_MIDI)
                    e.midiMessage (t, (uint8_t) (h.key >> 16), (uint8_t) (h.key >> 8), (uint8_t) h.key);
                else
                    e.note (t, h.type, (int16_t) h.key, h.velocity, h.id, h.channel, h.port);
            }
    }, out);
    CHECK (l == r);
    return l;
}

void testNoteAddresses()
{
    auto peak = [] (const std::vector<float>& samples, size_t from, size_t to) {
        float maximum = 0.0f;
        for (size_t i = from; i < to; ++i)
            maximum = std::max (maximum, std::fabs (samples[i]));
        return maximum;
    };
    const Patch notes { { "Mode", 1.0 }, { "Cutoff", 1.0 } };
    const Hit older { 0, CLAP_EVENT_NOTE_ON, 60, 0.6, 10, 2 };
    const Hit newer { 512, CLAP_EVENT_NOTE_ON, 60, 0.6, 11, 2 };
    const Hit wrongChannel { 1024, CLAP_EVENT_NOTE_CHOKE, 60, 0.0, 11, 3 };
    const Hit wrongPort { 1152, CLAP_EVENT_NOTE_CHOKE, 60, 0.0, 11, 2, 1 };
    const auto bothHeld = playHits (notes, { older, newer }, 16000);
    CHECK (bothHeld == playHits (notes, { older, newer, wrongChannel, wrongPort }, 16000));
    for (int first : { 10, 11 })
    {
        const Hit off { 2048, CLAP_EVENT_NOTE_OFF, -1, 0.0, first, -1, -1 };
        const Hit cut { 8192, CLAP_EVENT_NOTE_CHOKE, 60, 0.0, 21 - first, 2 };
        const auto played = playHits (notes, { older, newer, off, cut }, 16000);
        CHECK (peak (played, 4096, 8192) > 0.01f);
        CHECK (peak (played, 14000, 16000) < 1e-4f);
    }
    // A key sent again under a new id strikes as one sent again without: both envelopes start over (testRepeatedNotes).
    // The older note's off is heard by nobody, the newer one's ends the sound. Before 0.9.33 the two ran together.
    {
        const Patch envelopes { { "Mode", 1.0 }, { "Cutoff", 0.2 }, { "Resonance", 0.3 }, { "Env Mod", 0.9 }, { "Decay", 0.5 } };
        const Hit first { 0, CLAP_EVENT_NOTE_ON, 48, 0.6, 1 }, again { 19200, CLAP_EVENT_NOTE_ON, 48, 1.0, 2 };
        const Hit firstOff { 25000, CLAP_EVENT_NOTE_OFF, 48, 0.0, 1 }, againOff { 38400, CLAP_EVENT_NOTE_OFF, 48, 0.0, 2 };
        const auto repeated = playHits (envelopes, { first, again, firstOff, againOff }, 48000);
        CHECK (repeated == playHits (envelopes, { noteOnAt (0, 48), noteOnAt (19200, 48, 1.0), noteOffAt (38400, 48) }, 48000));
        CHECK (peak (repeated, 19200, 24000) > 1.5f * peak (repeated, 14400, 19200) && peak (repeated, 46000, 48000) < 1e-4f);
    }
    // Raw MIDI and CLAP address the same voice. Only an off or choke on its channel releases it.
    const Hit midiOn = midiAt (0, 0x92, 60, 100);
    const Hit otherOff = midiAt (2048, 0x83, 60, 0);
    const Hit ownOff = midiAt (8192, 0x82, 60, 0);
    CHECK (playHits (notes, { midiOn, otherOff }, 16000) == playHits (notes, { midiOn }, 16000));
    CHECK (peak (playHits (notes, { midiOn, ownOff }, 16000), 14000, 16000) < 1e-4f);
    const Hit ownChoke { 8192, CLAP_EVENT_NOTE_CHOKE, 60, 0.0, -1, 2 };
    CHECK (peak (playHits (notes, { midiOn, ownChoke }, 16000), 14000, 16000) < 1e-4f);

    // A channel-mode release cancels held notes and their minimum gates on that channel.
    const Hit onOther = midiAt (1024, 0x93, 67, 95);
    const Hit offOther = midiAt (6144, 0x83, 67, 0);
    const Hit shortOff = midiAt (1024, 0x83, 67, 0);
    for (const int cc : { 120, 123 })
    {
        CHECK (playHits (notes, { midiOn, midiAt (2048, 0xb3, cc, 0) }, 16000)
               == playHits (notes, { midiOn }, 16000));
        CHECK (playHits (notes, { midiOn, onOther, midiAt (6144, 0xb3, cc, 0), ownOff }, 16000)
               == playHits (notes, { midiOn, onOther, offOther, ownOff }, 16000));
        CHECK (playHits (notes, { midiOn, onOther, shortOff, midiAt (1088, 0xb4, cc, 0), ownOff }, 16000)
               == playHits (notes, { midiOn, onOther, shortOff, ownOff }, 16000));
        CHECK (playHits (notes, { midiOn, onOther, shortOff, midiAt (1088, 0xb3, cc, 0), ownOff }, 16000)
               == playHits (notes, { midiOn, onOther, midiAt (1088, 0x83, 67, 0), ownOff }, 16000));
    }

    // A one-shot step can also have a per-note choke while its gate is still open.
    const Patch sequence { { "Mode", 0.0 }, { "Gate", 1.0 }, { "Cutoff", 1.0 } };
    const Hit wrongPad { 256, CLAP_EVENT_NOTE_CHOKE, 60, 0.0, 10, 3 };
    const Hit ownPad { 256, CLAP_EVENT_NOTE_CHOKE, 60, 0.0, 10, 2 };
    const auto pad = playHits (sequence, { older }, 4096);
    CHECK (pad == playHits (sequence, { older, wrongPad }, 4096));
    CHECK (pad != playHits (sequence, { older, ownPad }, 4096));
    const Hit zero { 0, CLAP_EVENT_NOTE_ON, 60, 0.0, 10, 2 };
    CHECK (peak (playHits (notes, { zero }, 4096), 0, 4096) > 0.01f);
}


// The sequencer as the plug-in holds it after these settings and a Regen (its pattern made from the seed).
slink::Tb3po sequencerOf (uint16_t seed, int density, int scale, int root, int octave, int steps, int transpose = 0)
{
    slink::Tb3po t;
    t.start (1);
    t.setScale (scale);
    t.setRoot (root);
    t.setOctave (octave);
    t.setDensity (density + 7);
    t.setSteps (steps);
    t.setSeed (seed);
    t.setLocked (true);
    t.setTransposeInput (transpose * 128);
    t.reset (0);
    return t;
}

// A pad's step lasts Gate's share of a clock at the tempo, in whole frames, counted as the plug-in counts it.
uint32_t padLength (double gate, double bpm, double stepBeats = 0.25)
{
    return (uint32_t) std::max (1.0, std::floor ((double) (float) gate * stepBeats / (bpm / 60.0 / rate48)));
}

// A periodic signal's frequency in [from, to): from its first rising zero crossing to its last (each placed between
// samples, and armed by a dip below -h), so it is exact to a fraction of a percent over a few cycles.
double frequency (const std::vector<float>& x, size_t from, size_t to, float h = 0.002f)
{
    double first = 0.0, last = 0.0;
    int n = 0;
    bool armed = false;
    for (size_t i = from + 1; i < to && i < x.size(); ++i)
    {
        if (x[i] < -h)
            armed = true;
        if (armed && x[i - 1] <= 0.0f && x[i] > 0.0f)
        {
            const double t = (double) (i - 1) + (double) -x[i - 1] / (double) (x[i] - x[i - 1]);
            if (n == 0)
                first = t;
            last = t, ++n, armed = false;
        }
    }
    return n > 1 ? (n - 1) * rate48 / (last - first) : 0.0;
}

// The tone LFOs keep to the song's place while it plays: a held note (Mode: Notes, key 72) bent by the pitch LFO at one
// cycle a beat. Its pitch, in a window every quarter beat, as semitones.
// `scale` places a beat of the song in the output (2: a plug-in run twice a block, heard in its own stream).
std::vector<double> lfoPitches (const std::vector<float>& l, double perFrame, double beats, double scale = 1.0, double every = 0.25)
{
    std::vector<double> out;
    for (double b = 0.5; b + 0.05 < beats; b += every)
    {
        const double at = b / perFrame * scale, span = 0.04 / perFrame * scale;
        if (at + span >= (double) l.size())
            break;
        out.push_back (12.0 * std::log2 (frequency (l, (size_t) (at - span), (size_t) (at + span)) / 523.2511));
    }
    return out;
}

void testLfoSync()
{
    const double rate = 44100.0, bpm = 127.0;
    auto bent = [&] (Instance& a) {
        a.setup ({ { "Mode", 1 }, { "Filter", 2 }, { "Cutoff", 0.6 }, { "Resonance", 0 }, { "Env Mod", 0 }, { "Accent", 0 },
                   { "Pitch LFO Amount", 1.0 }, { "Cutoff LFO Amt", 0.0 }, { "Pitch LFO Speed", 1.0 }, { "Cutoff LFO Speed", 1.0 } });
    };
    // Struck again every 32 calls (the voice dies away under a held key), so it always sounds.
    auto key = [] (size_t k, Events& e) { if (k % 32 == 0) e.note (0, CLAP_EVENT_NOTE_ON, 72, 0.7); };
    // MTC's trim: the song's place runs 0.5 % faster than the tempo told. Against a host telling that tempo itself (the
    // same places), the LFO is where the song is, not where its own frames counted from Play would put it (0.16 beat
    // behind by beat 32: before, only a locate set it on the song).
    {
        const double fast = bpm * 1.005, perFast = fast / 60.0 / rate;
        const uint64_t blocks = (uint64_t) (32.0 / perFast / 128.0);
        auto place = [&] (uint64_t f) { return (double) f * perFast; };
        Instance a (rate), b (rate);
        bent (a), bent (b);
        const auto trimmed = lfoPitches (playCalls (a, hostCalls (blocks, bpm, rate, place), bpm, key), perFast, 32.0);
        const auto told = lfoPitches (playCalls (b, hostCalls (blocks, fast, rate, place), fast, key), perFast, 32.0);
        double worst = 0.0;
        for (size_t k = 0; k < trimmed.size() && k < told.size(); ++k)
            worst = std::max (worst, std::fabs (trimmed[k] - told[k]));
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug LFO under MTC's trim: %zu windows, worst %.3f semitone off\n", trimmed.size(), worst);
        CHECK (trimmed.size() > 100 && trimmed.size() == told.size());
        CHECK (worst < 0.25);
    }
    // Run twice a block (two tracks play it): the LFO counts each block's stretch of the song once, so heard as the
    // plug-in plays it (its calls one after another, twice the song's frames) it goes round once a beat of the song,
    // not once a beat of its own frames (twice as often).
    {
        const double perFrame = bpm / 60.0 / rate;
        const uint64_t blocks = (uint64_t) (16.0 / perFrame / 128.0);
        Instance a (rate);
        bent (a);
        const auto own = lfoPitches (playCalls (a, hostCalls (blocks, bpm, rate, [&] (uint64_t f) { return (double) f * perFrame; }, {}, true), bpm,
                                                key), perFrame, 16.0, 2.0, 1.0 / 16.0);
        double mid = 0.0; // the note's own pitch: the LFO's middle
        for (double p : own)
            mid += p / (double) own.size();
        int rounds = 0; // the pitch rising through it, from a semitone under to a semitone over
        bool under = false;
        for (double p : own)
        {
            if (p < mid - 1.0)
                under = true;
            else if (under && p > mid + 1.0)
                ++rounds, under = false;
        }
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug LFO run twice: %d rounds in 16 beats of the song\n", rounds);
        CHECK (rounds >= 14 && rounds <= 16);
    }
}

void testToneLfos()
{
    slink::ToneLfo sine;
    for (int i = 0; i <= 32; ++i)
    {
        const double beat = (double) i / 32.0;
        CHECK (std::fabs (sine.valueAt (beat) - std::sin (2.0 * M_PI * beat)) < 4.0e-6);
    }
    const float before = sine.valueAt (0.375);
    sine.setRate (3.0f, 0.375);
    CHECK (sine.valueAt (0.375) == before);
    CHECK (std::fabs (sine.valueAt (0.375 + 1.0 / 3.0) - before) < 1.0e-6);
    sine.sync();
    CHECK (sine.valueAt (0.0) == 0.0f);

    auto render = [] (double bpm, double pitchAmount, double cutoffAmount, double speed, uint32_t block,
                      bool playing = true, double cutoffSpeed = 0.0) {
        Instance a;
        a.setup ({ { "Mode", 1 }, { "Filter", 2 }, { "Cutoff", 0.6 }, { "Resonance", 0 }, { "Env Mod", 0 }, { "Accent", 0 },
                   { "Pitch LFO Amount", pitchAmount }, { "Cutoff LFO Amt", cutoffAmount },
                   { "Pitch LFO Speed", speed }, { "Cutoff LFO Speed", cutoffSpeed > 0.0 ? cutoffSpeed : speed } });
        std::vector<float> l, r;
        a.render (48000, block, l, r, [=] (uint64_t at) {
            return playing ? playingFrom (0.0, bpm, rate48, at) : Transport { false, bpm, 0.0 };
        }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 72, 0.7);
        });
        CHECK (l == r);
        return l;
    };
    auto energy = [] (const std::vector<float>& x, size_t from, size_t to) {
        double sum = 0.0;
        for (size_t i = from; i < to; ++i)
            sum += (double) x[i] * x[i];
        return sum;
    };
    for (double bpm : { 90.0, 120.0 })
        for (const auto& detent : slink::lfoDetents)
        {
            const double speed = detent.cyclesPerBeat;
            const double period = rate48 * 60.0 / (bpm * speed);
            const size_t high = (size_t) (0.25 * period), low = (size_t) (0.75 * period), span = (size_t) (0.05 * period);
            const auto dry = render (bpm, 0, 0, speed, 128);
            const auto pitch = render (bpm, 1, 0, speed, 128);
            const auto cutoff = render (bpm, 0, 1, speed, 128);
            const double highHz = frequency (pitch, high-span, high+span);
            const double lowHz = frequency (pitch, low-span, low+span);
            CHECK (highHz > 575.0 && lowHz > 445.0 && lowHz < 480.0);
            CHECK (std::fabs (frequency (cutoff, high-span, high+span) - 523.25) < 2.0);
            const double highGain = energy (cutoff, high-span, high+span) / energy (dry, high-span, high+span);
            const double lowGain = energy (cutoff, low-span, low+span) / energy (dry, low-span, low+span);
            CHECK (highGain > lowGain * 2.0);
        }
    // Running by hand while stopped also hears the host tempo. Host block boundaries never reset either sine.
    for (bool playing : { false, true })
    {
        const auto base = render (120, .8, .6, 2.0, 128, playing, 3.0);
        for (uint32_t block : { 1u, 37u, 4096u })
            CHECK (base == render (120, .8, .6, 2.0, block, playing, 3.0));
    }
    CHECK (render (90, 1, 1, 2, 128, false) != render (120, 1, 1, 2, 128, false));
    CHECK (render (120, 1, 1, 2, 128, true, 3) != render (120, 1, 1, 2, 128, true, 1));
}

double hzOf (int32_t cv) { return (double) slink::voiceBaseHz * std::exp2 ((double) cv / 1536.0); }

void testStepPads()
{
    const bool debug = std::getenv ("SLINK_DEBUG") != nullptr;
    auto peak = [] (const std::vector<float>& x, size_t from, size_t to) {
        float m = 0;
        for (size_t i = from; i < to && i < x.size(); ++i) m = std::max (m, std::fabs (x[i]));
        return m;
    };
    auto rms = [] (const std::vector<float>& x, size_t from, size_t to) {
        double s = 0;
        for (size_t i = from; i < to; ++i) s += (double) x[i] * x[i];
        return std::sqrt (s / (double) (to - from));
    };
    auto plus = [] (Patch p, const Patch& more) { p.insert (p.end(), more.begin(), more.end()); return p; };
    // The sequencer's settings, then Regen: the pattern is made from them now (a seed set while stopped otherwise
    // waits for the next clock; the pads then play the pattern that clock will make: see below).
    auto tb = [&] (const Patch& p) { return plus (p, { { "Regen", 1.0 } }); };
    auto notes = [&] (const Patch& p) { return plus (p, { { "Mode", 1.0 }, { "Regen", 1.0 } }); };
    auto playing = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };

    // A pattern with rests, accents and octave jumps among its first 24 steps (found with the port), in Aeolian: whole
    // semitones, so Mode: Notes can play each step's pitch as a key.
    const int density = -2, scale = 6, root = 3, octave = 0;
    uint16_t seed = 0;
    for (uint32_t s = 0x100; s < 0x4000 && seed == 0; ++s)
    {
        const auto t = sequencerOf ((uint16_t) s, density, scale, root, octave, 24);
        int rests = 0, accents = 0, jumps = 0;
        for (int i = 0; i < 16; ++i) // the steps the pads reach
            rests += ! t.gated (i), accents += t.accented (i), jumps += t.octaveUp (i) || t.octaveDown (i);
        if (rests >= 4 && accents >= 3 && jumps >= 2)
            seed = (uint16_t) s;
    }
    CHECK (seed != 0);
    const Patch acid { { "Seed Mode", 1.0 }, { "Seed", seed }, { "Density", density }, { "Scale", scale }, { "Root", root },
                       { "Octave", octave }, { "Cutoff", 0.45 }, { "Resonance", 0.7 }, { "Env Mod", 0.6 }, { "Decay", 0.3 },
                       { "Accent", 0.9 }, { "Gate", 0.5 } };
    const auto port = sequencerOf (seed, density, scale, root, octave, 24);
    auto keyOf = [&] (int step, int shift = 0) { return 36 + port.pitchOfStep (step) / 128 + shift; };
    const uint32_t len = padLength (0.5, 120.0); // 3,000 frames: half a 1/16 at 120 BPM
    const uint64_t at = 1280;
    if (debug)
        std::printf ("debug step pads: seed %04x, a pad %u frames\n", seed, len);

    // Each pad plays its step, host stopped, as Mode: Notes plays the step's pitch (to the bit): accented as the step
    // is, for Gate's share of a clock. Its note off does nothing. Rests play too. Steps 24: notes 36 - 51 are steps
    // 1 - 16 (17 - 24 are the sequencer's alone).
    {
        const Patch steps24 = plus (acid, { { "Steps", 24.0 } });
        int rests = 0;
        for (int s = 0; s < 16; ++s)
        {
            CHECK (port.pitchOfStep (s) % 128 == 0);
            const int key = keyOf (s);
            const auto pad = playHits (tb (steps24), { noteOnAt (at, 36 + s), noteOffAt (at + 200, 36 + s) }, 9600);
            const auto ref = playHits (notes (steps24), { noteOnAt (at, key, port.accented (s) ? 1.0 : 0.6), noteOffAt (at + len, key) }, 9600);
            CHECK (pad == ref);
            CHECK (peak (pad, at, at + 2400) > 0.01f && peak (pad, 0, at) == 0.0f);
            rests += ! port.gated (s);
        }
        CHECK (rests >= 4);
        // Steps 8: notes 36 - 51 are still the pads (steps 9 - 16 of the 32 the pattern holds).
        const auto port8 = sequencerOf (seed, density, scale, root, octave, 8);
        for (int s : { 3, 9, 15 })
        {
            const Patch steps8 = plus (acid, { { "Steps", 8.0 } });
            const int key = 36 + port8.pitchOfStep (s) / 128;
            CHECK (playHits (tb (steps8), { noteOnAt (at, 36 + s) }, 9600)
                   == playHits (notes (steps8), { noteOnAt (at, key, port8.accented (s) ? 1.0 : 0.6), noteOffAt (at + len, key) }, 9600));
        }
        CHECK (peak (playHits (tb (acid), { noteOnAt (at, 51) }, 9600), at, at + 2400) > 0.01f);
        // 0.9, the bank rule (hdslaveOS's - / + move the drum map's bank, 16 keys): every bank's pad plays bank A's
        // step, an octave up a bank, held to -2 .. +3 (B 52 - 67 +12, C 68 - 83 +24, D 84 - 99 +36, 100 on +36 too,
        // 20 - 35 -12, 4 - 19 -24), to the bit as Mode: Notes plays that pitch. Never another step, never silence,
        // with Steps 24 too (52 is step 1 an octave up, not step 17).
        for (int s : { 0, 5, 15 })
            for (int bank : { 1, 2, 3, 4, -1, -2 })
            {
                const int key = 36 + 16 * bank + s, shift = 12 * std::clamp (bank, -2, 3);
                const int note = keyOf (s, shift);
                if (note < 0 || note > 127)
                    continue; // no key plays it in Mode: Notes, to compare with
                const auto ref = playHits (notes (acid), { noteOnAt (at, note, port.accented (s) ? 1.0 : 0.6), noteOffAt (at + len, note) }, 9600);
                const auto pad = playHits (tb (acid), { noteOnAt (at, key) }, 9600);
                CHECK (pad == ref);
                CHECK (peak (pad, at, at + 2400) > 0.01f || ! port.gated (s));
                if (s == 0)
                    CHECK (playHits (tb (steps24), { noteOnAt (at, key) }, 9600) == ref);
            }
    }

    // A seed, Density and Scale set while stopped wait for the next clock to make the pattern again (the screen shows
    // the one before, PENDING): the pads play the steps that clock will play, the new pattern's.
    {
        const auto made = sequencerOf (seed, density, scale, root, octave, 16);
        int differ = 0;
        for (int s = 0; s < 16; ++s)
        {
            const int key = 36 + made.pitchOfStep (s) / 128;
            const auto pad = playHits (acid, { noteOnAt (at, 36 + s) }, 6400);
            CHECK (pad == playHits (notes (acid), { noteOnAt (at, key, made.accented (s) ? 1.0 : 0.6), noteOffAt (at + len, key) }, 6400));
            differ += pad != playHits (plus (acid, { { "Seed", seed ^ 0x5555 } }), { noteOnAt (at, 36 + s) }, 6400);
        }
        CHECK (differ >= 8);
    }

    // The Transpose knob applies to the pads' steps (0.9: no key transposes on hdslaveOS).
    {
        const auto up = sequencerOf (seed, density, scale, root, octave, 16, 12);
        auto ref = [&] (int s, uint64_t when) {
            const int key = 36 + up.pitchOfStep (s) / 128;
            return std::vector<Hit> { noteOnAt (when, key, up.accented (s) ? 1.0 : 0.6), noteOffAt (when + len, key) };
        };
        auto both = ref (3, at);
        for (const auto& h : ref (7, at + 6400))
            both.push_back (h);
        const auto first = playHits (tb (plus (acid, { { "Transpose", 12.0 } })), { noteOnAt (at, 36 + 3), noteOnAt (at + 6400, 36 + 7) }, 12800);
        CHECK (first == playHits (notes (acid), both, 12800));
    }

    // The pad's velocity: 100/127 or more accents a plain step (as Mode: Notes' accent); 99/127 does not. MIDI note
    // ons (0x90) and offs play the same as CLAP notes.
    {
        int plain = 0;
        while (plain < 16 && port.accented (plain))
            ++plain;
        CHECK (plain < 16);
        const int key = keyOf (plain);
        const auto loud = playHits (tb (acid), { noteOnAt (at, 36 + plain, 100.0 / 127.0) }, 9600);
        const auto soft = playHits (tb (acid), { noteOnAt (at, 36 + plain, 99.0 / 127.0) }, 9600);
        CHECK (loud == playHits (notes (acid), { noteOnAt (at, key, 1.0), noteOffAt (at + len, key) }, 9600));
        CHECK (soft == playHits (notes (acid), { noteOnAt (at, key, 0.6), noteOffAt (at + len, key) }, 9600));
        CHECK (loud != soft);
        CHECK (playHits (tb (acid), { midiAt (at, 0x90, 36 + plain, 76), midiAt (at + 128, 0x80, 36 + plain, 0) }, 9600) == soft);
    }

    // Two pads on one frame: the louder plays, once; on a tie, the later.
    {
        int other = 1;
        while (other < 16 && keyOf (other) == keyOf (0))
            ++other;
        CHECK (other < 16);
        const int a = 36, b = 36 + other;
        const auto onlyA = playHits (tb (acid), { noteOnAt (at, a, 0.9) }, 9600), onlyB = playHits (tb (acid), { noteOnAt (at, b, 0.9) }, 9600);
        CHECK (onlyA != onlyB && peak (onlyA, at, at + 2400) > 0.01f && peak (onlyB, at, at + 2400) > 0.01f);
        CHECK (playHits (tb (acid), { noteOnAt (at, a, 0.5), noteOnAt (at, b, 0.9) }, 9600) == onlyB);
        CHECK (playHits (tb (acid), { noteOnAt (at, a, 0.9), noteOnAt (at, b, 0.5) }, 9600) == onlyA);
        CHECK (playHits (tb (acid), { noteOnAt (at, a, 0.9), noteOnAt (at, b, 0.9) }, 9600) == onlyB);
        // The same pad twice on one frame (Melodee's on, on): once.
        CHECK (playHits (tb (acid), { noteOnAt (at, a, 0.9), noteOnAt (at, a, 0.9) }, 9600) == onlyA);
    }

    // On, on, off of one pad (Melodee retriggering it): the second on strikes again, both envelopes over (as Mode:
    // Notes' key let go and played again on that frame, to the bit); the one off does nothing. The MEG heard: a low
    // cutoff that Env Mod opens far; a quarter-note clock and Gate 95 % for a long step (475 ms).
    {
        const Patch meg = plus (acid, { { "Cutoff", 0.2 }, { "Resonance", 0.3 }, { "Env Mod", 0.9 }, { "Decay", 0.5 }, { "Gate", 0.95 },
                                        { "Clock Div", 1.0 } });
        const uint32_t long95 = padLength (0.95, 120.0, 1.0); // 22,799 frames (0.95 as a float is a hair under)
        const uint64_t again = 128 * 150; // 400 ms on
        int s = 0;
        while (s < 16 && port.accented (s))
            ++s;
        const int key = keyOf (s);
        const auto repeated = playHits (tb (meg), { noteOnAt (0, 36 + s), noteOnAt (again, 36 + s), noteOffAt (2 * again, 36 + s) }, 48000);
        const auto struck = playHits (notes (meg), { noteOnAt (0, key), noteOffAt (again, key), noteOnAt (again, key), noteOffAt (again + long95, key) }, 48000);
        const double before = rms (repeated, again - 2400, again), after = rms (repeated, again + 240, again + 2640);
        if (debug)
            std::printf ("debug pad on, on, off: rms %.4f before, %.4f after\n", before, after);
        CHECK (repeated == struck);
        CHECK (after > 1.5 * before);
        CHECK (repeated == playHits (tb (meg), { noteOnAt (0, 36 + s), noteOnAt (again, 36 + s) }, 48000)); // the off did nothing
        CHECK (peak (repeated, again + long95 - 2400, again + long95) > 1e-4f);
        CHECK (peak (repeated, again + long95 + 2400, 48000) < 1e-4f);         // the step's own end did
    }

    // Chokes, note offs and Melodee's silence (CC 120 and 123 on every channel, a choke of each key it played): a
    // note off or all notes off leaves the pad's step to its end; a choke of its key (or of every key) or All Sound
    // Off stops it there, as a note off stops a key in Mode: Notes.
    {
        const int s = 4, key = keyOf (s);
        const uint64_t cut = 1280;
        const auto whole = playHits (tb (acid), { noteOnAt (0, 36 + s) }, 9600);
        const auto stopped = playHits (notes (acid), { noteOnAt (0, key, port.accented (s) ? 1.0 : 0.6), noteOffAt (cut, key) }, 9600);
        CHECK (whole != stopped && peak (whole, 0, 2400) > 0.01f);
        std::vector<Hit> allOff { noteOnAt (0, 36 + s) }, storm { noteOnAt (0, 36 + s) };
        for (int ch = 0; ch < 16; ++ch)
        {
            allOff.push_back (midiAt (cut, 0xb0 | ch, 123, 0));
            storm.push_back (midiAt (cut, 0xb0 | ch, 120, 0));
            storm.push_back (midiAt (cut, 0xb0 | ch, 123, 0));
        }
        storm.push_back (chokeAt (cut, 36 + s));
        storm.push_back (noteOffAt (cut, 36 + s));
        CHECK (playHits (tb (acid), { noteOnAt (0, 36 + s), noteOffAt (cut, 36 + s) }, 9600) == whole);
        CHECK (playHits (tb (acid), allOff, 9600) == whole);
        CHECK (playHits (tb (acid), { noteOnAt (0, 36 + s), chokeAt (cut, 36 + s + 1) }, 9600) == whole);
        CHECK (playHits (tb (acid), { noteOnAt (0, 36 + s), chokeAt (cut, 36 + s) }, 9600) == stopped);
        CHECK (playHits (tb (acid), { noteOnAt (0, 36 + s), chokeAt (cut, -1) }, 9600) == stopped);
        CHECK (playHits (tb (acid), { noteOnAt (0, 36 + s), midiAt (cut, 0xb0, 120, 0) }, 9600) == stopped);
        CHECK (playHits (tb (acid), storm, 9600) == stopped);
        // A pad and a choke of it on one frame: nothing. While the sequencer plays and no pad sounds, an All Notes
        // Off storm alone changes nothing, to the bit; the full silence (All Sound Off among it) shuts the
        // sequencer's sounding gate until its next clock (0.5.2: it used to ring on), then the sequence goes on.
        CHECK (peak (playHits (tb (acid), { noteOnAt (cut, 36 + s), chokeAt (cut, 36 + s) }, 9600), 0, 9600) == 0.0f);
        std::vector<Hit> playingStorm, playingAllOff;
        for (const auto& h : storm)
            if (h.type != CLAP_EVENT_NOTE_ON)
                playingStorm.push_back ({ h.frame + 96000, h.type, h.key, h.velocity });
        for (const auto& h : allOff)
            if (h.type != CLAP_EVENT_NOTE_ON)
                playingAllOff.push_back ({ h.frame + 96000, h.type, h.key, h.velocity });
        CHECK (playHits (tb (acid), playingAllOff, 48000 * 3, playing) == playHits (tb (acid), {}, 48000 * 3, playing));
        const auto silenced = playHits (tb (acid), playingStorm, 48000 * 3, playing);
        CHECK (peak (silenced, 96000 + cut + 2400, 102000 - 600) < 1e-4f); // shut until the next clock (frame 102000)
        CHECK (peak (silenced, 102000, 48000 * 3) > 0.01f);                // and playing again after it
    }

    // While the host plays: a pattern (Semitone, a clean saw two octaves up) whose first three clocks open no gate.
    // Pads hit there sound as Mode: Notes' keys do with the sequencer unheard, to the bit, and so do they when the
    // host stops while one sounds (it plays to its end, as a key held by hand does) and once it has stopped.
    const Patch clean { { "Seed Mode", 1.0 }, { "Scale", 0.0 }, { "Density", -2.0 }, { "Octave", 2.0 }, { "Cutoff", 1.0 }, { "Resonance", 0.0 },
                        { "Env Mod", 0.0 }, { "Accent", 0.5 }, { "Volume", 1.0 }, { "Gate", 0.4 } };
    uint16_t quiet = 0;
    for (uint32_t s = 0x100; s < 0x4000 && quiet == 0; ++s)
    {
        auto t = sequencerOf ((uint16_t) s, -2, 0, 0, 2, 16);
        bool silent = true;
        for (int k = 0; k < 3; ++k)
            t.clock(), silent &= ! t.opened;
        if (silent)
            quiet = (uint16_t) s;
    }
    CHECK (quiet != 0);
    {
        const Patch p = plus (clean, { { "Seed", quiet } });
        const auto q = sequencerOf (quiet, -2, 0, 0, 2, 16);
        const uint32_t len40 = padLength (0.4, 120.0);
        auto keyAt = [&] (int step) { return 36 + q.pitchOfStep (step) / 128; };
        const auto pads = playHits (tb (p), { noteOnAt (1280, 36 + 3), noteOnAt (7680, 36 + 9, 1.0) }, 18000, playing);
        const auto ref = playHits (notes (p), { noteOnAt (1280, keyAt (3), q.accented (3) ? 1.0 : 0.6), noteOffAt (1280 + len40, keyAt (3)),
                                                noteOnAt (7680, keyAt (9), 1.0), noteOffAt (7680 + len40, keyAt (9)) }, 18000, playing);
        CHECK (pads == ref);
        CHECK (peak (pads, 1280, 1280 + 2000) > 0.05f && peak (pads, 7680, 7680 + 2000) > 0.05f);
        auto stopsAt = [] (uint64_t at) { return at < 8960 ? playingFrom (0.0, 120.0, rate48, at) : Transport { false, 120.0, 0.0 }; };
        const auto stopping = playHits (tb (p), { noteOnAt (7680, 36 + 9), noteOnAt (14080, 36 + 1) }, 24000, stopsAt);
        const auto stoppingRef = playHits (notes (p), { noteOnAt (7680, keyAt (9), q.accented (9) ? 1.0 : 0.6), noteOffAt (7680 + len40, keyAt (9)),
                                                        noteOnAt (14080, keyAt (1), q.accented (1) ? 1.0 : 0.6), noteOffAt (14080 + len40, keyAt (1)) },
                                           24000, stopsAt);
        CHECK (stopping == stoppingRef);
        CHECK (peak (stopping, 8960, 7680 + len40 - 100) > 0.05f && peak (stopping, 14080, 14080 + 2000) > 0.05f);
    }

    // The play head: the same pattern played for 6 s transposed +2 (the knob), and pads hit where
    // the pattern rests (two clocks without a gate). Each pad sounds its step's pitch, transposed (to 0.5 %), and is
    // gone before the next clock; every sequenced note starts where it does without the pads, at the same pitch: the
    // pads moved neither the play head nor the transposition. The pads report nothing to the host (no seed changed).
    {
        const Patch p = plus (clean, { { "Seed", quiet }, { "Gate", 0.5 }, { "Accent", 0.0 }, { "Transpose", 2.0 } }); // no accent sweep to bend the pitch read
        auto q = sequencerOf (quiet, -2, 0, 0, 2, 16, 2);
        const auto pitches = q; // the pattern's pitches with the transposition (the pads play these)
        std::vector<Hit> hits;
        std::vector<std::pair<uint64_t, int>> padAt; // frame, step
        bool restBefore = true;
        for (int k = 0; k < 48; ++k)
        {
            q.clock();
            const bool rest = ! q.opened;
            if (k >= 3 && rest && restBefore && padAt.size() < 8)
            {
                const uint64_t f = ((uint64_t) k * 6000 + 128) / 128 * 128 + 128; // a block's start, early in the step
                const int step = (k * 5 + 3) % 16;
                padAt.push_back ({ f, step });
                hits.push_back (noteOnAt (f, 36 + step, 0.6));
            }
            restBefore = rest;
            if (q.opened)
                q.halfStepPassed();
        }
        CHECK (padAt.size() >= 3);
        OutEvents out;
        const auto plain = playHits (tb (p), {}, 48000 * 6, playing);
        const auto padded = playHits (tb (p), hits, 48000 * 6, playing, 128, &out);
        CHECK (out.values.empty());
        // Onsets of the signal's envelope (its peak over the last 32 samples): the oscillator's phase differs after a pad,
        // and a note starting near a zero crossing would dip under the onset finder's quiet level in its first samples.
        auto envelope = [] (const std::vector<float>& x) {
            std::vector<float> e (x.size());
            for (size_t i = 0; i < x.size(); ++i)
                for (size_t j = i >= 31 ? i - 31 : 0; j <= i; ++j)
                    e[i] = std::max (e[i], std::fabs (x[j]));
            return e;
        };
        const auto a = onsets (envelope (plain)), b = onsets (envelope (padded));
        if (debug)
            std::printf ("debug pads while playing: %zu pads, %zu notes plain, %zu with the pads\n", padAt.size(), a.size(), b.size());
        CHECK (a.size() > 10 && b.size() == a.size() + padAt.size());
        for (const auto& [f, step] : padAt)
        {
            const double want = hzOf (pitches.pitchOfStep (step)), got = frequency (padded, f + 240, f + 2760);
            if (debug)
                std::printf ("debug pad at %llu, step %d: %.2f Hz, want %.2f\n", (unsigned long long) f, step + 1, got, want);
            CHECK (std::fabs (got / want - 1.0) < 0.005);
            CHECK (std::any_of (b.begin(), b.end(), [f = f] (long o) { return o >= (long) f && o < (long) f + 48; }));
            CHECK (peak (padded, f + 3000 + 2400, (f / 6000 + 1) * 6000) < 1e-4f && peak (plain, f, (f / 6000 + 1) * 6000) == 0.0f);
        }
        int compared = 0;
        for (long o : a)
        {
            const bool found = std::any_of (b.begin(), b.end(), [o] (long x) { return std::labs (x - o) <= 48; });
            CHECK (found);
            if (o + 2640 >= (long) plain.size())
                continue;
            const double x = frequency (plain, (size_t) o + 240, (size_t) o + 2640), y = frequency (padded, (size_t) o + 240, (size_t) o + 2640);
            CHECK (x > 0.0 && std::fabs (y / x - 1.0) < 0.005);
            ++compared;
        }
        CHECK (compared > 10);
    }

    // Play's frame and a clock's frame: a pad hit there gives way to the step the clock brings (the sequence plays as
    // without it, to the bit). 0.9: keys outside 36 - 51 are pads of other banks, and transpose nothing: hit on Play's
    // frame and a clock's, the sequence plays as without them, to the bit (52, 35, 72, 84, 62 with Steps 24).
    {
        auto fromStop = [] (uint64_t at) { return at < 2560 ? Transport { false, 120.0, 0.0 } : playingFrom (0.0, 120.0, rate48, at - 2560); };
        const auto none = playHits (tb (acid), {}, 2560 + 120000, fromStop);
        CHECK (playHits (tb (acid), { noteOnAt (2560, 40), noteOnAt (2560 + 96000, 45, 1.0) }, 2560 + 120000, fromStop) == none);
        CHECK (peak (none, 2560, 2560 + 96000) > 0.05f);
        CHECK (playHits (tb (acid), { noteOnAt (2560, 52), noteOnAt (2560 + 96000, 72, 1.0) }, 2560 + 120000, fromStop) == none);
        CHECK (playHits (tb (acid), { noteOnAt (2560, 35), noteOnAt (2560 + 96000, 84, 1.0) }, 2560 + 120000, fromStop) == none);
        const Patch steps24 = plus (acid, { { "Steps", 24.0 } });
        CHECK (playHits (tb (steps24), { noteOnAt (2560, 62) }, 2560 + 120000, fromStop) == playHits (tb (steps24), {}, 2560 + 120000, fromStop));
    }

    // Mode: Notes: the same notes are a keyboard, chromatic from C2 (36) at 0 V, held until let go: E2 and D#3, not the
    // steps' pitches. Switching to TB-3PO stops the key sounding; there the pads play steps again (to the bit as if it
    // had been TB-3PO all along); switching back stops the pad's step.
    {
        const auto keys = playHits (notes (clean), { noteOnAt (0, 40), noteOffAt (24000, 40), noteOnAt (30000, 51), noteOffAt (60000, 51) }, 64000);
        const double e2 = frequency (keys, 2400, 22000), ds3 = frequency (keys, 32400, 58000);
        if (debug)
            std::printf ("debug Mode: Notes keys: %.2f Hz (E2 82.41), %.2f Hz (D#3 155.56)\n", e2, ds3);
        CHECK (std::fabs (e2 / 82.407 - 1.0) < 0.003 && std::fabs (ds3 / 155.563 - 1.0) < 0.003);
        CHECK (peak (keys, 24000 + 2400, 30000) < 1e-4f && peak (keys, 60000 + 2400, 64000) < 1e-4f);
        CHECK (peak (keys, 20000, 23900) > 0.05f); // held past where a pad's step would end
        // 0.9 leaves Mode: Notes chromatic, as 0.8.2 played it: the bank rule is the step pads' alone. Bank B's first pad
        // (52) plays E3, 16 semitones over pad 1, not C3; 68 G#4, 84 C6, 35 B1, each at 2^((key - 36) / 12) x C2.
        auto one = [&] (int key) { return playHits (notes (clean), { noteOnAt (0, key), noteOffAt (24000, key) }, 26400); };
        for (int key : { 52, 68, 84, 35 })
        {
            const double want = 65.406 * std::exp2 ((key - 36) / 12.0), got = frequency (one (key), 2400, 22000);
            if (debug)
                std::printf ("debug Mode: Notes key %d: %.2f Hz, want %.2f\n", key, got, want);
            CHECK (std::fabs (got / want - 1.0) < 0.003);
        }
        CHECK (one (52) != one (48));
        Instance a;
        a.setup (notes (acid));
        std::vector<float> l, r, l2, r2;
        a.render (12800, 128, l, r, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 1280) a.set (e, "Mode", 0.0);
            if (at == 2560) e.note (0, CLAP_EVENT_NOTE_ON, 36 + 4, 0.6);
        });
        CHECK (l == playHits (tb (acid), { noteOnAt (2560, 36 + 4) }, 12800));
        Instance b;
        b.setup (tb (acid));
        b.render (12800, 128, l2, r2, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 36 + 4, 0.6);
            if (at == 1280) b.set (e, "Mode", 1.0);
            if (at == 2560) e.note (0, CLAP_EVENT_NOTE_ON, 40, 0.6);
        });
        const int key = keyOf (4);
        CHECK (l2 == playHits (notes (acid), { noteOnAt (0, key, port.accented (4) ? 1.0 : 0.6), noteOffAt (1280, key), noteOnAt (2560, 40) }, 12800));
    }

    // The same output for any block size (128, 37, 1, 4096 frames), with pads inside blocks (two on one frame, on,
    // on, off, a choke, MIDI ones and All Sound Off, a pad past 16 with Steps 24), a transposing note, playing and stopped.
    for (bool host : { true, false })
    {
        const std::vector<Hit> hits { noteOnAt (20011, 40, 0.7), noteOnAt (30001, 62, 0.8), noteOnAt (40003, 45, 1.0), noteOnAt (50021, 36, 0.5),
                                      noteOnAt (50021, 38, 0.9), noteOnAt (61007, 59), noteOffAt (61500, 59), noteOnAt (70001, 41), noteOnAt (71001, 41),
                                      noteOffAt (72001, 41), noteOnAt (80001, 44), chokeAt (81013, 44), midiAt (90001, 0x90, 47, 90), midiAt (91001, 0xb0, 120, 0),
                                      midiAt (100003, 0x90, 50, 127), midiAt (100003, 0x80, 50, 0), noteOnAt (110007, 53) };
        const Patch p = tb (plus (acid, { { "Steps", 24.0 } }));
        auto t = [host] (uint64_t at) { return host ? playingFrom (0.0, 133.0, rate48, at) : Transport { false, 133.0, 0.0 }; };
        const auto at128 = playHits (p, hits, 48000 * 3, t, 128);
        CHECK (peak (at128, 20011, 20011 + 1000) > 0.01f);
        for (uint32_t block : { 37u, 1u, 4096u })
            CHECK (playHits (p, hits, 48000 * 3, t, block) == at128);
    }
}

// Steps 17 - 32 have no pad, and hdslaveOS keeps Shift + Push: stopped, STEP EDIT's wheel plays each as it reaches it,
// as Shift + Push would from a host that sends it. Steps 1 - 16 stay the pads', and the song's playing is left alone.
void testWheelAudition()
{
    mpcHost = true;
    const Patch p { { "Seed Mode", 1 }, { "Seed", 0x1234 }, { "Steps", 32 }, { "Density", 7 } };
    auto silent = [] (const std::vector<float>& x) { return std::all_of (x.begin(), x.end(), [] (float v) { return std::fabs (v) < 1e-4f; }); };
    auto page = [&p] (const std::vector<std::array<int, 3>>& keys, const std::function<Transport (uint64_t)>& transport, double notes) {
        Instance a;
        a.setup (p);
        a.setup ({ { "Mode", notes } });
        const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
        std::vector<float> l, r;
        a.render (64, 64, l, r, transport);
        for (const auto& [kind, amount, shift] : keys)
        {
            const melodee_screen_input_t e { (uint32_t) kind, amount, (uint32_t) shift };
            CHECK (screen->input (a.plugin, &e));
        }
        a.render (4800, 64, l, r, [&] (uint64_t at) { return transport (at + 64); });
        return l;
    };
    using Keys = std::vector<std::array<int, 3>>;
    const std::array<int, 3> open { SAMPLE_SCREEN_STEP, -1, 0 }, hear { SAMPLE_SCREEN_PUSH, 0, 1 };
    auto wheel = [] (int n) { return std::array<int, 3> { SAMPLE_SCREEN_WHEEL, n, 0 }; };
    auto playing = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };
    for (int s : { 16, 17, 31 })
    {
        const auto heard = page (Keys { open, wheel (s) }, stoppedTransport, 0);
        CHECK (! silent (heard));
        CHECK (heard == page (Keys { open, wheel (s), hear }, stoppedTransport, 0));
        CHECK (heard != page (Keys { open, wheel (s), wheel (-1), hear }, stoppedTransport, 0)); // its own pitch or accent
        CHECK (silent (page (Keys { open, wheel (s) }, stoppedTransport, 1))); // Mode: Notes has no steps
        CHECK (page (Keys { open, wheel (s) }, playing, 0) == page (Keys { open }, playing, 0));
    }
    CHECK (silent (page (Keys { open, wheel (15) }, stoppedTransport, 0)));
    CHECK (silent (page (Keys { open, wheel (15), wheel (-3), wheel (2) }, stoppedTransport, 0)));
    mpcHost = false, pageKeys = 0;
}

#ifndef __arm__ // not in the SP-16 suite, which runs under emulation
// The page saves a mutated pattern while the audio thread reads it: each read is one whole save, never parts of two, and
// the last save arrives. (A race: a few million saves, their ends meeting reads at many offsets.)
void testWholeSaves()
{
    long torn = 0, reads = 0;
    bool last = true;
    for (int round = 0; round < 10; ++round)
    {
        slink::sp16::SeedEdits bank;
        std::atomic<uint32_t> edits { 0 };
        std::atomic<bool> saving { true };
        CHECK (bank.prepare ({}, 0));
        bank.projectEditSeq = &edits;
        const uint32_t saves = 500000;
        slink::sp16::StepEdits got { 7 };
        std::thread audio ([&] {
            uint32_t version = ~0u, seen = ~0u;
            while (saving || edits.load() != seen)
            {
                const uint32_t now = edits.load (std::memory_order_relaxed);
                if (now == seen) continue;
                std::atomic_thread_fence (std::memory_order_acquire);
                seen = now;
                if (! bank.readIfChanged (7, version, got)) continue;
                ++reads;
                torn += std::any_of (got.cells.begin(), got.cells.end(), [&] (uint16_t c) { return c != got.cells[0]; });
            }
        });
        for (uint32_t mix = 1; mix <= saves; ++mix)
        {
            uint16_t cells[32];
            std::fill (std::begin (cells), std::end (cells), (uint16_t) (mix % 100 + 1));
            bank.keep (mix, 7, cells);
            for (volatile uint32_t k = 0; k < mix % 30; k = k + 1) {}
        }
        saving = false;
        audio.join();
        last &= got.cells[0] == saves % 100 + 1;
    }
    CHECK (reads > 0);
    CHECK (torn == 0);
    CHECK (last);
}

// Waits for the other thread of a race, and lets it run where the two share a processor.
template <class Ready> void waitFor (Ready ready)
{
    for (unsigned n = 0; ! ready(); ++n)
        if (n > 10000) std::this_thread::yield();
}

// An edit the host makes while the page saves a mutated pattern stands: once a save is told as made, nothing of it is
// still to be written. (A race too: each save meets an edit of its last step.)
void testEditDuringSave()
{
    slink::sp16::SeedEdits bank;
    CHECK (bank.prepare ({}, 0));
    const uint32_t saves = 1000000;
    std::atomic<uint32_t> asked { 0 }, edited { 0 };
    std::thread audio ([&] {
        for (uint32_t mix = 1; mix <= saves; ++mix)
        {
            waitFor ([&] { return asked.load (std::memory_order_acquire) >= mix; });
            waitFor ([&] { return bank.kept (mix); });
            bank.set (7, 31, slink::sp16::StepLane::accent, 1);
            edited.store (mix, std::memory_order_release);
        }
    });
    uint32_t lost = 0;
    uint16_t cells[32];
    std::fill (std::begin (cells), std::end (cells), (uint16_t) 5);
    for (uint32_t mix = 1; mix <= saves; ++mix)
    {
        asked.store (mix, std::memory_order_release);
        bank.keep (mix, 7, cells);
        waitFor ([&] { return edited.load (std::memory_order_acquire) >= mix; });
        lost += bank.cell (7, 31) == 5;
    }
    audio.join();
    CHECK (lost == 0);
}

// The same in the plug-in: a pot's edit in the block that runs while the page's own edit saves the mutated pattern.
// Both edits stand, on either side of the save, and the other steps play on as they did. (A save takes some tens of
// nanoseconds, so few of these meet one. With keep() slowed by hand to microseconds most do: a keep() that both threads
// may enter then lost two edits of three.)
void testEditsAtOnce()
{
    constexpr clap_id base = 0x1600;
    mpcHost = true;
    Instance a;
    const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
    CHECK (screen != nullptr);
    std::vector<float> l, r, blockL, blockR;
    auto stop = [&] { a.render (128, 128, l, r, stoppedTransport); a.plugin->on_main_thread (a.plugin); };
    auto readings = [&] {
        std::array<double, 128> v {};
        for (clap_id k = 0; k < 128; ++k) a.params->get_value (a.plugin, base + k, &v[k]);
        return v;
    };
    a.setup ({ { "Mutate", 0.3 }, { "Steps", 32 }, { "Density", 3 } });
    melodee_screen_input_t e { SAMPLE_SCREEN_STEP, -1, 0 };
    CHECK (screen->input (a.plugin, &e));
    e = { SAMPLE_SCREEN_WHEEL, 3, 0 };
    CHECK (screen->input (a.plugin, &e)); // the page's edits: step 4's gate
    const int trials = 1000;
    std::atomic<int> go { 0 }, done { 0 };
    std::thread audio ([&] {
        for (int trial = 1; trial <= trials; ++trial)
        {
            waitFor ([&] { return go.load (std::memory_order_acquire) >= trial; });
            for (volatile int k = 0; k < trial % 31; k = k + 1) {}
            a.render (32, 32, blockL, blockR, stoppedTransport, [&] (uint64_t, uint32_t, Events& in) { in.param (0, base + 4 * 31, trial % 2 ? 24 : -24); });
            done.store (trial, std::memory_order_release);
        }
    });
    int pots = 0, pages = 0, rest = 0, mixes = 0;
    for (int trial = 1; trial <= trials; ++trial)
    {
        a.setup ({ { "Seed Mode", 0 } });
        stop();
        a.render (256, 256, l, r, [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }); // Play: another mix
        stop();
        mixes += a.value ("Seed Mode") == 0.0;
        const auto before = readings();
        e = { SAMPLE_SCREEN_PUSH, 0, 0 };
        go.store (trial, std::memory_order_release);
        for (volatile int k = 0; k < trial % 37; k = k + 1) {}
        screen->input (a.plugin, &e);
        waitFor ([&] { return done.load (std::memory_order_acquire) >= trial; });
        stop();
        const auto after = readings();
        pots += after[4 * 31] != (trial % 2 ? 24 : -24);
        pages += after[4 * 3 + 1] == before[4 * 3 + 1];
        for (size_t k = 0; k < 128; ++k) rest += k != 4 * 31 && k != 4 * 3 + 1 && after[k] != before[k];
    }
    audio.join();
    CHECK (mixes == trials);
    CHECK (pots == 0);
    CHECK (pages == 0);
    CHECK (rest == 0);
    mpcHost = false, pageKeys = 0;
}
#endif

// On the MPC, Shift + Push is Back and Shift + Minus / Plus undo and redo, on every page: no hint may name them. (The
// page takes them from a host that does send them: testMpcStepPage.)
void testPageHints (const char* path)
{
    std::FILE* f = std::fopen (path, "rb");
    CHECK (f != nullptr);
    if (f == nullptr) return;
    std::string bytes;
    char buffer[65536];
    for (size_t n; (n = std::fread (buffer, 1, sizeof buffer, f)) > 0;)
        bytes.append (buffer, n);
    std::fclose (f);
    auto prints = [&] (const char* text) { return bytes.find (text) != std::string::npos; };
    CHECK (! prints ("SHIFT PUSH") && ! prints ("SHIFT + PUSH"));
    CHECK (! prints ("SHIFT +/-"));
    CHECK (prints ("SHIFT + WHEEL  PITCH   PADS  STEPS 1-16")); // these do reach it
}

// 0.5.1: the host's tempo is held to 1 - 1000 BPM, and the sequencer's gate timer to 4e9 frames, as a pad's already
// was. In 0.5.0 a tempo of 0.0001 BPM overflowed the gate timer (an eighth at Gate 50 %: 7.2e9 frames, cast to 32
// bits), a pad's step lasted 4e9 frames, and an infinite tempo made every clock due at once, forever.
// 0.9: the drum map Melodee reads from the library (plugin/drum_map.h): its pads play as Drums, A01 - A16 on 36 - 51
// whatever the octave or key, and - / + move the bank. 16 voices with a name, notes 36 - 51, each once.
void testPadMap (const char* path)
{
    std::FILE* f = std::fopen (path, "rb");
    CHECK (f != nullptr);
    if (f == nullptr) return;
    std::string bytes;
    char buffer[65536];
    for (size_t n; (n = std::fread (buffer, 1, sizeof buffer, f)) > 0;)
        bytes.append (buffer, n);
    std::fclose (f);
    const size_t at = bytes.find ("{\"pad_layout\":\"drums\"");
    CHECK (at != std::string::npos);
    if (at == std::string::npos) return;
    const std::string json = bytes.substr (at, bytes.find ('\0', at) - at);
    CHECK (bytes.find ("\"pad_layout\"", at + 2) == std::string::npos); // the one map
    CHECK (json.find ("\"name\":\"hdslave Slink\"") != std::string::npos && json.back() == '}');
    int voices = 0;
    for (size_t i = json.find ("\"note\":"); i != std::string::npos; i = json.find ("\"note\":", i + 1))
        ++voices;
    CHECK (voices == 16);
    for (int k = 0; k < 16; ++k)
        CHECK (json.find ("{\"name\":\"Step " + std::to_string (k + 1) + "\",\"note\":" + std::to_string (36 + k) + "}") != std::string::npos);
    // the bank rule itself: A - D are 0, +1, +2, +3 octaves; held to -2 .. +3
    CHECK (slink::padOf (36).slot == 0 && slink::padOf (36).shift == 0 && slink::padOf (51).slot == 15);
    CHECK (slink::padOf (52).slot == 0 && slink::padOf (52).shift == 12 && slink::padOf (68).shift == 24);
    CHECK (slink::padOf (84).slot == 0 && slink::padOf (84).shift == 36 && slink::padOf (99).slot == 15 && slink::padOf (127).shift == 36);
    CHECK (slink::padOf (35).slot == 15 && slink::padOf (35).shift == -12 && slink::padOf (0).shift == -24);
}

void testTempoLimits()
{
    const double inf = std::numeric_limits<double>::infinity();
    auto peak = [] (const std::vector<float>& x, size_t from, size_t to) {
        float m = 0;
        for (size_t i = from; i < to && i < x.size(); ++i) m = std::max (m, std::fabs (x[i]));
        return m;
    };
    auto lastSound = [] (const std::vector<float>& x) { // the last frame not exactly 0 (-1: none)
        long i = (long) x.size() - 1;
        while (i >= 0 && x[(size_t) i] == 0.0f) --i;
        return i;
    };
    auto bounded = [] (const std::vector<float>& x) {
        bool ok = true;
        for (float s : x) ok &= std::isfinite (s) && std::fabs (s) <= 1.0f;
        return ok;
    };
    // The host playing at `bpm`, its place moving at `placeBpm` from the top.
    auto told = [] (double bpm, double placeBpm) {
        return [bpm, placeBpm] (uint64_t at) { return Transport { true, bpm, (double) at * placeBpm / 60.0 / rate48 }; };
    };
    auto stoppedAt = [] (double bpm) { return [bpm] (uint64_t) { return Transport { false, bpm, 0.0 }; }; };
    Patch p = timingPatch (0x303);
    p.push_back ({ "Density", -7.0 });
    p.push_back ({ "Gate", 0.5 });

    // The sequencer at 0.0001 BPM plays as at 1 BPM, to the bit: Play's step (gated, not sliding) sounds for Gate's
    // share of a 1-BPM eighth (720,000 frames), then its gate shuts (the next clock is 1,440,000 frames on at 1 BPM).
    {
        const auto t = sequencerOf (0x303, -7, slink::appletDefaultScale, 0, 0, 16);
        CHECK (t.gated (1) && ! t.slid (1));
        Patch eighths = p;
        CHECK (std::string (slink::clockDivChoices[3]) == "1/8" && slink::clockDivBeats[3] == 0.5);
        eighths.push_back ({ "Clock Div", 3.0 }); // 1/8
        const uint32_t frames = 720000 + 9600;
        const auto slow = playHits (eighths, {}, frames, told (0.0001, 0.0001)), one = playHits (eighths, {}, frames, told (1.0, 1.0));
        const long shut = (long) padLength (0.5, 1.0, 0.5);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug 0.0001 BPM: last sound at %ld (1 BPM: %ld), the gate due to shut at %ld\n", lastSound (slow), lastSound (one), shut);
        CHECK (slow == one);
        CHECK (peak (slow, 0, 4800) > 0.01f && std::labs (lastSound (slow) - shut) <= 2);
    }
    // A pad's step, the host stopped: at 0.0001 BPM as at 1 BPM (Gate's share of a 1-BPM sixteenth: 360,000 frames);
    // at 5000 BPM and an infinite tempo as at 1000 BPM (360 frames, then the VCA's release).
    {
        const std::vector<Hit> pad { noteOnAt (0, 36) };
        const auto slow = playHits (p, pad, 370000, stoppedAt (0.0001)), one = playHits (p, pad, 370000, stoppedAt (1.0));
        CHECK (slow == one && std::labs (lastSound (slow) - (long) padLength (0.5, 1.0)) <= 2);
        const auto fast = playHits (p, pad, 4800, stoppedAt (5000.0)), endless = playHits (p, pad, 4800, stoppedAt (inf));
        const auto top = playHits (p, pad, 4800, stoppedAt (1000.0));
        CHECK (fast == top && endless == top);
        CHECK (peak (top, 0, 300) > 0.01f && lastSound (top) > (long) padLength (0.5, 1000.0) && lastSound (top) < 2400 + (long) padLength (0.5, 1000.0));
    }
    // Playing at 5000 BPM (sixteenths 144 frames apart), or at an infinite tempo with the host's place moving at
    // 120 BPM: the steps come where the host's place puts them and their gates are timed at 1000 BPM, the same to the
    // bit as a host telling 1000 BPM at that place; the output stays a number within full scale.
    {
        const auto fast = playHits (p, {}, 48000, told (5000.0, 5000.0)), fastAt1000 = playHits (p, {}, 48000, told (1000.0, 5000.0));
        const auto endless = playHits (p, {}, 48000, told (inf, 120.0)), endlessAt1000 = playHits (p, {}, 48000, told (1000.0, 120.0));
        CHECK (fast == fastAt1000 && endless == endlessAt1000);
        CHECK (bounded (fast) && bounded (endless) && peak (fast, 0, 48000) > 0.01f && peak (endless, 0, 48000) > 0.01f);
    }
}

// A generated seed is a display update. Keep it until the host accepts it, unless a
// newer preset or host edit supersedes it while its event buffer is full.
void testSeedOutputRetry()
{
    enum class Retry { process, activeFlush, inactiveFlush, recall, edit };
    for (const auto mode : {Retry::process,Retry::activeFlush,Retry::inactiveFlush,Retry::recall,Retry::edit})
    {
        Instance a;
        a.setup({{"Seed Mode",0}});
        const auto seed = a.id("Seed");
        OutEvents out;
        out.rejectedParam = seed;
        std::vector<float> left,right;
        a.render(128,128,left,right,stoppedTransport,[&](uint64_t,uint32_t,Events& e) {
            e.param(0,a.id("Regen"),1);
        },&out);
        const double generated = a.value("Seed");
        const auto isSeed = [&](const auto& v) { return v.first == seed; };
        CHECK(std::none_of(out.values.begin(),out.values.end(),isSeed));
        out.rejectedParam = CLAP_INVALID_ID;
        Events edits;
        if (mode == Retry::inactiveFlush)
        {
            a.plugin->stop_processing(a.plugin);
            a.plugin->deactivate(a.plugin);
        }
        if (mode == Retry::recall) CHECK(a.loadPreset("root-pulse"));
        if (mode == Retry::edit) edits.param(0,seed,12345);
        if (mode == Retry::process)
            a.render(128,128,left,right,stoppedTransport,{},&out);
        else
            a.params->flush(a.plugin,&edits.in,&out.out);
        Events empty;
        a.params->flush(a.plugin,&empty.in,&out.out);
        const int count = int(std::count_if(out.values.begin(),out.values.end(),isSeed));
        if (mode == Retry::recall || mode == Retry::edit)
        {
            CHECK(count == 0);
            CHECK(a.value("Seed") == (mode == Retry::edit ? 12345 : 0x303));
        }
        else
        {
            CHECK(count == 1);
            for (size_t i=0; i<out.values.size(); ++i)
                if (isSeed(out.values[i]))
                {
                    CHECK(out.values[i].second == generated && (out.flags[i] & CLAP_EVENT_DONT_RECORD));
                    CHECK(out.times[i] == (mode == Retry::process ? 127u : 0u));
                }
        }
        if (mode == Retry::inactiveFlush)
        {
            CHECK(a.plugin->activate(a.plugin,a.rate,1,4096));
            CHECK(a.plugin->start_processing(a.plugin));
        }
    }
}

// A full host output queue can postpone the automatic return to zero. Retrying
// that report must not run the button's sequencer action again.
void testButtonReleaseRetry()
{
    enum class FirstCall { process, flush, noOutput };
    for (const char* name : {"Regen", "Seed Back"})
    {
        for (auto first : {FirstCall::process, FirstCall::flush, FirstCall::noOutput})
        {
            Instance a;
            a.setup({{"Seed Mode",0}});
            const auto button = a.id(name);
            OutEvents out;
            out.rejectedParam = button;
            std::vector<float> left, right;
            Events press;
            press.param(0,button,1);
            const int requestsBefore = processRequests;
            if (first != FirstCall::process)
                a.params->flush(a.plugin,&press.in,first == FirstCall::noOutput ? nullptr : &out.out);
            else
                a.render(128,128,left,right,stoppedTransport,[&](uint64_t,uint32_t,Events& e) {
                    e.param(17,button,1);
                },&out);
            CHECK(processRequests > requestsBefore);
            // A block takes the press (one made in a flush acts in the next block); the release is still refused.
            a.render(128,128,left,right,stoppedTransport,{},&out);
            const auto seed = a.value("Seed");
            out.rejectedParam = CLAP_INVALID_ID;
            Events none;
            a.params->flush(a.plugin,&none.in,&out.out);
            a.params->flush(a.plugin,&none.in,&out.out);
            const std::pair<clap_id,double> release{button,0};
            CHECK(std::count(out.values.begin(),out.values.end(),release)==1);
            for (size_t i=0; i<out.values.size(); ++i)
                if (out.values[i]==release) CHECK(out.flags[i]==0 && out.times[i]==0); // recordable, at the flush's frame
            // The resent release does not press again: the next block keeps the seed.
            a.render(128,128,left,right,stoppedTransport,{},&out);
            CHECK(a.value(name)==0 && a.value("Seed")==seed);
        }
    }
}

// 0.9.22 review: an inactive flush with no output queue keeps a refused report for later and asks for no flush from
// inside it (a host that answered with another such flush would loop).
void testNullFlushNoLoop()
{
    Instance a;
    a.setup({{"Seed Mode",0}});
    const auto button = a.id("Regen");
    OutEvents out;
    out.rejectedParam = button;
    std::vector<float> left,right;
    a.render(128,128,left,right,stoppedTransport,[&](uint64_t,uint32_t,Events& e) { e.param(0,button,1); },&out);
    a.plugin->stop_processing(a.plugin);
    a.plugin->deactivate(a.plugin);
    const int before = flushes;
    Events empty;
    a.params->flush(a.plugin,&empty.in,nullptr);
    a.params->flush(a.plugin,&empty.in,nullptr);
    CHECK(flushes == before);
    out.rejectedParam = CLAP_INVALID_ID;
    a.params->flush(a.plugin,&empty.in,&out.out);
    const std::pair<clap_id,double> release{button,0};
    CHECK(std::count(out.values.begin(),out.values.end(),release)==1);
    CHECK(a.plugin->activate(a.plugin,a.rate,1,4096));
    CHECK(a.plugin->start_processing(a.plugin));
}

// 0.9.22 review: a button pressed through a flush while inactive does nothing, and reports itself released as it does
// when active, so a host's copy never stays pressed. Refused, the release waits for the next flush.
void testInactiveButtonRelease()
{
    for (const char* name : {"Regen","Seed Back"})
    {
        for (bool refuse : {false,true})
        {
            Instance a;
            a.setup({{"Seed Mode",1},{"Seed",0x1234}});
            const auto button = a.id(name);
            a.plugin->stop_processing(a.plugin);
            a.plugin->deactivate(a.plugin);
            OutEvents out;
            if (refuse) out.rejectedParam = button;
            Events press;
            press.param(0,button,1);
            a.params->flush(a.plugin,&press.in,&out.out);
            if (refuse)
            {
                out.rejectedParam = CLAP_INVALID_ID;
                Events none;
                a.params->flush(a.plugin,&none.in,&out.out);
            }
            const std::pair<clap_id,double> release{button,0};
            CHECK(std::count(out.values.begin(),out.values.end(),release)==1);
            for (size_t i=0; i<out.values.size(); ++i)
                if (out.values[i]==release) CHECK(out.flags[i]==0 && out.times[i]==0);
            CHECK(a.value(name)==0 && a.value("Seed")==0x1234);
            CHECK(a.plugin->activate(a.plugin,a.rate,1,4096));
            CHECK(a.plugin->start_processing(a.plugin));
            std::vector<float> left,right;
            a.render(128,128,left,right,stoppedTransport,{},&out);
            CHECK(a.value("Seed")==0x1234); // the inactive press did not act later either
        }
    }
}

// 0.9.22 review: a value the page set that the host refuses asks to be run again (or flushed, inactive), so a host
// that puts the instrument to sleep still hears it.
void testScreenReportRetry()
{
    for (bool active : {true,false})
    {
        Instance a;
        auto* screen = static_cast<const melodee_screen_t*>(a.plugin->get_extension(a.plugin,MELODEE_SCREEN_CLAP));
        a.setup({{"Seed Mode",1},{"Seed",0x1234}});
        std::vector<float> left,right;
        a.render(128,128,left,right,stoppedTransport,{});
        const auto seed = a.id("Seed");
        if (!active)
        {
            a.plugin->stop_processing(a.plugin);
            a.plugin->deactivate(a.plugin);
        }
        melodee_screen_input_t e {MELODEE_SCREEN_WHEEL,3,0};
        CHECK(screen->input(a.plugin,&e));
        const double dialled = a.value("Seed");
        CHECK(dialled == 0x1237);
        OutEvents out;
        out.rejectedParam = seed;
        const int processBefore = processRequests, flushesBefore = flushes;
        Events none;
        if (active) a.render(128,128,left,right,stoppedTransport,{},&out);
        else a.params->flush(a.plugin,&none.in,&out.out);
        CHECK(active ? processRequests > processBefore : flushes > flushesBefore);
        out.rejectedParam = CLAP_INVALID_ID;
        if (active) a.render(128,128,left,right,stoppedTransport,{},&out);
        else a.params->flush(a.plugin,&none.in,&out.out);
        const std::pair<clap_id,double> report{seed,dialled};
        CHECK(std::count(out.values.begin(),out.values.end(),report)==1);
        if (!active)
        {
            CHECK(a.plugin->activate(a.plugin,a.rate,1,4096));
            CHECK(a.plugin->start_processing(a.plugin));
        }
    }
}

// A value the host sets in the same block or flush as a page edit it has not yet heard wins: the host never hears the
// page's older value after its own, so its copy ends where the engine does. A host value for another parameter leaves
// the page's report alone.
void testHostValueBeatsScreenReport()
{
    enum Mode { sameBlock, laterFrame, afterRefusal, activeFlush, inactiveFlush, otherParameter };
    for (int mode = sameBlock; mode <= otherParameter; ++mode)
    {
        Instance a;
        auto* screen = static_cast<const melodee_screen_t*>(a.plugin->get_extension(a.plugin,MELODEE_SCREEN_CLAP));
        a.setup({{"Seed Mode",1},{"Seed",0x1234}});
        std::vector<float> left,right;
        a.render(128,128,left,right,stoppedTransport,{});
        const auto seed = a.id("Seed"), cutoff = a.id("Cutoff");
        if (mode == inactiveFlush)
        {
            a.plugin->stop_processing(a.plugin);
            a.plugin->deactivate(a.plugin);
        }
        melodee_screen_input_t e {MELODEE_SCREEN_WHEEL,3,0};
        CHECK(screen->input(a.plugin,&e));
        const double dialled = a.value("Seed");
        CHECK(dialled == 0x1237);
        const double host = 0x2000;
        OutEvents out;
        if (mode == afterRefusal)
        {
            out.rejectedParam = seed;
            a.render(128,128,left,right,stoppedTransport,{},&out);
            out.rejectedParam = CLAP_INVALID_ID;
        }
        if (mode == activeFlush || mode == inactiveFlush)
        {
            Events in;
            in.param(0,seed,host);
            a.params->flush(a.plugin,&in.in,&out.out);
        }
        else
            a.render(128,128,left,right,stoppedTransport,[&](uint64_t,uint32_t,Events& ev) {
                if (mode == otherParameter) ev.param(0,cutoff,0.25);
                else ev.param(mode == laterFrame ? 77 : 0,seed,host);
            },&out);
        const double expect = mode == otherParameter ? dialled : host;
        CHECK(a.value("Seed") == expect);
        int reports = 0;
        for (const auto& [id,v] : out.values)
            if (id == seed) { CHECK(v == expect); ++reports; }
        if (mode == otherParameter) CHECK(reports == 1);
        // A page edit after the host's value is the newer one: the host hears it.
        CHECK(screen->input(a.plugin,&e));
        const double again = a.value("Seed");
        CHECK(again != expect);
        OutEvents later;
        Events none;
        if (mode == inactiveFlush) a.params->flush(a.plugin,&none.in,&later.out);
        else a.render(128,128,left,right,stoppedTransport,{},&later);
        const std::pair<clap_id,double> report{seed,again};
        CHECK(std::count(later.values.begin(),later.values.end(),report)==1);
        if (mode == inactiveFlush)
        {
            CHECK(a.plugin->activate(a.plugin,a.rate,1,4096));
            CHECK(a.plugin->start_processing(a.plugin));
        }
    }
}

// 0.5.2 (master review fixes): panic closes a sequencer gate, a scale change requantizes the held transposition,
// self-set seed events are DONT_RECORD, nan/inf text is refused, a null flush is safe, CC 121 centres bend and the
// wheel, a state loaded over a sounding note settles at once, Play's window no longer depends on the block size,
// and a state from a newer version is refused.
void testMasterFixes()
{
    auto peak = [] (const std::vector<float>& x, size_t from, size_t to) {
        float m = 0;
        for (size_t i = from; i < to && i < x.size(); ++i) m = std::max (m, std::fabs (x[i]));
        return m;
    };
    auto playing = [] (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); };

    // Panic while the sequencer's gate is open (half notes at Gate 95 %: the gate is still open at frame 10000):
    // CC 120 and a choke of every key each silence it within a block (then the VCA release); the sequence itself
    // goes on at the next clock (frame 48000).
    {
        Patch p = timingPatch (0x303);
        p.push_back ({ "Density", -7.0 });
        p.push_back ({ "Gate", 0.95 });
        p.push_back ({ "Clock Div", 0.0 }); // 1/2
        for (const auto& hit : std::vector<Hit> { midiAt (10000, 0xb0, 120, 0), chokeAt (10000, -1) })
        {
            const auto x = playHits (p, { hit }, 60000, playing);
            CHECK (peak (x, 1000, 9000) > 0.01f);
            CHECK (peak (x, 14000, 47000) < 1e-4f);
            CHECK (peak (x, 49000, 59000) > 0.01f);
        }
    }
    // A scale change requantizes the held transposition: Transpose +1 is a semitone in Semitone and nothing in
    // Pentatonic maj (its nearest notes are 0 and +2, the tie going to 0). A pad played after the change sounds at
    // the pitch a patch set in the new scale from the start gives, not the stale semitone.
    {
        auto padHz = [&] (const Patch& patch, bool changeScale) {
            Instance a;
            a.setup (patch);
            std::vector<float> l, r;
            a.render (9600, 128, l, r, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) {
                if (changeScale && at == 0) e.param (0, a.id ("Scale"), 10.0); // Pentatonic maj
                if (at == 128 * 10) e.note (0, CLAP_EVENT_NOTE_ON, 36, 0.6);
            });
            return frequency (l, 128 * 10 + 200, 128 * 10 + 5200);
        };
        Patch base { { "Seed Mode", 1.0 }, { "Seed", 0x303 }, { "Density", -7.0 }, { "Transpose", 1.0 },
                     { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 }, { "Volume", 1.0 },
                     { "Octave", 2.0 }, { "Gate", 0.95 } };
        Patch semitone = base; semitone.push_back ({ "Scale", 0.0 });
        // The fresh reference must land its Scale before its Transpose: setup applies a patch in order, so
        // appending Scale after Transpose (as semitone does) would transpose in the old scale on both sides
        // and the check below could not tell a stale transposition from a requantized one.
        Patch penta = base; penta.insert (penta.begin(), { "Scale", 10.0 });
        Patch plain = base; plain[3].second = 0.0; plain.push_back ({ "Scale", 0.0 }); // Transpose 0
        const double changed = padHz (semitone, true), fresh = padHz (penta, false);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug requantize: changed %.2f fresh %.2f semitone %.2f plain %.2f\n", changed, fresh,
                         padHz (semitone, false), padHz (plain, false));
        CHECK (fresh > 10.0 && std::fabs (changed / fresh - 1.0) < 0.01);
        // The transposition itself is real: in Semitone the same pad is a semitone over the untransposed one.
        CHECK (std::fabs (padHz (semitone, false) / padHz (plain, false) - std::exp2 (1.0 / 12.0)) < 0.01);
    }
    // A reset's new seed is told to the host flagged DONT_RECORD (it is the sequencer's own doing, not a gesture).
    {
        Instance a;
        a.setup ({ { "Seed Mode", 0.0 } }); // Random
        OutEvents out;
        std::vector<float> l, r;
        for (int round = 0; round < 8 && out.values.empty(); ++round)
            a.render (128, 128, l, r, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) {
                if (at == 0) e.param (0, a.id ("Regen"), 1.0);
            }, &out);
        bool seedTold = false, flagged = true;
        for (size_t i = 0; i < out.values.size(); ++i)
            if (out.values[i].first == a.id ("Seed"))
                seedTold = true, flagged &= (out.flags[i] & CLAP_EVENT_DONT_RECORD) != 0;
        CHECK (seedTold && flagged);
    }
    // Text that is not a finite number is refused, not clamped to an end of the range.
    {
        Instance a;
        double v = 0.0;
        for (const char* name : { "Cutoff", "Density", "Scale" })
            for (const char* text : { "nan", "inf", "-inf" })
                CHECK (! a.params->text_to_value (a.plugin, a.id (name), text, &v));
    }
    // CC 121 centres the pitch bend and the mod wheel: bent and wheeled, then reset before the note, the sound is
    // the plain patch's, to the bit.
    {
        auto render = [&] (bool bendAndWheel, bool reset) {
            Instance a;
            a.setup ({ { "Mode", 1.0 }, { "Cutoff", 0.3 }, { "Resonance", 0.2 }, { "Env Mod", 0.0 }, { "Accent", 0.0 } });
            std::vector<float> l, r;
            a.render (9600, 128, l, r, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) {
                if (at == 0)
                {
                    if (bendAndWheel) e.midiMessage (0, 0xe0, 0x7f, 0x7f), e.midiMessage (0, 0xb0, 1, 127);
                    if (reset) e.midiMessage (0, 0xb0, 121, 0);
                    e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
                }
            });
            return l;
        };
        CHECK (render (true, true) == render (false, false));
        CHECK (render (true, false) != render (false, false));
    }
    // A state loaded over a sounding note settles its smoothers at once: only Volume differs, so from the load's
    // block on the sound is the louder instance's, to the bit (the gain smoother does not ease over ~100 samples).
    {
        auto patch = [] (double volume) {
            return Patch { { "Mode", 1.0 }, { "Volume", volume }, { "Cutoff", 0.3 }, { "Resonance", 0.0 },
                           { "Env Mod", 0.0 }, { "Accent", 0.0 } };
        };
        Instance a, b;
        a.setup (patch (0.2));
        b.setup (patch (0.4));
        std::vector<uint8_t> saved;
        clap_ostream os { &saved, [] (const clap_ostream* s, const void* d, uint64_t n) -> int64_t {
            auto* v = static_cast<std::vector<uint8_t>*> (s->ctx);
            v->insert (v->end(), (const uint8_t*) d, (const uint8_t*) d + n);
            return (int64_t) n;
        } };
        CHECK (b.state->save (b.plugin, &os));
        auto note = [] (uint64_t at, uint32_t, Events& e) { if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6); };
        std::vector<float> la, ra, lb, rb;
        a.render (9600, 128, la, ra, stoppedTransport, note);
        b.render (9600, 128, lb, rb, stoppedTransport, note);
        CHECK (la != lb);
        struct Reader { const std::vector<uint8_t>* v; size_t at; } reader { &saved, 0 };
        clap_istream is { &reader, [] (const clap_istream* s, void* to, uint64_t n) -> int64_t {
            auto* r = static_cast<Reader*> (s->ctx);
            const size_t k = std::min<size_t> ((size_t) n, r->v->size() - r->at);
            std::memcpy (to, r->v->data() + r->at, k);
            r->at += k;
            return (int64_t) k;
        } };
        CHECK (a.state->load (a.plugin, &is));
        a.render (9600, 128, la, ra, stoppedTransport);
        b.render (9600, 128, lb, rb, stoppedTransport);
        CHECK (la == lb);
        // The same bytes with a version from the future are refused, and nothing changes.
        std::vector<uint8_t> future = saved;
        future[4] = 99;
        Instance c;
        Reader fr { &future, 0 };
        clap_istream fis { &fr, is.read };
        const double before = c.value ("Volume");
        CHECK (! c.state->load (c.plugin, &fis) && c.value ("Volume") == before);
    }
    // Play landing past a grid line: whether that step still plays is a musical window (128 frames), the same at
    // every block size. 1000 frames past, the step is skipped everywhere; 50 frames past, it plays at once.
    {
        Patch p = timingPatch (0x303);
        p.push_back ({ "Density", -7.0 });
        for (double lateFrames : { 1000.0, 50.0 })
        {
            const double start = (6000.0 + lateFrames) / 24000.0; // beats: a 1/16 at 120 BPM is 6000 frames
            auto t = [start] (uint64_t at) { return Transport { true, 120.0, start + (double) at / 24000.0 }; };
            const auto at128 = playHits (p, {}, 24000, t, 128);
            for (uint32_t block : { 1u, 37u, 4096u })
                CHECK (playHits (p, {}, 24000, t, block) == at128);
            if (lateFrames > 500.0)
                CHECK (peak (at128, 0, 4500) < 1e-4f && peak (at128, 5500, 11000) > 0.01f);
            else
                CHECK (peak (at128, 0, 2000) > 0.01f);
        }
    }
    // A host activating at no rate at all still gets finite, bounded output.
    {
        Instance a (0.0);
        a.setup ({ { "Mode", 1.0 } });
        std::vector<float> l, r;
        a.render (9600, 128, l, r, stoppedTransport, [] (uint64_t at, uint32_t, Events& e) {
            if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
        });
        bool ok = true;
        for (float s : l) ok &= std::isfinite (s) && std::fabs (s) <= 1.0f;
        CHECK (ok && peak (l, 0, l.size()) > 0.01f);
    }
    // A null event list flushes safely (last: on a build without the guard this is the crash it proves).
    {
        Instance a;
        a.params->flush (a.plugin, nullptr, nullptr);
        CHECK (true);
    }
}

// 0.8.1: two defects a review reproduced.
void testCleanAttackAndShortNotes()
{
    auto peak = [] (const std::vector<float>& x, size_t from, size_t to) {
        float m = 0;
        for (size_t i = from; i < to && i < x.size(); ++i) m = std::max (m, std::fabs (x[i]));
        return m;
    };
    // A note held until its MEG has died away (Decay 0: about 0.6 s), let go, then a new one: the filter starts the
    // new note clean, as after a shorter note. Before, the VCA's closing went straight to the silent fast path, which
    // never cleared the ladder, so the next attack began on the old note's filter state (0.15 off for 7 - 20 ms).
    // The reference holds its first note at Decay 2 s (the MEG still up when let go, so the filter is cleared on the
    // way to silence), with Decay 0 from the last block before the release: the oscillator, the VCA and the knobs run
    // the same in both, the MEG is 0 in both by the second note, and from that note on the two are the same to the bit.
    for (double filter : { 0.0, 1.0, 2.0 })
    {
        const uint64_t release = 48000, again = 48000 + 128 * 260; // 1 s held, then 0.69 s of silence
        auto playWith = [&] (double firstDecay) {
            Instance a;
            a.setup ({ { "Mode", 1.0 }, { "Filter", filter }, { "Cutoff", 0.45 }, { "Resonance", 0.5 }, { "Env Mod", 0.7 },
                       { "Accent", 0.0 }, { "Decay", firstDecay } });
            std::vector<float> l, r;
            a.render ((uint32_t) (again + 12000), 128, l, r, stoppedTransport, [&] (uint64_t at, uint32_t, Events& e) {
                if (at == 0) e.note (0, CLAP_EVENT_NOTE_ON, 36, 0.6);
                if (at == release - 128) a.set (e, "Decay", 0.0);
                if (at == release) e.note (0, CLAP_EVENT_NOTE_OFF, 36, 0.0);
                if (at == again) e.note (0, CLAP_EVENT_NOTE_ON, 36, 0.6);
                if (at == again + 9600) e.note (0, CLAP_EVENT_NOTE_OFF, 36, 0.0);
            });
            return l;
        };
        const auto longNote = playWith (0.0), cleared = playWith (1.0);
        float worst = 0.0f;
        for (size_t i = again; i < longNote.size(); ++i)
            worst = std::max (worst, std::fabs (longNote[i] - cleared[i]));
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug filter %.0f: the attack after a long note differs from a clean one by %.4f\n", filter, worst);
        CHECK (peak (longNote, (size_t) release - 4800, (size_t) release) > 0.01f); // the first note sounds to the end
        CHECK (peak (longNote, (size_t) again - 4800, (size_t) again) == 0.0f);    // then silence
        CHECK (peak (longNote, (size_t) again, (size_t) again + 4800) > 0.01f);
        CHECK (worst == 0.0f);
    }

    // Mode: Notes, a note on and its note off in one block (hdslaveOS sends a note shorter than its 128-frame block
    // so, both at frame 0): it plays, its gate open for 128 frames, exactly as when its off comes a block later. Before,
    // the gate shut before a sample sounded, and nothing played.
    {
        const Patch p { { "Mode", 1.0 }, { "Cutoff", 0.5 }, { "Resonance", 0.4 }, { "Env Mod", 0.6 }, { "Accent", 0.6 } };
        const uint64_t at = 1280;
        const auto shortNote = playHits (p, { noteOnAt (at, 48), noteOffAt (at, 48) }, 9600);
        const auto blockLong = playHits (p, { noteOnAt (at, 48), noteOffAt (at + 128, 48) }, 9600);
        if (std::getenv ("SLINK_DEBUG"))
            std::printf ("debug on and off in one block: peak %.4f (a block long: %.4f)\n", peak (shortNote, 0, 9600), peak (blockLong, 0, 9600));
        CHECK (peak (shortNote, at, at + 2400) > 0.01f);
        CHECK (shortNote == blockLong);
        CHECK (peak (shortNote, at + 4800, 9600) < 1e-4f); // and it ends
        // The same at every block size, and for an accented note, and for on, on, off of the key (Melodee's retrigger).
        for (uint32_t block : { 1u, 37u, 4096u })
            CHECK (playHits (p, { noteOnAt (at, 48), noteOffAt (at, 48) }, 9600, stoppedTransport, block) == shortNote);
        CHECK (playHits (p, { noteOnAt (at, 48), noteOnAt (at, 48), noteOffAt (at, 48) }, 9600) == shortNote);
        CHECK (playHits (p, { noteOnAt (at, 48, 1.0), noteOffAt (at, 48) }, 9600)
               == playHits (p, { noteOnAt (at, 48, 1.0), noteOffAt (at + 128, 48) }, 9600));
        // The rule: the note sounding (the newest key held) let go on the frame it was played, struck or glided to,
        // sounds for 128 frames as if its off came a block later; keys let go meanwhile leave it alone, and then the
        // voice goes to the newest key still held, or the gate shuts. The same at every block size.
        auto sameAtEveryBlock = [&] (const std::vector<Hit>& hits, const std::vector<Hit>& blockLater) {
            const auto want = playHits (p, blockLater, 9600);
            for (uint32_t block : { 128u, 1u, 37u, 4096u })
                CHECK (playHits (p, hits, 9600, stoppedTransport, block) == want);
        };
        // Two keys struck and let go on one frame: the newer, sounding, plays its 128 frames.
        sameAtEveryBlock ({ noteOnAt (at, 48), noteOnAt (at, 55), noteOffAt (at, 55), noteOffAt (at, 48) },
                          { noteOnAt (at, 48), noteOnAt (at, 55), noteOffAt (at, 48), noteOffAt (at + 128, 55) });
        // A short note that arrives legato: A held, then B on, A off, B off on one frame (a slide's order, on before
        // off). B glides and is heard for its 128 frames. Before, the gate shut on that frame, and B was never heard.
        sameAtEveryBlock ({ noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 48), noteOffAt (at, 55) },
                          { noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 48), noteOffAt (at + 128, 55) });
        // A short note over a key still held: A held, B on and off on one frame, A let go much later. B is heard for
        // its 128 frames, then the voice glides back to A. Before, it glided back at once: the same as A alone.
        sameAtEveryBlock ({ noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 55), noteOffAt (at + 2000, 48) },
                          { noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at + 128, 55), noteOffAt (at + 2000, 48) });
        CHECK (playHits (p, { noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 55), noteOffAt (at + 2000, 48) }, 9600)
               != playHits (p, { noteOnAt (0, 48), noteOffAt (at + 2000, 48) }, 9600));
        // B on, B off, then A off, on one frame: B is heard for its 128 frames, then the gate shuts.
        sameAtEveryBlock ({ noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 55), noteOffAt (at, 48) },
                          { noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 48), noteOffAt (at + 128, 55) });
        // Inside its 128 frames, a choke of B goes back to A at once, as B's off there would.
        CHECK (playHits (p, { noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at, 55), chokeAt (at + 64, 55), noteOffAt (at + 2000, 48) }, 9600,
                         stoppedTransport, 1)
               == playHits (p, { noteOnAt (0, 48), noteOnAt (at, 55), noteOffAt (at + 64, 55), noteOffAt (at + 2000, 48) }, 9600, stoppedTransport, 1));
        // Inside those 128 frames, a choke of the key, All Notes Off and All Sound Off shut it at once, as a note off
        // there would; a choke of another key does not; a new note strikes as after a note off (no glide from it).
        const auto offAt64 = playHits (p, { noteOnAt (at, 48), noteOffAt (at + 64, 48) }, 9600, stoppedTransport, 1);
        CHECK (offAt64 != shortNote);
        for (const Hit& cut : { chokeAt (at + 64, 48), chokeAt (at + 64, -1), midiAt (at + 64, 0xb0, 123, 0), midiAt (at + 64, 0xb0, 120, 0) })
            CHECK (playHits (p, { noteOnAt (at, 48), noteOffAt (at, 48), cut }, 9600, stoppedTransport, 1) == offAt64);
        CHECK (playHits (p, { noteOnAt (at, 48), noteOffAt (at, 48), chokeAt (at + 64, 50) }, 9600, stoppedTransport, 1) == shortNote);
        CHECK (playHits (p, { noteOnAt (at, 48), noteOffAt (at, 48), noteOnAt (at + 64, 55) }, 9600, stoppedTransport, 1)
               == playHits (p, { noteOnAt (at, 48), noteOffAt (at + 64, 48), noteOnAt (at + 64, 55) }, 9600, stoppedTransport, 1));
        // Switching Mode in them stops it, as it stops a held note.
        auto switched = [&] (bool shortOne) {
            Instance a;
            a.setup (p);
            std::vector<float> l, r;
            a.render (9600, 1, l, r, stoppedTransport, [&] (uint64_t f, uint32_t, Events& e) {
                if (f == at) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
                if (f == (shortOne ? at : at + 64)) e.note (0, CLAP_EVENT_NOTE_OFF, 48, 0.0);
                if (f == at + 64) a.set (e, "Mode", 0.0);
            });
            return l;
        };
        CHECK (switched (true) == switched (false));
    }
}

// Run against the shipped ARM object with freesp16's screen ABI and pad pitches.
void testSp16Panel(const std::string& folder)
{
    Instance touch(44100), pad(44100);
    const auto* ui = static_cast<const sixteen_plugin_screen_v1_t*>(touch.plugin->get_extension(touch.plugin, SIXTEEN_EXT_SCREEN_V1));
    CHECK(ui != nullptr);
    if (!ui) return;
    ui->on_open(touch.plugin);
    for (auto* a : {&touch, &pad})
    {
        CHECK(a->loadPreset("acid-line"));
        a->setup({{"Steps", 32}});
    }
    constexpr int stride = 789, h = SIXTEEN_SCREEN_V1_HEIGHT;
    std::vector<uint32_t> pixels(stride*h, 0x12345678);
    sixteen_screen_surface_v1_t surface {pixels.data(), SIXTEEN_SCREEN_V1_WIDTH, h, stride, 0};
    // Opening before the first process callback must show the same score as the first stopped block.
    // A preset recalled after an earlier publication must replace that score immediately too.
    {
        Instance cold;
        ui->on_open(cold.plugin);
        for (const char* preset : {static_cast<const char*>(nullptr), "acid-line", "square-lead"})
        {
            if (preset) CHECK(cold.loadPreset(preset));
            CHECK(ui->render(cold.plugin,&surface,true));
            const auto beforeAudio = pixels;
            cold.setup({});
            ui->render(cold.plugin,&surface,true);
            CHECK(beforeAudio==pixels);
            CHECK(ui->touch(cold.plugin,SIXTEEN_TOUCH_DOWN,85,113));
            CHECK(ui->touch(cold.plugin,SIXTEEN_TOUCH_UP,85,113));
        }
        ui->on_close(cold.plugin);
    }
    // While stopped, the score must match the pattern an audition will use, even
    // after several Density turns without a clock or a return to the original value.
    {
        Instance edited, regenerated;
        auto referencePixels = pixels;
        auto referenceSurface = surface;
        referenceSurface.pixels = referencePixels.data();
        for (auto* instance : {&edited, &regenerated})
        {
            ui->on_open(instance->plugin);
            instance->setup({{"Seed Mode",1},{"Seed",12345},{"Density",5},{"Regen",1}});
            CHECK(ui->touch(instance->plugin,SIXTEEN_TOUCH_DOWN,655,264)); // Pattern
        }
        CHECK(ui->render(edited.plugin,&surface,true));
        const auto original = pixels;
        for (int density : {0,-7,7,5})
        {
            edited.setup({{"Density",double(density)}});
            regenerated.setup({{"Density",double(density)},{"Regen",1}});
            ui->render(edited.plugin,&surface,false);
            CHECK(ui->render(regenerated.plugin,&referenceSurface,true));
            const auto body = pixels.begin()+100*stride, end = pixels.begin()+247*stride;
            CHECK(std::equal(body,end,referencePixels.begin()+100*stride));
            CHECK(std::equal(body,end,original.begin()+100*stride) == (density==5));
        }
        ui->on_close(edited.plugin);
        ui->on_close(regenerated.plugin);
    }
    // Selection moves the note rim without changing the black face or its chrome glyph.
    {
        Instance keys;
        ui->on_open(keys.plugin);
        for (int steps : {16,32})
        {
            keys.setup({{"Steps",double(steps)}});
            for (int page : {2,4,5})
            {
                CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_DOWN,339+page*79,264));
                CHECK(ui->render(keys.plugin,&surface,true));
                const bool pattern = page==4;
                const int left = pattern ? 66 : 6, nextLeft = pattern ? 109 : 54;
                const int top = pattern ? 143 : steps==16 ? 202 : page==5 ? 155 : 158;
                const int height = pattern ? 33 : steps==16 ? 42 : page==5 ? 32 : 29;
                if (page==5)
                {
                    // All three clock readouts share cell edges, including the narrow stacked rows.
                    const int timingY = 146;
                    bool aligned = true;
                    for (int col=0; col<16; ++col)
                    {
                        const int first = 6+col*767/16+(col!=0);
                        const int last = 6+(col+1)*767/16-1-(col!=15);
                        for (int edge : {first,last})
                        {
                            const auto ink=pixels[timingY*stride+edge];
                            aligned &= ink==0xff111225u || ink==0xff1c2a58u;
                            aligned &= pixels[(131+7)*stride+edge]!=0xff080812u;
                            aligned &= pixels[(top+height/2)*stride+edge]!=0xff080812u;
                        }
                    }
                    CHECK(aligned);
                }
                auto select = [&](int x) {
                    CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_DOWN,x,top+12));
                    CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_UP,x,top+12));
                    CHECK(ui->render(keys.plugin,&surface,false));
                };
                select(left+18);
                const auto firstSelected = pixels;
                select(nextLeft+18);
                for (int x : {left,nextLeft})
                {
                    CHECK(pixels[top*stride+x+12]!=firstSelected[top*stride+x+12]);
                    CHECK(pixels[(top+4)*stride+x+5]==0xff000000u);
                    bool sameFace = true;
                    for (int y=top+3; y<top+height-3; ++y)
                    {
                        const auto line = y*stride+x+4;
                        sameFace &= std::equal(pixels.begin()+line,pixels.begin()+line+34,firstSelected.begin()+line);
                    }
                    CHECK(sameFace);
                }
            }
            CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_DOWN,339,264));
            CHECK(ui->render(keys.plugin,&surface,true));
            const int rowTop = steps==16 ? 207 : 227;
            CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_DOWN,32,rowTop+8));
            CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_UP,32,rowTop+8));
            CHECK(ui->render(keys.plugin,&surface,false));
            const auto first = pixels;
            CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_DOWN,79,rowTop+8));
            CHECK(ui->touch(keys.plugin,SIXTEEN_TOUCH_UP,79,rowTop+8));
            CHECK(ui->render(keys.plugin,&surface,false));
            CHECK(pixels[rowTop*stride+11]!=first[rowTop*stride+11]);
            CHECK(pixels[rowTop*stride+59]!=first[rowTop*stride+59]);
            CHECK(std::equal(pixels.begin()+117*stride,pixels.begin()+204*stride,first.begin()+117*stride));
            const auto selected = pixels;
            CHECK(pixels[rowTop*stride+54] == 0xff79a5ffu); // tap framed the second step
            CHECK(ui->selector_push(keys.plugin));
            CHECK(ui->render(keys.plugin,&surface,false));
            CHECK(pixels[rowTop*stride+54] != 0xff79a5ffu);
            const auto interior = steps==16 ? (rowTop+14)*stride+59 : (rowTop+4)*stride+74;
            CHECK(pixels[interior] != selected[interior]);
            CHECK(ui->selector_push(keys.plugin));
            CHECK(ui->render(keys.plugin,&surface,false));
            CHECK(pixels == selected);

            // Moving a note outside the original range leaves every other pitch line in place.
            const auto beforePitchEdit = pixels;
            CHECK(ui->selector_turn(keys.plugin,36));
            keys.setup({});
            CHECK(ui->render(keys.plugin,&surface,false));
            bool othersUnchanged = true, pitchLineMoved = false;
            for (int y=207; y<245; ++y)
            {
                const auto row = y*stride;
                if (y>=rowTop && y<243)
                {
                    othersUnchanged &= std::equal(pixels.begin()+row+6,pixels.begin()+row+53,
                                                  beforePitchEdit.begin()+row+6);
                    othersUnchanged &= std::equal(pixels.begin()+row+101,pixels.begin()+row+773,
                                                  beforePitchEdit.begin()+row+101);
                    if (y>=rowTop+11)
                        pitchLineMoved |= pixels[row+76]!=beforePitchEdit[row+76];
                }
                else
                    othersUnchanged &= std::equal(pixels.begin()+row+6,pixels.begin()+row+773,
                                                  beforePitchEdit.begin()+row+6);
            }
            CHECK(othersUnchanged);
            CHECK(pitchLineMoved);
            CHECK(ui->selector_turn(keys.plugin,-36));
            keys.setup({});
            CHECK(ui->selector_push(keys.plugin));
        }
        ui->on_close(keys.plugin);
    }
    CHECK(ui->render(touch.plugin, &surface, true));
    CHECK(!ui->render(touch.plugin, &surface, false));
    auto checkFooter = [&] {
        constexpr uint32_t well = 0xff080812u;
        bool aligned = true;
        // Check the middle of the scale, film, both play mode keys and each page key through page and frame changes.
        for (int x : {64,150,204,265,338,417,496,575,654,733})
            aligned &= pixels[248*stride+x]==well && pixels[249*stride+x]!=well &&
                       pixels[281*stride+x]!=well && pixels[282*stride+x]==well;
        CHECK(aligned);
        CHECK(pixels[249*stride+294]==well);
        CHECK(pixels[281*stride+127]==well);
        // The storm's metal lip is continuous. Its corner ramps up to it.
        const uint32_t rim = pixels[249*stride+134];
        const uint32_t shoulder = pixels[249*stride+130];
        bool lip = true;
        for (int x = 130; x < 162; ++x) lip &= pixels[249*stride+x] != well;
        CHECK(lip);
        CHECK((shoulder & 255u) > (well & 255u) && (shoulder & 255u) < (rim & 255u));
    };
    checkFooter();
    const auto firstStorm = pixels;
    surface.now_ms += 17;
    CHECK(ui->render(touch.plugin, &surface, false));
    checkFooter();
    const int center = 265*stride+145;
    CHECK(!std::equal(pixels.begin()+center,pixels.begin()+center+128,firstStorm.begin()+center));
    for (int row = 0; row < h; ++row)
    {
        CHECK(pixels[row*stride+779] != 0x12345678);
        CHECK(pixels[row*stride+780] == 0x12345678);
    }
    uint32_t ids[6];
    char label[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE];
    std::vector<clap_id> reachable;
    const char* bankNames[] = {"Perform","Voice","Slide","LFO","Pattern","Clock"};
    const char* bankParams[][6] = {
        {"Cutoff","Resonance","Env Mod","Decay","Accent","Volume"},
        {"Waveform","Tuning","Filter","Peak Spread","Drive","Accent Decay"},
        {"Slide","Slide Time","Gate","Octave","Transpose",nullptr},
        {"Pitch LFO Amount","Pitch LFO Speed","Cutoff LFO Amt","Cutoff LFO Speed","Pitch LFO Shape","Cutoff LFO Shape"},
        {"Seed Mode","Seed","Mutate","Density","Scale","Root"},
        {"Clock Div","Swing","Reset","Steps","Mode","Accent From"}
    };
    auto openBank = [&](int bank) {
        CHECK(ui->touch(touch.plugin, SIXTEEN_TOUCH_DOWN, 339+bank*79, 264));
        CHECK(ui->knobs(touch.plugin, ids, label) && std::string(label)==bankNames[bank]);
        CHECK(ui->render(touch.plugin, &surface, false));
        checkFooter();
    };
    for (int bank = 0; bank < 6; ++bank)
    {
        for (int source=0; source<6; ++source)
        {
            openBank(source);
            openBank(bank);
        }
        CHECK(writePng((folder+"/thorn-"+bankNames[bank]+".png").c_str(),pixels.data(),780,h,stride,1));
        const double originalFilter=touch.value("Filter"), originalSlide=touch.value("Slide");
        if (bank==1) touch.setup({{"Filter",1}});
        if (bank==2) touch.setup({{"Slide",1}});
        if (bank == 4)
        {
            CHECK(ui->touch(touch.plugin, SIXTEEN_TOUCH_DOWN, 746, 90));
            CHECK(ui->knobs(touch.plugin,ids,label) && std::string(label) == "Pattern Generation");
        }
        CHECK(ui->knobs(touch.plugin,ids,label));
        for (int knob=0; knob<SIXTEEN_SCREEN_V1_KNOB_COUNT; ++knob)
        {
            const char* name=bankParams[bank][knob];
            const auto id=ids[knob];
            CHECK(id==(name ? touch.id(name) : SIXTEEN_SCREEN_V1_INVALID_PARAM_ID));
            if (!name) continue;
            double v;
            CHECK(touch.params->get_value(touch.plugin, id, &v));
            CHECK(std::find(reachable.begin(),reachable.end(),id)==reachable.end());
            reachable.push_back(id);
        }
        if (bank==1) touch.setup({{"Filter",originalFilter}});
        if (bank==2) touch.setup({{"Slide",originalSlide}});
        if (bank==4)
            CHECK(ui->touch(touch.plugin, SIXTEEN_TOUCH_DOWN, 746, 90));
    }
    for (const auto& item : touch.ids)
        if (item.first != "Regen" && item.first != "Seed Back")
            CHECK(std::find(reachable.begin(), reachable.end(), item.second) != reachable.end());
    openBank(2);
    const double oldSlideTime=touch.value("Slide Time");
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,150,115));
    CHECK(touch.value("Slide")==1);
    ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,150,115);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,88,115));
    CHECK(touch.value("Slide")==0 && touch.value("Slide Time")==oldSlideTime);
    ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,88,115);
    CHECK(ui->knobs(touch.plugin,ids,label) && ids[1]==SIXTEEN_SCREEN_V1_INVALID_PARAM_ID);
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,250,115));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,280,115));
    CHECK(touch.value("Slide Time")==oldSlideTime);
    touch.setup({{"Mode",1}});
    CHECK(ui->knobs(touch.plugin,ids,label) && ids[1]==touch.id("Slide Time"));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,250,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,250,115));
    touch.setup({{"Mode",0}});
    CHECK(ui->knobs(touch.plugin,ids,label) && ids[1]==SIXTEEN_SCREEN_V1_INVALID_PARAM_ID);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,150,115));
    ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,150,115);
    CHECK(ui->knobs(touch.plugin,ids,label) && ids[1]==touch.id("Slide Time"));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,250,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,280,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,280,115));
    CHECK(touch.value("Slide")==1 && touch.value("Slide Time")>oldSlideTime);
    touch.setup({{"Slide",0},{"Slide Time",oldSlideTime}});
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,370,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,390,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,390,115));
    CHECK(touch.value("Gate") > .5);
    touch.setup({{"Gate",.5}});
    openBank(5);
    const auto straightClock = pixels;
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,220,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,270,115));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,270,115));
    CHECK(touch.value("Swing") > .5);
    CHECK(ui->render(touch.plugin,&surface,false));
    CHECK(!std::equal(pixels.begin()+stride*145,pixels.begin()+stride*158,straightClock.begin()+stride*145));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,200,152));
    touch.setup({{"Swing",.5}});
    CHECK(ui->selector_push(touch.plugin));
    CHECK(ui->knobs(touch.plugin, ids, label) && std::string(label) == "Perform");
    CHECK(ui->selector_turn(touch.plugin, 3));
    CHECK(ui->knobs(touch.plugin, ids, label) && std::string(label) == "Perform");
    CHECK(ui->selector_turn(touch.plugin, -3));
    auto stopped = [](uint64_t) { return Transport{false,120,0}; };
    std::vector<float> left, right, expected, expectedR;
    for (const int step : {0, 15, 16, 31})
    {
        const int x = 32+47*(step%16), y = step < 16 ? 214 : 232;
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,x,y));
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,x,y));
        CHECK(ui->selector_turn(touch.plugin,1));
        const clap_id pitchId = 0x1600u+4*step;
        double offset=0;
        CHECK(touch.params->get_value(touch.plugin,pitchId,&offset) && offset==1);
        CHECK(ui->selector_turn(touch.plugin,-1));
        touch.render(1024,64,left,right,stopped);
        pad.render(1024,64,expected,expectedR,stopped);
        CHECK(left==expected && right==expectedR); // tapping and editing add no audition

        openBank(4); // Pattern keeps the step selected on Perform
        CHECK(ui->knobs(touch.plugin,ids,label) && ids[0]==pitchId);
        const int headerX = step%16 == 0 ? 85 : 748;
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,headerX,112));
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,headerX,112));
        touch.render(1024,64,left,right,stopped);
        pad.render(1024,64,expected,expectedR,stopped);
        CHECK(left==expected && right==expectedR);
        CHECK(ui->selector_push(touch.plugin));
        touch.render(1024,64,left,right,stopped);
        pad.render(1024,64,expected,expectedR,stopped,[step](uint64_t at,uint32_t,Events& e){
            if (!at) e.note(0, CLAP_EVENT_NOTE_ON, 60+step, 0.72);
        });
        CHECK(std::any_of(left.begin(), left.end(), [](float v){ return std::fabs(v) > 0.001f; }));
        CHECK(left == expected && right == expectedR);
        openBank(0);
    }
    touch.setup({{"Seed Mode",0}});
    auto playing = [](uint64_t at) { return playingFrom(0,120,44100,at); };
    touch.render(8000,64,left,right,playing);
    const int original = int(touch.value("Seed"));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,745,54));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,745,80)); // Regen, last painted row
    touch.render(8000,64,left,right,[](uint64_t at) { return playingFrom(0,120,44100,8000+at); });
    CHECK(int(touch.value("Seed")) != original);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,30,74));
    touch.render(8000,64,left,right,[](uint64_t at) { return playingFrom(0,120,44100,16000+at); });
    CHECK(int(touch.value("Seed")) == original && touch.value("Seed Mode") == 1.0);
    auto currentSeed = [&] { return int(touch.value("Seed")); };
    for (int n=0; n<3; ++n)
    {
        const int last=currentSeed();
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,745,75));
        touch.render(256,64,left,right,stopped);
        CHECK(currentSeed()!=last && touch.value("Seed Mode")==1);
    }
    openBank(4);
    // Check the score itself after successive stopped edits, without clocking or reactivating.
    auto notesRow = [&] {
        std::vector<uint32_t> row;
        for (int y=129; y<160; ++y)
            row.insert(row.end(),pixels.begin()+stride*y+66,pixels.begin()+stride*y+766);
        return row;
    };
    const int rolled=currentSeed();
    const auto rolledNotes=notesRow();
    for (int seed : {0x1234, 0x2345, rolled})
    {
        touch.render(256,64,left,right,stopped,[&](uint64_t at,uint32_t,Events& ev){
            if (!at) touch.set(ev,"Seed",seed);
        });
        ui->render(touch.plugin,&surface,false);
        CHECK(currentSeed()==seed);
        CHECK((notesRow()==rolledNotes)==(seed==rolled));
    }
    openBank(1);
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,400,188));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,40,225));
    CHECK(touch.value("Cutoff")==0 && touch.value("Resonance")==0);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,800,-20));
    CHECK(touch.value("Cutoff")==1 && touch.value("Resonance")==1);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,386,180));
    CHECK(std::abs(touch.value("Cutoff")-.5)<.01 && std::abs(touch.value("Resonance")-.5)<.01);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,800,-20));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,44,142));
    // The response moves during an XY sweep while the frequency ruler stays fixed.
    for (int model=0; model<3; ++model)
    {
        touch.setup({{"Filter",model},{"Cutoff",0},{"Resonance",0},{"Peak Spread",1.5}});
        openBank(1);
        const bool twin=model==1;
        CHECK(ui->knobs(touch.plugin,ids,label) && ids[3]==(twin ? touch.id("Peak Spread") : SIXTEEN_SCREEN_V1_INVALID_PARAM_ID));
        // The painted cards and their hit boxes share both edges, leaving the four-pixel gutters clear.
        for (int column=0; column<4; ++column)
        {
            const int x=6+column*771/4, end=6+(column+1)*771/4-4;
            const bool enabled=column!=1 || twin;
            for (int edge : {x,end-1})
            {
                CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,edge,115)==enabled);
                CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,edge,115)==enabled);
            }
            CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,end,115));
            CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,x+94,129));
        }
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,310,114)==twin);
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,345,114)==twin);
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,345,114)==twin);
        CHECK(twin ? touch.value("Peak Spread")>1.5 : touch.value("Peak Spread")==1.5);
        ui->render(touch.plugin,&surface,false);
        const auto before = pixels;
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,40,225));
        for (int n=1; n<=5; ++n)
        {
            CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,40+n*138,225-n*18));
            surface.now_ms += n%2 ? 16 : 17;
            CHECK(ui->render(touch.plugin,&surface,false));
            CHECK(!std::equal(pixels.begin()+stride*135,pixels.begin()+stride*226,before.begin()+stride*135));
            CHECK(std::equal(pixels.begin()+stride*229,pixels.begin()+stride*242,before.begin()+stride*229));
            auto redraw=pixels;
            auto checkSurface=surface;
            checkSurface.pixels=redraw.data();
            CHECK(ui->render(touch.plugin,&checkSurface,true));
            CHECK(redraw==pixels);
            CHECK(!ui->render(touch.plugin,&surface,false));
        }
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,730,135));
        surface.now_ms+=300;
        CHECK(ui->render(touch.plugin,&surface,false));
        CHECK(!ui->render(touch.plugin,&surface,false));
    }
    // The shared face animates on the LFO page during playback.
    CHECK(touch.loadPreset("root-pulse"));
    touch.setup({});
    openBank(3);
    ui->render(touch.plugin, &surface, true);
    auto facePixels = [&](const std::vector<uint32_t>& data) {
        std::vector<uint32_t> tile;
        for (int row = 0; row < 55; ++row)
            tile.insert(tile.end(), data.begin()+stride*row+717, data.begin()+stride*row+778);
        return tile;
    };
    ui->on_open(pad.plugin);
    auto restingPixels=pixels;
    auto restingSurface=surface;
    restingSurface.pixels=restingPixels.data();
    std::vector<std::vector<uint32_t>> phases;
    for (int poll = 0; poll < 65; ++poll)
    {
        touch.render(882,64,left,right,[poll](uint64_t at) { return playingFrom(0,120,44100,at+poll*882); });
        surface.now_ms += 20;
        ui->render(touch.plugin, &surface, false);
        restingSurface.now_ms=surface.now_ms;
        ui->render(pad.plugin,&restingSurface,true);
        auto frame = facePixels(pixels);
        CHECK(frame == facePixels(restingPixels));
        if (poll % 5 == 0)
        {
            auto redraw = pixels;
            auto checkSurface = surface;
            checkSurface.pixels = redraw.data();
            CHECK(ui->render(touch.plugin,&checkSurface,true));
            CHECK(redraw == pixels);
        }
        if (std::find(phases.begin(), phases.end(), frame) == phases.end())
            phases.push_back(frame);
    }
    CHECK(phases.size() >= 48);
    ui->on_close(pad.plugin);
    touch.setup({});
    ui->render(touch.plugin, &surface, false);
    // At rest the face still sways. At an identical timestamp it is deterministic.
    const auto resting = facePixels(pixels);
    CHECK(ui->render(touch.plugin, &surface, true));
    CHECK(facePixels(pixels) == resting);
    CHECK(!ui->render(touch.plugin, &surface, false));
    CHECK(!ui->selector_turn(touch.plugin,1)); // LFO is touch-selected
    openBank(4);
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,660,59));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,623,72));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,704,88)); // local Play, bottom right of its bounds
    touch.render(22050,64,left,right,stopped);
    CHECK(std::any_of(left.begin(),left.end(),[](float v){return std::fabs(v)>.005f;}));
    CHECK(ui->render(touch.plugin,&surface,false));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,660,88)); // local Stop in the same position
    touch.render(1024,64,left,right,stopped);
    CHECK(ui->render(touch.plugin,&surface,false));
    // Direct control drags update the same parameters the encoders expose.
    openBank(0);
    const double envBefore = touch.value("Env Mod"), decayBefore = touch.value("Decay");
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,388,117)); // left edge of the center divider
    CHECK(touch.value("Cutoff")==1 && touch.value("Resonance")==1);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,388,117));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,10,203));
    CHECK(touch.value("Cutoff")==0 && touch.value("Resonance")==0);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,450,117)); // first pad keeps capture
    CHECK(touch.value("Cutoff")==1 && touch.value("Resonance")==1);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,450,117));
    CHECK(touch.value("Env Mod")==envBefore && touch.value("Decay")==decayBefore);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,389,203));
    CHECK(touch.value("Env Mod")==0 && touch.value("Decay")==0);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,768,117));
    CHECK(touch.value("Env Mod")==1 && touch.value("Decay")==1);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,768,117));
    CHECK(touch.value("Cutoff")==1 && touch.value("Resonance")==1);

    // A length change moves the cutoff grid to the same pixel columns as the score.
    {
        Instance layout;
        ui->on_open(layout.plugin);
        CHECK(ui->touch(layout.plugin,SIXTEEN_TOUCH_DOWN,339,264));
        for (int length : {16,7,1,15,32,17,8})
        {
            layout.setup({{"Steps",double(length)},{"Cutoff",0},{"Resonance",0}});
            CHECK(ui->render(layout.plugin,&surface,false));
            const int columns=std::min(length,16);
            std::vector<int> dividers, gridLines;
            for (int col=1; col<columns; ++col)
            {
                const int x=6+col*767/columns;
                if (x>388) break;
                dividers.push_back(x);
                CHECK(pixels[207*stride+x]==(col%4 ? 0xff302840u : 0xff655975u));
            }
            for (int x=11; x<=388; ++x)
            {
                const auto ink=pixels[118*stride+x];
                if (ink==0xff191525u || ink==0xff211a30u) gridLines.push_back(x);
            }
            CHECK(gridLines==dividers);
            const auto incremental=pixels;
            CHECK(ui->render(layout.plugin,&surface,true) && pixels==incremental);
        }
        ui->on_close(layout.plugin);
    }
    // The envelope display reacts to the voice at fixed parameter values.
    {
        Instance meter(44100);
        meter.setup({{"Mode",1},{"Env Mod",.5},{"Decay",.25},{"Steps",8}});
        ui->on_open(meter.plugin);
        CHECK(ui->touch(meter.plugin,SIXTEEN_TOUCH_DOWN,339,264));
        CHECK(ui->render(meter.plugin,&surface,true));
        const auto idle = pixels;
        CHECK(ui->touch(meter.plugin,SIXTEEN_TOUCH_DOWN,741,214)); // step 8 fills the right edge
        CHECK(ui->touch(meter.plugin,SIXTEEN_TOUCH_UP,741,214));
        CHECK(ui->render(meter.plugin,&surface,false));
        CHECK(pixels[207*stride+681] != idle[207*stride+681]);
        meter.render(512,64,left,right,stopped,[](uint64_t at,uint32_t,Events& e) {
            if (!at) e.note(0,CLAP_EVENT_NOTE_ON,48,.8);
        });
        surface.now_ms += 17;
        CHECK(ui->render(meter.plugin,&surface,false));
        const auto rising = pixels;
        surface.now_ms += 34;
        CHECK(ui->render(meter.plugin,&surface,false));
        const auto peak = pixels;
        meter.render(44100,64,left,right,stopped);
        surface.now_ms += 17;
        CHECK(ui->render(meter.plugin,&surface,false));
        const auto falling = pixels;
        surface.now_ms += 600;
        CHECK(ui->render(meter.plugin,&surface,false));
        bool rose = false, keptFading = false, cutoffStill = true, settled = true;
        for (int y=117; y<204; ++y)
        {
            const auto row = y*stride;
            rose |= !std::equal(peak.begin()+row+397,peak.begin()+row+765,rising.begin()+row+397);
            keptFading |= !std::equal(falling.begin()+row+397,falling.begin()+row+765,idle.begin()+row+397);
            cutoffStill &= std::equal(idle.begin()+row+15,idle.begin()+row+383,peak.begin()+row+15);
            settled &= std::equal(idle.begin()+row+397,idle.begin()+row+765,pixels.begin()+row+397);
        }
        CHECK(rose && keptFading && cutoffStill && settled);
        meter.setup({{"Steps",20}});
        CHECK(ui->render(meter.plugin,&surface,false));
        CHECK(pixels[227*stride+181]!=pixels[227*stride+300]); // second row ends at step 20
        CHECK(!ui->touch(meter.plugin,SIXTEEN_TOUCH_DOWN,300,232));
        ui->on_close(meter.plugin);
    }
    openBank(3);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,6,216));
    CHECK(touch.value("Pitch LFO Amount")==0 && touch.value("Pitch LFO Speed")==slink::lfoMinRate);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,388,134));
    CHECK(touch.value("Pitch LFO Amount")==1 && touch.value("Pitch LFO Speed")==slink::lfoMaxRate);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,388,134));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,389,216));
    CHECK(touch.value("Cutoff LFO Amt")==0 && touch.value("Cutoff LFO Speed")==slink::lfoMinRate);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,772,134));
    CHECK(touch.value("Cutoff LFO Amt")==1 && touch.value("Cutoff LFO Speed")==slink::lfoMaxRate);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,772,134));

    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,5,170));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,773,170));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,388,134));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,420,216));
    CHECK(touch.value("Pitch LFO Speed")==slink::lfoMaxRate && touch.value("Pitch LFO Amount")==0);
    CHECK(touch.value("Cutoff LFO Amt")==1);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,420,216));

    auto tapLfo = [&](int x) {
        CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,x,231));
        ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,x,231);
    };
    tapLfo(80); // Pitch triangle
    tapLfo(508); // Cutoff square
    CHECK(touch.value("Pitch LFO Shape") == 1 && touch.value("Cutoff LFO Shape") == 2);
    touch.setup({{"Pitch LFO Speed",2},{"Pitch LFO Amount",.5}});
    tapLfo(281); // lock pitch X (rate)
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,180,170));
    CHECK(touch.value("Pitch LFO Speed") == 2 && touch.value("Pitch LFO Amount") == .5);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,260,150));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,260,150));
    const double depth = touch.value("Pitch LFO Amount");
    CHECK(std::abs(depth - (.5 + .25*20/82)) < 1e-6);
    CHECK(touch.value("Pitch LFO Speed") == 2);
    tapLfo(340); // both locked
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,180,170));
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,200,140));
    ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,200,140);
    CHECK(touch.value("Pitch LFO Amount") == depth && touch.value("Pitch LFO Speed") == 2);
    tapLfo(281); // unlock X, keep Y locked
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,180,170));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_MOVE,280,140));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,280,140));
    CHECK(touch.value("Pitch LFO Amount") == depth);
    CHECK(std::abs(touch.value("Pitch LFO Speed") - 2*std::pow(32.0,.25*100/382)) < 1e-6);
    CHECK(touch.value("Cutoff LFO Amt")==1 && touch.value("Cutoff LFO Speed")==slink::lfoMaxRate);
    openBank(4);
    // A host Play takes over a local preview. The screen becomes a sync
    // indicator, and the host Stop must not restart the preview.
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,660,68));
    touch.render(4096,64,left,right,stopped);
    touch.render(4096,64,left,right,playing);
    ui->render(touch.plugin,&surface,true);
    CHECK(!ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,660,68));
    touch.render(4096,64,left,right,stopped);
    ui->render(touch.plugin,&surface,true);
    touch.setup({{"Steps",32}});
    ui->render(touch.plugin,&surface,true);
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,560,40)); // select steps 17–32
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,748,145));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,748,145));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,560,40));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,172,145));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_UP,172,145));
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,345,44));
    ui->render(touch.plugin,&surface,true);
    auto crestPixels=[&] {
        std::vector<uint32_t> tile;
        for(int y=6;y<96;++y) tile.insert(tile.end(),pixels.begin()+y*stride+186,pixels.begin()+y*stride+518);
        return tile;
    };
    auto held=crestPixels();surface.now_ms+=800;ui->render(touch.plugin,&surface,false);
    CHECK(held==crestPixels());
    CHECK(ui->touch(touch.plugin,SIXTEEN_TOUCH_DOWN,345,44));
    surface.now_ms+=800;ui->render(touch.plugin,&surface,false);
    CHECK(held!=crestPixels());
    // A silent note edit, painted switches, project recall and an audible SELECT press.
    Instance editor(44100), recalled(44100);
    for (auto* a : {&editor,&recalled})
    {
        ui->on_open(a->plugin);
        a->setup({{"Seed Mode",1},{"Seed",0x4321},{"Steps",32}});
    }
    auto editSurface=surface;
    auto rendered=pixels;
    editSurface.pixels=rendered.data();
    auto repaint=[&](Instance& a) {
        a.render(512,64,left,right,stopped);
        ui->render(a.plugin,&editSurface,true);
    };
    repaint(editor);
    auto press=[&](int x,int y){return ui->touch(editor.plugin,SIXTEEN_TOUCH_DOWN,x,y);};
    auto drag=[&](int x,int y){return ui->touch(editor.plugin,SIXTEEN_TOUCH_MOVE,x,y);};
    auto lift=[&](int x,int y){return ui->touch(editor.plugin,SIXTEEN_TOUCH_UP,x,y);};
    CHECK(press(561,40)); // second bank
    repaint(editor);
    const auto beforeRail = rendered;
    CHECK(press(85,133) && drag(85,105) && lift(85,105)); // pitch trace, step 17, +4 semitones
    repaint(editor);
    CHECK(!std::equal(rendered.begin()+123*stride,rendered.begin()+143*stride,beforeRail.begin()+123*stride));
    for (int y : {178,206,231})
        CHECK(press(85,y) && drag(213,y) && lift(213,y)); // jump across four columns
    repaint(editor);
    CHECK(std::all_of(left.begin(),left.end(),[](float s){ return s==0; }));
    CHECK(press(339,264)); // Perform
    CHECK(press(748,232) && lift(748,232)); // tapping Step 32 enters pitch editing
    CHECK(ui->selector_turn(editor.plugin,-4));
    CHECK(ui->selector_push(editor.plugin));
    CHECK(press(655,264)); // Pattern, with the second half still selected
    // Save while the Pattern encoder edit is still pending on the main thread.
    CHECK(press(85,133) && lift(85,133));
    CHECK(ui->knobs(editor.plugin,ids,label));
    const clap_id editedPitch = ids[0];
    Events encoder;
    encoder.param(0, editedPitch, 6);
    OutEvents encoderOut;
    editor.params->flush(editor.plugin, &encoder.in, &encoderOut.out);
    auto saved=writeState(editor);
    const uint32_t synthRecords = editor.params->count(editor.plugin) - 32 * 4;
    auto record=[&](int slot){
        float value=-1;
        const size_t pos=12+(synthRecords+slot)*8+4;
        if(pos+4<=saved.size()) std::memcpy(&value,saved.data()+pos,4);
        return int(value);
    };
    CHECK(record(0)==0x4321);
    CHECK((record(17)&255)==6 && (record(18)&255)==0);
    for(int i=17;i<=20;++i) CHECK((record(i)&0x2a00)==0x2a00);
    CHECK(record(16)==0 && record(21)==0);
    CHECK((record(32)&255)==252); // -4 semitones from the Perform selector
    struct Cursor{const std::vector<uint8_t>& data;size_t pos=0;} cursor{saved};
    clap_istream input{&cursor,[](const clap_istream* stream,void* dst,uint64_t n)->int64_t{
        auto& c=*static_cast<Cursor*>(stream->ctx);
        const size_t count=std::min<size_t>(n,c.data.size()-c.pos);
        std::memcpy(dst,c.data.data()+c.pos,count);
        c.pos+=count;
        return count;
    }};
    // The live sequencer already has the saved seed, generated with a different density.
    recalled.setup({{"Density",-7},{"Seed",0x4320}});
    recalled.setup({{"Seed",0x4321}});
    CHECK(recalled.state->load(recalled.plugin,&input));
    // Read the restored second bank, including its manual overrides, before audio runs again.
    CHECK(ui->render(recalled.plugin,&editSurface,true));
    CHECK(ui->touch(recalled.plugin,SIXTEEN_TOUCH_DOWN,561,40));
    CHECK(ui->render(recalled.plugin,&editSurface,false));
    const auto beforeRecallAudio=rendered;
    repaint(recalled);
    CHECK(rendered==beforeRecallAudio);
    CHECK(writeState(recalled)==saved);
    double recalledPitch = 0;
    CHECK(recalled.params->get_value(recalled.plugin, editedPitch, &recalledPitch) && recalledPitch == 6);
    CHECK(ui->selector_push(editor.plugin)); // audition selected step while stopped
    editor.render(1024,64,left,right,stopped);
    recalled.render(1024,64,expected,expectedR,stopped,[](uint64_t at,uint32_t,Events& e){
        if(!at) e.note(0,CLAP_EVENT_NOTE_ON,76,0.72);
    });
    CHECK(std::any_of(left.begin(),left.end(),[](float s){ return std::abs(s)>.001f; }));
    CHECK(left==expected && right==expectedR);
    for(int row=0;row<h;++row)
        CHECK(pixels[row*stride+780]==0x12345678);
    // An inactive host may send the displayed switches back to the plug-in.
    // These must keep following the generator across future density changes.
    {
        Instance idle;
        idle.setup({{"Seed Mode",0},{"Seed",301}});
        idle.plugin->stop_processing(idle.plugin);
        idle.plugin->deactivate(idle.plugin);
        const auto before=writeState(idle);
        Events echoed;
        for (clap_id id=0x1601;id<=0x1603;++id)
        {
            double current=0;
            CHECK(idle.params->get_value(idle.plugin,id,&current));
            echoed.param(0,id,current);
        }
        OutEvents out;
        idle.params->flush(idle.plugin,&echoed.in,&out.out);
        idle.plugin->on_main_thread(idle.plugin);
        CHECK(writeState(idle)==before);
        CHECK(idle.plugin->activate(idle.plugin,48000,1,4096));
        CHECK(idle.plugin->start_processing(idle.plugin));
    }
    // A Perform edit and a Pattern encoder edit on the same step belong to different seeds.
    Instance seeds(44100), fresh(44100), reopened(44100);
    constexpr clap_id firstPitch=0x1600;
    constexpr int seedA=301, seedB=0xfffe;
    auto offset=[&](Instance& instance) {
        double value=0;
        CHECK(instance.params->get_value(instance.plugin,firstPitch,&value));
        return value;
    };
    auto flush=[&](Instance& instance, Events& events) {
        OutEvents out;
        instance.params->flush(instance.plugin,&events.in,&out.out);
    };
    seeds.setup({{"Seed Mode",1},{"Seed",seedA}});
    ui->on_open(seeds.plugin);
    CHECK(ui->touch(seeds.plugin,SIXTEEN_TOUCH_DOWN,339,264));
    CHECK(ui->render(seeds.plugin,&surface,true));
    CHECK(ui->touch(seeds.plugin,SIXTEEN_TOUCH_DOWN,25,217));
    CHECK(ui->touch(seeds.plugin,SIXTEEN_TOUCH_UP,25,217));
    CHECK(ui->selector_turn(seeds.plugin,7));
    CHECK(offset(seeds)==7);
    CHECK(ui->touch(seeds.plugin,SIXTEEN_TOUCH_DOWN,655,264));
    Events toB;
    seeds.set(toB,"Seed",seedB);
    flush(seeds,toB);
    CHECK(offset(seeds)==0); // before the next audio block or screen paint
    Events rapidTurns;
    rapidTurns.param(0,firstPitch,-4);
    seeds.set(rapidTurns,"Seed",seedA);
    rapidTurns.param(0,firstPitch,9);
    flush(seeds,rapidTurns);
    seeds.plugin->on_main_thread(seeds.plugin);
    CHECK(offset(seeds)==9);
    seeds.setup({{"Seed",seedB}});
    CHECK(offset(seeds)==-4);
    CHECK(ui->render(seeds.plugin,&surface,true));
    CHECK(ui->touch(seeds.plugin,SIXTEEN_TOUCH_DOWN,745,67)); // Regen in Locked mode
    seeds.setup({});
    const int newSeed=int(seeds.value("Seed"));
    CHECK(newSeed!=seedB);
    if (newSeed==seedA) seeds.setup({{"Seed",12345}}); // possible random revisit
    const double cleanSeed=seeds.value("Seed");
    CHECK(offset(seeds)==0);
    const auto project=writeState(seeds);
    Cursor projectCursor{project};
    clap_istream projectIn{&projectCursor,input.read};
    CHECK(reopened.state->load(reopened.plugin,&projectIn));
    fresh.setup({{"Seed Mode",1},{"Seed",cleanSeed}});
    reopened.setup({});
    auto auditionFirst=[](uint64_t at,uint32_t,Events& e) {
        if (!at) e.note(0,CLAP_EVENT_NOTE_ON,60,.72);
    };
    reopened.render(1024,64,left,right,stopped,auditionFirst);
    fresh.render(1024,64,expected,expectedR,stopped,auditionFirst);
    CHECK(left==expected && right==expectedR);
    for (auto* instrument : {&seeds,&reopened})
    {
        instrument->setup({{"Seed",seedA}});
        CHECK(offset(*instrument)==9);
        instrument->setup({{"Seed",seedB}});
        CHECK(offset(*instrument)==-4);
        instrument->setup({{"Seed",cleanSeed}});
        CHECK(offset(*instrument)==0);
    }
    // A pitch byte of 0x80 decodes to -128, outside the released parameter range.
    // Check both the original single-seed record and a sparse record for another seed.
    for (bool sparse : {false,true})
    {
        auto malformed=project;
        bool changedCell=false;
        for (size_t pos=12;pos+8<=malformed.size();pos+=8)
        {
            uint32_t id=0;
            std::memcpy(&id,malformed.data()+pos,sizeof(id));
            if (sparse ? (id<0x60000000u || id>=0x60200000u) : id!=0x534c0001u) continue;
            const float invalidPitch=128.0f;
            std::memcpy(malformed.data()+pos+sizeof(id),&invalidPitch,sizeof(invalidPitch));
            changedCell=true;
            break;
        }
        CHECK(changedCell);
        Cursor badCursor{malformed};
        clap_istream badStream{&badCursor,input.read};
        CHECK(!reopened.state->load(reopened.plugin,&badStream));
        CHECK(writeState(reopened)==project);
    }
    // A fresh preset replaces the project's entire edit bank.
    CHECK(reopened.loadPreset("default"));
    reopened.setup({{"Seed",seedA}});
    CHECK(offset(reopened)==0);

    // Save immediately after a host flush that moved through more than sixteen seeds.
    Events seedSweep;
    for (int turn=0; turn<24; ++turn)
    {
        seeds.set(seedSweep,"Seed",100+turn);
        seedSweep.param(0,firstPitch,1+turn);
    }
    flush(seeds,seedSweep);
    const auto sweepState=writeState(seeds);
    Cursor sweepCursor{sweepState};
    clap_istream sweepIn{&sweepCursor,input.read};
    CHECK(reopened.state->load(reopened.plugin,&sweepIn));
    for (int turn=0; turn<24; ++turn)
    {
        reopened.setup({{"Seed",100+turn}});
        CHECK(offset(reopened)==1+turn);
    }
    // Reloading the same seed ends a pitch drag that began before the recall.
    CHECK(reopened.loadPreset("default"));
    reopened.setup({});
    ui->on_open(reopened.plugin);
    CHECK(ui->touch(reopened.plugin,SIXTEEN_TOUCH_DOWN,655,264));
    CHECK(ui->render(reopened.plugin,&surface,true));
    auto pitchTouch=[&](int phase,int y) { return ui->touch(reopened.plugin,phase,85,y); };
    CHECK(pitchTouch(SIXTEEN_TOUCH_DOWN,133));
    CHECK(pitchTouch(SIXTEEN_TOUCH_MOVE,105));
    CHECK(pitchTouch(SIXTEEN_TOUCH_UP,105));
    CHECK(offset(reopened)==4);
    CHECK(pitchTouch(SIXTEEN_TOUCH_DOWN,133));
    CHECK(reopened.loadPreset("default"));
    CHECK(offset(reopened)==0);
    pitchTouch(SIXTEEN_TOUCH_MOVE,126);
    pitchTouch(SIXTEEN_TOUCH_UP,126);
    CHECK(offset(reopened)==0);
    CHECK(pitchTouch(SIXTEEN_TOUCH_DOWN,133));
    CHECK(pitchTouch(SIXTEEN_TOUCH_MOVE,126));
    CHECK(pitchTouch(SIXTEEN_TOUCH_UP,126));
    CHECK(offset(reopened)==1);
    ui->on_close(reopened.plugin);
    ui->on_close(seeds.plugin);
    CHECK(writePng((folder+"/thorn-pattern.png").c_str(),pixels.data(),780,285,stride,1));
    ui->on_close(touch.plugin);
}

// The smiley folds the artwork away: the header becomes one strip and every page grows into its rows.
// The full layout must come back unchanged, and partial redraws must match a full one.
void testSp16CompactArt(const std::string& folder)
{
    Instance a(44100);
    const auto* ui = static_cast<const sixteen_plugin_screen_v1_t*>(a.plugin->get_extension(a.plugin, SIXTEEN_EXT_SCREEN_V1));
    CHECK(ui != nullptr);
    if (!ui) return;
    ui->on_open(a.plugin);
    CHECK(a.loadPreset("acid-line"));
    a.setup({{"Steps", 32}});
    constexpr int stride = 789, h = SIXTEEN_SCREEN_V1_HEIGHT;
    std::vector<uint32_t> pixels(stride*h, 0x12345678);
    sixteen_screen_surface_v1_t surface {pixels.data(), SIXTEEN_SCREEN_V1_WIDTH, h, stride, 0};
    const char* names[] = {"Perform","Voice","Slide","LFO","Pattern","Clock"};
    auto open = [&](int page) {
        CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 339+page*79, 264));
        ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 339+page*79, 264);
        ui->render(a.plugin, &surface, false);
    };
    auto smiley = [&](int x, int y) {
        const bool used = ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, x, y);
        ui->touch(a.plugin, SIXTEEN_TOUCH_UP, x, y);
        return used;
    };
    auto rows = [&](int top, int bottom) {
        std::vector<uint32_t> out;
        for (int y=top; y<bottom; ++y)
            out.insert(out.end(), pixels.begin()+y*stride, pixels.begin()+y*stride+780);
        return out;
    };
    std::array<std::vector<uint32_t>,6> full;
    for (int page=0; page<6; ++page)
    {
        open(page);
        CHECK(ui->render(a.plugin, &surface, true));
        full[page] = rows(0, h);
    }
    open(0);
    CHECK(!smiley(745, 54));  // the gap above Regen stays dead
    CHECK(smiley(746, 20));
    CHECK(ui->render(a.plugin, &surface, false));
    // The strip is y = 2..31: two background rows above and below. The wordmark and seed share one key, and
    // the crown fills its plate to the edges between that key and Step, with background in the gap beside it.
    const auto plainArea = [&](int left, int top, int right, int bottom) {
        bool plain = true;
        for (int y=top; y<bottom; ++y)
            for (int x=left; x<right; ++x)
                plain &= pixels[y*stride+x] == 0xff080812u;
        return plain;
    };
    CHECK(plainArea(6, 0, 774, 2) && plainArea(6, 32, 774, 34));
    CHECK(plainArea(270, 2, 275, 32));
    CHECK(!plainArea(6, 2, 121, 32) && !plainArea(121, 12, 126, 20));
    CHECK(!plainArea(275, 2, 358, 32) && !plainArea(300, 12, 330, 22));
    // The storm's footer aperture (168x33 at 127,249) as on the full-art Perform page.
    bool sameStorm = true;
    for (int y=249; y<282; ++y)
        for (int x=127; x<295; ++x)
            sameStorm &= pixels[y*stride+x] == full[0][y*780+x];
    CHECK(sameStorm && !plainArea(127, 250, 295, 281));
    // A tap on the framed crown holds the camera, as on the full one; the gap beside it stays dead.
    CHECK(smiley(316, 17));
    CHECK(smiley(316, 17));
    CHECK(!smiley(272, 17));
    for (int page=0; page<6; ++page)
    {
        open(page);
        const auto partial = rows(0, h);
        CHECK(ui->render(a.plugin, &surface, true));
        CHECK(rows(0, h) == partial);
        CHECK(writePng((folder+"/compact-"+names[page]+".png").c_str(), pixels.data(), 780, h, stride, 1));
    }
    // Closing and reopening the page keeps the compact layout: its first full frame is the one shown before.
    const auto beforeClose = rows(0, h);
    ui->on_close(a.plugin);
    ui->on_open(a.plugin);
    std::fill(pixels.begin(), pixels.end(), 0x12345678u);
    CHECK(ui->render(a.plugin, &surface, true));
    CHECK(rows(0, h) == beforeClose);
    // Back to the artwork: every page as before, then without it again.
    CHECK(smiley(760, 16));
    for (int page=0; page<6; ++page)
    {
        open(page);
        CHECK(ui->render(a.plugin, &surface, true));
        CHECK(rows(0, h) == full[page]);
    }
    CHECK(smiley(746, 20));
    // The pads reach the strip: the top-left corner of each is now 66 rows higher.
    open(0);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 10, 51));
    CHECK(a.value("Cutoff")==0 && a.value("Resonance")==1);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_MOVE, 10, 203));
    CHECK(a.value("Cutoff")==0 && a.value("Resonance")==0);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 10, 203));
    CHECK(!ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 10, 49));
    open(1);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 40, 69));
    CHECK(a.value("Cutoff")==0 && a.value("Resonance")==1);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 40, 69));
    open(3);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 100, 68));
    CHECK(a.value("Pitch LFO Amount")==1);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_MOVE, 100, 216));
    CHECK(a.value("Pitch LFO Amount")==0);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 100, 216));
    // The strip's keys: Edit on Pattern, the step counter's bank, Regen and Seed back.
    open(4);
    uint32_t ids[SIXTEEN_SCREEN_V1_KNOB_COUNT];
    char label[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE];
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 715, 16));
    CHECK(ui->knobs(a.plugin, ids, label) && std::string(label) == "Pattern Generation");
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 715, 16));
    CHECK(ui->knobs(a.plugin, ids, label) && std::string(label) == "Pattern");
    CHECK(ui->knobs(a.plugin, ids, label));
    const uint32_t firstBank = ids[0];
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 420, 16));
    CHECK(ui->knobs(a.plugin, ids, label) && ids[0] != firstBank);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 420, 16));
    CHECK(ui->knobs(a.plugin, ids, label) && ids[0] == firstBank);
    std::vector<float> left, right;
    auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
    a.setup({{"Seed Mode", 0}});
    a.render(8000, 64, left, right, [](uint64_t at) { return playingFrom(0,120,44100,at); });
    const int original = int(a.value("Seed"));
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 660, 16));
    a.render(8000, 64, left, right, [](uint64_t at) { return playingFrom(0,120,44100,8000+at); });
    CHECK(int(a.value("Seed")) != original);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 150, 16));
    a.render(8000, 64, left, right, [](uint64_t at) { return playingFrom(0,120,44100,16000+at); });
    CHECK(int(a.value("Seed")) == original);
    a.render(256, 64, left, right, stopped);
    // On Pattern the numbered caps moved up with the score; the pitch rail fills the rows between.
    ui->render(a.plugin, &surface, false);
    CHECK(ui->knobs(a.plugin, ids, label));
    const uint32_t stepOne = ids[0];
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 300, 45));
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 300, 45));
    CHECK(ui->knobs(a.plugin, ids, label) && ids[0] != stepOne);
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 300, 100));
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 300, 100));
    CHECK(ui->render(a.plugin, &surface, false));
    CHECK(smiley(760, 16));
    CHECK(ui->render(a.plugin, &surface, false));
    ui->on_close(a.plugin);
}

// freesp16 and hdslaveOS-SP16 save a plug-in's own state only once it is marked dirty. A page edit marks it
// once, when the finger lets go; a page switch, the smiley and playback without edits do not.
void testSp16PageEditsMarkDirty()
{
    Instance a(44100);
    const auto* ui = static_cast<const sixteen_plugin_screen_v1_t*>(a.plugin->get_extension(a.plugin, SIXTEEN_EXT_SCREEN_V1));
    CHECK(ui != nullptr);
    if (!ui) return;
    ui->on_open(a.plugin);
    std::vector<float> left, right;
    auto stopped = [] (uint64_t) { return Transport { false, 120.0, 0.0 }; };
    a.render(256, 64, left, right, stopped);
    auto tap = [&](int x, int y) {
        ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, x, y);
        ui->touch(a.plugin, SIXTEEN_TOUCH_UP, x, y);
    };
    tap(339, 264); // Perform
    int before = dirtyMarks;
    const double cutoff = a.value("Cutoff");
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 100, 150));
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_MOVE, 200, 130));
    CHECK(ui->touch(a.plugin, SIXTEEN_TOUCH_MOVE, 250, 140));
    CHECK(a.value("Cutoff") != cutoff && dirtyMarks == before);
    ui->touch(a.plugin, SIXTEEN_TOUCH_UP, 250, 140);
    CHECK(dirtyMarks == before+1);
    before = dirtyMarks;
    tap(745, 75); // Regen
    CHECK(dirtyMarks == before+1);
    a.render(256, 64, left, right, stopped);
    before = dirtyMarks;
    tap(339+79, 264); // Voice
    tap(746, 20);     // the smiley, without the artwork
    tap(760, 16);     // and back
    a.render(48000, 128, left, right, [](uint64_t at) { return playingFrom(0, 120, 44100, at); });
    CHECK(dirtyMarks == before);
    ui->on_close(a.plugin);
}

// sp16plugins SPEC 0.2: clap.remote-controls (6 pages), org.sixteen.screen/2 dirty rectangles,
// suggest_page, request_redraw coalescing, optional clap.timer-support, and paired touch gestures.
void testSp16V2AndRemoteControls()
{
    Instance a(44100);
    const auto* remote = static_cast<const clap_plugin_remote_controls_t*>(a.plugin->get_extension(a.plugin, CLAP_EXT_REMOTE_CONTROLS));
    const auto* remoteCompat = static_cast<const clap_plugin_remote_controls_t*>(a.plugin->get_extension(a.plugin, CLAP_EXT_REMOTE_CONTROLS_COMPAT));
    const auto* v2 = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin, SIXTEEN_EXT_SCREEN));
    const auto* v1 = static_cast<const sixteen_plugin_screen_v1_t*>(a.plugin->get_extension(a.plugin, SIXTEEN_EXT_SCREEN_V1));
    const auto* pointer = static_cast<const SlinkSelectorPointer*>(a.plugin->get_extension(a.plugin,slinkSelectorPointerExt));
    const auto* timer = static_cast<const clap_plugin_timer_support_t*>(a.plugin->get_extension(a.plugin, CLAP_EXT_TIMER_SUPPORT));
    CHECK(remote != nullptr && remote == remoteCompat);
    CHECK(v2 != nullptr && v2->struct_size >= sizeof(sixteen_plugin_screen_t) && v2->version == SIXTEEN_SCREEN_VERSION);
    CHECK(v1 != nullptr && timer != nullptr && timer->on_timer != nullptr && pointer != nullptr);
    if (!remote || !v2 || !v1 || !timer || !pointer) return;

    CHECK(remote->count(a.plugin) == 6);
    clap_remote_controls_page_t page{};
    CHECK(!remote->get(a.plugin, 6, &page));
    const char* names[6] = {"Perform","Voice","Slide","LFO","Pattern","Clock"};
    for (uint32_t i = 0; i < 6; ++i)
    {
        std::memset(&page, 0, sizeof(page));
        CHECK(remote->get(a.plugin, i, &page));
        CHECK(page.page_id == i && std::strcmp(page.page_name, names[i]) == 0);
        CHECK(page.param_ids[6] == CLAP_INVALID_ID && page.param_ids[7] == CLAP_INVALID_ID);
    }
    uint16_t pw = 0, ph = 0;
    CHECK(v2->preferred_size(a.plugin, &pw, &ph) && pw == SIXTEEN_SCREEN_DEFAULT_WIDTH && ph == SIXTEEN_SCREEN_DEFAULT_HEIGHT);

    const int rBefore = redraw16Requests;
    const size_t tBefore = registeredTimers.size(), uBefore = unregisteredTimers.size();
    suggestedPages.clear();
    v2->on_open(a.plugin, pw, ph);
    CHECK(registeredTimers.size() == tBefore + 1 && registeredTimers.back().second == 40);
    // Slink opens on Pattern (page 4), so on_open immediately syncs host encoders to page 4.
    CHECK(suggestedPages.size() == 1 && suggestedPages.back() == 4);
    const clap_id tid = registeredTimers.back().first;

    CHECK(redraw16Requests == rBefore + 1);
    timer->on_timer(a.plugin, tid);
    timer->on_timer(a.plugin, tid);
    CHECK(redraw16Requests == rBefore + 1);

    std::vector<uint32_t> px((size_t)pw * ph, 0u);
    sixteen_screen_surface_t s2{};
    s2.struct_size = sizeof(s2);
    s2.version = SIXTEEN_SCREEN_VERSION;
    s2.pixels = px.data();
    s2.width = pw;
    s2.height = ph;
    s2.stride = pw;
    s2.now_ms = 1000;
    sixteen_screen_rect_t rects[4]{};
    // Defensive guard: no dirty-rect room paints nothing and returns 0.
    CHECK(v2->render(a.plugin, &s2, true, nullptr, 0) == 0);
    CHECK(std::all_of(px.begin(), px.end(), [](uint32_t v) { return v == 0u; }));
    uint32_t n = v2->render(a.plugin, &s2, true, rects, 4);
    CHECK(n == 1 && rects[0].x == 0 && rects[0].y == 0 && rects[0].width == pw && rects[0].height == ph);
    CHECK(v2->render(a.plugin, &s2, false, rects, 4) == 0);

    // A rejected full paint must still restore the animation sprites on the next ordinary paint.
    // Crest, face and footer animate in separate regions. Retain both upload slots.
    s2.now_ms+=250;
    CHECK(v2->render(a.plugin,&s2,false,rects,2)==2);
    const auto complete = px;
    std::fill(px.begin(),px.end(),0u);
    CHECK(v2->render(a.plugin,&s2,true,nullptr,0) == 0);
    CHECK(v2->render(a.plugin,&s2,false,rects,4) == 1);
    CHECK(px == complete);

    // An encoder event queued before SELECT moves still addresses its original step.
    a.setup({{"Steps",32}, {"Seed Mode",1}, {"Seed",0x4321}});
    CHECK(v2->render(a.plugin, &s2, true, rects, 4) > 0);
    for (int step=1; step<=17; ++step)
    {
        const auto before = px;
        CHECK(v2->selector_turn(a.plugin,1));
        const uint32_t count = v2->render(a.plugin,&s2,false,rects,4);
        CHECK(count > 0 && count <= 4);
        int area = 0;
        for (uint32_t i=0; i<count; ++i) area += rects[i].width*rects[i].height;
        // Only crossing into steps 17–32 replaces the whole score. Animation time is fixed.
        CHECK(step==16 ? area > 100000 : area < 40000);
        bool covered = true;
        for (int y=0; y<ph; ++y)
            for (int x=0; x<pw; ++x)
            {
                const size_t pixel = size_t(y)*pw+x;
                if (before[pixel] != px[pixel])
                    covered &= std::any_of(rects,rects+count,[&](const auto& rect) {
                        return x>=rect.x && x<rect.x+rect.width && y>=rect.y && y<rect.y+rect.height;
                    });
            }
        CHECK(covered);
        const auto incremental = px;
        CHECK(v2->render(a.plugin,&s2,true,rects,4) == 1);
        CHECK(px == incremental);
    }
    CHECK(v2->selector_turn(a.plugin,-17));
    CHECK(v2->render(a.plugin, &s2, false, rects, 4) > 0);
    auto readStep = [&] (clap_id id) {
        double value = -999.0;
        CHECK(a.params->get_value(a.plugin, id, &value));
        return value;
    };
    CHECK(remote->get(a.plugin, 4, &page));
    const auto first = page;
    CHECK(first.param_ids[4] == CLAP_INVALID_ID && first.param_ids[5] == CLAP_INVALID_ID);
    const double gate = 1 - readStep(first.param_ids[1]);
    const double accent = 1 - readStep(first.param_ids[2]);
    const double slide = 1 - readStep(first.param_ids[3]);
    const int changedBefore = remoteChangedCount;
    CHECK(v2->selector_turn(a.plugin, 16));
    CHECK(remoteChangedCount == changedBefore + 1);
    CHECK(remote->get(a.plugin, 4, &page) && page.param_ids[0] != first.param_ids[0]);
    const auto secondBank = page;
    Events stepEvents;
    stepEvents.param(0, first.param_ids[0], 7);
    stepEvents.param(0, first.param_ids[1], gate);
    stepEvents.param(0, first.param_ids[2], accent);
    stepEvents.param(0, first.param_ids[3], slide);
    stepEvents.param(0, secondBank.param_ids[0], -3);
    OutEvents stepOut;
    a.params->flush(a.plugin, &stepEvents.in, &stepOut.out);
    a.plugin->on_main_thread(a.plugin);
    CHECK(readStep(first.param_ids[0]) == 7 && readStep(secondBank.param_ids[0]) == -3);
    CHECK(readStep(first.param_ids[1]) == gate && readStep(first.param_ids[2]) == accent &&
          readStep(first.param_ids[3]) == slide);
    a.setup({});
    CHECK(v2->render(a.plugin, &s2, true, rects, 4) > 0);
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 339, 264)); // Perform
    CHECK(v2->selector_push(a.plugin));
    CHECK(v2->selector_turn(a.plugin,2));
    CHECK(v2->selector_turn(a.plugin,-1));
    CHECK(readStep(secondBank.param_ids[0]) == -2 && readStep(first.param_ids[0]) == 7);
    CHECK(remote->get(a.plugin, 4, &page) && page.param_ids[0] == secondBank.param_ids[0]);
    CHECK(!v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 664, 50)); // former button position above Play
    CHECK(v2->selector_push(a.plugin)); // leave pitch editing
    CHECK(v2->selector_turn(a.plugin,1));
    CHECK(remote->get(a.plugin, 4, &page) && page.param_ids[0] != secondBank.param_ids[0]);
    CHECK(readStep(secondBank.param_ids[0]) == -2);
    const int beforePatternPage=remoteChangedCount;
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 655, 264));
    CHECK(remoteChangedCount==beforePatternPage+1); // a caching host must rebind before the first turn
    CHECK(v2->render(a.plugin, &s2, true, rects, 4) > 0);
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 125, 112)); // select Step 18 by touch
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_UP, 125, 112));
    CHECK(remote->get(a.plugin, 4, &page) && page.param_ids[0] != secondBank.param_ids[0]);
    uint32_t stepKnobs[6] {};
    char stepLabel[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE] {};
    CHECK(v1->knobs(a.plugin, stepKnobs, stepLabel) && stepKnobs[0] == page.param_ids[0]);
    suggestedPages.clear();
    CHECK(v2->selector_push(a.plugin));
    CHECK(suggestedPages.empty());
    CHECK(v1->knobs(a.plugin, stepKnobs, stepLabel) && stepKnobs[0] == page.param_ids[0]
          && std::string(stepLabel) == "Pattern");
    const auto step18Pitch = stepKnobs[0];
    CHECK(!pointer->pushAt(a.plugin,12,190)); // outside the score
    CHECK(pointer->pushAt(a.plugin,171,186)); // step 19, over the gate lane
    CHECK(v2->render(a.plugin,&s2,false,rects,4) > 0);
    CHECK(px[103*pw+152] != 0xff79a5ffu); // normal Pattern selection, no edit frame
    CHECK(remote->get(a.plugin,4,&page) && page.param_ids[0] != step18Pitch);
    const auto step19Pitch = page.param_ids[0], step19Gate = page.param_ids[1];
    const double gateBefore = readStep(step19Gate);
    CHECK(v2->selector_turn(a.plugin,1));
    CHECK(remote->get(a.plugin,4,&page) && page.param_ids[0] == step19Pitch+4 && readStep(step19Pitch) == 0);
    CHECK(pointer->pushAt(a.plugin,171,186));
    CHECK(remote->get(a.plugin,4,&page) && page.param_ids[0] == step19Pitch);
    Events patternPitchEdit;
    patternPitchEdit.param(0,page.param_ids[0],3);
    OutEvents editOut;
    a.params->flush(a.plugin,&patternPitchEdit.in,&editOut.out);
    a.plugin->on_main_thread(a.plugin);
    CHECK(readStep(step19Pitch) == 3 && readStep(step18Pitch) == 0 && readStep(step19Gate) == gateBefore);
    char note[16]{}, originalNote[16]{};
    double readOffset = 0;
    CHECK(a.params->value_to_text(a.plugin,step19Pitch,3,note,sizeof(note)) && note[0]>='A' && note[0]<='G');
    CHECK(a.params->value_to_text(a.plugin,step19Pitch,0,originalNote,sizeof(originalNote)));
    CHECK(std::string(originalNote)!=note);
    CHECK(a.params->text_to_value(a.plugin,step19Pitch,note,&readOffset) && readOffset==3);
    CHECK(a.params->text_to_value(a.plugin,step19Pitch,"+3 st",&readOffset) && readOffset==3);
    CHECK(v2->selector_turn(a.plugin,1));
    CHECK(remote->get(a.plugin,4,&page) && page.param_ids[0] != step19Pitch && readStep(step19Pitch) == 3);
    CHECK(v1->knobs(a.plugin,stepKnobs,stepLabel) && stepKnobs[0] == page.param_ids[0]);
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 746, 90));
    CHECK(remote->get(a.plugin, 4, &page) && page.param_ids[0] == a.id("Seed Mode"));
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 746, 90));
    CHECK(remote->get(a.plugin, 4, &page) && page.param_ids[0] == stepKnobs[0]);

    // Edit keeps the visible tab and puts Pattern Generation on the encoders across tab changes.
    const char* setupParams[] = {"Seed Mode","Seed","Mutate","Density","Scale","Root"};
    for (int tab=0; tab<6; ++tab)
    {
        CHECK(v2->touch(a.plugin,SIXTEEN_TOUCH_DOWN,339+tab*79,264));
        CHECK(v2->render(a.plugin,&s2,false,rects,4)>0);
        const auto beforeEdit = px;
        const int notifications = remoteChangedCount;
        suggestedPages.clear();
        CHECK(v2->touch(a.plugin,SIXTEEN_TOUCH_DOWN,746,90));
        CHECK(remoteChangedCount==notifications+1);
        CHECK(tab==4 ? suggestedPages.empty() : suggestedPages==std::vector<clap_id>{4});
        CHECK(v2->render(a.plugin,&s2,false,rects,4)>0);
        CHECK(std::equal(px.begin()+100*pw,px.end(),beforeEdit.begin()+100*pw));
        CHECK(v1->knobs(a.plugin,stepKnobs,stepLabel) && std::string(stepLabel)=="Pattern Generation");
        CHECK(remote->get(a.plugin,4,&page) && std::string(page.page_name)=="Pattern Generation");
        for (int i=0; i<6; ++i)
            CHECK(page.param_ids[i]==a.id(setupParams[i]) && stepKnobs[i]==page.param_ids[i]);
        suggestedPages.clear();
        const int next = (tab+1)%6;
        CHECK(v2->touch(a.plugin,SIXTEEN_TOUCH_DOWN,339+next*79,264));
        CHECK(suggestedPages==std::vector<clap_id>{4}); // Edit keeps its page on the encoders, whichever tab shows
        suggestedPages.clear();
        CHECK(v1->knobs(a.plugin,stepKnobs,stepLabel) && std::string(stepLabel)=="Pattern Generation");
        CHECK(v2->touch(a.plugin,SIXTEEN_TOUCH_DOWN,746,90));
        CHECK(next==4 ? suggestedPages.empty() : suggestedPages==std::vector<clap_id>{clap_id(next)});
        CHECK(remote->get(a.plugin,next,&page) && std::string(page.page_name)==names[next]);
        CHECK(v1->knobs(a.plugin,stepKnobs,stepLabel) && std::string(stepLabel)==names[next]);
        CHECK(std::equal(stepKnobs,stepKnobs+6,page.param_ids));
    }

    // Tab switch emits suggest_page and clean dirty rects.
    suggestedPages.clear();
    auto prev = px;
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 339 + 1 * 79, 264)); // Voice (page 1)
    CHECK(suggestedPages.size() == 1 && suggestedPages.back() == 1);
    CHECK(!v2->selector_turn(a.plugin, 1));
    CHECK(suggestedPages.size() == 1);
    s2.now_ms += 40;
    n = v2->render(a.plugin, &s2, false, rects, 4);
    CHECK(n >= 1);
    bool outsideDirty = false;
    for (int y = 0; y < ph; ++y)
        for (int x = 0; x < pw; ++x)
            if (px[(size_t)y * pw + (size_t)x] != prev[(size_t)y * pw + (size_t)x])
            {
                bool cov = false;
                for (uint32_t i = 0; i < n; ++i)
                    if (x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y && y < rects[i].y + rects[i].height)
                        cov = true;
                if (!cov) outsideDirty = true;
            }
    CHECK(!outsideDirty);

    // Dual-parameter filterXY drag on Voice page, closed cleanly on on_close mid-drag.
    Events emptyIn;
    OutEvents drain;
    a.params->flush(a.plugin, &emptyIn.in, &drain.out);
    const clap_id cutId = a.id("Cutoff"), resId = a.id("Resonance");
    CHECK(v2->touch(a.plugin,SIXTEEN_TOUCH_DOWN,746,90)); // leave Edit engaged when closing
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_DOWN, 40, 225));
    CHECK(v2->touch(a.plugin, SIXTEEN_TOUCH_MOVE, 386, 180));
    v2->on_close(a.plugin);
    CHECK(unregisteredTimers.size() == uBefore + 1 && unregisteredTimers.back() == tid);
    OutEvents xyOut;
    a.params->flush(a.plugin, &emptyIn.in, &xyOut.out);
    int cBeg = 0, cEnd = 0, cVal = 0, rBeg = 0, rEnd = 0, rVal = 0;
    for (const auto& ev : xyOut.stream)
    {
        if (ev.id == cutId && ev.type == CLAP_EVENT_PARAM_GESTURE_BEGIN) ++cBeg;
        if (ev.id == cutId && ev.type == CLAP_EVENT_PARAM_GESTURE_END) ++cEnd;
        if (ev.id == cutId && ev.type == CLAP_EVENT_PARAM_VALUE) ++cVal;
        if (ev.id == resId && ev.type == CLAP_EVENT_PARAM_GESTURE_BEGIN) ++rBeg;
        if (ev.id == resId && ev.type == CLAP_EVENT_PARAM_GESTURE_END) ++rEnd;
        if (ev.id == resId && ev.type == CLAP_EVENT_PARAM_VALUE) ++rVal;
    }
    CHECK(cBeg == 1 && cEnd == 1 && cVal >= 1 && rBeg == 1 && rEnd == 1 && rVal >= 1);
    // Reopening syncs host encoders to the remembered bank (Voice = page 1).
    suggestedPages.clear();
    v2->on_open(a.plugin, pw, ph);
    CHECK(suggestedPages.size() == 1 && suggestedPages.back() == 1);
    CHECK(v1->knobs(a.plugin,stepKnobs,stepLabel) && std::string(stepLabel)=="Voice");
    CHECK(remote->get(a.plugin,4,&page) && std::string(page.page_name)=="Pattern");
    v2->on_close(a.plugin);
}

// A host can close an editor and defer its flush while the audio device is suspended.
void testSp16DeferredGestures()
{
    for (bool recall : {false,true})
    {
        Instance a(44100);
        const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
        uint16_t width=0,height=0;
        CHECK(ui && ui->preferred_size(a.plugin,&width,&height));
        if (!width || !height) return;
        ui->on_open(a.plugin,width,height);
        CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,418,264)); // Voice tab
        CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,40,225));
        for (int i=0; i<300; ++i)
            CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_MOVE,45+(3*i)%680,136+i%88));
        ui->on_close(a.plugin);
        if (recall) CHECK(a.loadPreset("root-pulse"));

        // Accept only a few events per call and honor the plug-in's requests to retry.
        struct Limited {
            OutEvents accepted;
            int room=0;
            clap_output_events out {this,[](const clap_output_events* out,const clap_event_header* e) {
                auto& self = *static_cast<Limited*>(out->ctx);
                if (self.room == 0) return false;
                --self.room;
                return self.accepted.out.try_push(&self.accepted.out,e);
            }};
        } output;
        Events empty;
        for (int pass=0; pass<100; ++pass)
        {
            const int priorFlush = flushes;
            output.room = recall ? 1000 : pass==0 ? 0 : 7;
            a.params->flush(a.plugin,&empty.in,&output.out);
            a.plugin->on_main_thread(a.plugin);
            if (flushes == priorFlush) break;
        }
        for (const char* name : {"Cutoff","Resonance"})
        {
            const auto id = a.id(name);
            int begin=0,end=0,values=0;
            double last=-1;
            for (const auto& ev : output.accepted.stream)
            {
                if (ev.id != id) continue;
                if (ev.type == CLAP_EVENT_PARAM_GESTURE_BEGIN) { CHECK(begin == end); ++begin; }
                if (ev.type == CLAP_EVENT_PARAM_GESTURE_END) { CHECK(begin == end+1); ++end; }
                if (ev.type == CLAP_EVENT_PARAM_VALUE) { CHECK(begin == end+1); ++values; last=ev.value; }
            }
            CHECK(begin == 1 && end == 1);
            if (recall) CHECK(values == 0); // The preset rescan already gave the host its new values.
            else CHECK(values > 0 && last == a.value(name));
        }
    }
}

// A panel value still waiting for the host (refused, queued behind a refused event, or spilled past the full queue) is
// dropped once the host sets that parameter itself, in a flush or a block, so the host's copy ends on its own value as
// the engine does. The gesture still opens and closes, and the other parameter's values still arrive.
void testSp16HostValueBeatsPanel()
{
    enum Mode { byFlush, byFlushSpilled, byBlock };
    for (int mode = byFlush; mode <= byBlock; ++mode)
    {
        Instance a(44100);
        const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
        uint16_t width=0,height=0;
        CHECK(ui && ui->preferred_size(a.plugin,&width,&height));
        if (!width || !height) return;
        ui->on_open(a.plugin,width,height);
        CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,418,264)); // Voice tab
        CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,40,225));
        const int moves = mode == byFlushSpilled ? 300 : 30; // 300: more than the queue holds, the rest spilled
        for (int i=0; i<moves; ++i)
            CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_MOVE,45+(23*i)%680,136+(7*i)%88));
        ui->on_close(a.plugin);

        struct Limited {
            OutEvents accepted;
            int room=0;
            clap_output_events out {this,[](const clap_output_events* out,const clap_event_header* e) {
                auto& self = *static_cast<Limited*>(out->ctx);
                if (self.room == 0) return false;
                --self.room;
                return self.accepted.out.try_push(&self.accepted.out,e);
            }};
        } output;
        const auto cutoff = a.id("Cutoff");
        const double host = 0.25;
        Events empty, hostSets;
        hostSets.param(mode == byBlock ? 40 : 0,cutoff,host);
        // One stopped 64-frame block, its events and output as given.
        auto block = [&](Events& in) {
            std::vector<float> l(64),r(64);
            float* outs[2] = {l.data(),r.data()};
            clap_audio_buffer buffer {};
            buffer.data32 = outs;
            buffer.channel_count = 2;
            clap_event_transport tr {};
            tr.header = {sizeof(tr),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_TRANSPORT,0};
            tr.flags = CLAP_TRANSPORT_HAS_TEMPO;
            tr.tempo = 120;
            clap_process pr {};
            pr.frames_count = 64;
            pr.transport = &tr;
            pr.audio_outputs = &buffer;
            pr.audio_outputs_count = 1;
            pr.in_events = &in.in;
            pr.out_events = &output.out;
            CHECK(a.plugin->process(a.plugin,&pr) != CLAP_PROCESS_ERROR);
        };
        auto call = [&](Events& in) {
            if (mode == byBlock) block(in);
            else a.params->flush(a.plugin,&in.in,&output.out);
            a.plugin->on_main_thread(a.plugin);
        };
        // Nothing gets through, then the host sets Cutoff while still refusing everything; then all of it gets through.
        output.room = 0;
        call(empty);
        call(hostSets);
        for (int pass=0; pass<100; ++pass)
        {
            const int priorFlush = flushes;
            output.room = 1000;
            call(empty);
            if (flushes == priorFlush && pass > 1) break;
        }
        CHECK(a.value("Cutoff") == host);
        for (const char* name : {"Cutoff","Resonance"})
        {
            const auto id = a.id(name);
            int begin=0,end=0,values=0;
            double last=-1;
            for (const auto& ev : output.accepted.stream)
            {
                if (ev.id != id) continue;
                if (ev.type == CLAP_EVENT_PARAM_GESTURE_BEGIN) { CHECK(begin == end); ++begin; }
                if (ev.type == CLAP_EVENT_PARAM_GESTURE_END) { CHECK(begin == end+1); ++end; }
                if (ev.type == CLAP_EVENT_PARAM_VALUE) { CHECK(begin == end+1); ++values; last=ev.value; }
            }
            CHECK(begin == 1 && end == 1);
            if (id == cutoff) CHECK(values == 0);
            else CHECK(values > 0 && last == a.value(name));
        }
        // A panel edit after the host's value is the newer one: the host hears it.
        const size_t heard = output.accepted.stream.size();
        ui->on_open(a.plugin,width,height);
        CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,40,225));
        for (int i=0; i<5; ++i)
            CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_MOVE,300+40*i,150+5*i));
        ui->on_close(a.plugin);
        for (int pass=0; pass<100; ++pass)
        {
            const int priorFlush = flushes;
            output.room = 1000;
            call(empty);
            if (flushes == priorFlush && pass > 1) break;
        }
        int later = 0;
        double last = -1;
        for (size_t k = heard; k < output.accepted.stream.size(); ++k)
            if (output.accepted.stream[k].id == cutoff && output.accepted.stream[k].type == CLAP_EVENT_PARAM_VALUE)
                ++later, last = output.accepted.stream[k].value;
        CHECK(later > 0 && last == a.value("Cutoff") && last != host);
    }
}

// Remote step values and note text must work without a plug-in editor. Query a freshly
// loaded preset before processing, then change the seed with the panel closed.
void testSp16ClosedStepControls()
{
    Instance a(44100);
    const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
    uint16_t width=0,height=0;
    CHECK(ui && ui->preferred_size(a.plugin,&width,&height));
    if (!width || !height) return;
    std::vector<uint32_t> pixels(size_t(width)*height);
    sixteen_screen_surface_t s{};
    s.struct_size=sizeof(s); s.version=SIXTEEN_SCREEN_VERSION;
    s.width=width; s.height=height; s.stride=width; s.pixels=pixels.data();
    sixteen_screen_rect_t rects[4]{};
    constexpr clap_id pitch=0x1600;
    auto readings = [&] {
        std::vector<std::string> rows;
        for (int step=0;step<16;++step)
        {
            const auto id=pitch+4*step;
            char note[32]{};
            double offset=0,gate=0,parsed=0;
            CHECK(a.params->get_value(a.plugin,id,&offset));
            CHECK(a.params->value_to_text(a.plugin,id,offset,note,sizeof(note)));
            CHECK(a.params->text_to_value(a.plugin,id,note,&parsed) && parsed==offset);
            CHECK(a.params->get_value(a.plugin,id+1,&gate));
            rows.push_back(std::string(note)+(gate ? " on" : " off"));
        }
        return rows;
    };
    auto block = [&] { std::vector<float> l,r; a.render(64,64,l,r,stoppedTransport); };
    CHECK(a.loadPreset("acid-line"));
    const auto recalled=readings();
    CHECK(readings()==recalled);
    block();
    CHECK(readings()==recalled);
    a.setup({{"Seed Mode",1},{"Seed",12345},{"Density",3},{"Steps",16}});
    const auto closed=readings();
    ui->on_open(a.plugin,width,height);
    block();
    ui->render(a.plugin,&s,true,rects,4);
    CHECK(readings()==closed);
    ui->on_close(a.plugin);

    // The host stops callbacks directly after Play and sends a seed and encoder turn in one flush.
    std::vector<float> left,right;
    a.render(128,64,left,right,[](uint64_t at) {return playingFrom(0,120,44100,at);});
    a.plugin->stop_processing(a.plugin);
    Events event;
    OutEvents out;
    a.set(event,"Seed",23987);
    event.param(0,pitch,7);
    a.params->flush(a.plugin,&event.in,&out.out);
    a.plugin->on_main_thread(a.plugin);
    double offset=0;
    CHECK(a.params->get_value(a.plugin,pitch,&offset) && offset==7);
    CHECK(a.plugin->start_processing(a.plugin));
    block();
    const auto edited=readings();
    CHECK(edited!=closed);
    ui->on_open(a.plugin,width,height);
    ui->render(a.plugin,&s,true,rects,4);
    CHECK(a.params->get_value(a.plugin,pitch,&offset) && offset==7);
    CHECK(readings()==edited);
    ui->on_close(a.plugin);

    // A held key's transposition is live engine state: flushing a knob while inactive leaves it alone. Starting the
    // audio again is a new start, with no key held.
    a.render(64,64,left,right,stoppedTransport,[](uint64_t,uint32_t,Events& e){
        e.note(0,CLAP_EVENT_NOTE_ON,36,.8);
    });
    const auto transposed=readings();
    CHECK(transposed!=edited);
    a.plugin->stop_processing(a.plugin);
    a.plugin->deactivate(a.plugin);
    CHECK(readings()==transposed);
    Events volume;
    a.set(volume,"Volume",.6);
    a.params->flush(a.plugin,&volume.in,&out.out);
    CHECK(readings()==transposed);
    CHECK(a.plugin->activate(a.plugin,44100,1,4096));
    CHECK(a.plugin->start_processing(a.plugin));
    block();
    CHECK(readings()==edited);

    // Change seed and pitch between two running clocks. The edit must reach the incoming pattern.
    a.render(128,128,left,right,[](uint64_t at) { return playingFrom(0,120,44100,at); });
    Events incoming;
    a.set(incoming,"Seed",31425);
    incoming.param(0,pitch,-3);
    a.params->flush(a.plugin,&incoming.in,&out.out);
    a.plugin->on_main_thread(a.plugin);
    a.render(16000,128,left,right,[](uint64_t at) { return playingFrom(0,120,44100,128+at); });
    CHECK(a.params->get_value(a.plugin,pitch,&offset) && offset==-3);
}

// A delayed encoder callback belongs to the preset in which the turn happened,
// even if the host has since recalled the same preset and seed repeatedly.
void testSp16StepEditRecall()
{
    Instance a(44100);
    constexpr clap_id pitch = 0x1600;
    CHECK(a.loadPreset("default"));
    a.setup({});
    auto turn = [&](int value) {
        Events events;
        OutEvents out;
        events.param(0,pitch,value);
        a.params->flush(a.plugin,&events.in,&out.out);
    };
    double offset = 0;
    for (const int value : {-127,0,127})
    {
        turn(value);
        a.plugin->on_main_thread(a.plugin);
        CHECK(a.params->get_value(a.plugin,pitch,&offset) && offset == value);
    }
    turn(7);
    for (int i=0;i<128;++i)
        CHECK(a.loadPreset("default"));
    a.plugin->on_main_thread(a.plugin);
    CHECK(a.params->get_value(a.plugin,pitch,&offset) && offset == 0);
}

void testSp16StepEventOrder()
{
    constexpr clap_id pitch=0x1600;
    Instance back(48000);
    back.setup({{"Seed Mode",1},{"Seed",100}});
    std::vector<float> left,right;
    for (int section=0; section<2; ++section)
    {
        back.render(24000,128,left,right,[&](uint64_t at) {
            return playingFrom(0,120,48000,24000*section+at);
        },[&](uint64_t at,uint32_t,Events& e) {
            if (!at) back.set(e,"Seed",100+section);
        });
    }
    CHECK(back.value("Seed")==101);
    Events change;
    OutEvents out;
    back.set(change,"Seed Back",1);
    change.param(0,pitch,7);
    back.params->flush(back.plugin,&change.in,&out.out);
    back.plugin->on_main_thread(back.plugin);
    CHECK(back.value("Seed")==100);
    double offset=0;
    CHECK(back.params->get_value(back.plugin,pitch,&offset) && offset==7);
    back.setup({{"Seed",101}});
    CHECK(back.params->get_value(back.plugin,pitch,&offset) && offset==0);

    // The pad immediately after a turn must play the edited note in the same audio call.
    enum class Turn { none, beforeBlock, beforeNote };
    auto audition=[&](Turn timing) {
        Instance a(48000);
        a.setup({{"Seed Mode",1},{"Seed",101}});
        if (timing==Turn::beforeBlock)
        {
            Events turn;
            turn.param(0,pitch,12);
            a.params->flush(a.plugin,&turn.in,&out.out);
            a.plugin->on_main_thread(a.plugin);
        }
        std::vector<float> result,other;
        a.render(4096,64,result,other,stoppedTransport,[&](uint64_t at,uint32_t,Events& e) {
            if (at) return;
            if (timing==Turn::beforeNote) e.param(0,pitch,12);
            e.note(0,CLAP_EVENT_NOTE_ON,60,.72);
        });
        return result;
    };
    const auto edited=audition(Turn::beforeBlock);
    CHECK(edited!=audition(Turn::none));
    CHECK(edited==audition(Turn::beforeNote));
}

// Controls requested before a recall belong to the old pattern. A fresh press in the new one still works.
void testSp16RecallActions()
{
    for (bool afterRecall : {false,true})
    {
        Instance a(44100);
        const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
        uint16_t w=0,h=0;
        CHECK(ui && ui->preferred_size(a.plugin,&w,&h));
        if (!w || !h) return;
        ui->on_open(a.plugin,w,h);
        CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,655,264)); // Pattern
        const auto press = [&] {
            CHECK(ui->selector_push(a.plugin)); // stopped audition
            CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,745,67)); // Regen
        };
        if (!afterRecall) press();
        CHECK(a.loadPreset("root-pulse"));
        if (afterRecall) press();
        std::vector<float> l,r;
        a.render(2048,128,l,r,stoppedTransport,[&](uint64_t at,uint32_t,Events& e){
            if (at) return;
            // Random-mode automation on the first block makes a queued Regen observable.
            a.set(e,"Seed Mode",0);
            a.set(e,"Seed",65535); // random seeds are 0..65534
        });
        const bool audible=std::any_of(l.begin(),l.end(),[](float s){return std::abs(s)>.001f;});
        CHECK(audible==afterRecall);
        CHECK((a.value("Seed")!=65535)==afterRecall);
        ui->on_close(a.plugin);
    }
}

void testSp16LocalClockRest()
{
    Instance a(44100,64);
    const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
    uint16_t width=0,height=0;
    CHECK(ui && ui->preferred_size(a.plugin,&width,&height));
    if (!width || !height) return;
    ui->on_open(a.plugin,width,height);
    a.setup({{"Volume",0}});
    CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,660,82)); // local Play
    int quietBlocks=0, before=processRequests;
    std::vector<float> left,right;
    for (int block=0; block<4200 && quietBlocks<3450; ++block)
    {
        a.render(64,64,left,right,stoppedTransport);
        const bool silent = std::all_of(left.begin(),left.end(),[](float v){return std::abs(v)<1e-5f;});
        quietBlocks = silent && processRequests==before ? quietBlocks+1 : 0;
        before = processRequests;
    }
    CHECK(quietBlocks<3450); // hdslaveOS-SP16 suspends a quiet instrument after this many 64-frame blocks
    CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,660,82)); // local Stop
    before = processRequests;
    a.render(1024,64,left,right,stoppedTransport);
    CHECK(processRequests==before);
    before = processRequests;
    a.render(4096,64,left,right,[](uint64_t at) { return playingFrom(0,120,44100,at); });
    CHECK(processRequests-before==4096/64); // Host transport can also run through silent rests.
    ui->on_close(a.plugin);
}

void testSp16IdleNotifications()
{
    Instance a(44100,64);
    const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
    uint16_t width=0,height=0;
    CHECK(ui && ui->preferred_size(a.plugin,&width,&height));
    if (!width || !height) return;
    ui->on_open(a.plugin,width,height);
    std::vector<uint32_t> pixels(size_t(width)*height);
    sixteen_screen_surface_t surface{};
    surface.struct_size=sizeof(surface); surface.version=SIXTEEN_SCREEN_VERSION;
    surface.width=width; surface.height=height; surface.stride=width; surface.pixels=pixels.data();
    sixteen_screen_rect_t dirty[4]{};
    auto paint=[&] { ui->render(a.plugin,&surface,false,dirty,4); };
    auto flush=[&](double value) {
        Events input;
        a.set(input,"Cutoff",value);
        OutEvents out;
        const int before=redraw16Requests;
        a.params->flush(a.plugin,&input.in,&out.out);
        CHECK(redraw16Requests==before+1);
        paint();
    };
    a.setup({});
    paint();
    CHECK(ui->touch(a.plugin,SIXTEEN_TOUCH_DOWN,575,264)); // LFO
    paint();
    a.setup({{"Pitch LFO Amount",.44}});
    const uint32_t count=ui->render(a.plugin,&surface,false,dirty,4);
    CHECK(count==1 && dirty[0].x+dirty[0].width<=int(width)/2);
    flush(.61);
    a.plugin->stop_processing(a.plugin);
    a.plugin->deactivate(a.plugin);
    flush(.62);
    a.plugin->on_main_thread(a.plugin);
    const int before=redraw16Requests, changed=remoteChangedCount;
    CHECK(a.loadPreset("root-pulse"));
    CHECK(redraw16Requests==before+1);
    a.plugin->on_main_thread(a.plugin);
    CHECK(remoteChangedCount==changed+1);
    ui->on_close(a.plugin);
    CHECK(a.plugin->activate(a.plugin,44100,1,64) && a.plugin->start_processing(a.plugin));
}

void testSp16PlayheadDamage()
{
    Instance a(48000);
    const auto* ui = static_cast<const sixteen_plugin_screen_t*>(a.plugin->get_extension(a.plugin,SIXTEEN_EXT_SCREEN));
    uint16_t width = 0, height = 0;
    CHECK(ui && ui->preferred_size(a.plugin,&width,&height));
    if (!width || !height) return;
    std::vector<uint32_t> pixels(size_t(width)*height);
    sixteen_screen_surface_t surface{};
    surface.struct_size=sizeof(surface); surface.version=SIXTEEN_SCREEN_VERSION;
    surface.pixels=pixels.data(); surface.width=width; surface.height=height; surface.stride=width;
    sixteen_screen_rect_t damage[SIXTEEN_SCREEN_MAX_DIRTY]{};
    ui->on_open(a.plugin,width,height);
    a.setup({{"Seed Mode",1},{"Seed",12345},{"Steps",32}});
    ui->render(a.plugin,&surface,true,damage,SIXTEEN_SCREEN_MAX_DIRTY);
    std::vector<float> left,right;
    for (int step=0;step<9;++step)
    {
        if (step==4) ui->selector_turn(a.plugin,16);
        if (step==6) ui->selector_turn(a.plugin,-16);
        a.render(6000,128,left,right,[step](uint64_t at) { return playingFrom(0,120,48000,at+6000*step); });
        const auto count = ui->render(a.plugin,&surface,false,damage,SIXTEEN_SCREEN_MAX_DIRTY);
        if (step==2 || step==3)
        {
            int markers=0;
            for (uint32_t i=0;i<count;++i)
                markers += damage[i].width==32 && damage[i].height==2;
            CHECK(markers==2);
        }
    }
    const auto incremental = pixels;
    CHECK(ui->render(a.plugin,&surface,true,damage,SIXTEEN_SCREEN_MAX_DIRTY)==1);
    CHECK(pixels==incremental);
    ui->on_close(a.plugin);
}

void testLfoShapes()
{
    auto render = [](bool pitch, double shape, uint32_t block) {
        Instance a(44100);
        a.setup({{"Mode",1}, {pitch ? "Pitch LFO Amount" : "Cutoff LFO Amt",1},
                 {pitch ? "Pitch LFO Shape" : "Cutoff LFO Shape",shape}});
        std::vector<float> left, right;
        a.render(24000,block,left,right,[](uint64_t at) { return playingFrom(0,120,44100,at); },
            [](uint64_t at,uint32_t,Events& e) { if (!at) e.note(0,CLAP_EVENT_NOTE_ON,60,.8); });
        CHECK(std::all_of(left.begin(),left.end(),[](float v) { return std::isfinite(v); }));
        return left;
    };
    for (const bool pitch : {true,false})
    {
        const auto sine = render(pitch,0,64);
        for (int shape=1; shape<=4; ++shape)
        {
            const auto shaped = render(pitch,shape,64);
            CHECK(shaped != sine);
            CHECK(shaped == render(pitch,shape,257));
        }
    }
}

// Hold an audio callback on the old project while the editor stages the next
// two recalls. Each publication owns its knob snapshot and edits together.
void testStepBankPublication()
{
    using namespace slink;
    sp16::StepEditProject project;
    CHECK(project.initialize(2));
    const int root=paramIndex(ParamId::root);
    constexpr uint16_t seed=111;
    sp16::SeedEdits::Records rows;
    rows[seed].seed=seed;
    std::array<float,paramCount> values{};
    auto stage=[&](uint32_t revision,int note,int rootValue) {
        rows[seed].cells[0]=uint8_t(note);
        values[root]=float(rootValue);
        CHECK(project.stage(rows,revision,values.data()));
    };
    auto checkAudio=[&](uint32_t revision,int note,int rootValue) {
        const auto& bank=project.audio();
        CHECK(bank.projectRevision==revision);
        CHECK(sp16::StepEdits::pitch(bank.cell(seed,0))==note);
        CHECK(bank.recallValues[root]==rootValue);
    };

    stage(4,12,3);
    project.receive();
    checkAudio(2,0,0);
    project.publish();
    stage(6,7,5);
    project.receive();
    checkAudio(4,12,3);
    project.publish();
    checkAudio(4,12,3);
    project.receive();
    checkAudio(6,7,5);
}

// SP-16's keys and notes. A bright, plain voice, so a note's pitch can be read from its zero crossings.
Patch plainVoice (std::initializer_list<std::pair<std::string, double>> more)
{
    Patch patch { { "Cutoff", 1.0 }, { "Resonance", 0.0 }, { "Env Mod", 0.0 }, { "Accent", 0.0 }, { "Volume", 1.0 }, { "Decay", 1.0 } };
    patch.insert (patch.end(), more);
    return patch;
}
constexpr uint16_t lineSeed = 0x303;
constexpr int lineOctave = 2;
Patch linePatch (std::initializer_list<std::pair<std::string, double>> more = {})
{
    auto patch = plainVoice ({ { "Seed Mode", 1.0 }, { "Seed", lineSeed }, { "Scale", 0 }, { "Root", 0 }, { "Density", 7 }, { "Octave", lineOctave },
                               { "Steps", 16 } });
    patch.insert (patch.end(), more);
    return patch;
}
Transport from120 (uint64_t at) { return playingFrom (0.0, 120.0, rate48, at); }
double keyHz (int key) { return hzOf ((key - 36) * 128); }
bool pitched (const std::vector<float>& x, size_t from, size_t to, double hz, const char* what, int which)
{
    const double found = frequency (x, from, to);
    const bool right = std::fabs (found / hz - 1.0) < 0.012;
    if (! right)
        std::printf ("  %s %d: %.2f Hz, expected %.2f\n", what, which, found, hz);
    return right;
}
float loudest (const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from; i < to && i < x.size(); ++i)
        m = std::max (m, std::fabs (x[i]));
    return m;
}
Hit onId (uint64_t frame, int key, int32_t id, double velocity = 0.6, int16_t channel = 0) { return { frame, CLAP_EVENT_NOTE_ON, key, velocity, id, channel }; }
Hit offId (uint64_t frame, int key, int32_t id, int16_t channel = 0) { return { frame, CLAP_EVENT_NOTE_OFF, key, 0.0, id, channel }; }

// The key map (SPEC 4.3). Mode: Sequence: keys 60 .. 75 play steps 1 .. 16, on to 91 with 32 Steps, and every other key
// plays nothing by itself. Mode: Notes: every key plays its own pitch.
void testSp16Keys()
{
    constexpr uint32_t each = 9000;
    const auto slow = [] (uint64_t) { return Transport { false, 60.0, 0.0 }; };
    for (const int steps : { 16, 32 })
    {
        const auto patch = linePatch ({ { "Steps", steps }, { "Gate", 0.95 } });
        const auto score = sequencerOf (lineSeed, 7, 0, 0, lineOctave, steps);
        std::vector<Hit> hits;
        for (int s = 0; s < steps; ++s)
            hits.push_back (noteOnAt (uint64_t (s) * each, 60 + s)), hits.push_back (noteOffAt (uint64_t (s) * each + 4000, 60 + s));
        const auto played = playHits (patch, hits, uint32_t (steps) * each, slow);
        for (int s = 0; s < steps; ++s)
            CHECK (pitched (played, size_t (s) * each + 400, size_t (s) * each + 8000, hzOf (score.pitchOfStep (s)), "step key", 60 + s));
        std::vector<Hit> others;
        uint64_t at = 0;
        for (int key = 0; key < 128; ++key)
            if (key < 60 || key >= 60 + steps)
                others.push_back (noteOnAt (at, key)), others.push_back (noteOffAt (at + 256, key)), at += 512;
        CHECK (loudest (playHits (patch, others, uint32_t (at), slow), 0, at) == 0.0f);
    }
    std::vector<Hit> hits;
    constexpr int low = 24, high = 108;
    for (int key = low; key < high; ++key)
        hits.push_back (noteOnAt (uint64_t (key - low) * each, key)), hits.push_back (noteOffAt (uint64_t (key - low) * each + 8000, key));
    const auto played = playHits (linePatch ({ { "Mode", 1 } }), hits, (high - low) * each, slow);
    for (int key = low; key < high; ++key)
        CHECK (pitched (played, size_t (key - low) * each + 400, size_t (key - low) * each + 7800, keyHz (key), "Notes mode key", key));
}

// Mode: Sequence: a key outside the step pads transposes the pattern while it is held, and leaves nothing behind.
// Before 0.9.33 the last one stayed, so one stray note moved the pattern until another came or the plug-in was loaded again.
void testSp16TransposeKey()
{
    constexpr uint32_t step = 6000, frames = 34 * step;
    for (const auto& patch : { linePatch(), linePatch ({ { "Scale", 6 }, { "Transpose", 5 }, { "Root", 2 } }) })
    {
        const auto plain = playHits (patch, {}, frames, from120);
        CHECK (loudest (plain, 0, frames) > 0.05f);
        const Hit on { 100, CLAP_EVENT_NOTE_ON, 79, 0.6, 5, 1 };
        // A key let go before the next step starts was never heard, however it is let go.
        const Hit ends[] {
            { 3000, CLAP_EVENT_NOTE_OFF, 79, 0.0, 5, 1 },
            { 3000, CLAP_EVENT_NOTE_OFF, 79, 0.0, -1, 1 },
            { 3000, CLAP_EVENT_NOTE_OFF, -1, 0.0, 5, -1, -1 },
            { 3000, CLAP_EVENT_NOTE_OFF, -1, 0.0, -1, -1, -1 },
            { 3000, CLAP_EVENT_NOTE_CHOKE, 79, 0.0, 5, 1 },
            { 3000, CLAP_EVENT_NOTE_CHOKE, -1, 0.0, -1, 1 },
            midiAt (3000, 0x81, 79, 0),
            midiAt (3000, 0x91, 79, 0),
            midiAt (3000, 0xb1, 123, 0),
            { step, CLAP_EVENT_NOTE_OFF, 79, 0.0, 5, 1 }, // on the step's own frame: events come first
        };
        for (const auto& end : ends)
            CHECK (playHits (patch, { on, end }, frames, from120) == plain);
        // What stops everything stops the transposition too.
        for (const Hit& stop : { chokeAt (3000, -1), midiAt (3000, 0xb0, 120, 0) })
            CHECK (playHits (patch, { on, stop }, frames, from120) == playHits (patch, { stop }, frames, from120));
        // The off of another note is not its own.
        const auto held = playHits (patch, { on }, frames, from120);
        CHECK (held != plain);
        for (const Hit& other : { offId (3000, 79, 6, 1), offId (3000, 79, 5, 2), offId (3000, 78, 5, 1), midiAt (3000, 0xb2, 123, 0) })
            CHECK (playHits (patch, { on, other }, frames, from120) == held);
        // The newest key held counts; let go, the one before it counts again.
        const Hit second { 200, CLAP_EVENT_NOTE_ON, 53, 0.6, 7, 1 };
        CHECK (playHits (patch, { on, second, offId (300, 53, 7, 1) }, frames, from120) == held);
        CHECK (playHits (patch, { on, second, offId (300, 79, 5, 1) }, frames, from120) == playHits (patch, { second }, frames, from120));
        // The same key twice under two ids: held until both are let go.
        CHECK (playHits (patch, { on, onId (200, 79, 8, 0.6, 1), offId (300, 79, 5, 1) }, frames, from120) == held);
        CHECK (playHits (patch, { on, onId (200, 79, 8, 0.6, 1), offId (300, 79, 5, 1), offId (400, 79, 8, 1) }, frames, from120) == plain);
        // A Mode switch and a reset leave no key behind.
        auto switched = [&] (bool key) {
            Instance a;
            a.setup (patch);
            std::vector<float> l, r;
            a.render (frames, 100, l, r, from120, [&] (uint64_t at, uint32_t, Events& e) {
                if (key && at == 100) e.note (0, CLAP_EVENT_NOTE_ON, 79, 0.6);
                if (at == 1000) a.set (e, "Mode", 1);
                if (at == 2000) a.set (e, "Mode", 0);
            });
            return l;
        };
        CHECK (switched (true) == switched (false));
        auto restarted = [&] (bool key) {
            Instance a;
            a.setup (patch);
            std::vector<float> l, r;
            a.render (4000, 100, l, r, from120, [&] (uint64_t at, uint32_t, Events& e) {
                if (key && at == 100) e.note (0, CLAP_EVENT_NOTE_ON, 79, 0.6);
            });
            a.plugin->reset (a.plugin);
            a.render (frames, 100, l, r, from120);
            return l;
        };
        CHECK (restarted (true) == restarted (false));
    }
    // Held from before the first step, 48 is the pattern an octave down, slides and all.
    CHECK (playHits (linePatch(), { noteOnAt (0, 48) }, frames, from120) == playHits (linePatch ({ { "Octave", lineOctave - 1 } }), {}, frames, from120));
    // Held over steps 5 .. 12 of each pass, it moves just those by its distance from 60. In Semitone that is exact.
    for (const int key : { 55, 48, 79 })
    {
        const auto played = playHits (linePatch(), { noteOnAt (4 * step, key), noteOffAt (12 * step, key) }, 24 * step, from120);
        auto score = sequencerOf (lineSeed, 7, 0, 0, lineOctave, 16);
        int moved = 0, still = 0;
        for (int clock = 0; clock < 24; ++clock)
        {
            const int before = score.currentStep();
            score.clock();
            const bool own = score.opened && ! score.slid (before);
            if (score.opened) score.halfStepPassed();
            if (! own) continue;
            const bool up = clock >= 4 && clock < 12;
            CHECK (pitched (played, size_t (clock) * step + 200, size_t (clock) * step + 2900,
                            hzOf (score.slideEnd + (up ? (key - 60) * 128 : 0)), "clock", clock));
            ++(up ? moved : still);
        }
        CHECK (moved >= 3 && still >= 6);
    }
    // With a scale that rounds, the Transpose knob's own rounding is as if no key had been played.
    for (int scale = 0; scale < slink::scaleCount; scale += 7)
        for (int knob = -24; knob <= 24; knob += 5)
            for (const int key : { 43, 59, 61, 76 })
            {
                auto never = sequencerOf (lineSeed, 7, scale, 0, 0, 16, knob), once = never;
                once.holdTranspose ((key - 60) * 128);
                once.holdTranspose (0);
                bool same = true;
                for (const int next : { knob, knob + 1, knob - 1 })
                {
                    never.setTransposeInput (next * 128);
                    once.setTransposeInput (next * 128);
                    for (int s = 0; s < 16; ++s)
                        same &= never.pitchOfStep (s) == once.pitchOfStep (s);
                }
                CHECK (same);
            }
}

// Mode: Notes, driven as a host's sequencer drives it: what is sent is what sounds.
void testSp16NoteStreams()
{
    constexpr uint32_t step = 6000;
    const auto patch = linePatch ({ { "Mode", 1 }, { "Slide Time", 1.0 } });
    // Notes that meet (the off on the next one's frame, before it): each strikes at its own pitch, with no slide.
    const int line[] { 48, 60, 55, 55, 72, 43, 52, 64, 36, 67 };
    for (const bool ids : { false, true })
    {
        std::vector<Hit> hits;
        int n = 0;
        for (const int key : line)
        {
            hits.push_back (onId (uint64_t (n) * step, key, ids ? 100 + n : -1));
            hits.push_back (offId (uint64_t (n + 1) * step, key, ids ? 100 + n : -1));
            ++n;
        }
        std::stable_sort (hits.begin(), hits.end(), [] (const Hit& a, const Hit& b) {
            return a.frame != b.frame ? a.frame < b.frame : a.type == CLAP_EVENT_NOTE_OFF && b.type == CLAP_EVENT_NOTE_ON;
        });
        const auto played = playHits (patch, hits, uint32_t (n + 1) * step, from120);
        for (int i = 0; i < n; ++i)
            CHECK (pitched (played, size_t (i) * step + 100, size_t (i + 1) * step - 100, keyHz (line[i]), "line note", i));
        CHECK (loudest (played, size_t (n) * step + 3000, played.size()) < 1e-4f);
    }
    // An arpeggio of half-length notes over three octaves, each under an id of its own.
    {
        const int chord[] { 48, 52, 55, 59 };
        std::vector<Hit> hits;
        for (int i = 0; i < 16; ++i)
        {
            const int key = chord[(i * 3) % 4] + 12 * (i % 3);
            hits.push_back (onId (uint64_t (i) * step, key, i)), hits.push_back (offId (uint64_t (i) * step + step / 2, key, i));
        }
        const auto played = playHits (patch, hits, 16 * step, from120);
        for (int i = 0; i < 16; ++i)
        {
            CHECK (pitched (played, size_t (i) * step + 100, size_t (i) * step + 2900, keyHz (chord[(i * 3) % 4] + 12 * (i % 3)), "arpeggio note", i));
            CHECK (loudest (played, size_t (i) * step + 5000, size_t (i + 1) * step) < 1e-3f);
        }
    }
    // A chord on one frame: one voice, struck once at the last note's pitch, without a slide from the others. Before
    // 0.9.33 it was heard as a glide up through the chord.
    for (const auto& chord : { std::vector<int> { 48, 52, 55 }, std::vector<int> { 67, 48 }, std::vector<int> { 60, 48, 72, 55 } })
    {
        std::vector<Hit> hits, last { onId (0, chord.back(), 40), offId (step, chord.back(), 40) };
        for (size_t i = 0; i < chord.size(); ++i)
            hits.push_back (onId (0, chord[i], int32_t (50 + i)));
        for (size_t i = 0; i < chord.size(); ++i)
            hits.push_back (offId (step, chord[i], int32_t (50 + i)));
        const auto played = playHits (patch, hits, 2 * step, from120), alone = playHits (patch, last, 2 * step, from120);
        CHECK (std::equal (played.begin(), played.begin() + step, alone.begin()));
        CHECK (pitched (played, 100, step - 100, keyHz (chord.back()), "chord of", int (chord.size())));
        CHECK (loudest (played, step + 3000, 2 * step) < 1e-4f);
        // A key played later, over the chord, slides as ever.
        hits.insert (hits.begin() + long (chord.size()), onId (3000, 41, 60));
        const auto over = playHits (patch, hits, 2 * step, from120);
        CHECK (std::fabs (frequency (over, 3000, 3700) / keyHz (41) - 1.0) > 0.012);
    }
    // The same key again under a new id while the first is held (SPEC 4.4): it strikes, and each ends with its own off.
    for (const int other : { -1, 43 })
    {
        std::vector<Hit> hits { onId (0, 48, 1) }, struck { onId (0, 48, 1) };
        if (other >= 0)
            hits.push_back (onId (2000, other, 9)), struck.push_back (onId (2000, other, 9)), struck.push_back (offId (step, other, 9));
        struck.push_back (offId (step, 48, 1));
        for (auto* list : { &hits, &struck })
            list->push_back (onId (step, 48, 2));
        hits.push_back (offId (step + 1500, 48, 1));
        const auto played = playHits (patch, hits, 3 * step, from120), expected = playHits (patch, struck, 3 * step, from120);
        CHECK (played == expected);
        hits.push_back (offId (2 * step, 48, 2));
        const auto ended = playHits (patch, hits, 3 * step, from120);
        CHECK (pitched (ended, step + 100, 2 * step - 100, keyHz (48), "repeat over", other));
        if (other < 0)
            CHECK (loudest (ended, 2 * step + 3000, 3 * step) < 1e-4f);
    }
}

// What a host's own pattern generator sends lands on step pads and transposing keys alike. The pattern is itself again
// after the last off, and a pattern that Mutate changes at every bar goes on doing so with keys played over it.
void testSp16GeneratedNotes()
{
    constexpr uint32_t step = 6000;
    uint32_t random = 12345;
    std::vector<Hit> hits;
    for (int i = 0; i < 32; ++i)
    {
        random = random * 1664525u + 1013904223u;
        const int key = 40 + int ((random >> 16) % 48);
        const uint32_t length = 1500 + (random >> 24) * 40;
        hits.push_back (onId (uint64_t (i) * step + (i % 3) * 700, key, i));
        hits.push_back (offId (uint64_t (i) * step + (i % 3) * 700 + length, key, i));
    }
    std::stable_sort (hits.begin(), hits.end(), [] (const Hit& a, const Hit& b) { return a.frame < b.frame; });
    const auto played = playHits (linePatch(), hits, 68 * step, from120);
    auto score = sequencerOf (lineSeed, 7, 0, 0, lineOctave, 16);
    int compared = 0;
    for (int clock = 0; clock < 68; ++clock)
    {
        const int before = score.currentStep();
        score.clock();
        const bool own = score.opened && ! score.slid (before);
        if (score.opened) score.halfStepPassed();
        if (clock < 36 || ! own) continue;
        CHECK (pitched (played, size_t (clock) * step + 200, size_t (clock) * step + 2900, hzOf (score.slideEnd), "clock after the notes", clock));
        ++compared;
    }
    CHECK (compared >= 12);

    // Mutate changes part of the line at every bar, and each bar is what the seed it reports makes of the bar before.
    // (A new seed comes partly from where the engine lies in memory, so two instances have no line in common.)
    auto entropyOf = [] (uint16_t seed) {
        uint32_t entropy = 1;
        for (slink::TeensyRandom random; random.randomSeed (entropy), random.between (0, 65535) != seed;)
            ++entropy;
        return entropy;
    };
    std::vector<Hit> letGo; // over the last step of each bar
    for (int bar = 0; bar < 4; ++bar)
        letGo.push_back (onId (uint64_t (bar) * 16 * step + 15 * step + 100, 79, bar)), letGo.push_back (offId (uint64_t (bar + 1) * 16 * step, 79, bar));
    const struct { std::vector<Hit> keys; int moved; } lines[] { { {}, 0 }, { letGo, 0 }, { { onId (0, 48, 1) }, -12 } };
    for (const auto& line : lines)
    {
        std::vector<float> changing;
        std::vector<uint16_t> seeds;
        for (int go = 0; go < 4 && seeds.size() != 4; ++go) // once in 16,000 or so a bar draws the seed it has, and reports none
        {
            OutEvents out;
            changing = playHits (linePatch ({ { "Seed Mode", 0 }, { "Reset", 1 }, { "Mutate", 0.4 } }), line.keys, 64 * step, from120, 128, &out);
            seeds.clear();
            for (const auto& [id, value] : out.values)
                if (id == slink::ParamId::seed)
                    seeds.push_back ((uint16_t) value);
        }
        CHECK (seeds.size() == 4);
        if (seeds.size() != 4) continue;
        auto bars = sequencerOf (lineSeed, 7, 0, 0, lineOctave, 16);
        bars.setLocked (false);
        int heard = 0;
        for (int clock = 0; clock < 64; ++clock)
        {
            if (clock % 16 == 0) bars.reset (entropyOf (seeds[size_t (clock / 16)]), 0.4f);
            const int before = bars.currentStep();
            bars.clock();
            const bool own = bars.opened && ! bars.slid (before);
            if (bars.opened) bars.halfStepPassed();
            if (clock % 16 == 0 || clock % 16 == 15 || ! own) continue; // the key's own step, and one the bar before may slide into
            CHECK (pitched (changing, size_t (clock) * step + 200, size_t (clock) * step + 2900, hzOf (bars.slideEnd + line.moved * 128), "mutated clock", clock));
            ++heard;
        }
        CHECK (heard >= 12);
    }
}

// The host's own steps on the pattern's clocks: each rounds down to a frame, so half of them come a frame before the clock.
// The pattern's step is the one heard, rests and slides too. A step key between two clocks still plays.
void testSp16StepsOnClocks()
{
    const auto at44 = [] (uint64_t at) { return playingFrom (0.0, 120.0, 44100.0, at); };
    for (const int density : { 0, 7 })
    {
        auto play = [&] (double late) {
            Instance a (44100);
            a.setup (linePatch ({ { "Density", density } }));
            std::vector<float> l, r;
            a.render (33 * 5512, 64, l, r, at44, [&] (uint64_t at, uint32_t n, Events& e) {
                for (int s = 0; late >= 0.0 && s < 32; ++s)
                    if (const auto f = uint64_t ((s + late) * 5512.5); f >= at && f < at + n)
                        e.note (uint32_t (f - at), CLAP_EVENT_NOTE_ON, 63, 0.6, s);
            });
            return l;
        };
        CHECK (play (0.0) == play (-1.0));
        CHECK (play (0.5) != play (-1.0));
    }
}

// A host's pitch wheel as a CLAP note expression (SPEC 4.8): the MIDI one's sound, in either mode.
void testSp16HostBend()
{
    for (const int mode : { 0, 1 })
    {
        enum { none, midi, clap, one };
        auto play = [&] (int how) {
            Instance a;
            a.setup (linePatch ({ { "Mode", mode } }));
            std::vector<float> l, r;
            a.render (40000, 100, l, r, from120, [&] (uint64_t at, uint32_t, Events& e) {
                if (at == 0 && mode == 1) e.note (0, CLAP_EVENT_NOTE_ON, 48, 0.6);
                if (at != 3000 && at != 20000) return;
                const int down = at == 3000 ? 4096 : 0; // a semitone down, then straight again
                if (how == midi) e.midiMessage (0, 0xe0, (8192 - down) & 127, uint8_t ((8192 - down) >> 7));
                if (how == clap) e.tuning (0, -down / 4096.0), e.tuning (0, NAN);
                if (how == one) e.tuning (0, -down / 4096.0, 55); // another key's own
            });
            return l;
        };
        CHECK (play (clap) == play (midi) && play (clap) != play (none));
        CHECK (play (one) == play (none));
    }
}

// org.sixteen.transpose/1 (SPEC 4.10).
void testSp16HostTranspose()
{
    constexpr uint32_t step = 6000, frames = 18 * step;
    using Moves = std::vector<std::pair<uint64_t, int32_t>>;
    // The value is set between blocks of 100 frames, before the first block it applies to, as a host does.
    auto play = [&] (const Patch& patch, const std::vector<Hit>& hits, const Moves& moves, std::vector<uint8_t>* saved = nullptr, OutEvents* out = nullptr) {
        Instance a;
        const auto* transpose = static_cast<const sixteen_plugin_transpose_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_TRANSPOSE));
        CHECK (transpose != nullptr && transpose->version == SIXTEEN_TRANSPOSE_VERSION && transpose->set_transpose != nullptr
               && transpose->struct_size >= sizeof (sixteen_plugin_transpose_t));
        a.setup (patch);
        std::vector<float> l, r;
        a.render (frames, 100, l, r, from120, [&] (uint64_t at, uint32_t n, Events& e) {
            for (const auto& [frame, semitones] : moves)
                if (transpose && frame == at)
                    transpose->set_transpose (a.plugin, semitones);
            for (const auto& h : hits)
                if (h.frame >= at && h.frame < at + n)
                    e.note (uint32_t (h.frame - at), h.type, int16_t (h.key), h.velocity, h.id, h.channel);
        }, out);
        if (saved)
            *saved = writeState (a);
        return l;
    };
    const auto sequence = linePatch(), notes = linePatch ({ { "Mode", 1 }, { "Slide Time", 0.7 } });
    const std::vector<Hit> line { onId (0, 48, 1), offId (step, 48, 1), onId (step, 55, 2), onId (step + 3000, 60, 3), offId (2 * step, 60, 3),
                                  offId (3 * step, 55, 2) };
    auto up = [] (std::vector<Hit> hits, int by) { for (auto& h : hits) h.key += by; return hits; };
    // 0 is not there at all, set or set back.
    std::vector<uint8_t> plainState, movedState;
    OutEvents plainOut, movedOut;
    const auto plain = play (sequence, {}, {}, &plainState, &plainOut);
    CHECK (play (sequence, {}, { { 0, 0 } }) == plain);
    CHECK (play (sequence, {}, { { 100, 9 }, { 300, 0 } }) == plain);
    CHECK (play (notes, line, { { 0, 0 } }) == play (notes, line, {}));
    // Notes: the key plus the value; the off names the key.
    for (const int by : { 12, -5, 1 })
        CHECK (play (notes, line, { { 0, by } }) == play (notes, up (line, by), {}));
    // A note already sounding keeps its pitch, ends with its own off, and is gone back to at the pitch it had.
    CHECK (play (notes, line, { { 300, 7 }, { 5000, 0 } }) == play (notes, line, {}));
    {
        auto moved = line;
        moved[3].key += 7, moved[4].key += 7;
        CHECK (play (notes, line, { { step + 1000, 7 } }) == play (notes, moved, {}));
    }
    // Its own sequence and step pads, both ends of a slide with them, on top of scale and Transpose.
    const auto higher = play (sequence, {}, { { 0, 12 } }, &movedState, &movedOut);
    CHECK (higher == play (linePatch ({ { "Octave", lineOctave + 1 } }), {}, {}));
    auto score = sequencerOf (lineSeed, 7, 0, 0, lineOctave, 16);
    int compared = 0, slides = 0;
    for (int clock = 0; clock < 18; ++clock)
    {
        const int before = score.currentStep();
        score.clock();
        slides += score.slideStart != score.slideEnd;
        const bool own = score.opened && ! score.slid (before);
        if (score.opened) score.halfStepPassed();
        if (! own) continue;
        CHECK (pitched (higher, size_t (clock) * step + 200, size_t (clock) * step + 2900, hzOf (score.slideEnd + 1536), "transposed clock", clock));
        ++compared;
    }
    CHECK (compared >= 6 && slides >= 2);
    {
        // In a scale without a semitone's freedom the value still moves by semitones: it is the host's, not the scale's.
        const auto dorian = linePatch ({ { "Scale", 6 }, { "Gate", 0.95 } });
        auto pad = sequencerOf (lineSeed, 7, 6, 0, lineOctave, 16);
        Instance a;
        const auto* transpose = static_cast<const sixteen_plugin_transpose_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_TRANSPOSE));
        if (transpose) transpose->set_transpose (a.plugin, 1);
        a.setup (dorian);
        std::vector<float> l, r;
        a.render (16 * 9000, 100, l, r, [] (uint64_t) { return Transport { false, 60.0, 0.0 }; }, [&] (uint64_t at, uint32_t, Events& e) {
            if (at % 9000 == 0) e.note (0, CLAP_EVENT_NOTE_ON, int16_t (60 + at / 9000), 0.6);
        });
        for (int s = 0; s < 16; ++s)
            CHECK (pitched (l, size_t (s) * 9000 + 400, size_t (s) * 9000 + 8000, hzOf (pad.pitchOfStep (s) + 128), "transposed step pad", s));
    }
    // Not saved, not an edit.
    CHECK (movedState == plainState);
    CHECK (movedOut.values == plainOut.values);
    // Any value is allowed.
    for (const int32_t by : { 200, -200, std::numeric_limits<int32_t>::max(), std::numeric_limits<int32_t>::min() })
        for (const auto* patch : { &sequence, &notes })
        {
            const auto far = play (*patch, line, { { 0, by } });
            CHECK (std::all_of (far.begin(), far.end(), [] (float v) { return std::isfinite (v) && std::fabs (v) <= 2.0f; }));
        }
}

// The controls the page shows as asleep in Mode: Notes make no difference to a note, and Mutate none to a locked seed.
void testSp16DormantControls()
{
    const std::vector<Hit> line { noteOnAt (0, 48), noteOffAt (4000, 48), noteOnAt (6000, 55, 1.0), noteOnAt (9000, 43), noteOffAt (12000, 43),
                                  noteOffAt (15000, 55) };
    const auto notes = linePatch ({ { "Mode", 1 }, { "Pitch LFO Amount", 0.3 }, { "Seed Mode", 0 } });
    auto turned = [&] (const Patch& patch, const char* name, double to) {
        Instance a;
        a.setup (patch);
        std::vector<float> l, r;
        a.render (30000, 100, l, r, from120, [&] (uint64_t at, uint32_t n, Events& e) {
            if (name && at == 1000) a.set (e, name, to);
            if (at == 0) return;
            for (const auto& h : line)
                if (h.frame + 100 >= at && h.frame + 100 < at + n)
                    e.note (uint32_t (h.frame + 100 - at), h.type, int16_t (h.key), h.velocity);
        });
        return l;
    };
    const auto played = turned (notes, nullptr, 0);
    CHECK (loudest (played, 0, played.size()) > 0.05f);
    for (const auto& [name, to] : std::initializer_list<std::pair<const char*, double>> {
             { "Seed Mode", 1 }, { "Seed", 77 }, { "Regen", 1 }, { "Seed Back", 1 }, { "Mutate", 1.0 }, { "Density", -7 }, { "Scale", 9 }, { "Root", 5 },
             { "Octave", 3 }, { "Steps", 5 }, { "Transpose", 11 }, { "Gate", 0.95 }, { "Swing", 0.7 }, { "Clock Div", 1 }, { "Reset", 2 }, { "Slide", 1 } })
        CHECK (turned (notes, name, to) == played);
    CHECK (turned (notes, "Slide Time", 0.0) != played); // it glides the keys too
    const auto locked = linePatch();
    CHECK (turned (locked, "Mutate", 1.0) == turned (locked, nullptr, 0));
}

// The SP-16 page open, with what it painted.
struct OpenPanel
{
    Instance& a;
    const sixteen_plugin_screen_t* ui = nullptr;
    std::vector<uint32_t> pixels;
    uint16_t width = 0, height = 0;
    uint32_t now = 1000, count = 0;
    sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY] {};
    explicit OpenPanel (Instance& instance) : a (instance)
    {
        ui = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
        CHECK (ui != nullptr && ui->preferred_size (a.plugin, &width, &height));
        pixels.resize (size_t (width) * height);
        ui->on_open (a.plugin, width, height);
        paint (true);
    }
    ~OpenPanel() { ui->on_close (a.plugin); }
    // Paints, and checks that whatever changed was reported.
    void paint (bool full = false)
    {
        sixteen_screen_surface_t surface {};
        surface.struct_size = sizeof (surface), surface.version = SIXTEEN_SCREEN_VERSION;
        surface.pixels = pixels.data(), surface.width = width, surface.height = height, surface.stride = width, surface.now_ms = now;
        const auto before = pixels;
        count = ui->render (a.plugin, &surface, full, rects, SIXTEEN_SCREEN_MAX_DIRTY);
        bool covered = true;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                if (before[size_t (y) * width + x] != pixels[size_t (y) * width + x])
                    covered &= std::any_of (rects, rects + count, [&] (const auto& r) { return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height; });
        CHECK (covered);
    }
    bool tap (int x, int y)
    {
        const bool used = ui->touch (a.plugin, SIXTEEN_TOUCH_DOWN, x, y);
        ui->touch (a.plugin, SIXTEEN_TOUCH_UP, x, y);
        return used;
    }
    std::vector<uint32_t> area (int left, int top, int right, int bottom) const
    {
        std::vector<uint32_t> out;
        for (int y = top; y < bottom; ++y)
            out.insert (out.end(), pixels.begin() + y * width + left, pixels.begin() + y * width + right);
        return out;
    }
    bool save (const std::string& to) const { return writePng (to.c_str(), pixels.data(), width, height, width, 1); }
};
double brightness (const std::vector<uint32_t>& pixels)
{
    double sum = 0;
    for (const auto p : pixels) sum += ((p >> 16) & 255) + ((p >> 8) & 255) + (p & 255);
    return sum / double (pixels.size());
}

// Sequence | Notes stands on every page, in both layouts: which one plays is in sight, and one tap changes it.
void testSp16PlayMode (const std::string& folder)
{
    Instance a (44100);
    CHECK (a.loadPreset ("acid-line"));
    a.setup ({ { "Seed Mode", 1 }, { "Mode", 0 } });
    OpenPanel panel (a);
    auto drain = [&] { Events none; OutEvents out; a.params->flush (a.plugin, &none.in, &out.out); return out; };
    drain();
    const auto sequenceKey = [&] { return panel.area (175, 249, 234, 282); };
    const auto notesKey = [&] { return panel.area (236, 249, 295, 282); };
    const auto seedPlate = [&] { return panel.area (12, 54, 172, 94); };
    for (const bool compact : { false, true })
    {
        if (compact) CHECK (panel.tap (746, 20));
        for (int page = 0; page < 6; ++page)
        {
            CHECK (panel.tap (339 + page * 79, 264));
            panel.paint();
            const auto sequence = sequenceKey(), notes = notesKey(), scaleKey = panel.area (6, 249, 121, 282);
            const auto header = panel.area (0, 0, 780, compact ? 34 : 100), whole = panel.pixels;
            CHECK (brightness (sequence) > brightness (notes));
            a.plugin->on_main_thread (a.plugin);
            const int told = remoteChangedCount;
            CHECK (panel.tap (page % 2 ? 294 : 237, page % 3 ? 284 : 248));
            CHECK (a.value ("Mode") == 1);
            const auto edit = drain().stream;
            a.plugin->on_main_thread (a.plugin);
            CHECK (remoteChangedCount == told + 1); // the encoders follow what the mode leaves in use
            CHECK (edit.size() == 3 && edit[0].type == CLAP_EVENT_PARAM_GESTURE_BEGIN && edit[1].id == a.id ("Mode") && edit[1].value == 1
                   && edit[2].type == CLAP_EVENT_PARAM_GESTURE_END);
            panel.paint();
            CHECK (brightness (sequenceKey()) < brightness (notesKey()));
            // The scale and what makes the pattern look asleep.
            CHECK (brightness (panel.area (6, 249, 121, 282)) < .8 * brightness (scaleKey));
            CHECK (panel.area (0, 0, 780, compact ? 34 : 100) != header);
            const auto incremental = panel.pixels;
            panel.paint (true);
            CHECK (panel.pixels == incremental);
            if (page == 4 || page == 2)
                CHECK (panel.save (folder + (compact ? "/compact-notes-" : "/thorn-notes-") + (page == 4 ? "Pattern.png" : "Slide.png")));
            CHECK (panel.tap (294, 264)); // the one that is on already: nothing to undo
            CHECK (a.value ("Mode") == 1 && drain().stream.empty());
            CHECK (panel.tap (page % 2 ? 175 : 234, 265));
            CHECK (a.value ("Mode") == 0 && drain().stream.size() == 3);
            panel.paint();
            CHECK (panel.pixels == whole);
        }
    }
    CHECK (panel.tap (760, 16));
    panel.paint();
    // The lightning keeps its left end, and a tap on it is no switch.
    CHECK (! panel.tap (150, 265) && a.value ("Mode") == 0);
    // Mode from the host.
    CHECK (panel.tap (339 + 4 * 79, 264));
    panel.paint();
    const auto plate = seedPlate();
    a.setup ({ { "Mode", 1 } });
    panel.paint();
    CHECK (brightness (seedPlate()) < .8 * brightness (plate));
    CHECK (brightness (sequenceKey()) < brightness (notesKey()));
    a.setup ({ { "Mode", 0 } });
    panel.paint();
    CHECK (seedPlate() == plate);
}

// A key the host sends in Mode: Sequence says at the switch what it did there: the step it played, or how far it
// transposes. It is gone after a moment.
void testSp16KeyCue (const std::string& folder)
{
    Instance a (44100);
    a.setup ({ { "Seed Mode", 1 }, { "Mode", 0 } });
    OpenPanel panel (a);
    std::vector<float> l, r;
    auto send = [&] (int key, bool on = true, bool midi = false) {
        a.render (64, 64, l, r, stoppedTransport, [&] (uint64_t, uint32_t, Events& e) {
            if (midi) e.midiMessage (0, on ? 0x90 : 0x80, uint8_t (key), on ? 90 : 0);
            else e.note (0, on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF, int16_t (key), 0.6);
        });
    };
    const auto lit = [&] { return panel.area (175, 249, 234, 282); };
    const auto rest = [&] { return panel.area (236, 249, 295, 282); };
    const auto plain = lit(), other = rest();
    std::vector<std::vector<uint32_t>> cues;
    for (const int key : { 64, 75, 67, 48 })
    {
        // A key held over 60 .. 75 is a step; 48 transposes by -12.
        const int before = redraw16Requests;
        send (key, true, key == 67);
        CHECK (redraw16Requests == before + 1);
        panel.paint();
        cues.push_back (lit());
        CHECK (lit() != plain && rest() == other);
        const auto incremental = panel.pixels;
        panel.paint (true);
        CHECK (panel.pixels == incremental);
        if (key == 48 || key == 64)
            CHECK (panel.save (folder + (key == 48 ? "/thorn-key-transposes.png" : "/thorn-key-step.png")));
        send (key, false, key == 67);
        panel.now += 1400;
        panel.paint();
        CHECK (lit() == cues.back());
        panel.now += 200;
        panel.paint();
        CHECK (lit() == plain);
    }
    for (size_t i = 0; i < cues.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            CHECK (cues[i] != cues[j]);
    // In Mode: Notes a key plays itself, which needs no word.
    a.setup ({ { "Mode", 1 } });
    panel.paint();
    const auto notes = panel.area (175, 249, 295, 282);
    send (48);
    panel.paint();
    CHECK (panel.area (175, 249, 295, 282) == notes);
    send (48, false);
    a.setup ({ { "Mode", 0 } });
    panel.paint();
    CHECK (lit() == plain);
}

// The Pattern page says why the pattern, or the control in hand, is not heard.
void testSp16PatternNotice (const std::string& folder)
{
    Instance a (44100);
    CHECK (a.loadPreset ("acid-line"));
    a.setup ({ { "Seed Mode", 1 }, { "Mode", 0 }, { "Mutate", 0 }, { "Steps", 32 } });
    OpenPanel panel (a);
    for (const bool compact : { false, true })
    {
        const auto rail = [&] { return panel.area (0, compact ? 40 : 100, 780, 247); };
        if (compact) CHECK (panel.tap (746, 20));
        panel.paint();
        const auto plain = panel.pixels;
        a.setup ({ { "Mode", 1 } });
        panel.paint();
        const auto notes = panel.pixels;
        // Incremental and full frames agree while the notice stands over a moving selection.
        for (const int turn : { 1, 1, 14, 1, -17 })
        {
            CHECK (panel.ui->selector_turn (a.plugin, turn));
            panel.paint();
            const auto incremental = panel.pixels;
            panel.paint (true);
            CHECK (panel.pixels == incremental);
        }
        CHECK (panel.pixels == notes);
        a.setup ({ { "Mode", 0 } });
        panel.paint();
        CHECK (panel.pixels == plain);
        // EDIT puts Seed Mode, Seed, Mutate and Density on the encoders. Mutate does nothing to a locked seed.
        CHECK (panel.tap (compact ? 715 : 746, compact ? 16 : 90));
        panel.paint();
        const auto edit = rail();
        a.setup ({ { "Mutate", 0.4 } });
        panel.paint();
        CHECK (rail() != edit);
        CHECK (panel.save (folder + (compact ? "/compact-seed-locked.png" : "/thorn-seed-locked.png")));
        a.setup ({ { "Seed Mode", 0 } });
        panel.paint();
        CHECK (rail() == edit);
        a.setup ({ { "Seed Mode", 1 } });
        panel.paint();
        CHECK (rail() != edit);
        CHECK (panel.tap (compact ? 715 : 746, compact ? 16 : 90)); // not in hand any more
        panel.paint();
        a.setup ({ { "Mutate", 0 } });
        panel.paint();
        CHECK (panel.pixels == plain);
    }
}

// Every tab tapped is suggested to the host, the one already shown too (SPEC 6.2): its own page may have moved since.
void testSp16SuggestsTappedPage()
{
    Instance a (44100);
    OpenPanel panel (a);
    for (const int page : { 0, 0, 3, 3, 3, 4, 4, 5 })
    {
        suggestedPages.clear();
        CHECK (panel.tap (339 + page * 79, 264));
        CHECK (suggestedPages == std::vector<clap_id> { clap_id (page) });
    }
    suggestedPages.clear();
    CHECK (panel.tap (265, 265)); // no tab
    CHECK (suggestedPages.empty());
}

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf (stderr, "usage: host Slink.clap OUT_FOLDER\n");
        return 2;
    }
    void* library = dlopen (argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr)
    {
        std::printf ("FAIL dlopen: %s\n", dlerror());
        return 1;
    }
    entry = static_cast<const clap_plugin_entry*> (dlsym (library, "clap_entry"));
    if (entry == nullptr || ! entry->init (argv[1]))
    {
        std::printf ("FAIL no clap_entry\n");
        return 1;
    }
    factory = static_cast<const clap_plugin_factory*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
    testStepBankPublication();
    if (argc == 4 && std::strcmp(argv[3], "--sp16") == 0)
    {
        expectedPluginId = "com.hdslave.slink";
        freescreenHost = true;
        testDescription();
        testParameters();
        testState();
        testPresets();
        testSeedOutputRetry();
        testButtonReleaseRetry();
        testNullFlushNoLoop();
        testInactiveButtonRelease();
        testDrivenBass();
        testSp16Panel(argv[2]);
        testSp16CompactArt(argv[2]);
        testSp16PageEditsMarkDirty();
        testSp16V2AndRemoteControls();
        testSp16DeferredGestures();
        testSp16HostValueBeatsPanel();
        testLfoShapes();
        testSp16PlayheadDamage();
        testSp16RecallActions();
        testSp16LocalClockRest();
        testSp16IdleNotifications();
        testSp16ClosedStepControls();
        testSp16StepEditRecall();
        testMutatedEdit (true);
        testEditWhileWaiting();
        testEditBackToSeed (true);
        testPatternSongs (true);
        testSp16StepEventOrder();
        testNoteAddresses();
        testRepeatedNotes();
        testNotes();
        testAccentFrom (true);
        testGateAndMutate();
        testSeedBack();
        testCleanAttackAndShortNotes();
        testSp16Keys();
        testSp16TransposeKey();
        testSp16NoteStreams();
        testSp16GeneratedNotes();
        testSp16StepsOnClocks();
        testSp16HostBend();
        testSp16HostTranspose();
        testSp16DormantControls();
        testSp16PlayMode (argv[2]);
        testSp16KeyCue (argv[2]);
        testSp16PatternNotice (argv[2]);
        testSp16SuggestsTappedPage();
        entry->deinit();
        std::printf("SP-16: %d checks, %d failed\n", checks, failures);
        return failures == 0 ? 0 : 1;
    }
    testDescription();
    testParameters();
    testState();
    testLfoShapes();
    testPresets();
    testTiming();
    testStopRestartJump();
    testLoopsAndClockChanges();
    testPositionJitter();
    testJumpEdges();
    testLfoSync();
    testBlockSizes();
    testSeed();
    testTranspose();
    testVoice();
    testSwing();
    testSeedBack();
    testNotes();
    testAccentFrom (false);
    testGateAndMutate();
    testDriveSlideAccentDecay();
    testDrivenBass();
    testFilters();
    testScreen (argv[2]);
    testMpcStepPage(argv[2]);
    testPageKeys();
    testMutatedEdit (false);
    testEditWhileWaiting();
    testEditBackToSeed (false);
    testPatternSongs (false);
    testSp16StepEditRecall();
    testReviewFixes();
    testRepeatedNotes();
    testNoteAddresses();
    testAccentDecayAcrossSlides();
    testStepPads();
    testWheelAudition();
    testPadMap (argv[1]);
    testPageHints (argv[1]);
#ifndef __arm__
    testWholeSaves();
    testEditDuringSave();
    testEditsAtOnce();
#endif
    testToneLfos();
    testTempoLimits();
    testBendAndWheel();
    testSeedOutputRetry();
    testButtonReleaseRetry();
    testNullFlushNoLoop();
    testInactiveButtonRelease();
    testScreenReportRetry();
    testHostValueBeatsScreenReport();
    testMasterFixes();
    testCleanAttackAndShortNotes();
    testExtremes();
    demos (argv[2]);
    entry->deinit();
    std::printf ("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
