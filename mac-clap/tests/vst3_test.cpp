// The VST3 build against the CLAP build. Both hold the same instrument and editor; the VST3 reaches it through
// clap-wrapper and the patches in cmake/SlinkVST3.cmake.
//
// One performance is played through both formats at block sizes from 1 to 4,000 samples, and every output sample and
// every value the plug-in reports back must match: the sequencer on the host's transport through a stop and a loop
// wrap; dense automation; notes sharing a sample with each other and with parameter and controller points; MIDI
// controllers on two channels, sent as single-precision normalized values. Then states cross between the formats;
// the program list, zero-sample calls and the output flags are checked; and the editor is driven with mouse events
// the way a VST3 host (and, through the shell's debug interface, a CLAP host) delivers them.
//
//   vst3_test <Slink.clap> <Slink.vst3> [sections]
//
// `sections`, a comma-separated list such as 2,8e, runs only those checks (1 2 2b 3 4 4b 5 6 7 8a 8c 8d 8e 8f 8g 8h
// 8i 8j 8k 8l 8m 8n 9 9b 9c 9d and the MIDI checks 10a - 10k).
//
// On macOS both arguments are bundles. On Windows the first is Slink.clap and the second the DLL inside
// Slink.vst3/Contents/x86_64-win (the editor checks are macOS only).

#include <clap/clap.h>
#include <clap/ext/preset-load.h>

#include <pluginterfaces/base/funknown.h>
#include <pluginterfaces/base/ibstream.h>
#include <pluginterfaces/gui/iplugview.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstevents.h>
#include <pluginterfaces/vst/ivsthostapplication.h>
#include <pluginterfaces/vst/ivstmidicontrollers.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
#include <pluginterfaces/vst/ivstprocesscontext.h>
#include <pluginterfaces/vst/ivstunits.h>

#include "console_layout.h"
#include "desktop_wrapper.h"
#include "../src/parameter_value.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <CoreFoundation/CoreFoundation.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

#define CHECK(condition)                                                                   \
    do                                                                                     \
    {                                                                                      \
        if (!(condition))                                                                  \
        {                                                                                  \
            std::fprintf (stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);     \
            std::exit (1);                                                                 \
        }                                                                                  \
    } while (false)

#ifdef __APPLE__
bool testVst3View (IPlugView* view); // tests/vst3_view_macos.mm
bool testVst3AttachUnsized (IPlugView* view);
bool panelOpen (IPlugView* view, int w, int h);
void panelClose (IPlugView* view);
void panelMouse (int kind, float x, float y, int clicks = 1);
bool panelTouch(int phase, int finger, float x, float y);
#endif

namespace
{
constexpr double rate = 48000.0;
constexpr int second = 48000;
constexpr int total = 5 * second;
constexpr int maxBlock = 4096;
constexpr int panelW = 1352, panelH = 708;

// The main thread's own work (the adapter's idle timer): let it run for a moment.
void pumpMainThread (double seconds)
{
#ifdef __APPLE__
    CFRunLoopRunInMode (kCFRunLoopDefaultMode, seconds, false);
#else
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double> (seconds);
    MSG msg;
    while (std::chrono::steady_clock::now() < until)
    {
        while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage (&msg);
            DispatchMessageW (&msg);
        }
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
    }
#endif
}

// --- The performance ---------------------------------------------------------------------------------------------

struct Action
{
    enum Kind { param, noteOn, noteOff, cc, bend } kind;
    int frame = 0;
    std::string name; // a parameter, by the name the plug-in gives it
    double normalized = 0.0;
    int key = 0;
    float velocity = 0.0f;
    int32_t noteId = -1;
    int controller = 0;
    int value = 0;
    int channel = 0;
};

// The host's transport: playing from bar 1 at 126 BPM for two seconds, stopped for one, then playing at 98 BPM in a
// loop from beat 32 that lasts exactly a second, so it wraps at 4 s. Every block size used here divides a second,
// so each block starts inside one segment, and the wrap falls between blocks as a host's does.
struct Place
{
    bool playing, looping;
    double beats, tempo;
    int64_t projectSamples;
};
const double loopStart = 32.0, loopEnd = 32.0 + 98.0 / 60.0;

// A host that tells the bar but not the song position: the plug-in must count the beats from Play itself.
bool barOnly = false;

Place placeAt (int frame)
{
    if (frame < 2 * second)
        return { true, false, frame / rate * 126.0 / 60.0, 126.0, frame };
    if (frame < 3 * second)
        return { false, false, 2.0 * 126.0 / 60.0, 126.0, 2 * second };
    const int into = (frame - 3 * second) % second;
    const int64_t start = int64_t (loopStart * 60.0 / 98.0 * rate);
    return { true, true, loopStart + into / rate * 98.0 / 60.0, 98.0, start + into };
}

std::vector<Action> performance()
{
    std::vector<Action> list;
    std::vector<bool> taken (total, false); // frames already holding a parameter or controller point
    auto point = [&] (int frame, const char* name, double normalized, bool exact = false) {
        while (!exact && taken[size_t (frame)]) ++frame;
        taken[size_t (frame)] = true;
        Action a { Action::param, frame };
        a.name = name;
        a.normalized = normalized;
        list.push_back (a);
    };
    auto controller = [&] (int frame, Action::Kind kind, int number, int value, int channel = 0, bool exact = false) {
        while (!exact && taken[size_t (frame)]) ++frame;
        taken[size_t (frame)] = true;
        Action a { kind, frame };
        a.controller = number;
        a.value = value;
        a.channel = channel;
        list.push_back (a);
    };
    auto note = [&] (int frame, bool on, int key, float velocity, int32_t id) {
        Action a { on ? Action::noteOn : Action::noteOff, frame };
        a.key = key;
        a.velocity = velocity;
        a.noteId = id;
        list.push_back (a);
    };

    // The sequencer plays, its tone automated densely: Cutoff at every 37th sample, others now and then.
    for (int f = 0; f < 70000; f += 37)
        point (f, "Cutoff", 0.35 + 0.3 * std::sin (f * 0.0007));
    for (int f = 11; f < 90000; f += 997)
        point (f, "Resonance", 0.4 + 0.5 * std::fabs (std::sin (f * 0.0001)));
    for (int f = 5; f < 2 * second; f += 4801)
        point (f, "Env Mod", 0.2 + 0.07 * ((f / 4801) % 9));
    point (3001, "Decay", 0.6);
    point (5003, "Pitch LFO Amount", 0.5);
    point (5007, "Cutoff LFO Amt", 0.4);
    // Each shape enters between block boundaries. Exercise matching waves, independent shapes and a changed rate.
    for (int shape = 1; shape <= 4; ++shape)
    {
        point (5011 + shape * 3000, "Pitch LFO Shape", shape / 4.0);
        point (7021 + shape * 3000, "Cutoff LFO Shape", shape / 4.0);
    }
    point (19211, "Pitch LFO Speed", 0.55);
    point (35213, "Pitch LFO Shape", 0.0);
    point (49013, "Cutoff LFO Shape", 0.0);
    point (9001, "Drive", 0.55);
    point (15013, "Accent Decay", 0.7);
    point (20011, "Filter", 1.0 / 2.0);  // Twin Peak
    point (30011, "Regen", 1.0);         // a button: it presses once and reports itself released
    point (40009, "Seed", 4321.0 / 65535.0);
    point (50021, "Density", 9.0 / 14.0);
    point (60013, "Clock Div", 3.0 / 9.0); // 1/8
    point (70001, "Steps", 23.0 / 31.0);   // 24 steps
    point (80021, "Swing", 0.6);
    point (85009, "Filter", 1.0);          // 18 dB
    // Keys while the sequencer plays.
    note (20000, true, 40, 0.6f, 1);
    note (26000, false, 40, 0.0f, 1);
    note (45000, true, 52, 0.9f, 2);
    note (45000, false, 52, 0.0f, 2);

    // Stopped, then Notes on the very sample of a key: the key plays the voice. Then a held key, one slid over it, a
    // re-pressed key arriving as on, on, off on one frame, a note whose on and off share a frame, the wheel on two
    // channels, the bend, All Notes Off, and All Notes Off with a key on one sample (the key plays).
    point (100003, "Mode", 1.0, true);
    note (100003, true, 47, 0.6f, 9);
    note (100400, false, 47, 0.0f, 9);
    note (100500, true, 48, 0.5f, 10);
    note (103000, true, 51, 100.0f / 127.0f, 11);
    note (104000, false, 51, 0.0f, 11);
    note (106000, false, 48, 0.0f, 10);
    note (110000, true, 62, 0.7f, 12);
    note (115000, true, 62, 0.8f, 13);
    note (115000, true, 62, 0.8f, 14);
    note (115000, false, 62, 0.0f, 13);
    note (118000, false, 62, 0.0f, 14);
    note (120000, true, 55, 0.95f, 15);
    note (120000, false, 55, 0.0f, 15);
    note (121000, true, 43, 0.75f, 16);
    for (int f = 121100, v = 0; f < 130000; f += 211, v = (v + 5) % 128)
        controller (f, Action::cc, 1, v, f % 2 ? 15 : 0);
    for (int f = 121150, v = 8192; f < 131000; f += 307, v = (v + 997) % 16384)
        controller (f, Action::bend, 0, v);
    controller (132000, Action::cc, 123, 0);
    controller (133000, Action::cc, 123, 0, 0, true);
    note (133000, true, 50, 0.7f, 19);
    note (133800, false, 50, 0.0f, 19);
    note (134000, true, 45, 0.6f, 17);
    note (139000, false, 45, 0.0f, 17);
    controller (139500, Action::bend, 0, 8192);
    controller (139600, Action::cc, 1, 0);
    controller (139700, Action::cc, 1, 127, 15);
    controller (139800, Action::cc, 1, 0, 15);

    // Playing again in the loop; Sequence again a little later, then a new tone while it plays, the waveform turned
    // on a key's sample, and more automation after the loop wraps.
    note (150000, true, 50, 0.85f, 18);
    note (152000, false, 50, 0.0f, 18);
    point (160001, "Mode", 0.0);
    point (165001, "Waveform", 1.0, true);
    note (165001, true, 41, 0.8f, 20);
    note (166001, false, 41, 0.0f, 20);
    point (170003, "Tuning", 0.5 + 3.0 / 24.0);
    point (175007, "Slide", 1.0);
    point (176011, "Slide Time", 0.8);
    point (180001, "Octave", 4.0 / 6.0);
    point (185003, "Transpose", 41.0 / 72.0);
    for (int f = 192013; f < 230000; f += 53)
        point (f, "Cutoff", 0.45 + 0.25 * std::sin (f * 0.0011));
    point (200009, "Clock Div", 5.0 / 9.0);
    note (210000, true, 44, 0.7f, 21);
    note (214000, false, 44, 0.0f, 21);
    std::stable_sort (list.begin(), list.end(), [] (const Action& a, const Action& b) { return a.frame < b.frame; });
    return list;
}

// What a VST3 host sends for a controller value: normalized in single precision, as Steinberg's own wrapper does.
double ccNormalized (int value) { return double (float (value / 127.0)); }
double bendNormalized (int value) { return double (float (value / 16383.0)); }

// A value the plug-in sent back to its host: a released button, a new seed.
struct Reported
{
    int frame;
    uint32_t id;
    double value;
    bool operator== (const Reported& o) const { return frame == o.frame && id == o.id && value == o.value; }
};

struct Render
{
    std::vector<float> left, right;
    std::vector<Reported> reported;
};

Render blank (int frames)
{
    Render r;
    r.left.assign (size_t (frames), 0.0f);
    r.right.assign (size_t (frames), 0.0f);
    return r;
}

// --- The CLAP host -----------------------------------------------------------------------------------------------

struct ClapParam
{
    clap_id id;
    std::string name;
    double min, max, def;
    uint32_t flags;
    void* cookie;
    bool stepped() const { return (flags & CLAP_PARAM_IS_STEPPED) != 0; }
};

const clap_plugin_entry_t* clapEntry = nullptr;

const void* CLAP_ABI hostExtension (const clap_host_t*, const char*) { return nullptr; }
void CLAP_ABI hostRequest (const clap_host_t*) {}

const clap_host_t clapHost {
    CLAP_VERSION, nullptr, "Slink VST3 test", "hdslave", "", "1", hostExtension, hostRequest, hostRequest, hostRequest,
};

struct ClapEvents
{
    std::vector<std::vector<uint8_t>> storage;
    static uint32_t CLAP_ABI size (const clap_input_events_t* l) { return uint32_t (static_cast<ClapEvents*> (l->ctx)->storage.size()); }
    static const clap_event_header_t* CLAP_ABI get (const clap_input_events_t* l, uint32_t i)
    {
        auto* self = static_cast<ClapEvents*> (l->ctx);
        return i < self->storage.size() ? reinterpret_cast<const clap_event_header_t*> (self->storage[i].data()) : nullptr;
    }
    template <typename T> void add (const T& event)
    {
        std::vector<uint8_t> bytes (sizeof (T));
        std::memcpy (bytes.data(), &event, sizeof (T));
        storage.push_back (std::move (bytes));
    }
};

using EditTrace = std::map<clap_id, std::vector<std::pair<uint16_t, double>>>;

struct ClapOut
{
    std::vector<Reported>* reported = nullptr;
    EditTrace* edits = nullptr;
    int blockStart = 0;
    int begins = 0, ends = 0;
    int capacity = -1;
    int unrecordedSeeds = 0;
    static bool CLAP_ABI push (const clap_output_events_t* l, const clap_event_header_t* e)
    {
        auto* self = static_cast<ClapOut*> (l->ctx);
        if (self->capacity==0) return false;
        if (self->capacity>0) --self->capacity;
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID) return true;
        if (e->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value_t*> (e);
            if (v->param_id==tbmpc::ParamId::seed && (e->flags&CLAP_EVENT_DONT_RECORD))
                ++self->unrecordedSeeds;
            if (self->reported)
                self->reported->push_back ({ self->blockStart + int (e->time), v->param_id, v->value });
            if (self->edits) (*self->edits)[v->param_id].emplace_back (e->type, v->value);
        }
        else if (self->edits && (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || e->type == CLAP_EVENT_PARAM_GESTURE_END))
        {
            const auto* g = reinterpret_cast<const clap_event_param_gesture_t*> (e);
            (*self->edits)[g->param_id].emplace_back (e->type, 0);
        }
        self->begins += e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN;
        self->ends += e->type == CLAP_EVENT_PARAM_GESTURE_END;
        return true;
    }
};

struct ClapSynth
{
    const clap_plugin_t* plugin = nullptr;
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const clap_plugin_preset_load_t* presets = nullptr;
    std::vector<ClapParam> list;

