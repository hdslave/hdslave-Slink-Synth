// Long random songs of all a player does to the pattern, each step held after every move against a plain model of it
// (../../tests/pattern_model.h, which the MPC and SP-16 editions' tests share). Steps are edited as the editor's score
// edits them: this links the instrument itself and uses the editor's own way into it (slink_panel_access.h).
#include "../src/tb3po.h"
#include "../src/melodee_screen.h"
#include "slink_panel_access.h"
#include "../../tests/pattern_model.h"

#include <cstring>

extern "C" const clap_plugin_entry_t hdslave_inner_clap_entry;

namespace
{
using namespace slink;

// The instrument publishes its score for a host with a screen, as the desktop shell is one.
const melodee_screen_host_t screen {[] (const void*, uint32_t) {}};
const clap_host_t host {CLAP_VERSION, nullptr, "Slink pattern test", "tests", "", "1",
    [] (const clap_host_t*, const char* id) -> const void* { return std::strcmp (id, MELODEE_SCREEN_CLAP_HOST) ? nullptr : &screen; },
    [] (const clap_host_t*) {}, [] (const clap_host_t*) {}, [] (const clap_host_t*) {}};

struct SongPlayer final : pattern_model::Player
{
    static constexpr double rate = 48000, bpm = 480;
    static constexpr uint32_t step = 1500, block = 128; // frames
    const clap_plugin_factory_t* factory = static_cast<const clap_plugin_factory_t*> (hdslave_inner_clap_entry.get_factory (CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin_t* plug = nullptr;
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const DesktopPanelAccess* panel = nullptr;
    PatternView view {};
    bool playing = false, ok = factory != nullptr;
    uint64_t place = 0;

    ~SongPlayer() override { close(); }
    void close()
    {
        if (! plug) return;
        plug->stop_processing (plug);
        plug->deactivate (plug);
        plug->destroy (plug);
        plug = nullptr;
    }
    void open() override
    {
        close();
        playing = false;
        plug = factory->create_plugin (factory, &host, factory->get_plugin_descriptor (factory, 0)->id);
        ok &= plug && plug->init (plug) && plug->activate (plug, rate, 1, block) && plug->start_processing (plug);
        params = static_cast<const clap_plugin_params_t*> (plug->get_extension (plug, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state_t*> (plug->get_extension (plug, CLAP_EXT_STATE));
        panel = static_cast<const DesktopPanelAccess*> (plug->get_extension (plug, desktopPanelAccessId));
    }
    void run (bool on, int steps) override
    {
        if (on && ! playing) place = 0;
        playing = on;
        static const clap_input_events_t none {nullptr, [] (const clap_input_events_t*) { return 0u; },
            [] (const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; }};
        static const clap_output_events_t out {nullptr, [] (const clap_output_events_t*, const clap_event_header_t*) { return true; }};
        for (uint32_t left = steps > 0 ? uint32_t (steps) * step : block; left > 0;)
        {
            const uint32_t frames = std::min (left, block);
            float samples[2][block];
            float* channels[] {samples[0], samples[1]};
            clap_audio_buffer_t buffer {};
            buffer.data32 = channels, buffer.channel_count = 2;
            clap_event_transport_t transport {};
            transport.header = {sizeof transport, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
            transport.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | (playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
            transport.tempo = bpm;
            transport.song_pos_beats = playing ? (clap_beattime) std::llround (double (place) * bpm / 60 / rate * CLAP_BEATTIME_FACTOR) : 0;
            clap_process_t process {};
            process.steady_time = -1, process.frames_count = frames, process.transport = &transport;
            process.audio_outputs = &buffer, process.audio_outputs_count = 1;
            process.in_events = &none, process.out_events = &out;
            ok &= plug->process (plug, &process) != CLAP_PROCESS_ERROR;
            place += frames, left -= frames;
        }
        plug->on_main_thread (plug);
        view = panel->readPattern (plug); // as the editor does for each picture
    }
    clap_id id (const char* name) const
    {
        clap_param_info_t info {};
        for (uint32_t i = 0; i < params->count (plug); ++i)
            if (params->get_info (plug, i, &info) && ! std::strcmp (info.name, name)) return info.id;
        return CLAP_INVALID_ID;
    }
    void set (const char* name, double value) override
    {
        clap_event_param_value_t event {};
        event.header = {sizeof event, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        event.param_id = id (name), event.note_id = event.port_index = event.channel = event.key = -1, event.value = value;
        const clap_input_events_t in {&event, [] (const clap_input_events_t*) { return 1u; },
            [] (const clap_input_events_t* list, uint32_t) { return static_cast<const clap_event_header_t*> (list->ctx); }};
        const clap_output_events_t out {nullptr, [] (const clap_output_events_t*, const clap_event_header_t*) { return true; }};
        params->flush (plug, &in, &out);
        run (playing, 0); // the editor shows what the next block publishes
    }
    double value (const char* name) override
    {
        double v = 0;
        ok &= params->get_value (plug, id (name), &v);
        return v;
    }
    // A press on a step turns its switch; a pitch is dragged from where it is. Both show from the next block.
    void edit (pattern_model::Model& model, int s, pattern_model::Lane lane, int value, unsigned) override
    {
        const int was = model.read (s).value[lane];
        if (s >= model.steps) ok &= ! panel->beginStep (plug, s, sp16::StepLane (int (sp16::StepLane::pitch) + lane));
        else if (value != was || lane == pattern_model::pitch)
        {
            ok &= panel->beginStep (plug, s, sp16::StepLane (int (sp16::StepLane::pitch) + lane));
            if (lane == pattern_model::pitch) panel->moveStep (plug, s, value - was);
            panel->endStep (plug);
        }
        model.edit (s, lane, value);
        run (playing, 0);
    }
    std::vector<uint8_t> save() override
    {
        std::vector<uint8_t> data;
        const clap_ostream_t out {&data, [] (const clap_ostream_t* stream, const void* from, uint64_t size) -> int64_t {
            auto& bytes = *static_cast<std::vector<uint8_t>*> (stream->ctx);
            bytes.insert (bytes.end(), static_cast<const uint8_t*> (from), static_cast<const uint8_t*> (from) + size);
            return (int64_t) size;
        }};
        ok &= state->save (plug, &out);
        return data;
    }
    void load (const std::vector<uint8_t>& data) override
    {
        struct Reader { const std::vector<uint8_t>& bytes; size_t at; } reader {data, 0};
        const clap_istream_t in {&reader, [] (const clap_istream_t* stream, void* to, uint64_t size) -> int64_t {
            auto& from = *static_cast<Reader*> (stream->ctx);
            const size_t n = std::min<size_t> (size, from.bytes.size() - from.at);
            std::memcpy (to, from.bytes.data() + from.at, n);
            from.at += n;
            return (int64_t) n;
        }};
        ok &= state->load (plug, &in);
        run (playing, 0);
    }
    // One step's pitch dragged by `semitones`, no block after it.
    void drag (int s, int semitones)
    {
        ok &= panel->beginStep (plug, s, sp16::StepLane::pitch);
        panel->moveStep (plug, s, semitones);
        panel->endStep (plug);
    }
    bool reads (int s, const pattern_model::Reading& wanted, bool) override
    {
        const auto on = [s] (uint32_t bits) { return int ((bits >> s) & 1u); };
        return view.steps > s && view.pitch[s] == wanted.playedPitch && on (view.gates) == wanted.value[pattern_model::gate]
            && on (view.accents) == wanted.value[pattern_model::accent] && on (view.slides) == wanted.value[pattern_model::slide];
    }
};

// An edit ends a mix even where it leaves the seed's saved edits as they were: a mix with one step's pitch of its own, set
// back to the seed's; and a step turned and turned back, no block between, while Density waits over a mix. The seed's own
// pattern is there after both.
bool editBackToSeed (SongPlayer& player)
{
    int met = 0, stays = 0, back = 0;
    pattern_model::Model own;
    auto start = [&] (double mutate) {
        player.set ("Seed Mode", 0), player.set ("Mutate", mutate), player.set ("Density", 3);
        player.run (false, 0), player.run (true, 1), player.run (false, 0);
        own.seed = (int) player.value ("Seed"), own.density = 3, own.scale = 6;
        own.open();
    };
    auto others = [&] {
        std::vector<int> out;
        const auto wanted = own.readings();
        for (int s = 0; s < 32; ++s)
            if (! player.reads (s, wanted[(size_t) s], true)) out.push_back (s);
        return out;
    };
    player.open();
    player.set ("Steps", 32), player.set ("Scale", 6);
    for (int trial = 0; trial < 1500 && met < 12; ++trial)
    {
        start (0.96);
        const auto moved = others();
        if (moved.size() != 1) continue;
        const int s = moved[0], away = player.view.pitch[s] - own.read (s).playedPitch;
        auto wanted = own.read (s);
        wanted.playedPitch += away;
        if (! player.reads (s, wanted, true)) continue; // a switch of its own too
        ++met;
        player.drag (s, -away / 128), player.run (false, 0);
        stays += ! others().empty();
    }
    for (int s = 0; s < 12; ++s)
    {
        start (0.3);
        player.set ("Density", 6);
        player.drag (s, 2), player.drag (s, -2), player.run (false, 0);
        player.ok &= player.value ("Seed Mode") == 1;
        player.set ("Density", 3);
        back += ! others().empty();
    }
    const bool good = met == 12 && stays == 0 && back == 0 && player.ok;
    std::printf ("%s  an edit back to the seed's own: %d of %d mixes play on, %d of 12 under a pattern that waits\n", good ? "ok" : "FAIL", stays, met, back);
    return good;
}
} // namespace

int main (int argc, char** argv)
{
    if (! hdslave_inner_clap_entry.init ("")) return 1;
    SongPlayer player;
    const bool back = editBackToSeed (player);
    const auto songs = pattern_model::playSongs (player, argc > 1 ? std::atoi (argv[1]) : 200, 100);
    player.close();
    hdslave_inner_clap_entry.deinit();
    const bool met = argc > 1 || (songs.mixes >= 400 && songs.mixesEdited >= 100 && songs.editsOverMix >= 40 && songs.mixesBack >= 15
        && songs.waitingMutated >= 20 && songs.loads >= 500 && songs.mixesUndone >= 1);
    std::printf ("%s  pattern songs: %d of %d came to a wrong pattern%s%s\n", songs.wrong == 0 && met && player.ok ? "ok" : "FAIL",
                 songs.wrong, songs.songs, met ? "" : ", and they missed a case they are for", player.ok ? "" : ", and the plug-in refused a call");
    if (argc > 1) std::printf ("    mixes %d, edited %d, edits over one %d, back %d, waiting mutated %d, loads %d, undone %d\n", songs.mixes, songs.mixesEdited,
                               songs.editsOverMix, songs.mixesBack, songs.waitingMutated, songs.loads, songs.mixesUndone);
    return back && songs.wrong == 0 && met && player.ok ? 0 : 1;
}