    explicit ClapSynth (const clap_host_t* host = &clapHost)
    {
        const auto* factory = static_cast<const clap_plugin_factory_t*> (clapEntry->get_factory (CLAP_PLUGIN_FACTORY_ID));
        CHECK (factory && factory->get_plugin_count (factory) == 1);
        const auto* descriptor = factory->get_plugin_descriptor (factory, 0);
        plugin = factory->create_plugin (factory, host, descriptor->id);
        CHECK (plugin && plugin->init (plugin));
        params = static_cast<const clap_plugin_params_t*> (plugin->get_extension (plugin, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state_t*> (plugin->get_extension (plugin, CLAP_EXT_STATE));
        presets = static_cast<const clap_plugin_preset_load_t*> (plugin->get_extension (plugin, CLAP_EXT_PRESET_LOAD));
        CHECK (params && state && presets);
        for (uint32_t i = 0; i < params->count (plugin); ++i)
        {
            clap_param_info_t info {};
            CHECK (params->get_info (plugin, i, &info));
            list.push_back ({ info.id, info.name, info.min_value, info.max_value, info.default_value, info.flags, info.cookie });
        }
        CHECK (plugin->activate (plugin, rate, 1, maxBlock) && plugin->start_processing (plugin));
    }
    ~ClapSynth()
    {
        plugin->stop_processing (plugin);
        plugin->deactivate (plugin);
        plugin->destroy (plugin);
    }
    const ClapParam& named (const std::string& name) const
    {
        for (const auto& p : list)
            if (p.name == name) return p;
        std::fprintf (stderr, "no parameter %s\n", name.c_str());
        std::exit (1);
    }
    const ClapParam& byId (clap_id id) const
    {
        for (const auto& p : list)
            if (p.id == id) return p;
        std::fprintf (stderr, "no parameter %u\n", unsigned (id));
        std::exit (1);
    }
};

// What a VST3 host's normalized point stands for, as a CLAP host would send it: the stepped values whole.
double plainOf (const ClapParam& p, double normalized)
{
    const double plain = p.min + normalized * (p.max - p.min);
    return p.stepped() ? std::round (plain) : plain;
}

clap_event_transport_t clapTransport (const Place& place)
{
    clap_event_transport_t transport {};
    transport.header = { sizeof (transport), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
    transport.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_TIME_SIGNATURE | CLAP_TRANSPORT_HAS_SECONDS_TIMELINE
                      | (barOnly ? 0 : CLAP_TRANSPORT_HAS_BEATS_TIMELINE) | (place.playing ? CLAP_TRANSPORT_IS_PLAYING : 0)
                      | (place.looping ? CLAP_TRANSPORT_IS_LOOP_ACTIVE : 0);
    transport.song_pos_beats = barOnly ? 0 : clap_beattime (std::round (place.beats * CLAP_BEATTIME_FACTOR));
    transport.song_pos_seconds = clap_sectime (std::round (place.projectSamples / rate * CLAP_SECTIME_FACTOR));
    transport.tempo = place.tempo;
    transport.tsig_num = 4;
    transport.tsig_denom = 4;
    if (place.looping)
    {
        transport.loop_start_beats = clap_beattime (std::round (loopStart * CLAP_BEATTIME_FACTOR));
        transport.loop_end_beats = clap_beattime (std::round (loopEnd * CLAP_BEATTIME_FACTOR));
    }
    return transport;
}

void processClap (ClapSynth& synth, ClapEvents& events, int start, int frames, const clap_event_transport_t* transport,
                  float* left, float* right, ClapOut* sink)
{
    static std::vector<float> scratchL (maxBlock), scratchR (maxBlock);
    float* channels[2] { left ? left : scratchL.data(), right ? right : scratchR.data() };
    clap_audio_buffer_t output {};
    output.data32 = channels;
    output.channel_count = 2;
    clap_input_events_t in { &events, ClapEvents::size, ClapEvents::get };
    ClapOut local;
    if (!sink) sink = &local;
    sink->blockStart = start;
    clap_output_events_t outEvents { sink, ClapOut::push };
    clap_process_t process {};
    process.steady_time = start;
    process.frames_count = uint32_t (frames);
    process.transport = transport;
    process.audio_outputs = &output;
    process.audio_outputs_count = 1;
    process.in_events = &in;
    process.out_events = &outEvents;
    CHECK (synth.plugin->process (synth.plugin, &process) == CLAP_PROCESS_CONTINUE);
}

void addClapAction (ClapSynth& synth, ClapEvents& events, const Action& a, uint32_t time)
{
    switch (a.kind)
    {
        case Action::noteOn:
        case Action::noteOff:
        {
            clap_event_note_t e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, uint16_t (a.kind == Action::noteOn ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0 };
            e.note_id = a.noteId;
            e.port_index = 0;
            e.channel = int16_t(a.channel);
            e.key = int16_t (a.key);
            e.velocity = double (a.velocity);
            events.add (e);
            break;
        }
        case Action::param:
        {
            const auto& p = synth.named (a.name);
            clap_event_param_value_t e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
            e.param_id = p.id;
            e.cookie = p.cookie;
            e.note_id = -1;
            e.port_index = e.channel = e.key = -1;
            e.value = plainOf (p, a.normalized);
            events.add (e);
            break;
        }
        case Action::cc:
        case Action::bend:
        {
            clap_event_midi_t e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
            e.port_index = 0;
            if (a.kind == Action::cc)
                e.data[0] = uint8_t (0xB0 | a.channel), e.data[1] = uint8_t (a.controller), e.data[2] = uint8_t (a.value);
            else
                e.data[0] = uint8_t (0xE0 | a.channel), e.data[1] = uint8_t (a.value & 0x7F), e.data[2] = uint8_t (a.value >> 7);
            events.add (e);
            break;
        }
    }
}

// As a DAW means them: on one sample, the parameter and controller points come before the notes.
void renderClap (ClapSynth& synth, const std::vector<Action>& actions, int begin, int end, int block, Render& out)
{
    size_t next = 0;
    while (next < actions.size() && actions[next].frame < begin) ++next;
    for (int start = begin; start < end; start += block)
    {
        const int frames = std::min (block, end - start);
        ClapEvents events;
        std::vector<const Action*> notes, points;
        for (; next < actions.size() && actions[next].frame < start + frames; ++next)
            (actions[next].kind == Action::noteOn || actions[next].kind == Action::noteOff ? notes : points).push_back (&actions[next]);
        size_t n = 0, q = 0;
        while (n < notes.size() || q < points.size())
        {
            const Action* a = (q < points.size() && (n == notes.size() || points[q]->frame <= notes[n]->frame)) ? points[q++] : notes[n++];
            addClapAction (synth, events, *a, uint32_t (a->frame - start));
        }
        const auto transport = clapTransport (placeAt (start));
        ClapOut sink;
        sink.reported = &out.reported;
        processClap (synth, events, start, frames, &transport, out.left.data() + start, out.right.data() + start, &sink);
    }
}

std::vector<uint8_t> saveClap (ClapSynth& synth)
{
    struct Sink
    {
        std::vector<uint8_t> bytes;
        static int64_t CLAP_ABI write (const clap_ostream_t* s, const void* data, uint64_t size)
        {
            auto& b = static_cast<Sink*> (s->ctx)->bytes;
            b.insert (b.end(), static_cast<const uint8_t*> (data), static_cast<const uint8_t*> (data) + size);
            return int64_t (size);
        }
    } sink;
    clap_ostream_t stream { &sink, Sink::write };
    CHECK (synth.state->save (synth.plugin, &stream));
    return sink.bytes;
}

bool tryLoadClap (ClapSynth& synth, const std::vector<uint8_t>& bytes)
{
    struct Source
    {
        const std::vector<uint8_t>* bytes;
        size_t at;
        static int64_t CLAP_ABI read (const clap_istream_t* s, void* data, uint64_t size)
        {
            auto* self = static_cast<Source*> (s->ctx);
            const size_t n = std::min<size_t> (size_t (size), self->bytes->size() - self->at);
            std::memcpy (data, self->bytes->data() + self->at, n);
            self->at += n;
            return int64_t (n);
        }
    } source { &bytes, 0 };
    clap_istream_t stream { &source, Source::read };
    return synth.state->load(synth.plugin,&stream);
}

void loadClap (ClapSynth& synth, const std::vector<uint8_t>& bytes)
{
    CHECK(tryLoadClap(synth,bytes));
}

// --- The saved state: the shell's envelope (HDSD) around the instrument's records (TB3P), then the CC map ----------

uint32_t innerSizeOf (const std::vector<uint8_t>& s)
{
    CHECK (s.size() > 12 && std::memcmp (s.data(), "HDSD", 4) == 0);
    uint32_t n;
    std::memcpy (&n, s.data() + 8, 4);
    return n;
}
size_t valueAt (const std::vector<uint8_t>& s, uint32_t id)
{
    CHECK (std::memcmp (s.data() + 12, "TB3P", 4) == 0);
    uint32_t records;
    std::memcpy (&records, s.data() + 20, 4);
    for (uint32_t i = 0; i < records; ++i)
    {
        const size_t at = 24 + size_t (i) * 8;
        uint32_t pid;
        std::memcpy (&pid, s.data() + at, 4);
        if (pid == id) return at + 4;
    }
    CHECK (false);
    return 0;
}
float valueIn (const std::vector<uint8_t>& s, uint32_t id)
{
    float v;
    std::memcpy (&v, s.data() + valueAt (s, id), 4);
    return v;
}
void setValue (std::vector<uint8_t>& s, uint32_t id, float v) { std::memcpy (s.data() + valueAt (s, id), &v, 4); }
uint32_t ccIn (const std::vector<uint8_t>& s, int cc)
{
    uint32_t v;
    std::memcpy (&v, s.data() + 12 + innerSizeOf (s) + size_t (cc) * 4, 4);
    return v;
}
void setCc (std::vector<uint8_t>& s, int cc, uint32_t id) { std::memcpy (s.data() + 12 + innerSizeOf (s) + size_t (cc) * 4, &id, 4); }

// --- The VST3 host -----------------------------------------------------------------------------------------------

template <typename Base>
struct Unknown : Base
{
    const TUID& iid;
    explicit Unknown (const TUID& id) : iid (id) {}
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API queryInterface (const TUID id, void** object) override
    {
        if (std::memcmp (id, iid, sizeof (TUID)) == 0 || std::memcmp (id, FUnknown_iid, sizeof (TUID)) == 0)
        {
            *object = static_cast<Base*> (this);
            return kResultOk;
        }
        *object = nullptr;
        return kNoInterface;
    }
};

struct Host : Unknown<IHostApplication>
{
    Host() : Unknown (IHostApplication_iid) {}
    tresult PLUGIN_API getName (String128 name) override
    {
        const char16_t label[] = u"Slink VST3 test";
        std::copy (std::begin (label), std::end (label), name);
        return kResultOk;
    }
    tresult PLUGIN_API createInstance (TUID, TUID, void** object) override
    {
        *object = nullptr;
        return kNoInterface;
    }
};

// The host's side of the controller: user edits (begin, perform, end), restarts and the project's dirty flag.
struct Handler : IComponentHandler, IComponentHandler2
{
    int restarts = 0, begins = 0, ends = 0, dirty = 0;
    // The host's view of each edit: a begin for an edit already open, an end for none, or a value outside its edit
    // breaks it. And where each end came: the edits the host had been told by then.
    std::set<ParamID> open;
    int nested = 0, stray = 0, outside = 0;
    std::vector<std::pair<ParamID, ParamValue>> edits;
    std::vector<std::pair<ParamID, size_t>> endsAt;
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API queryInterface (const TUID id, void** object) override
    {
        *object = nullptr;
        if (std::memcmp (id, IComponentHandler_iid, sizeof (TUID)) == 0 || std::memcmp (id, FUnknown_iid, sizeof (TUID)) == 0)
            *object = static_cast<IComponentHandler*> (this);
        else if (std::memcmp (id, IComponentHandler2_iid, sizeof (TUID)) == 0)
            *object = static_cast<IComponentHandler2*> (this);
        return *object ? kResultOk : kNoInterface;
    }
    tresult PLUGIN_API beginEdit (ParamID id) override
    {
        ++begins;
        nested += open.insert (id).second ? 0 : 1;
        return kResultOk;
    }
    tresult PLUGIN_API performEdit (ParamID id, ParamValue v) override
    {
        outside += open.count (id) ? 0 : 1;
        edits.emplace_back (id, v);
        return kResultOk;
    }
    tresult PLUGIN_API endEdit (ParamID id) override
    {
        ++ends;
        stray += open.erase (id) ? 0 : 1;
        endsAt.emplace_back (id, edits.size());
        return kResultOk;
    }
    tresult PLUGIN_API restartComponent (int32) override
    {
        ++restarts;
        return kResultOk;
    }
    tresult PLUGIN_API setDirty (TBool state) override
    {
        dirty += state ? 1 : 0;
        return kResultOk;
    }
    tresult PLUGIN_API requestOpenEditor (FIDString) override { return kResultFalse; }
    tresult PLUGIN_API startGroupEdit() override { return kResultOk; }
    tresult PLUGIN_API finishGroupEdit() override { return kResultOk; }
};

struct Queue : Unknown<IParamValueQueue>
{
    ParamID id = 0;
    bool refusePoint = false;
    std::vector<std::pair<int32, ParamValue>> points;
    Queue() : Unknown (IParamValueQueue_iid) {}
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return int32 (points.size()); }
    tresult PLUGIN_API getPoint (int32 i, int32& offset, ParamValue& value) override
    {
        if (i < 0 || i >= getPointCount()) return kResultFalse;
        offset = points[size_t (i)].first;
        value = points[size_t (i)].second;
        return kResultOk;
    }
    tresult PLUGIN_API addPoint (int32 offset, ParamValue value, int32& index) override
    {
        if (refusePoint) return kResultFalse;
        index = int32 (points.size());
        points.emplace_back (offset, value);
        return kResultOk;
    }
};

struct Changes : Unknown<IParameterChanges>
{
    std::vector<Queue> queues;
    ParamID refuseQueueFor = kNoParamId, refusePointFor = kNoParamId;
    size_t used = 0;
    Changes() : Unknown (IParameterChanges_iid) { queues.resize (4096); }
    void clear()
    {
        for (size_t i = 0; i < used; ++i) queues[i].points.clear();
        used = 0;
    }
    Queue& queueFor (ParamID id)
    {
        for (size_t i = 0; i < used; ++i)
            if (queues[i].id == id) return queues[i];
        CHECK (used < queues.size());
        queues[used].id = id;
        return queues[used++];
    }
    void add (ParamID id, int32 offset, ParamValue value)
    {
        int32 index = 0;
        queueFor (id).addPoint (offset, value, index);
    }
    int32 PLUGIN_API getParameterCount() override { return int32 (used); }
    IParamValueQueue* PLUGIN_API getParameterData (int32 i) override { return i >= 0 && size_t (i) < used ? &queues[size_t (i)] : nullptr; }
    IParamValueQueue* PLUGIN_API addParameterData (const ParamID& id, int32& index) override
    {
        if (id == refuseQueueFor) return nullptr;
        auto& q = queueFor (id);
        q.refusePoint = id == refusePointFor;
        index = int32 (&q - queues.data());
        return &q;
    }
};

struct Events : Unknown<IEventList>
{
    std::vector<Event> list;
    Events() : Unknown (IEventList_iid) {}
    int32 PLUGIN_API getEventCount() override { return int32 (list.size()); }
    tresult PLUGIN_API getEvent (int32 i, Event& e) override
    {
        if (i < 0 || i >= getEventCount()) return kResultFalse;
        e = list[size_t (i)];
        return kResultOk;
    }
    tresult PLUGIN_API addEvent (Event& e) override
    {
        list.push_back (e);
        return kResultOk;
    }
};

struct Memory : Unknown<IBStream>
{
    std::vector<uint8_t> bytes;
    int64 at = 0;
    Memory() : Unknown (IBStream_iid) {}
    tresult PLUGIN_API read (void* data, int32 n, int32* done) override
    {
        const int32 k = int32 (std::min<int64> (n, int64 (bytes.size()) - at));
        if (k > 0) std::memcpy (data, bytes.data() + at, size_t (k));
        at += std::max (k, 0);
        if (done) *done = std::max (k, 0);
        return kResultOk;
    }
    tresult PLUGIN_API write (void* data, int32 n, int32* done) override
    {
        if (at + n > int64 (bytes.size())) bytes.resize (size_t (at + n));
        std::memcpy (bytes.data() + at, data, size_t (n));
        at += n;
        if (done) *done = n;
        return kResultOk;
    }
    tresult PLUGIN_API seek (int64 pos, int32 mode, int64* result) override
    {
        at = mode == kIBSeekSet ? pos : mode == kIBSeekCur ? at + pos : int64 (bytes.size()) + pos;
        if (result) *result = at;
        return kResultOk;
    }
    tresult PLUGIN_API tell (int64* pos) override
    {
        *pos = at;
        return kResultOk;
    }
};

IPluginFactory* vstFactory = nullptr;

template <typename T>
T* query (FUnknown* object, const TUID iid)
{
    void* out = nullptr;
    return object->queryInterface (iid, &out) == kResultOk ? static_cast<T*> (out) : nullptr;
}

struct VstSynth
{
    Host host;
    Handler handler;
    IComponent* component = nullptr;
    IAudioProcessor* processor = nullptr;
    IEditController* controller = nullptr;
    IMidiMapping* midi = nullptr;
    std::map<std::string, ParameterInfo> byName;
    Changes changes, outChanges;
    Events events, outEvents;

    explicit VstSynth (bool activate = true)
    {
        PClassInfo info {};
        CHECK (vstFactory->countClasses() == 1 && vstFactory->getClassInfo (0, &info) == kResultOk);
        CHECK (std::strcmp (info.category, kVstAudioEffectClass) == 0);
        CHECK (vstFactory->createInstance (info.cid, IComponent_iid, reinterpret_cast<void**> (&component)) == kResultOk && component);
        CHECK (component->initialize (&host) == kResultOk);
        processor = query<IAudioProcessor> (component, IAudioProcessor_iid);
        controller = query<IEditController> (component, IEditController_iid);
        midi = query<IMidiMapping> (component, IMidiMapping_iid);
        CHECK (processor && controller && midi);
        CHECK (controller->setComponentHandler (&handler) == kResultOk);
        for (int32 i = 0; i < controller->getParameterCount(); ++i)
        {
            ParameterInfo p {};
            CHECK (controller->getParameterInfo (i, p) == kResultOk);
            std::string name;
            for (int c = 0; c < 128 && p.title[c]; ++c) name += char (p.title[c]);
            byName.emplace (name, p);
        }
        if (activate) start();
    }
    void start (double sampleRate = rate)
    {
        SpeakerArrangement stereo = SpeakerArr::kStereo;
        CHECK (processor->setBusArrangements (nullptr, 0, &stereo, 1) == kResultOk);
        ProcessSetup setup { kRealtime, kSample32, maxBlock, sampleRate };
        CHECK (processor->setupProcessing (setup) == kResultOk);
        CHECK (component->activateBus (kAudio, kOutput, 0, true) == kResultOk);
        CHECK (component->activateBus (kEvent, kInput, 0, true) == kResultOk);
        CHECK (component->setActive (true) == kResultOk && processor->setProcessing (true) == kResultOk);
    }
    ~VstSynth()
    {
        processor->setProcessing (false);
        component->setActive (false);
        // Whatever a check did, the host never saw a begin for an edit already open, an end for none, or a value
        // outside its edit.
        if (handler.nested || handler.stray || handler.outside)
            std::fprintf (stderr, "the host saw %d nested begins, %d stray ends and %d values outside an edit\n",
                          handler.nested, handler.stray, handler.outside);
        CHECK (!handler.nested && !handler.stray && !handler.outside);
        midi->release();
        controller->release();
        processor->release();
        CHECK (component->terminate() == kResultOk);
        component->release();
    }
    ParamID controllerId (int number, int channel = 0)
    {
        ParamID id = kNoParamId;
        CHECK (midi->getMidiControllerAssignment (0, int16 (channel), CtrlNumber (number), id) == kResultTrue);
        return id;
    }
};

struct VstPoint
{
    ParamID id;
    int32 offset;
    double value;
};

// One VST3 block: points, notes, a transport (null: no ProcessContext), the output into `left` / `right`. The
// output buffers arrive flagged as `flags` says, and must leave unflagged.
void processVst (VstSynth& synth, int frames, const std::vector<VstPoint>& points, const std::vector<Event>& notes,
                 const ProcessContext* context, float* left = nullptr, float* right = nullptr, uint64 flags = 0)
{
    static std::vector<float> scratchL (maxBlock), scratchR (maxBlock);
    synth.changes.clear();
    synth.outChanges.clear();
    synth.events.list = notes;
    synth.outEvents.list.clear();
    for (const auto& p : points) synth.changes.add (p.id, p.offset, p.value);
    float* channels[2] { left ? left : scratchL.data(), right ? right : scratchR.data() };
    AudioBusBuffers bus {};
    bus.numChannels = 2;
    bus.channelBuffers32 = channels;
    bus.silenceFlags = flags;
    ProcessData data {};
    data.processMode = kRealtime;
    data.symbolicSampleSize = kSample32;
    data.numSamples = frames;
    data.numOutputs = frames > 0 ? 1 : 0;
    data.outputs = frames > 0 ? &bus : nullptr;
    data.inputParameterChanges = &synth.changes;
    data.outputParameterChanges = &synth.outChanges;
    data.inputEvents = &synth.events;
    data.outputEvents = &synth.outEvents;
    data.processContext = const_cast<ProcessContext*> (context);
    CHECK (synth.processor->process (data) == kResultOk);
    CHECK (frames == 0 || bus.silenceFlags == 0);
}

ProcessContext vstContext (const Place& place)
{
    ProcessContext context {};
    context.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid | (place.playing ? ProcessContext::kPlaying : 0)
                    | (barOnly ? ProcessContext::kBarPositionValid : ProcessContext::kProjectTimeMusicValid)
                    | (place.looping ? ProcessContext::kCycleActive | ProcessContext::kCycleValid : 0);
    context.sampleRate = rate;
    context.projectTimeSamples = place.projectSamples;
    context.projectTimeMusic = place.beats;
    context.barPositionMusic = std::floor (place.beats / 4.0) * 4.0;
    context.cycleStartMusic = loopStart;
    context.cycleEndMusic = loopEnd;
    context.tempo = place.tempo;
    context.timeSigNumerator = 4;
    context.timeSigDenominator = 4;
    return context;
}

Event vstNote (bool on, int32 offset, int key, float velocity, int32 id, int channel = 0)
{
    Event e {};
    e.busIndex = 0;
    e.sampleOffset = offset;
    if (on)
    {
        e.type = Event::kNoteOnEvent;
        e.noteOn = { int16(channel), int16 (key), 0.0f, velocity, 0, id };
    }
    else
    {
        e.type = Event::kNoteOffEvent;
        e.noteOff = { int16(channel), int16 (key), velocity, id, 0.0f };
    }
    return e;
}

void renderVst (VstSynth& synth, ClapSynth& names, const std::vector<Action>& actions, int begin, int end, int block, Render& out)
{
    const ParamID bendId = synth.controllerId (kPitchBend);
    size_t next = 0;
    while (next < actions.size() && actions[next].frame < begin) ++next;
    for (int start = begin; start < end; start += block)
    {
        const int frames = std::min (block, end - start);
        std::vector<VstPoint> points;
        std::vector<Event> notes;
        for (; next < actions.size() && actions[next].frame < start + frames; ++next)
        {
            const auto& a = actions[next];
            const int32 offset = a.frame - start;
            switch (a.kind)
            {
                case Action::noteOn:
                case Action::noteOff:
                    notes.push_back (vstNote (a.kind == Action::noteOn, offset, a.key, a.velocity, a.noteId,a.channel));
                    break;
                case Action::param:
                    points.push_back ({ ParamID (names.named (a.name).id), offset, a.normalized });
                    break;
                case Action::cc:
                    points.push_back ({ synth.controllerId (a.controller, a.channel), offset, ccNormalized (a.value) });
                    break;
                case Action::bend:
                    points.push_back ({ bendId, offset, bendNormalized (a.value) });
                    break;
            }
        }
        const auto context = vstContext (placeAt (start));
        processVst (synth, frames, points, notes, &context, out.left.data() + start, out.right.data() + start);
        for (size_t i = 0; i < synth.outChanges.used; ++i)
        {
            const auto& q = synth.outChanges.queues[i];
            const auto& p = names.byId (q.id);
            for (const auto& [offset, value] : q.points)
                out.reported.push_back ({ start + offset, p.id, plainOf (p, value) });
        }
    }
}

std::vector<uint8_t> saveVst (VstSynth& synth)
{
    Memory m;
    CHECK (synth.component->getState (&m) == kResultOk);
    return m.bytes;
}

void loadVst (VstSynth& synth, const std::vector<uint8_t>& bytes)
{
    Memory m;
    m.bytes = bytes;
    CHECK (synth.component->setState (&m) == kResultOk);
}

// Where two renders first part, or -1.
long firstDifference (const Render& a, const Render& b)
{
    for (size_t i = 0; i < a.left.size(); ++i)
        if (std::memcmp (&a.left[i], &b.left[i], sizeof (float)) != 0 || std::memcmp (&a.right[i], &b.right[i], sizeof (float)) != 0)
            return long (i);
    return -1;
}

void sameReports (std::vector<Reported> a, std::vector<Reported> b, const char* what)
{
    auto order = [] (const Reported& x, const Reported& y) { return x.frame != y.frame ? x.frame < y.frame : x.id < y.id; };
    std::stable_sort (a.begin(), a.end(), order);
    std::stable_sort (b.begin(), b.end(), order);
    if (a == b) return;
    std::fprintf (stderr, "%s: the plug-in's reported values differ (%zu against %zu)\n", what, a.size(), b.size());
    for (size_t i = 0; i < std::max (a.size(), b.size()); ++i)
    {
        if (i < a.size() && i < b.size() && a[i] == b[i]) continue;
        if (i < a.size()) std::fprintf (stderr, "  CLAP %d id %u = %.9g\n", a[i].frame, unsigned (a[i].id), a[i].value);
        if (i < b.size()) std::fprintf (stderr, "  VST3 %d id %u = %.9g\n", b[i].frame, unsigned (b[i].id), b[i].value);
        break;
    }
    std::exit (1);
}

double peak (const Render& r, size_t from = 0, size_t to = ~size_t (0))
{
    float m = 0.0f;
    for (size_t i = from; i < std::min (to, r.left.size()); ++i) m = std::max (m, std::fabs (r.left[i]));
    return m;
}

// --- The panel ---------------------------------------------------------------------------------------------------

using Mouse = std::function<void (int kind, float x, float y)>;

hdslave_desktop::ConsoleLayout layout()
{
    hdslave_desktop::ConsoleLayout l;
    l.arrange (panelW, panelH);
    return l;
}

void dragSlot (const Mouse& mouse, int slot, float dy, int steps, bool release = true)
{
    const auto r = layout().slots[size_t (slot)];
    const float x = r.x + r.w / 2.0f, y = r.y + r.h / 2.0f;
    mouse (0, x, y);
    for (int i = 1; i <= steps; ++i)
        mouse (1, x, y - dy * i / steps);
    if (release) mouse (2, x, y - dy);
}

void clickRect (const Mouse& mouse, const hdslave_desktop::Rect& r)
{
    mouse (0, r.x + r.w / 2.0f, r.y + r.h / 2.0f);
    mouse (2, r.x + r.w / 2.0f, r.y + r.h / 2.0f);
}

// Across the filter pad (Cutoff by Resonance) in `moves` mouse moves.
void dragPad (const Mouse& mouse, int moves)
{
    const auto r = layout().plotArea (hdslave_desktop::performFilterPlot);
    mouse (0, r.x + 2, r.y + r.h - 2);
    for (int i = 1; i <= moves; ++i)
    {
        const float t = float (i % 200) / 200.0f;
        mouse (1, r.x + 2 + t * (r.w - 4), r.y + r.h - 2 - t * (r.h - 4));
    }
    mouse (2, r.x + r.w / 2, r.y + 2);
}

void* loadLibrary (const char* path, const char* symbol, bool data)
{
#ifdef _WIN32
    (void) data;
    const auto library = LoadLibraryA (path);
    CHECK (library);
    if (std::strcmp (symbol, "GetPluginFactory") == 0)
    {
        const auto init = reinterpret_cast<bool (PLUGIN_API*)()> (GetProcAddress (library, "InitDll"));
        CHECK (init && init());
    }
    return reinterpret_cast<void*> (GetProcAddress (library, symbol));
#else
    const auto url = CFURLCreateFromFileSystemRepresentation (nullptr, reinterpret_cast<const UInt8*> (path), CFIndex (std::strlen (path)), true);
    CHECK (url);
    const auto bundle = CFBundleCreate (nullptr, url);
    CFRelease (url);
    CHECK (bundle && CFBundleLoadExecutable (bundle));
    const auto key = CFStringCreateWithCString (nullptr, symbol, kCFStringEncodingUTF8);
    void* address = data ? CFBundleGetDataPointerForName (bundle, key) : CFBundleGetFunctionPointerForName (bundle, key);
    CFRelease (key);
    if (std::strcmp (symbol, "GetPluginFactory") == 0)
    {
        const auto entry = reinterpret_cast<bool (*) (CFBundleRef)> (CFBundleGetFunctionPointerForName (bundle, CFSTR ("bundleEntry")));
        CHECK (entry && entry (bundle));
    }
    return address;
#endif
}

std::string utf8 (const char16* s)
{
    std::string out;
    for (int c = 0; c < 128 && s[c]; ++c) out += char (s[c]);
    return out;
}

// The program list: waits for the adapter's preset scan (it is published on the main thread's idle tick).
ProgramListInfo programList (IUnitInfo* units)
{
    ProgramListInfo list {};
    UnitInfo root {};
    CHECK (units->getUnitInfo (0, root) == kResultOk && root.id == kRootUnitId);
    for (int tries = 0; tries < 200; ++tries)
    {
        pumpMainThread (0.02);
        for (int32 i = 0; i < units->getProgramListCount(); ++i)
            if (units->getProgramListInfo (i, list) == kResultOk && list.id == root.programListId && list.programCount > 0)
                return list;
    }
    CHECK (false);
    return list;
}

bool becomes (VstSynth& vst, const std::vector<uint8_t>& state)
{
    for (int tries = 0; tries < 100; ++tries)
    {
        pumpMainThread (0.02);
        if (saveVst (vst) == state) return true;
    }
    const auto now = saveVst (vst);
    std::fprintf (stderr, "state: %zu bytes, wanted %zu; cutoff %.4f, wanted %.4f\n", now.size(), state.size(),
                  valueIn (now, tbmpc::ParamId::cutoff), valueIn (state, tbmpc::ParamId::cutoff));
    for (const auto& [id, value] : vst.handler.edits) std::fprintf (stderr, "  edit %u = %.4f\n", unsigned (id), value);
    for (size_t i = 0; i < std::min (now.size(), state.size()); ++i)
        if (now[i] != state[i])
        {
            std::fprintf (stderr, "  first difference at byte %zu\n", i);
            break;
        }
    return false;
}

// --- MIDI checks -------------------------------------------------------------------------------------------------

// A short script of actions through one CLAP instance, from a state, at one block size; transport playing from beat
// `from` at `bpm` when `play` is set.
Render clapScript (const std::vector<uint8_t>& state, const std::vector<Action>& script, int frames, int block,
                   bool play = false, double from = 0.0, double bpm = 120.0)
{
    Render out = blank (frames);
    ClapSynth clap;
    loadClap (clap, state);
    size_t next = 0;
    for (int start = 0; start < frames; start += block)
    {
        const int n = std::min (block, frames - start);
        ClapEvents events;
        std::vector<const Action*> notes, points;
        for (; next < script.size() && script[next].frame < start + n; ++next)
            (script[next].kind == Action::noteOn || script[next].kind == Action::noteOff ? notes : points).push_back (&script[next]);
        size_t a = 0, b = 0;
        while (a < notes.size() || b < points.size())
        {
            const Action* x = (b < points.size() && (a == notes.size() || points[b]->frame <= notes[a]->frame)) ? points[b++] : notes[a++];
            addClapAction (clap, events, *x, uint32_t (x->frame - start));
        }
        const auto transport = clapTransport ({ play, false, from + start / rate * bpm / 60.0, bpm, int64_t (start) });
        processClap (clap, events, start, n, &transport, out.left.data() + start, out.right.data() + start, nullptr);
    }
    return out;
}

Render vstScript (const std::vector<uint8_t>& state, const std::vector<Action>& script, int frames, int block,
                  bool play = false, double from = 0.0, double bpm = 120.0)
{
    Render out = blank (frames);
    ClapSynth names;
    VstSynth vst;
    loadVst (vst, state);
    size_t next = 0;
    for (int start = 0; start < frames; start += block)
    {
        const int n = std::min (block, frames - start);
        std::vector<VstPoint> points;
        std::vector<Event> notes;
        for (; next < script.size() && script[next].frame < start + n; ++next)
        {
            const auto& a = script[next];
            const int32 offset = a.frame - start;
            if (a.kind == Action::noteOn || a.kind == Action::noteOff)
                notes.push_back (vstNote (a.kind == Action::noteOn, offset, a.key, a.velocity, a.noteId,a.channel));
            else if (a.kind == Action::param)
                points.push_back ({ ParamID (names.named (a.name).id), offset, a.normalized });
            else if (a.kind == Action::cc)
                points.push_back ({ vst.controllerId (a.controller, a.channel), offset, ccNormalized (a.value) });
            else
                points.push_back ({ vst.controllerId (kPitchBend), offset, bendNormalized (a.value) });
        }
        const auto context = vstContext ({ play, false, from + start / rate * bpm / 60.0, bpm, int64_t (start) });
        processVst (vst, n, points, notes, &context, out.left.data() + start, out.right.data() + start);
    }
    return out;
}

Action noteAt (int frame, bool on, int key, int32_t id = -1, float velocity = 0.7f)
{
    Action a { on ? Action::noteOn : Action::noteOff, frame };
    a.key = key, a.noteId = id, a.velocity = on ? velocity : 0.0f;
    return a;
}
Action ccAt (int frame, int cc, int value)
{
    Action a { Action::cc, frame };
    a.controller = cc, a.value = value;
    return a;
}
Action bendAt (int frame, int value)
{
    Action a { Action::bend, frame };
    a.value = value;
    return a;
}

double rms (const Render& r, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; ++i) sum += double (r.left[i]) * r.left[i];
    return std::sqrt (sum / double (to - from));
}
} // namespace

std::string sections;
bool section (const char* name)
{
    if (sections.empty()) return true;
    return ("," + sections + ",").find (std::string (",") + name + ",") != std::string::npos;
}

int main (int argc, char** argv)
{
    CHECK (argc == 3 || argc == 4);
    if (argc == 4) sections = argv[3];
    clapEntry = static_cast<const clap_plugin_entry_t*> (loadLibrary (argv[1], "clap_entry", true));
    CHECK (clapEntry && clapEntry->init (argv[1]));
    const auto getFactory = reinterpret_cast<IPluginFactory* (PLUGIN_API*)()> (loadLibrary (argv[2], "GetPluginFactory", false));
    CHECK (getFactory);
    vstFactory = getFactory();
    CHECK (vstFactory);

    const auto actions = performance();
    std::vector<uint8_t> initState;
    {
        ClapSynth clap;
        initState = saveClap (clap);
    }

    // 1. The class a project names, and the parameters a host lists: the CLAP's, by the same ids, ranges, steps and
    //    defaults. Projects refer to the class id: it never changes.
    if (section ("1"))
    {
        auto* factory2 = query<IPluginFactory2> (vstFactory, IPluginFactory2_iid);
        CHECK (factory2);
        PClassInfo2 info {};
        CHECK (factory2->getClassInfo2 (0, &info) == kResultOk);
        char cid[33] {};
        FUID::fromTUID (info.cid).toString (cid);
        CHECK (std::string (cid) == "F5FB73B2A7C154008D946DD1F0FFE249");
        CHECK (std::string (info.subCategories) == "Instrument|Synth");
        CHECK (std::string (info.name) == "hdslave Slink" && std::string (info.vendor) == "hdslave");
        factory2->release();

        ClapSynth clap;
        VstSynth vst (false);
        for (const auto& p : clap.list)
        {
            const auto it = vst.byName.find (p.name);
            CHECK (it != vst.byName.end());
            const auto& param = it->second;
            CHECK (param.id == p.id);
            CHECK (param.stepCount == (p.stepped() ? int32 (p.max - p.min) : 0));
            CHECK (std::fabs (param.defaultNormalizedValue - (p.def - p.min) / (p.max - p.min)) < 1.0e-12);
            CHECK (bool (param.flags & ParameterInfo::kCanAutomate) == bool (p.flags & CLAP_PARAM_IS_AUTOMATABLE));
            CHECK (std::fabs (vst.controller->getParamNormalized (param.id) - (p.def - p.min) / (p.max - p.min)) < 1.0e-12);
        }
        // The mod wheel, pitch bend and channel-mode controllers reach the instrument on every channel; the bend
        // rests at its centre.
        for (int16 channel = 0; channel < 16; ++channel)
            for (CtrlNumber c : { CtrlNumber (kCtrlModWheel), CtrlNumber (kPitchBend), CtrlNumber (kCtrlAllNotesOff), CtrlNumber (kCtrlAllSoundsOff) })
            {
                ParamID id = kNoParamId;
                CHECK (vst.midi->getMidiControllerAssignment (0, channel, c, id) == kResultTrue && id != kNoParamId);
            }
        CHECK (std::fabs (vst.controller->getParamNormalized (vst.controllerId (kPitchBend)) - 8192.0 / 16383.0) < 1.0e-12);
        std::printf ("ok  class F5FB73B2A7C154008D946DD1F0FFE249, Instrument|Synth; %zu parameters match the CLAP's\n", clap.list.size());
    }

    // 2. One performance, both formats, block sizes from one sample to 4,000.
    Render reference = blank (total);
    if (section ("2"))
    {
        ClapSynth clap;
        renderClap (clap, actions, 0, total, 128, reference);
        CHECK (peak (reference) > 0.05);
        CHECK (peak (reference, 100003, 100400) > 0.05); // the key on Mode's own sample plays the voice
        CHECK (peak (reference, 133000, 133800) > 0.05); // and the key on All Notes Off's sample plays
    }
    for (int block : { 1, 75, 128, 480, 1000, 4000 })
        if (section ("2"))
    {
        Render clapRender = blank (total), vstRender = blank (total);
        {
            ClapSynth clap;
            renderClap (clap, actions, 0, total, block, clapRender);
        }
        {
            ClapSynth names;
            VstSynth vst;
            renderVst (vst, names, actions, 0, total, block, vstRender);
        }
        const long clapAt = firstDifference (reference, clapRender), vstAt = firstDifference (clapRender, vstRender);
        if (clapAt >= 0) std::fprintf (stderr, "the CLAP at %d-sample blocks parts from 128 at sample %ld\n", block, clapAt);
        if (vstAt >= 0) std::fprintf (stderr, "the VST3 at %d-sample blocks parts from the CLAP at sample %ld\n", block, vstAt);
        CHECK (clapAt < 0 && vstAt < 0);
        sameReports (clapRender.reported, vstRender.reported, "reported values");
        CHECK (!vstRender.reported.empty());
        std::printf ("ok  %4d-sample blocks: VST3 = CLAP, %d samples, %zu values reported back\n", block, total, vstRender.reported.size());
    }

    // The bar alone, no song position: the sequencer still steps, counting from Play as in a CLAP host that says
    // nothing of the beats.
    if (section ("2b"))
    {
        barOnly = true;
        Render clapRender = blank (2 * second), vstRender = blank (2 * second);
        {
            ClapSynth clap;
            renderClap (clap, actions, 0, 2 * second, 480, clapRender);
        }
        {
            ClapSynth names;
            VstSynth vst;
            renderVst (vst, names, actions, 0, 2 * second, 480, vstRender);
        }
        barOnly = false;
        CHECK (peak (clapRender) > 0.05);
        const long at = firstDifference (clapRender, vstRender);
        if (at >= 0) std::fprintf (stderr, "with only a bar position the VST3 parts from the CLAP at sample %ld\n", at);
        CHECK (at < 0);
        std::printf ("ok  a host's bar position without its song position: VST3 = CLAP\n");
    }

    // 3. States cross between the formats: a project saved in either opens in the other with the same sound.
    if (section ("3"))
    {
        ClapSynth clap;
        VstSynth vst;
        Render a = blank (total), b = blank (total);
        renderClap (clap, actions, 0, 2 * second, 256, a);
        renderVst (vst, clap, actions, 0, 2 * second, 256, b);
        const auto clapState = saveClap (clap), vstState = saveVst (vst);
        CHECK (!clapState.empty() && clapState == vstState);

        ClapSynth clap2;
        VstSynth vst2;
        loadClap (clap2, vstState);
        loadVst (vst2, clapState);
        // The host's view of the parameters follows the state.
        for (const auto& p : clap2.list)
        {
            double v = 0.0;
            CHECK (clap2.params->get_value (clap2.plugin, p.id, &v));
            const double expected = p.stepped() ? std::floor (v - p.min) / (p.max - p.min) : (v - p.min) / (p.max - p.min);
            CHECK (std::fabs (vst2.controller->getParamNormalized (p.id) - expected) < 1.0e-9);
        }
        Render c = blank (total), d = blank (total);
        renderClap (clap2, actions, 2 * second, total, 256, c);
        renderVst (vst2, clap2, actions, 2 * second, total, 256, d);
        CHECK (firstDifference (c, d) < 0);
        sameReports (c.reported, d.reported, "after a state crossed formats");
        CHECK (saveClap (clap2) == saveVst (vst2));
        std::printf ("ok  a %zu-byte state crosses between CLAP and VST3 both ways, the same sound after\n", clapState.size());
    }

    // 3b. A project the host opens: the adapter brings the host's copy of every value up to date inside setState, so
    //     nothing follows the load, processing or not: no parameter restart (the CLAP build's rescan after a state
    //     load is for CLAP hosts) and no dirty project.
    if (section ("3b"))
    {
        auto project = initState;
        ClapParam moved {};
        {
            ClapSynth clap;
            for (const auto& p : clap.list)
                if (!p.stepped() && p.max > p.min)
                {
                    moved = p;
                    break;
                }
        }
        CHECK (moved.max > moved.min);
        setValue (project, moved.id, float (moved.min + 0.37 * (moved.max - moved.min)));
        for (const bool active : { false, true })
        {
            VstSynth vst (active);
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            programList (units); // the preset list is complete, and its own restart has gone out
            units->release();
            pumpMainThread (0.2);
            const int restarts = vst.handler.restarts, dirty = vst.handler.dirty;
            loadVst (vst, project);
            CHECK (std::fabs (vst.controller->getParamNormalized (moved.id) - 0.37) < 1.0e-6);
            for (int i = 0; i < 10; ++i)
            {
                if (active) processVst (vst, 512, {}, {}, nullptr);
                pumpMainThread (0.03);
            }
            CHECK (vst.handler.restarts == restarts && vst.handler.dirty == dirty);
        }
        std::printf ("ok  a project the host opens: its values in the host's copy at once, then no restart and no dirty project\n");
    }

    // 4. The factory presets as a host's program list, numbered in the order Slink lists them, and the selector.
    if (section ("4"))
    {
        const std::vector<std::string> expected { "Default", "Acid Line", "Root Pulse", "Square Lead", "Dub Steps", "Note Bass", "Velvet Saw Alt", "Wire Square Alt" };
        std::vector<uint8_t> acidState;
        {
            ClapSynth clap;
            CHECK (clap.presets->from_location (clap.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "acid-line"));
            acidState = saveClap (clap);
        }
        {
            VstSynth vst;
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            CHECK (units);
            const auto list = programList (units);
            CHECK (list.programCount == int32 (expected.size()));
            for (int32 i = 0; i < list.programCount; ++i)
            {
                String128 name {};
                CHECK (units->getProgramName (list.id, i, name) == kResultOk);
                CHECK (utf8 (name) == expected[size_t (i)]);
            }
            // A host that sends the selector's value in every block: a fresh instance's 0 is Default, what it holds.
            for (int b = 0; b < 4; ++b)
            {
                processVst (vst, 512, { { ParamID (list.id), 0, 0.0 } }, {}, nullptr);
                pumpMainThread (0.05);
            }
            CHECK (saveVst (vst) == initState);
            // The user picks Acid Line; the load happens on the main thread.
            processVst (vst, 512, { { ParamID (list.id), 0, 1.0 / (list.programCount - 1) } }, {}, nullptr);
            CHECK (becomes (vst, acidState));
            units->release();
        }
        // After a project's state loads, the host's selector value is adopted, not loaded over it, for the first two
        // seconds of audio. A host that sends the selector only when the user picks still gets that first pick.
        auto project = initState;
        setValue (project, tbmpc::ParamId::cutoff, 0.123f);
        for (bool streaming : { true, false })
        {
            VstSynth vst;
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            const auto list = programList (units);
            loadVst (vst, project);
            if (streaming)
            {
                // The project was saved on Acid Line; the host goes on sending that.
                for (int b = 0; b < 4; ++b)
                {
                    processVst (vst, 512, { { ParamID (list.id), 0, 1.0 / (list.programCount - 1) } }, {}, nullptr);
                    pumpMainThread (0.05);
                }
                CHECK (saveVst (vst) == project);
            }
            else
            {
                for (int b = 0; b < 200; ++b) processVst (vst, 512, {}, {}, nullptr); // two seconds of audio, no selector
                processVst (vst, 512, { { ParamID (list.id), 0, 1.0 / (list.programCount - 1) } }, {}, nullptr);
                CHECK (becomes (vst, acidState));
            }
            units->release();
        }
        std::printf ("ok  %zu presets in Slink's order; a fresh instance holds Default, a project's state is kept, the first pick loads\n",
                     expected.size());
    }

    // 4b. The adopt window is two seconds of audio at any block size and sample rate: a host processing 32-sample
    //     blocks that first sends the project's selector a second after the load has it adopted, and one that sends
    //     it after more than two seconds has it loaded. So does a host that loads the project before it sets up
    //     processing at 96 kHz and sends the selector 1.5 s of audio later.
    if (section ("4b"))
    {
        std::vector<uint8_t> acidState;
        {
            ClapSynth clap;
            CHECK (clap.presets->from_location (clap.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "acid-line"));
            acidState = saveClap (clap);
        }
        auto project = initState;
        setValue (project, tbmpc::ParamId::cutoff, 0.123f);
        for (const double seconds : { 1.0, 2.1 })
        {
            VstSynth vst;
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            const auto list = programList (units);
            loadVst (vst, project);
            for (int b = 0; b < int (seconds * rate / 32); ++b) processVst (vst, 32, {}, {}, nullptr);
            processVst (vst, 32, { { ParamID (list.id), 0, 1.0 / (list.programCount - 1) } }, {}, nullptr);
            if (seconds < 2.0)
            {
                for (int b = 0; b < 10; ++b) pumpMainThread (0.02), processVst (vst, 32, {}, {}, nullptr);
                CHECK (saveVst (vst) == project);
            }
            else
                CHECK (becomes (vst, acidState));
            units->release();
        }
        {
            VstSynth vst (false);
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            const auto list = programList (units);
            loadVst (vst, project);
            vst.start (96000.0);
            for (int b = 0; b < int (1.5 * 96000.0 / 32); ++b) processVst (vst, 32, {}, {}, nullptr);
            processVst (vst, 32, { { ParamID (list.id), 0, 1.0 / (list.programCount - 1) } }, {}, nullptr);
            for (int b = 0; b < 10; ++b) pumpMainThread (0.02), processVst (vst, 32, {}, {}, nullptr);
            CHECK (saveVst (vst) == project);
            units->release();
        }
        std::printf ("ok  the selector after a state load is adopted for two seconds of audio at 32-sample blocks and 96 kHz, then loads\n");
    }

    // 5. Zero-sample calls. Processing, the controllers in one (the bend, All Notes Off) reach the instrument as in
    //    the CLAP, which hears them at the next block's start. Not processing, a parameter value is taken.
    if (section ("5"))
    {
        ClapSynth clap;
        VstSynth vst;
        const ParamID mode = ParamID (clap.named ("Mode").id);
        Render a = blank (8 * 512), b = blank (8 * 512);
        for (int k = 0; k < 8; ++k)
        {
            ClapEvents events;
            if (k == 0)
            {
                Action m { Action::param, 0 };
                m.name = "Mode";
                m.normalized = 1.0;
                addClapAction (clap, events, m, 0);
                Action on { Action::noteOn, 0 };
                on.key = 48, on.velocity = 0.8f, on.noteId = 1;
                addClapAction (clap, events, on, 0);
            }
            if (k == 3)
            {
                Action bend { Action::bend, 0 };
                bend.value = 12000;
                addClapAction (clap, events, bend, 0);
            }
            if (k == 5)
            {
                Action off { Action::cc, 0 };
                off.controller = 123;
                addClapAction (clap, events, off, 0);
            }
            processClap (clap, events, k * 512, 512, nullptr, a.left.data() + k * 512, a.right.data() + k * 512, nullptr);

            std::vector<VstPoint> points;
            std::vector<Event> notes;
            if (k == 0) points.push_back ({ mode, 0, 1.0 }), notes.push_back (vstNote (true, 0, 48, 0.8f, 1));
            if (k == 3) processVst (vst, 0, { { vst.controllerId (kPitchBend), 0, bendNormalized (12000) } }, {}, nullptr);
            if (k == 5) processVst (vst, 0, { { vst.controllerId (kCtrlAllNotesOff), 0, 0.0 } }, {}, nullptr);
            processVst (vst, 512, points, notes, nullptr, b.left.data() + k * 512, b.right.data() + k * 512);
        }
        CHECK (peak (a, 0, 2560) > 0.05);
        const long at = firstDifference (a, b);
        if (at >= 0) std::fprintf (stderr, "controllers in a zero-sample call part the VST3 from the CLAP at sample %ld\n", at);
        CHECK (at < 0);

        vst.processor->setProcessing (false);
        processVst (vst, 0, { { ParamID (clap.named ("Cutoff").id), 0, 0.9 } }, {}, nullptr);
        CHECK (std::fabs (valueIn (saveVst (vst), tbmpc::ParamId::cutoff) - 0.9f) < 1.0e-6f);
        vst.processor->setProcessing (true);
        std::printf ("ok  zero-sample calls: controllers while processing as the CLAP hears them, values while not\n");
    }

    // 6. The output is never left flagged silent (checked after every block above, here from flags set before it).
    if (section ("6"))
    {
        VstSynth vst;
        processVst (vst, 256, {}, {}, nullptr, nullptr, nullptr, ~uint64 (0));
        std::printf ("ok  the output's silence flags are cleared\n");
    }

#ifdef __APPLE__
    // 7. The editor in a host's window: attached, sized, resized within its limits, removed, attached again; one
    //    opened without its size asked first; and a second view asked for while the first lives.
    if (section ("7"))
    {
        VstSynth vst;
        IPlugView* view = vst.controller->createView (ViewType::kEditor);
        CHECK (view && testVst3View (view));
        IPlugView* again = vst.controller->createView (ViewType::kEditor);
        CHECK (again == view);
        CHECK (again->release() >= 1); // the first reference still holds it
        view->release();
        VstSynth other;
        IPlugView* fresh = other.controller->createView (ViewType::kEditor);
        CHECK (fresh && testVst3AttachUnsized (fresh));
        fresh->release();
        std::printf ("ok  the editor attaches, resizes, leaves the host's window, comes back, and counts its references\n");
    }

    // 8. The editor driven by mouse events, as a VST3 host's window delivers them.
    const Mouse vstMouse = [] (int kind, float x, float y) { panelMouse (kind, x, y); };
    auto withPanel = [] (VstSynth& vst, const std::function<void()>& body) {
        IPlugView* view = vst.controller->createView (ViewType::kEditor);
        CHECK (view && panelOpen (view, panelW, panelH));
        body();
        panelClose (view);
        view->release();
    };
    const uint32_t cutoff = tbmpc::ParamId::cutoff;
    if (section ("touch"))
    {
        VstSynth vst;
        withPanel(vst,[&] {
            const auto desk=layout();
            const auto filter=desk.plotArea(hdslave_desktop::performFilterPlot);
            const auto env=desk.plotArea(hdslave_desktop::envelopePlot);
            CHECK(panelTouch(0,3,filter.x+2,filter.y+2));
            CHECK(panelTouch(0,8,env.x+2,env.y+2));
            CHECK(panelTouch(1,8,env.x+env.w-1,env.y+env.h-1));
            CHECK(panelTouch(1,3,filter.x+filter.w-1,filter.y));
            CHECK(panelTouch(2,3,filter.x+filter.w-1,filter.y));
            CHECK(panelTouch(1,8,env.x,env.y+env.h-1));
            CHECK(panelTouch(3,8,env.x,env.y));
            processVst(vst,256,{},{},nullptr);
            pumpMainThread(.1);
            const auto state=saveVst(vst);
            CHECK(valueIn(state,tbmpc::ParamId::cutoff)==1 && valueIn(state,tbmpc::ParamId::resonance)==1);
            CHECK(valueIn(state,tbmpc::ParamId::envMod)==0 && valueIn(state,tbmpc::ParamId::decay)==0);
            CHECK(vst.handler.begins>=4 && vst.handler.begins==vst.handler.ends);
        });
        std::printf("ok  Cocoa direct contacts automate both Perform pads in the VST3 editor\n");
    }
    if (section ("regen"))
    {
        VstSynth vst;
        withPanel(vst,[&] {
            const auto desk=layout();
            for (int taps=1;taps<=6;++taps)
            {
                const auto r=taps%2 ? desk.face : desk.regenKey;
                const auto before=valueIn(saveVst(vst),tbmpc::ParamId::seed);
                panelMouse(0,r.x+r.w/2,r.y+r.h/2,taps);
                panelMouse(2,r.x+r.w/2,r.y+r.h/2,taps);
                processVst(vst,256,{},{},nullptr);
                pumpMainThread(.02);
                CHECK(valueIn(saveVst(vst),tbmpc::ParamId::seed)!=before);
            }
        });
        std::printf("ok  six successive Cocoa clicks on the Regen face and caption roll six seeds\n");
    }
    if (section ("mutated"))
    {
        // The first step edit of a mutated pattern saves the whole of it as step edits (host_test holds them against
        // the score). Play afterwards adds nothing to it, and the CLAP opens and saves the same project.
        using namespace tbmpc;
        auto project = initState;
        setValue (project, ParamId::seedMode, 0.0f);
        setValue (project, ParamId::mutate, 0.3f);
        setValue (project, ParamId::steps, 32.0f);
        VstSynth vst;
        loadVst (vst, project);
        auto play = [&] {
            for (int k = 0; k < 64; ++k)
            {
                const auto context = vstContext ({ k < 56, false, k * 256 * 2.0 / rate, 120.0, k * 256 });
                processVst (vst, 256, {}, {}, &context);
            }
            pumpMainThread (0.05);
        };
        withPanel (vst, [&] {
            for (int k = 0; k < 4; ++k) play();
            const auto desk = layout();
            clickRect (vstMouse, desk.column (20, 32).intersect (desk.lane (3))); // step 21's accent
            play();
            const auto saved = saveVst (vst);
            CHECK (valueIn (saved, ParamId::seedMode) == 1.0f);
            int cells = 0;
            for (uint32_t step = 0; step < 32; ++step) cells += valueIn (saved, 0x534c0001u + step) != 0.0f;
            CHECK (cells > 8);
            play();
            CHECK (saveVst (vst) == saved);
            ClapSynth clap;
            loadClap (clap, saved);
            CHECK (saveClap (clap) == saved);
        });
        std::printf ("ok  the first step edit of a mutated pattern saves the whole of it from the VST3\n");
    }
    if (section ("8a"))
    {
        // a. Inactive (a host that keeps a plug-in inactive while its editor is open): a drag lands at once.
        VstSynth vst (false);
        withPanel (vst, [&] {
            dragSlot (vstMouse, int (cutoff), 60, 6);
            pumpMainThread (0.3);
            CHECK (valueIn (saveVst (vst), cutoff) > 0.6f && vst.handler.begins >= 1 && vst.handler.begins == vst.handler.ends);
            // b. A drag the host's state load overtakes (before any main-thread tick) is dropped, not applied over it.
            dragSlot (vstMouse, int (cutoff), -40, 4);
            auto project = initState;
            setValue (project, cutoff, 0.2f);
            loadVst (vst, project);
            vst.start();
            pumpMainThread (0.2);
            processVst (vst, 256, {}, {}, nullptr);
            pumpMainThread (0.1);
            CHECK (std::fabs (valueIn (saveVst (vst), cutoff) - 0.2f) < 1.0e-6f);
        });
        std::printf ("ok  panel edits land while the host keeps the plug-in inactive, and a state load drops older ones\n");
    }
    if (section ("8c"))
    {
        // c. Processing, but the host has stopped calling process (a suspended track): the drag still lands.
        VstSynth vst;
        for (int k = 0; k < 4; ++k) processVst (vst, 256, {}, {}, nullptr);
        withPanel (vst, [&] {
            dragSlot (vstMouse, int (cutoff), 60, 6);
            pumpMainThread (0.3);
            CHECK (valueIn (saveVst (vst), cutoff) > 0.6f);
        });
        std::printf ("ok  panel edits land when the host stops calling process\n");
    }
    if (section ("8d"))
    {
        // d. A pad drag exceeding the 2048-event queue still holds one gesture per axis (spilling cleanly).
        //    Both gestures close, and host automation of Cutoff applies afterwards.
        VstSynth vst (false);
        withPanel (vst, [&] {
            dragPad (vstMouse, 1200);
            vst.start();
            pumpMainThread (0.3);
            processVst (vst, 256, {}, {}, nullptr);
            pumpMainThread (0.3);
            // Exactly one gesture for each axis of the pad, held across the drag and queue spill, and both closed.
            CHECK (vst.handler.begins == 2 && vst.handler.begins == vst.handler.ends);
            pumpMainThread (1.1); // the wait for the host's echo of the last edit runs out
            processVst (vst, 256, { { cutoff, 0, 0.05 } }, {}, nullptr);
            CHECK (std::fabs (valueIn (saveVst (vst), cutoff) - 0.05f) < 1.0e-6f);
        });
        std::printf ("ok  a long overflowing pad drag keeps one gesture per axis, and both end\n");
    }
    if (section ("8e"))
    {
        // e. MIDI Learn ignores channel-mode messages: All Notes Off at value 0 neither takes the slot nor moves
        //    Cutoff. The next ordinary controller is learned, and the project is marked changed.
        VstSynth vst;
        processVst (vst, 256, {}, {}, nullptr);
        withPanel (vst, [&] {
            const float before = valueIn (saveVst (vst), cutoff);
            clickRect (vstMouse, layout().tools[size_t (hdslave_desktop::Item::Learn)]);
            dragSlot (vstMouse, int (cutoff), 0, 0);
            processVst (vst, 256, { { vst.controllerId (kCtrlAllNotesOff), 0, 0.0 } }, {}, nullptr);
            pumpMainThread (0.1);
            auto s = saveVst (vst);
            CHECK (ccIn (s, 123) == CLAP_INVALID_ID && valueIn (s, cutoff) == before);
            const int dirtyBefore = vst.handler.dirty;
            processVst (vst, 256, { { vst.controllerId (74), 0, ccNormalized (100) } }, {}, nullptr);
            pumpMainThread (0.1);
            s = saveVst (vst);
            CHECK (ccIn (s, 74) == cutoff && std::fabs (valueIn (s, cutoff) - 100.0f / 127.0f) < 1.0e-6f);
            CHECK (vst.handler.dirty > dirtyBefore);
        });
        std::printf ("ok  MIDI Learn skips CC 120 - 127, learns CC 74, and marks the project changed\n");
    }
    if (section ("8f"))
    {
        // f. A host that hands every user edit back to the processor three blocks after the main-thread tick that
        //    sent it. A MIDI-learned CC sweep is no user edit: nothing comes back, and the sound is the CLAP's. A
        //    panel drag's late echoes never pull the value back.
        auto run = [&] (bool echo, bool learned, Render& out, int& edits) {
            VstSynth vst;
            auto project = initState;
            setCc (project, 74, cutoff);
            loadVst (vst, project);
            for (int b = 0; b < 400; ++b) processVst (vst, 256, {}, {}, nullptr); // past the selector's adopt window
            std::vector<std::vector<VstPoint>> late (4);
            const auto r = layout().slots[cutoff];
            const float x = r.x + r.w / 2.0f, y = r.y + r.h / 2.0f;
            withPanel (vst, [&] {
                const ParamID cc74 = vst.controllerId (74);
                for (int b = 0; b < 240; ++b)
                {
                    std::vector<VstPoint> points;
                    if (learned) points.push_back ({ cc74, 64, ccNormalized ((b * 3) % 128) });
                    if (echo)
                        for (const auto& p : late[size_t (b % 4)]) points.push_back (p);
                    late[size_t (b % 4)].clear();
                    if (!learned)
                    {
                        if (b == 20) vstMouse (0, x, y);
                        if (b > 20 && b < 60) vstMouse (1, x, y - (b - 20) * 1.5f);
                        if (b == 60) vstMouse (2, x, y - 60);
                    }
                    const auto context = vstContext ({ true, false, b * 256 / rate * 2.0, 120.0, int64_t (b) * 256 });
                    processVst (vst, 256, points, {}, &context, out.left.data() + b * 256, out.right.data() + b * 256);
                    pumpMainThread (0.002);
                    for (const auto& [id, value] : vst.handler.edits)
                    {
                        if (id == cutoff) ++edits;
                        late[size_t ((b + 3) % 4)].push_back ({ id, 0, value });
                    }
                    vst.handler.edits.clear();
                }
            });
        };
        Render clapRender = blank (240 * 256);
        {
            ClapSynth clap;
            auto project = initState;
            setCc (project, 74, cutoff);
            loadClap (clap, project);
            for (int b = 0; b < 240; ++b)
            {
                ClapEvents events;
                Action cc { Action::cc, 0 };
                cc.controller = 74;
                cc.value = (b * 3) % 128;
                addClapAction (clap, events, cc, 64);
                const auto transport = clapTransport ({ true, false, b * 256 / rate * 2.0, 120.0, int64_t (b) * 256 });
                processClap (clap, events, b * 256, 256, &transport, clapRender.left.data() + b * 256, clapRender.right.data() + b * 256, nullptr);
            }
        }
        Render learnedEcho = blank (240 * 256);
        int edits = 0;
        run (true, true, learnedEcho, edits);
        CHECK (edits == 0);
        const long learnedAt = firstDifference (clapRender, learnedEcho);
        if (learnedAt >= 0) std::fprintf (stderr, "a learned CC under an echoing host parts from the CLAP at sample %ld\n", learnedAt);
        CHECK (learnedAt < 0);

        Render quiet = blank (240 * 256), echoed = blank (240 * 256);
        int quietEdits = 0, echoEdits = 0;
        run (false, false, quiet, quietEdits);
        run (true, false, echoed, echoEdits);
        CHECK (quietEdits > 10 && echoEdits == quietEdits);
        const long at = firstDifference (quiet, echoed);
        if (at >= 0) std::fprintf (stderr, "a host's late echoes of a panel drag change the sound from sample %ld\n", at);
        CHECK (at < 0);
        std::printf ("ok  a learned CC sends no user edits; a panel drag's late echoes from the host change nothing\n");
    }
    if (section ("8g"))
    {
        // g. A preset picked on the panel (Next from a fresh instance: Default, then Acid Line) moves the host's
        //    program list. The host hands that value back, as a VST3 host does with an edit, and its user's pick of
        //    Default then loads it.
        VstSynth vst;
        auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
        const auto list = programList (units);
        withPanel (vst, [&] {
            vst.handler.edits.clear();
            clickRect (vstMouse, layout().tools[size_t (hdslave_desktop::Item::PresetNext)]);
            clickRect (vstMouse, layout().tools[size_t (hdslave_desktop::Item::PresetNext)]);
            pumpMainThread (0.2);
            double selector = -1.0;
            for (const auto& [id, value] : vst.handler.edits)
                if (id == ParamID (list.id)) selector = value;
            CHECK (std::fabs (selector - 1.0 / (list.programCount - 1)) < 1.0e-9 && saveVst (vst) != initState);
            processVst (vst, 256, { { ParamID (list.id), 0, selector } }, {}, nullptr);
            processVst (vst, 256, { { ParamID (list.id), 0, 0.0 } }, {}, nullptr);
            CHECK (becomes (vst, initState));
        });
        units->release();
        std::printf ("ok  the panel's preset moves the host's program list, and the host's pick loads its own\n");
    }
    if (section ("8i"))
    {
        // i. A host that sends the selector in every block (Default), and a preset picked on the panel (Acid Line):
        //    the block or two before the host follows still carry Default, which is no pick and loads nothing over
        //    the panel's. Once the host follows, its user's pick of Default loads, and so does another program.
        std::vector<uint8_t> acidState, rootState;
        {
            ClapSynth clap;
            CHECK (clap.presets->from_location (clap.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "acid-line"));
            acidState = saveClap (clap);
            CHECK (clap.presets->from_location (clap.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "root-pulse"));
            rootState = saveClap (clap);
        }
        VstSynth vst;
        auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
        const auto list = programList (units);
        const auto program = [&] (int i) { return VstPoint { ParamID (list.id), 0, double (i) / (list.programCount - 1) }; };
        for (int b = 0; b < 4; ++b) processVst (vst, 256, { program (0) }, {}, nullptr), pumpMainThread (0.02);
        withPanel (vst, [&] {
            // The host's Default is the panel's current preset, so Next is Acid Line.
            clickRect (vstMouse, layout().tools[size_t (hdslave_desktop::Item::PresetNext)]);
            CHECK (becomes (vst, acidState));
            for (int b = 0; b < 3; ++b) processVst (vst, 256, { program (0) }, {}, nullptr), pumpMainThread (0.05);
            CHECK (saveVst (vst) == acidState);
            for (int b = 0; b < 3; ++b) processVst (vst, 256, { program (1) }, {}, nullptr), pumpMainThread (0.05);
            CHECK (saveVst (vst) == acidState);
            processVst (vst, 256, { program (0) }, {}, nullptr);
            CHECK (becomes (vst, initState));
            clickRect (vstMouse, layout().tools[size_t (hdslave_desktop::Item::PresetNext)]);
            CHECK (becomes (vst, acidState));
            processVst (vst, 256, { program (1) }, {}, nullptr);
            processVst (vst, 256, { program (2) }, {}, nullptr);
            CHECK (becomes (vst, rootState));
        });
        units->release();
        std::printf ("ok  the host's selector before it follows a panel pick loads nothing over it; its next pick loads\n");
    }
    if (section ("8k"))
    {
        // k. A host that sends the selector in every block, four blocks behind its own program list, and two presets
        //    picked on the panel three blocks apart (Acid Line, then Root Pulse): the host's lagging values, its own
        //    Default and then Acid Line, load nothing, and Root Pulse stays. A host that never follows a pick has its
        //    own program loaded again after a second.
        std::vector<uint8_t> acidState, rootState;
        {
            ClapSynth clap;
            CHECK (clap.presets->from_location (clap.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "acid-line"));
            acidState = saveClap (clap);
            CHECK (clap.presets->from_location (clap.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "root-pulse"));
            rootState = saveClap (clap);
        }
        const auto next = layout().tools[size_t (hdslave_desktop::Item::PresetNext)];
        {
            VstSynth vst;
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            const auto list = programList (units);
            double shown = 0.0;
            std::vector<double> history;
            auto hostBlock = [&] {
                for (const auto& [id, value] : vst.handler.edits)
                    if (id == ParamID (list.id)) shown = value;
                vst.handler.edits.clear();
                history.push_back (shown);
                processVst (vst, 256, { { ParamID (list.id), 0, history[history.size() > 4 ? history.size() - 5 : 0] } }, {}, nullptr);
                pumpMainThread (0.004);
            };
            for (int b = 0; b < 16; ++b) hostBlock();
            withPanel (vst, [&] {
                clickRect (vstMouse, next);
                pumpMainThread (0.03);
                for (int b = 0; b < 3; ++b) hostBlock();
                clickRect (vstMouse, next);
                pumpMainThread (0.03);
                CHECK (saveVst (vst) == rootState);
                int loads = 0;
                for (int b = 0; b < 200; ++b)
                {
                    hostBlock();
                    loads += saveVst (vst) != rootState;
                }
                if (loads) std::fprintf (stderr, "8k: %d blocks did not hold the panel's pick\n", loads);
                CHECK (loads == 0);
            });
            units->release();
        }
        {
            VstSynth vst;
            auto* units = query<IUnitInfo> (vst.component, IUnitInfo_iid);
            const auto list = programList (units);
            for (int b = 0; b < 4; ++b) processVst (vst, 256, { { ParamID (list.id), 0, 0.0 } }, {}, nullptr), pumpMainThread (0.02);
            withPanel (vst, [&] {
                clickRect (vstMouse, next);
                CHECK (becomes (vst, acidState));
                const auto from = std::chrono::steady_clock::now();
                bool held = true;
                for (double t = 0.0; t < 1.5; t = std::chrono::duration<double> (std::chrono::steady_clock::now() - from).count())
                {
                    processVst (vst, 256, { { ParamID (list.id), 0, 0.0 } }, {}, nullptr);
                    pumpMainThread (0.01);
                    if (t < 0.8) held &= saveVst (vst) == acidState;
                }
                CHECK (held && saveVst (vst) == initState);
            });
            units->release();
        }
        std::printf ("ok  two panel picks under a host that follows late hold; a host that never follows loads its own after a second\n");
    }
    if (section ("8j"))
    {
        // j. While the host calls process, the editor's edits go out with the next block, never through a flush on
        //    the main thread between blocks, which would hold the audio thread up.
        VstSynth vst;
        for (int k = 0; k < 4; ++k) processVst (vst, 256, {}, {}, nullptr);
        withPanel (vst, [&] {
            processVst (vst, 256, {}, {}, nullptr);
            const auto lastBlock = std::chrono::steady_clock::now();
            vst.handler.edits.clear();
            const int beginsBefore = vst.handler.begins;
            dragSlot (vstMouse, int (cutoff), 60, 6);
            pumpMainThread (0.05); // five idle ticks
            const double since = std::chrono::duration<double> (std::chrono::steady_clock::now() - lastBlock).count();
            if (since < 0.09)
                CHECK (vst.handler.begins == beginsBefore && vst.handler.edits.empty());
            else
                std::fprintf (stderr, "8j: the drag took %.0f ms; not checked\n", since * 1000.0);
            // The host goes on processing; the edits reach it from the blocks.
            for (int b = 0; b < 100 && vst.handler.edits.empty(); ++b) processVst (vst, 256, {}, {}, nullptr), pumpMainThread (0.01);
            CHECK (vst.handler.begins > beginsBefore && !vst.handler.edits.empty() && valueIn (saveVst (vst), cutoff) > 0.6f);
        });
        std::printf ("ok  panel edits go out with the next block while the host processes\n");
    }
    if (section ("8l"))
    {
        // A delayed controller tick can leave over 8192 edits in the VST3 processor-to-controller queue.
        VstSynth vst;
        withPanel (vst, [&] {
            pumpMainThread (0.1);
            const auto resonance = tbmpc::ParamId::resonance;
            const auto knob = layout().slots[size_t (resonance)];
            const float x = knob.x + knob.w/2, y = knob.y + knob.h/2;
            const int begins = vst.handler.begins, ends = vst.handler.ends;
            vst.handler.edits.clear();
            vstMouse (0, x, y);
            for (int batch = 0; batch < 65; ++batch)
            {
                for (int move = 0; move < 128; ++move)
                    vstMouse (1, x, y - (move % 2 ? 8 : 12));
                processVst (vst, 128, {}, {}, nullptr);
            }
            vstMouse (1, x, y-24); // a distinct final value while the queue is still full
            vstMouse (2, x, y-24);
            for (int i = 0; i < 5; ++i)
            {
                processVst (vst, 128, {}, {}, nullptr);
                pumpMainThread (0.05);
            }
            CHECK (vst.handler.begins == begins+1 && vst.handler.ends == ends+1);
            const auto last = std::find_if (vst.handler.edits.rbegin(), vst.handler.edits.rend(),
                                            [&](const auto& edit) { return edit.first == ParamID (resonance); });
            CHECK (last != vst.handler.edits.rend() && std::abs (last->second - valueIn (saveVst (vst), resonance)) < 1e-6);
        });
        std::puts ("ok  VST3 retains the final knob value and both gesture boundaries across a delayed controller tick");
    }
    if (section ("8o"))
    {
        // o. A panel edit kept waiting behind a full controller queue, then a value of the host's: the host's wins, so
        //    the waiting edit is not told late (the host's copy would end on it while the plug-in plays the host's).
        VstSynth vst;
        withPanel (vst, [&] {
            pumpMainThread (0.1);
            const auto resonance = tbmpc::ParamId::resonance;
            const auto knob = layout().slots[size_t (cutoff)];
            const float x = knob.x + knob.w / 2, y = knob.y + knob.h / 2;
            vstMouse (0, x, y);
            for (int batch = 0; batch < 65; ++batch)
            {
                for (int move = 0; move < 128; ++move)
                    vstMouse (1, x, y - (move % 2 ? 8 : 12));
                processVst (vst, 128, {}, {}, nullptr);
            }
            vstMouse (2, x, y - 12);
            dragSlot (vstMouse, int (resonance), 30, 3); // waits behind Cutoff's edits
            processVst (vst, 128, {}, {}, nullptr);
            processVst (vst, 128, { { ParamID (resonance), 0, 0.125 } }, {}, nullptr);
            for (int i = 0; i < 5; ++i)
            {
                processVst (vst, 128, {}, {}, nullptr);
                pumpMainThread (0.05);
            }
            const double played = valueIn (saveVst (vst), resonance);
            const auto last = std::find_if (vst.handler.edits.rbegin(), vst.handler.edits.rend(),
                                            [&] (const auto& edit) { return edit.first == ParamID (resonance); });
            if (std::abs (played - 0.125) >= 1e-6 || (last != vst.handler.edits.rend() && std::abs (last->second - played) >= 1e-6))
                std::fprintf (stderr, "8o: the plug-in plays %.9g, the host was last told %.9g\n", played,
                              last != vst.handler.edits.rend() ? last->second : -1.0);
            CHECK (std::abs (played - 0.125) < 1e-6);
            CHECK (last == vst.handler.edits.rend() || std::abs (last->second - played) < 1e-6);
            CHECK (vst.handler.begins == vst.handler.ends);
        });
        std::puts ("ok  VST3: the host's own value wins over a panel edit still waiting behind a full controller queue");
    }
    if (section ("8p"))
    {
        // p. A host that hands back one tick's edits of a drag in one block, one of them a value the drag came back to,
        //    while a new drag's first value waits: those are echoes, not the host's own values, so the new value wins.
        //    (The adapter drops the host's values while an edit is open, so the echoes come once the drag has ended.)
        VstSynth vst;
        withPanel (vst, [&] {
            pumpMainThread (0.1);
            const auto knob = layout().slots[size_t (cutoff)];
            const float x = knob.x + knob.w / 2, y = knob.y + knob.h / 2;
            vst.handler.edits.clear();
            vstMouse (0, x, y);
            vstMouse (1, x, y - 8);
            vstMouse (1, x, y - 12);
            vstMouse (1, x, y - 8); // back to the first value
            vstMouse (2, x, y - 8);
            processVst (vst, 128, {}, {}, nullptr);
            for (int tick = 0; tick < 5 && vst.handler.edits.size() < 3; ++tick)
                pumpMainThread (0.05);
            std::vector<VstPoint> echoes;
            for (const auto& [id, value] : vst.handler.edits)
                if (id == ParamID (cutoff)) echoes.push_back ({ id, int32 (echoes.size()), value });
            if (echoes.size() != 3)
                std::fprintf (stderr, "8p: expected three cutoff edits, received %zu\n", echoes.size());
            CHECK (echoes.size() == 3 && echoes[0].value == echoes[2].value && echoes[0].value != echoes[1].value);
            vstMouse (0, x, y);
            vstMouse (1, x, y - 20);
            vstMouse (2, x, y - 20);
            processVst (vst, 128, echoes, {}, nullptr);
            for (int i = 0; i < 3; ++i)
            {
                processVst (vst, 128, {}, {}, nullptr);
                pumpMainThread (0.05);
            }
            const double played = valueIn (saveVst (vst), cutoff);
            const auto last = std::find_if (vst.handler.edits.rbegin(), vst.handler.edits.rend(),
                                            [&] (const auto& edit) { return edit.first == ParamID (cutoff); });
            if (last == vst.handler.edits.rend() || std::abs (last->second - played) >= 1e-6 || std::abs (played - echoes[1].value) < 1e-6
                || std::abs (played - echoes[0].value) < 1e-6)
                std::fprintf (stderr, "8p: the plug-in plays %.9g, the host was last told %.9g; the echoes were %.9g, %.9g\n", played,
                              last != vst.handler.edits.rend() ? last->second : -1.0, echoes[0].value, echoes[1].value);
            CHECK (last != vst.handler.edits.rend() && std::abs (last->second - played) < 1e-6);
            CHECK (std::abs (played - echoes[0].value) >= 1e-6 && std::abs (played - echoes[1].value) >= 1e-6);
            CHECK (vst.handler.begins == vst.handler.ends);
        });
        std::puts ("ok  VST3: a drag's echoes handed back together, one a value it came back to, do not cancel its next value");
    }
    if (section ("8q"))
    {
        // q. A parameter still waiting for its echoes, whose next panel edit waits behind a full controller queue: the
        //    host hands back the echo, then sends a value of its own in the same block. The host's value reaches the
        //    plug-in, so the waiting edit is not told late. (Resonance's drag fills all but three of the queue's 8191
        //    places, so that Cutoff's edit, its begin, value and end, goes out just before the queue is full and its
        //    echo wait is still open: filling the queue takes longer than the wait.)
        VstSynth vst;
        withPanel (vst, [&] {
            pumpMainThread (0.1);
            const auto resonance = tbmpc::ParamId::resonance;
            const auto c = layout().slots[size_t (cutoff)], r = layout().slots[size_t (resonance)];
            const float cx = c.x + c.w / 2, cy = c.y + c.h / 2, rx = r.x + r.w / 2, ry = r.y + r.h / 2;
            const int moves = 8191 - 3 - 2;
            vstMouse (0, rx, ry);
            for (int move = 0; move < moves; ++move)
            {
                vstMouse (1, rx, ry - (move % 2 ? 8 : 12));
                if (move % 128 == 127) processVst (vst, 128, {}, {}, nullptr);
            }
            vstMouse (2, rx, ry - ((moves - 1) % 2 ? 8 : 12));
            processVst (vst, 128, {}, {}, nullptr);
            vstMouse (0, cx, cy);
            vstMouse (1, cx, cy - 10);
            vstMouse (2, cx, cy - 10);
            processVst (vst, 128, {}, {}, nullptr); // Cutoff's edit fills the queue: its echo wait opens
            const double echo = valueIn (saveVst (vst), cutoff);
            vstMouse (0, cx, cy);
            vstMouse (1, cx, cy - 30);
            vstMouse (2, cx, cy - 30);
            processVst (vst, 128, {}, {}, nullptr); // Cutoff's next edit waits
            processVst (vst, 128, { { ParamID (cutoff), 0, echo }, { ParamID (cutoff), 1, 0.0625 } }, {}, nullptr);
            for (int i = 0; i < 5; ++i)
            {
                processVst (vst, 128, {}, {}, nullptr);
                pumpMainThread (0.05);
            }
            const double played = valueIn (saveVst (vst), cutoff);
            const auto last = std::find_if (vst.handler.edits.rbegin(), vst.handler.edits.rend(),
                                            [&] (const auto& edit) { return edit.first == ParamID (cutoff); });
            const bool agree = last != vst.handler.edits.rend() && std::abs (last->second - echo) < 1e-6;
            if (std::abs (played - 0.0625) >= 1e-6 || !agree)
                std::fprintf (stderr, "8q: the plug-in plays %.9g, the host was last told %.9g (the echo %.9g)\n", played,
                              last != vst.handler.edits.rend() ? last->second : -1.0, echo);
            CHECK (std::abs (played - 0.0625) < 1e-6 && agree);
            CHECK (vst.handler.begins == vst.handler.ends);
        });
        std::puts ("ok  VST3: a value of the host's after an echo wins over a panel edit waiting behind a full queue");
    }
    if (section ("8h"))
    {
        // h. A value the plug-in reports while a panel drag is held on another control reaches the host.
        VstSynth vst;
        processVst (vst, 256, {}, {}, nullptr);
        withPanel (vst, [&] {
            const auto r = layout().slots[tbmpc::ParamId::resonance];
            dragSlot (vstMouse, int (tbmpc::ParamId::resonance), 20, 2, false);
            processVst (vst, 256, {}, {}, nullptr);
            processVst (vst, 256, { { ParamID (tbmpc::ParamId::regen), 0, 1.0 } }, {}, nullptr);
            bool released = false;
            for (size_t i = 0; i < vst.outChanges.used; ++i)
                if (vst.outChanges.queues[i].id == ParamID (tbmpc::ParamId::regen))
                    for (const auto& pt : vst.outChanges.queues[i].points) released |= pt.second == 0.0;
            CHECK (released);
            vstMouse (2, r.x + r.w / 2.0f, r.y + r.h / 2.0f - 20);
        });
        std::printf ("ok  a value the plug-in reports during a panel drag reaches the host\n");
    }
    if (section ("8n"))
    {
        // n. A host that deactivates mid-drag (an audio device change). The adapter ends the edit there. The rest of
        //    the drag is one new edit the host is told about, and the release ends it once.
        VstSynth vst;
        processVst (vst, 256, {}, {}, nullptr);
        // Idle ticks until the host has the edit events a check expects. Under Rosetta the editor's first frames can
        // keep the main thread busy past a single tick.
        auto pumpUntil = [] (const std::function<bool()>& done) {
            for (int i = 0; i < 200 && !done(); ++i) pumpMainThread (0.01);
        };
        withPanel (vst, [&] {
            const auto r = layout().slots[size_t (cutoff)];
            const float x = r.x + r.w / 2.0f, y = r.y + r.h / 2.0f;
            const int begins = vst.handler.begins, ends = vst.handler.ends;
            vstMouse (0, x, y);
            vstMouse (1, x, y + 20);
            processVst (vst, 256, {}, {}, nullptr);
            pumpUntil ([&] { return vst.handler.begins == begins + 1; });
            CHECK (vst.handler.begins == begins + 1 && vst.handler.ends == ends);
            vst.processor->setProcessing (false);
            vst.component->setActive (false);
            pumpUntil ([&] { return vst.handler.ends == ends + 1; });
            CHECK (vst.handler.ends == ends + 1);
            vst.start();
            vst.handler.edits.clear();
            vstMouse (1, x, y + 40);
            processVst (vst, 256, {}, {}, nullptr);
            pumpUntil ([&] { return vst.handler.begins == begins + 2 && !vst.handler.edits.empty(); });
            const bool told = std::any_of (vst.handler.edits.begin(), vst.handler.edits.end(),
                                           [&] (const auto& edit) { return edit.first == ParamID (cutoff); });
            if (!told || vst.handler.begins != begins + 2)
                std::fprintf (stderr, "8n: after the restart: told %d, %d begins, %d ends\n", int (told),
                              vst.handler.begins - begins, vst.handler.ends - ends);
            CHECK (told && vst.handler.begins == begins + 2 && vst.handler.ends == ends + 1);
            vstMouse (2, x, y + 40);
            processVst (vst, 256, {}, {}, nullptr);
            pumpUntil ([&] { return vst.handler.ends == ends + 2; });
            CHECK (vst.handler.begins == begins + 2 && vst.handler.ends == ends + 2);

            // The host deactivates, the drag goes on while it is inactive, and the host calls setActive(false) once
            // more (as after a failed setActive(true)). The edit the drag reopened stays open until its release.
            vstMouse (0, x, y);
            vstMouse (1, x, y - 20);
            processVst (vst, 256, {}, {}, nullptr);
            pumpUntil ([&] { return vst.handler.begins == begins + 3; });
            const int begins2 = vst.handler.begins, ends2 = vst.handler.ends;
            vst.processor->setProcessing (false);
            vst.component->setActive (false);
            pumpUntil ([&] { return vst.handler.ends == ends2 + 1; });
            vstMouse (1, x, y - 30);
            // the idle tick hands the inactive plug-in's edit to the host
            pumpUntil ([&] { return vst.handler.begins == begins2 + 1; });
            CHECK (vst.handler.begins == begins2 + 1 && vst.handler.ends == ends2 + 1);
            vst.component->setActive (false);
            pumpMainThread (0.05);
            vst.start();
            vst.handler.edits.clear();
            vstMouse (1, x, y - 40);
            processVst (vst, 256, {}, {}, nullptr);
            // An end the second deactivation queued would reach the host ahead of this value.
            pumpUntil ([&] { return !vst.handler.edits.empty(); });
            const bool toldAgain = std::any_of (vst.handler.edits.begin(), vst.handler.edits.end(),
                                                [&] (const auto& edit) { return edit.first == ParamID (cutoff); });
            if (!toldAgain || vst.handler.ends != ends2 + 1)
                std::fprintf (stderr, "8n: after a second deactivation: told %d, %d begins, %d ends\n", int (toldAgain),
                              vst.handler.begins - begins2, vst.handler.ends - ends2);
            CHECK (toldAgain && vst.handler.begins == begins2 + 1 && vst.handler.ends == ends2 + 1);
            vstMouse (2, x, y - 40);
            processVst (vst, 256, {}, {}, nullptr);
            pumpUntil ([&] { return vst.handler.ends == ends2 + 2; });
            CHECK (vst.handler.begins == begins2 + 1 && vst.handler.ends == ends2 + 2);

            // The host deactivates after a long drag has filled the adapter's queue to the controller (its idle tick
            // has not run), and the drag goes on before the next tick. The deactivate's end follows the edits queued
            // before it, and the rest of the drag is one new edit after that end.
            CHECK (vst.handler.open.empty() && !vst.handler.nested && !vst.handler.stray && !vst.handler.outside);
            const int begins3 = vst.handler.begins, ends3 = vst.handler.ends;
            vst.handler.edits.clear();
            vst.handler.endsAt.clear();
            vstMouse (0, x, y);
            vstMouse (1, x, y - 12);
            processVst (vst, 128, {}, {}, nullptr);
            pumpUntil ([&] { return vst.handler.begins == begins3 + 1; });
            CHECK (vst.handler.begins == begins3 + 1 && vst.handler.ends == ends3);
            const size_t queuedFrom = vst.handler.edits.size(); // the press has reached the host: the queue is empty
            for (int batch = 0; batch < 65; ++batch)
            {
                for (int move = 0; move < 128; ++move)
                    vstMouse (1, x, y - (move % 2 ? 8 : 12));
                processVst (vst, 128, {}, {}, nullptr);
            }
            vst.processor->setProcessing (false);
            vst.component->setActive (false);
            vst.start();
            vstMouse (1, x, y - 19);
            processVst (vst, 128, {}, {}, nullptr);
            vst.processor->setProcessing (false); // and once more while the end still waits
            vst.component->setActive (false);
            vst.start();
            for (int batch = 0; batch < 4; ++batch)
            {
                vstMouse (1, x, y - 20 - batch);
                processVst (vst, 128, {}, {}, nullptr);
            }
            for (int i = 0; i < 5; ++i)
            {
                processVst (vst, 128, {}, {}, nullptr);
                pumpMainThread (0.05);
            }
            vstMouse (2, x, y - 23);
            for (int i = 0; i < 5; ++i)
            {
                processVst (vst, 128, {}, {}, nullptr);
                pumpMainThread (0.05);
            }
            pumpUntil ([&] { return vst.handler.ends >= ends3 + 2; });
            const auto last = std::find_if (vst.handler.edits.rbegin(), vst.handler.edits.rend(),
                                            [&] (const auto& edit) { return edit.first == ParamID (cutoff); });
            const bool lastHeld = last != vst.handler.edits.rend() && std::abs (last->second - valueIn (saveVst (vst), cutoff)) < 1e-6;
            if (vst.handler.nested || vst.handler.stray || !vst.handler.open.empty() || !lastHeld)
                std::fprintf (stderr, "8n: with a full queue: %d nested begins, %d stray ends, %d left open, %d begins, %d ends, last value %s\n",
                              vst.handler.nested, vst.handler.stray, int (vst.handler.open.size()), vst.handler.begins - begins3,
                              vst.handler.ends - ends3, lastHeld ? "held" : "lost");
            CHECK (!vst.handler.nested && !vst.handler.stray && !vst.handler.outside && vst.handler.open.empty() && lastHeld);
            CHECK (vst.handler.begins == begins3 + 2 && vst.handler.ends == ends3 + 2);
            // The queue was full (it holds 8191 events) when the host deactivated, and every one of them reached the
            // host before the deactivation's end.
            CHECK (!vst.handler.endsAt.empty() && vst.handler.endsAt[0].first == ParamID (cutoff) &&
                   vst.handler.endsAt[0].second - queuedFrom == 8191);
        });
        std::printf ("ok  a drag across host deactivations, even a repeated one or one with a full queue, goes on as one new edit and ends once\n");
    }
#endif

    if (section ("8m"))
    {
        // Either stage of writing to a supplied VST3 output list can run out of space.
        auto random = initState;
        setValue (random, tbmpc::ParamId::seedMode, 0);
        bool allRecovered = true;
        for (bool refuseQueue : {true, false})
        {
            for (auto button : {tbmpc::ParamId::regen, tbmpc::ParamId::seedBack})
            {
                VstSynth vst;
                loadVst (vst, random);
                auto play = vstContext ({true, false, 0, 120, 0});
                auto stop = vstContext ({false, false, 0, 120, 0});
                // Three played seeds give Seed Back two choices, so a repeated action is observable.
                for (int i = 0; i < 3; ++i)
                {
                    processVst (vst, 128, {}, {}, &play);
                    processVst (vst, 128, {}, {}, &stop);
                }
                const auto before = valueIn (saveVst (vst), tbmpc::ParamId::seed);
                auto& refusal = refuseQueue ? vst.outChanges.refuseQueueFor : vst.outChanges.refusePointFor;
                refusal = button;
                processVst (vst, 128, {{button, 0, 1.0}}, {}, &stop);
                const auto pressed = valueIn (saveVst (vst), tbmpc::ParamId::seed);
                CHECK (pressed != before);
                refusal = kNoParamId;
                size_t releases = 0;
                for (int i = 0; i < 4; ++i)
                {
                    processVst (vst, 128, {}, {}, &stop);
                    for (size_t j = 0; j < vst.outChanges.used; ++j)
                        if (vst.outChanges.queues[j].id == button)
                            for (const auto& point : vst.outChanges.queues[j].points)
                            {
                                CHECK (point.second == 0);
                                ++releases;
                            }
                }
                const auto after = valueIn (saveVst (vst), tbmpc::ParamId::seed);
                if (releases != 1 || after != pressed)
                {
                    std::fprintf (stderr, "%s after refused %s: %zu releases; seed %.0f -> %.0f\n",
                                  button == tbmpc::ParamId::regen ? "Regen" : "Seed Back", refuseQueue ? "queue" : "point",
                                  releases, pressed, after);
                    allRecovered = false;
                }
            }
        }
        CHECK (allRecovered);
        std::puts ("ok  VST3 retries Regen and Seed Back releases after a parameter queue or point is refused");
    }

    // 9. The same shell as a CLAP, driven through its debug interface: a value the plug-in reports during a panel
    //    drag goes out bracketed once the drag ends, not lost; an edit queue that overflows keeps its gestures
    //    balanced.
    if (section ("9"))
    {
        ClapSynth clap;
        const auto* debug = static_cast<const hdslave_desktop_debug_api_t*> (clap.plugin->get_extension (clap.plugin, "com.hdslave.desktop.debug/1"));
        CHECK (debug && debug->ui_open (clap.plugin));
        int w = 0, h = 0;
        CHECK (debug->ui_render (clap.plugin, panelW, panelH, 1, &w, &h));
        const Mouse mouse = [&] (int kind, float x, float y) { debug->ui_mouse (clap.plugin, kind, x, y, 0, 0, 0.0f, 1); };
        ClapOut sink;
        std::vector<Reported> reported;
        sink.reported = &reported;
        auto block = [&] (const std::vector<Action>& list) {
            ClapEvents events;
            for (const auto& a : list) addClapAction (clap, events, a, 0);
            processClap (clap, events, 0, 256, nullptr, nullptr, nullptr, &sink);
        };
        auto released = [&] {
            for (const auto& r : reported)
                if (r.id == tbmpc::ParamId::regen && r.value == 0.0) return true;
            return false;
        };
        block ({});
        const auto r = layout().slots[tbmpc::ParamId::resonance];
        dragSlot (mouse, int (tbmpc::ParamId::resonance), 20, 2, false);
        block ({});
        Action regen { Action::param, 0 };
        regen.name = "Regen";
        regen.normalized = 1.0;
        reported.clear();
        block ({ regen });
        const bool duringDrag = released();
        mouse (2, r.x + r.w / 2.0f, r.y + r.h / 2.0f - 20);
        block ({});
        CHECK (!duringDrag && released() && sink.begins == sink.ends);

        sink.begins = sink.ends = 0;
        dragPad (mouse, 1200);
        block ({});
        block ({});
        CHECK (sink.begins == 2 && sink.begins == sink.ends);
        debug->ui_close (clap.plugin);
        std::printf ("ok  CLAP: a value reported during a panel drag goes out after it; an overflowing pad drag stays balanced\n");
    }


    if (section ("9b"))
    {
        // One free output slot per flush. A generated seed needs a begin, value and end.
        ClapSynth clap;
        auto random = initState;
        setValue(random,tbmpc::ParamId::seedMode,0);
        loadClap(clap,random);
        ClapOut sink;
        std::vector<Reported> reported;
        sink.reported=&reported;
        auto generate=[&]() {
            double before=0, after=0;
            CHECK(clap.params->get_value(clap.plugin,tbmpc::ParamId::seed,&before));
            for (int i=0;i<4;++i)
            {
                Action regen{Action::param,0};
                regen.name="Regen"; regen.normalized=1;
                ClapEvents events;
                addClapAction(clap,events,regen,0);
                sink.capacity=0;
                processClap(clap,events,0,64,nullptr,nullptr,nullptr,&sink);
                CHECK(clap.params->get_value(clap.plugin,tbmpc::ParamId::seed,&after));
                if (after!=before) break;
            }
            CHECK(after!=before);
            return after;
        };
        clap_output_events_t out{&sink,ClapOut::push};
        auto flush=[&]() { sink.capacity=1; clap.params->flush(clap.plugin,nullptr,&out); };
        const double seed=generate();
        for (int i=0;i<8;++i) flush();
        CHECK(reported.size()==2 && sink.unrecordedSeeds==1 && sink.begins==2 && sink.ends==2);
        CHECK(std::any_of(reported.begin(),reported.end(),[&](const Reported& event){
            return event.id==tbmpc::ParamId::seed && event.value==seed;
        }));
        CHECK(std::any_of(reported.begin(),reported.end(),[](const Reported& event){
            return event.id==tbmpc::ParamId::regen && event.value==0;
        }));
        generate();
        flush(); // begin accepted, value still pending
        loadClap(clap,initState);
        flush(); flush();
        CHECK(reported.size()==2 && sink.begins==3 && sink.ends==3);
        // Retrying the Seed Back release must not walk the seed history a second time.
        Action back {Action::param, 0};
        back.name = "Seed Back";
        back.normalized = 1;
        ClapEvents events;
        addClapAction (clap, events, back, 0);
        reported.clear();
        sink.capacity = 0;
        processClap (clap, events, 0, 64, nullptr, nullptr, nullptr, &sink);
        double seedAfterBack = 0, seedAfterRetry = 0;
        CHECK (clap.params->get_value (clap.plugin, tbmpc::ParamId::seed, &seedAfterBack));
        for (int i = 0; i < 12; ++i) flush();
        CHECK (clap.params->get_value (clap.plugin, tbmpc::ParamId::seed, &seedAfterRetry) && seedAfterBack == seedAfterRetry);
        CHECK (std::count_if (reported.begin(), reported.end(), [](const Reported& event) {
            return event.id == tbmpc::ParamId::seedBack && event.value == 0;
        }) == 1);
        CHECK (sink.begins == sink.ends);
        std::puts("ok  seed and button reports survive one-slot output and recalls");
    }

    if (section ("9c"))
    {
        // A callback holding the previous revision cannot overwrite a recalled seed.
        tbmpc::ParameterValue parameter;
        parameter.recall(12,2);
        CHECK(parameter.publish(13,2));
        parameter.recall(14,4);
        CHECK(!parameter.publish(15,2) && parameter.load()==14);
        ClapSynth clap;
        auto mapped=initState;
        setCc(mapped,74,tbmpc::ParamId::cutoff);
        loadClap(clap,mapped);
        auto cut=initState;
        cut.pop_back();
        CHECK(!tryLoadClap(clap,cut) && saveClap(clap)==mapped);
        auto future=initState;
        uint32_t version=4;
        std::memcpy(future.data()+16,&version,sizeof(version));
        CHECK(!tryLoadClap(clap,future) && saveClap(clap)==mapped);
        auto legacy=initState;
        legacy.resize(12+innerSizeOf(legacy)); // HDSD v1 with no CC table
        CHECK(tryLoadClap(clap,legacy) && saveClap(clap)==initState);
        std::puts("ok  incomplete project state leaves settings untouched and a map-free state clears MIDI Learn");
    }

    if (section ("9d"))
    {
        const auto resonance = tbmpc::ParamId::resonance;
        EditTrace reference;
        struct Wake { bool main = false, flush = false, audio = false; };
        static const clap_host_params_t hostParams {
            [](const clap_host_t*, clap_param_rescan_flags) {},
            [](const clap_host_t*, clap_id, clap_param_clear_flags) {},
            [](const clap_host_t* h) {
                auto& wake = *static_cast<Wake*>(h->host_data);
                CHECK (!wake.audio); // request_flush belongs outside the audio callback
                wake.flush = true;
            },
        };
        for (int initialCapacity : {-1, 0, 1})
        {
            Wake wake;
            clap_host_t host = clapHost;
            host.host_data = &wake;
            host.request_callback = [](const clap_host_t* h) { static_cast<Wake*>(h->host_data)->main = true; };
            host.get_extension = [](const clap_host_t*, const char* id) -> const void* {
                return std::strcmp (id, CLAP_EXT_PARAMS) == 0 ? &hostParams : nullptr;
            };
            ClapSynth clap (&host);
            const auto* ui = static_cast<const hdslave_desktop_debug_api_t*> (clap.plugin->get_extension (clap.plugin, "com.hdslave.desktop.debug/1"));
            CHECK (ui && ui->ui_open (clap.plugin));
            int w = 0, h = 0;
            CHECK (ui->ui_render (clap.plugin, panelW, panelH, 1, &w, &h));
            const Mouse mouse = [&](int kind, float x, float y) { ui->ui_mouse (clap.plugin, kind, x, y, 0, 0, 0.0f, 1); };
            ClapOut sink;
            EditTrace edits;
            sink.edits = &edits;
            clap_output_events_t out {&sink, ClapOut::push};
            ClapEvents empty;
            auto block = [&](int room) {
                sink.capacity = room;
                processClap (clap, empty, 0, 128, nullptr, nullptr, nullptr, &sink);
            };
            auto drain = [&] {
                // This is more callbacks than the entire edit. Duplicate retries are captured too.
                for (int i = 0; i < 32; ++i)
                {
                    block (1);
                    sink.capacity = 1;
                    clap.params->flush (clap.plugin, nullptr, &out);
                }
            };
            auto value = [&](clap_id id) {
                double plain = 0;
                CHECK (clap.params->get_value (clap.plugin, id, &plain));
                return plain;
            };
            block (-1);
            edits.clear();

            const double before = value (resonance);
            dragSlot (mouse, int (resonance), 20, 2);
            block (initialCapacity);
            CHECK (value (resonance) != before); // the engine hears the drag even if the host has no room
            dragPad (mouse, 4);
            block (initialCapacity);
            drain();
            if (initialCapacity < 0)
            {
                reference = edits;
                CHECK (reference.size() == 2);
                for (auto id : {tbmpc::ParamId::cutoff, resonance})
                {
                    const auto& axis = reference.at (id);
                    // The knob and then the pad both edit Resonance before the first blocked gesture can drain.
                    const int gestures = id == resonance ? 2 : 1;
                    CHECK (std::count (axis.begin(), axis.end(), std::make_pair (uint16_t (CLAP_EVENT_PARAM_GESTURE_BEGIN), 0.)) == gestures);
                    CHECK (std::count (axis.begin(), axis.end(), std::make_pair (uint16_t (CLAP_EVENT_PARAM_GESTURE_END), 0.)) == gestures);
                    CHECK (axis[axis.size()-2].first == CLAP_EVENT_PARAM_VALUE
                           && std::abs (axis[axis.size()-2].second - value (id)) < 1e-6);
                }
            }
            else CHECK (edits == reference);

            if (initialCapacity == 1)
            {
                // A sustained drag can exceed the pending-output queue. Each axis
                // still delivers its final value inside one complete gesture.
                edits.clear();
                dragPad (mouse, 1200);
                block (0);
                block (0);
                block (-1);
                block (-1);
                CHECK (edits.size() == 2);
                for (auto id : {tbmpc::ParamId::cutoff, resonance})
                {
                    const auto& axis = edits.at (id);
                    CHECK (axis.size() >= 3 && axis.front().first == CLAP_EVENT_PARAM_GESTURE_BEGIN
                           && axis.back().first == CLAP_EVENT_PARAM_GESTURE_END);
                    CHECK (std::all_of (axis.begin()+1, axis.end()-1, [](const auto& event) {
                        return event.first == CLAP_EVENT_PARAM_VALUE;
                    }));
                    CHECK (std::abs (axis[axis.size()-2].second - value (id)) < 1e-6);
                }

                // Recall retires old values, including one queued between an accepted begin and its end.
                edits.clear();
                dragSlot (mouse, int (resonance), 10, 1);
                block (1);
                CHECK (edits[resonance].size() == 1 && edits[resonance][0].first == CLAP_EVENT_PARAM_GESTURE_BEGIN);
                loadClap (clap, initState);
                drain();
                CHECK (edits[resonance].size() == 2 && edits[resonance][1].first == CLAP_EVENT_PARAM_GESTURE_END);
                CHECK (value (resonance) == before);

                // A delayed host notification must never inject its original knob value a second time.
                dragSlot (mouse, int (resonance), 20, 2);
                block (0);
                ClapEvents automation;
                Action overrideValue {Action::param, 0};
                overrideValue.name = "Resonance";
                overrideValue.normalized = 0.125;
                addClapAction (clap, automation, overrideValue, 0);
                processClap (clap, automation, 0, 128, nullptr, nullptr, nullptr, &sink);
                drain();
                CHECK (value (resonance) == 0.125);

                // Some hosts keep processing enabled but only run flushes on request.
                // Give the first flush one slot, then honor exactly the callbacks Slink asks for.
                auto serviceRequests = [&](int slots) {
                    for (int i = 0; i < 32 && (wake.main || wake.flush); ++i)
                    {
                        if (wake.main)
                        {
                            wake.main = false;
                            clap.plugin->on_main_thread (clap.plugin);
                        }
                        if (wake.flush)
                        {
                            wake.flush = false;
                            sink.capacity = slots;
                            wake.audio = true;
                            clap.params->flush (clap.plugin, nullptr, &out);
                            wake.audio = false;
                        }
                    }
                    CHECK (!wake.main && !wake.flush);
                };
                serviceRequests (-1);
                edits.clear();
                dragSlot (mouse, int (resonance), 12, 1);
                wake.flush = true;
                serviceRequests (1);
                const auto& final = edits[resonance];
                CHECK (final.size() == 3 && final[0].first == CLAP_EVENT_PARAM_GESTURE_BEGIN
                       && final[1].first == CLAP_EVENT_PARAM_VALUE && final[2].first == CLAP_EVENT_PARAM_GESTURE_END);
                CHECK (std::abs (final[1].second - value (resonance)) < 1e-6);
            }
            ui->ui_close (clap.plugin);
        }
        std::puts ("ok  desktop knob and pad automation survive zero or one free output slot, recall and later automation");
    }

    // 9e. A value the host sets wins over one the plug-in has not told it yet: a panel edit (in the same block, or kept
    //     from a block whose output the host refused), a learned CC before it in the block (or kept the same way), or
    //     a seed the panel's Regen set. Told after the host's own value, the older one would leave the host's copy on
    //     it while the plug-in plays the host's.
    if (section ("9e"))
    {
        ClapSynth clap;
        auto mapped = initState;
        setCc (mapped, 74, tbmpc::ParamId::resonance);
        loadClap (clap, mapped);
        const auto* debug = static_cast<const hdslave_desktop_debug_api_t*> (clap.plugin->get_extension (clap.plugin, "com.hdslave.desktop.debug/1"));
        CHECK (debug && debug->ui_open (clap.plugin));
        int w = 0, h = 0;
        CHECK (debug->ui_render (clap.plugin, panelW, panelH, 1, &w, &h));
        const Mouse mouse = [&] (int kind, float x, float y) { debug->ui_mouse (clap.plugin, kind, x, y, 0, 0, 0.0f, 1); };
        const auto resonance = tbmpc::ParamId::resonance, seed = tbmpc::ParamId::seed;
        std::map<clap_id, double> copy; // the host's copy: the values it sends, then the ones the plug-in reports
        ClapOut sink;
        std::vector<Reported> reported;
        sink.reported = &reported;
        auto block = [&] (const std::vector<Action>& list, int capacity) {
            ClapEvents events;
            for (const auto& a : list)
            {
                addClapAction (clap, events, a, 0);
                if (a.kind == Action::param) copy[clap.named (a.name).id] = plainOf (clap.named (a.name), a.normalized);
            }
            reported.clear();
            sink.capacity = capacity;
            processClap (clap, events, 0, 256, nullptr, nullptr, nullptr, &sink);
            for (const auto& r : reported) copy[r.id] = r.value;
        };
        auto set = [] (const char* name, double normalized) {
            Action a { Action::param, 0 };
            a.name = name;
            a.normalized = normalized;
            return a;
        };
        auto cc = [] (int value) {
            Action a { Action::cc, 0 };
            a.controller = 74;
            a.value = value;
            return a;
        };
        bool allAgree = true;
        auto agrees = [&] (const char* what, clap_id id, double expected) {
            double value = 0;
            CHECK (clap.params->get_value (clap.plugin, id, &value));
            const auto known = copy.find (id);
            // The plug-in keeps its values as floats; a report carries the value it was given.
            if (float (value) == float (expected) && known != copy.end() && float (known->second) == float (value)) return;
            std::fprintf (stderr, "9e, %s: the plug-in has %.9g (expected %.9g), the host's copy %.9g\n", what, value, expected,
                          known != copy.end() ? known->second : -1.0);
            allAgree = false;
        };
        const auto& res = clap.named ("Resonance");
        auto ccValue = [&] (int value) { return res.min + double (value) / 127.0 * (res.max - res.min); };
        block ({}, -1);

        dragSlot (mouse, int (resonance), 20, 2);
        block ({ set ("Resonance", 0.25) }, -1);
        agrees ("a drag, then the host's value in the same block", resonance, plainOf (res, 0.25));

        dragSlot (mouse, int (resonance), -30, 3);
        block ({}, 0);
        block ({ set ("Resonance", 0.6) }, 0);
        block ({}, -1);
        block ({}, -1);
        agrees ("a refused drag, then the host's value", resonance, plainOf (res, 0.6));

        block ({ cc (100), set ("Resonance", 0.1) }, -1);
        agrees ("a learned CC, then the host's value", resonance, plainOf (res, 0.1));
        block ({ set ("Resonance", 0.3), cc (90) }, -1);
        agrees ("the host's value, then a learned CC", resonance, ccValue (90));

        block ({ cc (20) }, 0);
        block ({ set ("Resonance", 0.9) }, 0);
        block ({}, -1);
        agrees ("a refused learned CC, then the host's value", resonance, plainOf (res, 0.9));

        double before = 0;
        CHECK (clap.params->get_value (clap.plugin, seed, &before));
        const auto key = layout().regenKey;
        mouse (0, key.x + key.w / 2, key.y + key.h / 2);
        mouse (2, key.x + key.w / 2, key.y + key.h / 2);
        double rolled = 0;
        CHECK (clap.params->get_value (clap.plugin, seed, &rolled) && rolled != before
               && rolled != plainOf (clap.named ("Seed"), 0.5));
        block ({ set ("Seed", 0.5) }, -1);
        agrees ("a seed the panel rolled, then the host's", seed, plainOf (clap.named ("Seed"), 0.5));

        // A seed the panel rolled, then the host's in a flush: the plug-in yields at once and does not tell the host's
        // own value back as an edit of its own (a host recording automation would take it for the user's).
        mouse (0, key.x + key.w / 2, key.y + key.h / 2);
        mouse (2, key.x + key.w / 2, key.y + key.h / 2);
        {
            ClapEvents events;
            addClapAction (clap, events, set ("Seed", 0.75), 0);
            copy[seed] = plainOf (clap.named ("Seed"), 0.75);
            clap_input_events_t in { &events, ClapEvents::size, ClapEvents::get };
            clap_output_events_t out { &sink, ClapOut::push };
            reported.clear();
            sink.capacity = -1;
            clap.params->flush (clap.plugin, &in, &out);
            for (const auto& r : reported) copy[r.id] = r.value;
            const bool toldBack = std::any_of (reported.begin(), reported.end(), [&] (const Reported& r) { return r.id == seed; });
            if (toldBack) std::fprintf (stderr, "9e: a flush told the host's own seed back\n");
            allAgree = allAgree && !toldBack;
        }
        agrees ("a seed the panel rolled, then the host's in a flush", seed, plainOf (clap.named ("Seed"), 0.75));

        // A burst of learned CCs past the block's room for mapped values, the host's value before its last message:
        // that message's value goes to the place of the last one that fitted, before the host's, which wins.
        {
            std::vector<Action> burst;
            for (int i = 0; i < int (4096 + 1); ++i) burst.push_back (cc (i % 128));
            burst.insert (burst.end() - 1, set ("Resonance", 0.45));
            burst.back() = cc (5);
            block (burst, -1);
        }
        agrees ("a learned-CC burst past the block's room around the host's value", resonance, plainOf (res, 0.45));

        // A panel edit after the host's value is told as before.
        dragSlot (mouse, int (resonance), 40, 2);
        block ({}, -1);
        double dragged = 0;
        CHECK (clap.params->get_value (clap.plugin, resonance, &dragged) && dragged != plainOf (res, 0.9));
        agrees ("a later drag", resonance, dragged);
        CHECK (allAgree && sink.begins == sink.ends);
        debug->ui_close (clap.plugin);
        std::puts ("ok  CLAP: the host's own value wins over a panel edit, learned CC or panel seed it has not been told");
    }

    // 9f. A Regen or Seed Back press that reaches an inactive plug-in does nothing, and the button reports itself
    //     released, so the host's copy does not stay pressed: also when a release from an active block waits for room.
    if (section ("9f"))
    {
        ClapSynth clap;
        ClapOut sink;
        std::vector<Reported> reported;
        sink.reported = &reported;
        std::map<clap_id, double> copy;
        auto press = [&] (const char* name) {
            Action a { Action::param, 0 };
            a.name = name;
            a.normalized = 1.0;
            return a;
        };
        auto apply = [&] (const std::vector<Action>& list, ClapEvents& events) {
            for (const auto& a : list)
            {
                addClapAction (clap, events, a, 0);
                copy[clap.named (a.name).id] = plainOf (clap.named (a.name), a.normalized);
            }
        };
        auto flush = [&] (const std::vector<Action>& list, int capacity) {
            ClapEvents events;
            apply (list, events);
            clap_input_events_t in { &events, ClapEvents::size, ClapEvents::get };
            clap_output_events_t out { &sink, ClapOut::push };
            reported.clear();
            sink.capacity = capacity;
            clap.params->flush (clap.plugin, &in, &out);
            for (const auto& r : reported) copy[r.id] = r.value;
        };
        bool released = true;
        auto check = [&] (const char* what, clap_id id) {
            double value = 1;
            CHECK (clap.params->get_value (clap.plugin, id, &value));
            if (value == 0 && copy.count (id) && copy[id] == 0) return;
            std::fprintf (stderr, "9f, %s: the plug-in has %.9g, the host's copy %.9g\n", what, value, copy.count (id) ? copy[id] : -1.0);
            released = false;
        };
        const auto regen = tbmpc::ParamId::regen, back = tbmpc::ParamId::seedBack;
        // A release the host refused in an active block, then the same button pressed again while inactive.
        {
            ClapEvents events;
            apply ({ press ("Regen") }, events);
            reported.clear();
            sink.capacity = 0;
            processClap (clap, events, 0, 64, nullptr, nullptr, nullptr, &sink);
        }
        clap.plugin->stop_processing (clap.plugin);
        clap.plugin->deactivate (clap.plugin);
        flush ({ press ("Regen") }, -1);
        check ("a refused release, then a press while inactive", regen);
        flush ({ press ("Seed Back") }, -1);
        check ("a press while inactive", back);
        CHECK (clap.plugin->activate (clap.plugin, rate, 1, maxBlock) && clap.plugin->start_processing (clap.plugin));
        CHECK (released && sink.begins == sink.ends);
        std::puts ("ok  CLAP: a button pressed while inactive reports itself released");
    }

    // 10. MIDI, both formats.
    {
        auto notesState = initState;
        setValue (notesState, tbmpc::ParamId::mode, 1.0f);
        if (section ("10a"))
        {
            // a. A note's off, and a note's on, in a VST3 zero-sample call: taken as the CLAP takes them at the next
            //    block's start, not dropped (a stuck note, a lost one).
            ClapSynth clap;
            VstSynth vst;
            loadClap (clap, notesState);
            loadVst (vst, notesState);
            Render a = blank (16 * 512), b = blank (16 * 512);
            for (int k = 0; k < 16; ++k)
            {
                ClapEvents events;
                std::vector<Event> notes;
                if (k == 0) addClapAction (clap, events, noteAt (0, true, 48, 7), 0), notes.push_back (vstNote (true, 0, 48, 0.7f, 7));
                if (k == 4) addClapAction (clap, events, noteAt (0, false, 48, 7), 0);
                if (k == 8) addClapAction (clap, events, noteAt (0, true, 52, 8), 0);
                if (k == 12) addClapAction (clap, events, noteAt (0, false, 52, 8), 0);
                if (k == 4) processVst (vst, 0, {}, { vstNote (false, 0, 48, 0.0f, 7) }, nullptr);
                if (k == 8) processVst (vst, 0, {}, { vstNote (true, 0, 52, 0.7f, 8) }, nullptr);
                if (k == 12) processVst (vst, 0, {}, { vstNote (false, 0, 52, 0.0f, 8) }, nullptr);
                processClap (clap, events, k * 512, 512, nullptr, a.left.data() + k * 512, a.right.data() + k * 512, nullptr);
                processVst (vst, 512, {}, notes, nullptr, b.left.data() + k * 512, b.right.data() + k * 512);
            }
            CHECK (rms (a, 8 * 512, 12 * 512) > 0.02 && rms (a, 14 * 512, 16 * 512) < 1.0e-4);
            CHECK (firstDifference (a, b) < 0);
            std::printf ("ok  notes in a zero-sample VST3 call: offs and ons as the CLAP takes them\n");
        }
        if (section ("10b"))
        {
            // b. Play from a little past a step (beat 0.1, 1/16 steps): the same pattern at every buffer size.
            const int frames = 4 * second;
            const auto ref = clapScript (initState, {}, frames, 64, true, 0.1);
            CHECK (peak (ref) > 0.05);
            for (int block : { 128, 512, 4096 })
                CHECK (firstDifference (ref, clapScript (initState, {}, frames, block, true, 0.1)) < 0);
            CHECK (firstDifference (ref, vstScript (initState, {}, frames, 4096, true, 0.1)) < 0);
            std::printf ("ok  a Play landing mid-step starts the same pattern at 64 to 4096-sample blocks\n");
        }
        if (section ("10c"))
        {
            // c. Reset All Controllers (CC 121) centres the bend and the wheel, as their own centre values do.
            const auto reset = clapScript (notesState, { bendAt (0, 16383), ccAt (1, 1, 127), ccAt (2048, 121, 0), noteAt (4096, true, 45) }, 3 * 4096, 256);
            const auto centred = clapScript (notesState, { bendAt (0, 16383), ccAt (1, 1, 127), bendAt (2048, 8192), ccAt (2049, 1, 0), noteAt (4096, true, 45) }, 3 * 4096, 256);
            CHECK (peak (reset) > 0.05 && firstDifference (reset, centred) < 0);
            CHECK (firstDifference (reset, vstScript (notesState, { bendAt (0, 16383), ccAt (1, 1, 127), ccAt (2048, 121, 0), noteAt (4096, true, 45) }, 3 * 4096, 256)) < 0);
            std::printf ("ok  CC 121 centres the bend and the mod wheel\n");
        }
        if (section ("10d"))
        {
            // d. Sequence mode: All Sound Off (CC 120) and a choke of every key shut the sequencer's gate until its
            //    next step. 120 BPM, 1/16 steps of 6000 samples, Gate at its longest.
            auto longGates = initState;
            setValue (longGates, tbmpc::ParamId::gate, 0.95f);
            std::vector<Action> panic;
            for (int step = 0; step < 32; ++step)
                panic.push_back (ccAt (step * 6000 + 1500, 120, 0));
            const int frames = 32 * 6000;
            const auto plain = clapScript (longGates, {}, frames, 256, true);
            const auto panicked = clapScript (longGates, panic, frames, 256, true);
            double inPlain = 0.0, inPanicked = 0.0;
            for (int step = 0; step < 32; ++step)
                inPlain += rms (plain, step * 6000 + 2500, step * 6000 + 5500), inPanicked += rms (panicked, step * 6000 + 2500, step * 6000 + 5500);
            CHECK (inPlain > 0.2 && inPanicked < 0.02 * inPlain);
            CHECK (firstDifference (panicked, vstScript (longGates, panic, frames, 256, true)) < 0);
            // The choke of every key, as a CLAP host sends it.
            Render choked = blank (frames);
            {
                ClapSynth clap;
                loadClap (clap, longGates);
                for (int start = 0; start < frames; start += 500)
                {
                    ClapEvents events;
                    if (start % 6000 == 1500)
                    {
                        clap_event_note_t e {};
                        e.header = { sizeof (e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_CHOKE, 0 };
                        e.note_id = -1, e.port_index = -1, e.channel = -1, e.key = -1;
                        events.add (e);
                    }
                    const auto transport = clapTransport ({ true, false, start / rate * 2.0, 120.0, int64_t (start) });
                    processClap (clap, events, start, 500, &transport, choked.left.data() + start, choked.right.data() + start, nullptr);
                }
            }
            double inChoked = 0.0;
            for (int step = 0; step < 32; ++step) inChoked += rms (choked, step * 6000 + 2500, step * 6000 + 5500);
            CHECK (inChoked < 0.02 * inPlain);
            std::printf ("ok  All Sound Off and a choke of every key shut the sequencer's gate\n");
        }
        if (section ("10e"))
        {
            // e. Two notes of one key under different ids: the first one's off leaves the second sounding.
            const std::vector<Action> script { noteAt (0, true, 50, 1), noteAt (9600, true, 50, 2), noteAt (19200, false, 50, 1), noteAt (48000, false, 50, 2) };
            const auto clap = clapScript (notesState, script, 60000, 256);
            CHECK (rms (clap, 24000, 44000) > 0.02 && rms (clap, 52000, 60000) < 1.0e-4);
            CHECK (firstDifference (clap, vstScript (notesState, script, 60000, 256)) < 0);
            // Without ids (hdslaveOS, MIDI), the key's off ends it.
            const auto plain = clapScript (notesState, { noteAt (0, true, 50), noteAt (9600, true, 50), noteAt (19200, false, 50) }, 60000, 256);
            CHECK (rms (plain, 24000, 44000) < 1.0e-4);
            std::printf ("ok  note-offs match the note id when the host sends one\n");
        }
        if (section ("10k"))
        {
            // A wildcard release on channel two must uncover the older note on channel one.
            for (int command : {120,123})
            {
                auto second=noteAt(4096,true,55,27);
                second.channel=1;
                auto release=ccAt(8192,command,0);
                release.channel=1;
                const auto first=noteAt(0,true,55,27);
                const std::vector<Action> play{first,second,release,noteAt(16384,false,55,27)};
                const auto clap=clapScript(notesState,play,24576,128);
                CHECK(rms(clap,10240,15360)>.01 && rms(clap,20480,24576)<1.e-4);
                CHECK(firstDifference(clap,vstScript(notesState,play,24576,512))<0);
            }
            // Releasing the newest of two distinct IDs on one pitch restores the older one.
            const std::vector<Action> overlap{noteAt(0,true,50,1),noteAt(4096,true,50,2),
                noteAt(8192,false,50,2),noteAt(16384,false,50,1)};
            const auto held=clapScript(notesState,overlap,24576,128);
            CHECK(rms(held,10240,15360)>.01 && rms(held,20480,24576)<1.e-4);
            CHECK(firstDifference(held,vstScript(notesState,overlap,24576,512))<0);
            const std::vector<Action> tap{noteAt(0,true,50,1),noteAt(0,false,50,1)};
            const auto shortNote=clapScript(notesState,tap,4096,37);
            const auto gate=clapScript(notesState,{noteAt(0,true,50,1),noteAt(128,false,50,1)},4096,128);
            CHECK(peak(shortNote)>.01 && firstDifference(shortNote,gate)<0);
            CHECK(firstDifference(shortNote,vstScript(notesState,tap,4096,256))<0);
            std::puts("ok  overlapping notes, per-channel panic, and a same-sample tap agree in both formats");
        }
        if (section ("10f"))
        {
            // f. A MIDI-learned CC 1 moves its parameter, not the mod wheel as well: the same sound as CC 2 learned.
            auto one = notesState, two = notesState;
            setCc (one, 1, tbmpc::ParamId::volume);
            setCc (two, 2, tbmpc::ParamId::volume);
            std::vector<Action> a { noteAt (0, true, 45) }, b { noteAt (0, true, 45) };
            for (int f = 100, v = 0; f < 20000; f += 300, v = (v + 9) % 128) a.push_back (ccAt (f, 1, v)), b.push_back (ccAt (f, 2, v));
            const auto byOne = clapScript (one, a, 24000, 256), byTwo = clapScript (two, b, 24000, 256);
            CHECK (peak (byOne) > 0.02 && firstDifference (byOne, byTwo) < 0);
            CHECK (firstDifference (byOne, vstScript (one, a, 24000, 256)) < 0);
            std::printf ("ok  a learned CC 1 is that parameter alone\n");
        }
        if (section ("10g"))
        {
            // g. More learned-CC messages than one block can merge: the parameter ends at the last one's value.
            auto mapped = initState;
            setCc (mapped, 74, tbmpc::ParamId::cutoff);
            ClapSynth clap;
            loadClap (clap, mapped);
            ClapEvents events;
            for (int i = 0; i < 8192; ++i)
            {
                Action cc = ccAt (0, 74, i == 8191 ? 120 : i % 100);
                addClapAction (clap, events, cc, uint32_t (i / 2));
            }
            processClap (clap, events, 0, 4096, nullptr, nullptr, nullptr, nullptr);
            CHECK (std::fabs (valueIn (saveClap (clap), tbmpc::ParamId::cutoff) - 120.0f / 127.0f) < 1.0e-6f);
            std::printf ("ok  a burst of learned-CC messages ends at its last value\n");
        }
        if (section ("10h"))
        {
            // h. The VST3's controller lookup refuses channels outside 1 - 16.
            VstSynth vst (false);
            ParamID id = 0;
            CHECK (vst.midi->getMidiControllerAssignment (0, 16, kCtrlModWheel, id) == kResultFalse);
            CHECK (vst.midi->getMidiControllerAssignment (0, -1, kCtrlModWheel, id) == kResultFalse);
            CHECK (vst.midi->getMidiControllerAssignment (0, 15, kCtrlModWheel, id) == kResultTrue);
            std::printf ("ok  the controller lookup checks its channel\n");
        }
        if (section ("10i"))
        {
            // i. A state saved by the MPC or SP-16 build carries no MIDI Learn map: loading it clears the old one.
            //    And a state load disarms an armed Learn, which would otherwise learn into the new project.
            auto mapped = initState;
            setCc (mapped, 74, tbmpc::ParamId::cutoff);
            const std::vector<uint8_t> raw (mapped.begin() + 12, mapped.begin() + 12 + innerSizeOf (mapped));
            ClapSynth clap;
            loadClap (clap, mapped);
            loadClap (clap, raw);
            CHECK (ccIn (saveClap (clap), 74) == CLAP_INVALID_ID);
            const auto* debug = static_cast<const hdslave_desktop_debug_api_t*> (clap.plugin->get_extension (clap.plugin, "com.hdslave.desktop.debug/1"));
            CHECK (debug && debug->ui_open (clap.plugin));
            int w = 0, h = 0;
            CHECK (debug->ui_render (clap.plugin, panelW, panelH, 1, &w, &h));
            const Mouse mouse = [&] (int kind, float x, float y) { debug->ui_mouse (clap.plugin, kind, x, y, 0, 0, 0.0f, 1); };
            clickRect (mouse, layout().tools[size_t (hdslave_desktop::Item::Learn)]);
            dragSlot (mouse, int (tbmpc::ParamId::cutoff), 0, 0);
            loadClap (clap, initState);
            ClapEvents events;
            addClapAction (clap, events, ccAt (0, 74, 90), 0);
            processClap (clap, events, 0, 256, nullptr, nullptr, nullptr, nullptr);
            CHECK (ccIn (saveClap (clap), 74) == CLAP_INVALID_ID);
            debug->ui_close (clap.plugin);
            std::printf ("ok  a state without a map clears MIDI Learn's, and a state load disarms Learn\n");
        }
    }

    vstFactory->release();
    clapEntry->deinit();
    std::puts ("PASS: Slink's VST3 plays, reports, saves and loads as its CLAP does");
    return 0;
}
