// What Slink's 32 steps must be, whatever a player does, and long random songs that hold a plug-in to it.
// tests/host.cpp plays them on the MPC and SP-16 editions, mac-clap/tests/pattern_test.cpp on the desktop: include the
// edition's own tb3po.h first.
//
// The model is what a player could write down: the settings, the edits saved with each seed, and at most one mix. A mix is
// what Play makes in Random with Mutate; it is written out whole and belongs to the seed, Density and scale size it was made
// at. Set those otherwise and the seed's own pattern with its saved edits is there instead; set them back, with nothing
// played or edited meanwhile, and so is the mix. A seed's own pattern comes from a sequencer that has only ever made that
// one (tests/reference.cpp holds those against the applet); nothing else here is the plug-in's.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace pattern_model
{
enum Lane { pitch, gate, accent, slide, lanes };

// A step as a seed makes it, and what a player set on it (semitones added; a switch -1 where the seed's stands).
struct Made { int note = 0, octave = 0; std::array<bool, lanes> on {}; };
struct Edit { int semitones = 0; std::array<int, lanes> set { 0, -1, -1, -1 }; };
template <typename T> using Steps = std::array<T, 32>;
struct Line { Steps<Made> made; Steps<Edit> edits; };

// A step as it reads: its switches, the semitones its pitch is from the seed's own, that pitch, and the one it plays (a
// mix's own until an edit saves it; 1/128 semitone).
struct Reading { std::array<int, lanes> value {}; int savedPitch = 0, playedPitch = 0; };

class Model
{
public:
    int seed = 0, density = 0, scale = 0, steps = 32;
    bool locked = false;
    double mutate = 0;
    std::map<int, Steps<Edit>> saved;

    // A plug-in just opened: its scales are the applet's first and then these.
    void open()
    {
        quantizer = {};
        quantizer.init();
        quantizer.configure (slink::scaleTable[slink::appletDefaultScale]);
        quantizer.configure (slink::scaleTable[scale]);
        mix.reset();
    }
    // This project opened in the plug-in that `before` was the state of: no mix, and that one's scales went before.
    void openIn (const Model& before)
    {
        quantizer = before.quantizer;
        quantizer.configure (slink::scaleTable[scale]);
        mix.reset();
    }
    void setScale (int index) { scale = index, quantizer.configure (slink::scaleTable[index]); }
    bool mixed() const { return mix && mix->seed == seed && mix->density == density && mix->notes == notes(); }
    bool mixHidden() const { return mix && ! mixed(); }

    // A clock came: a mix that does not stand is gone. Stopped, a block takes a typed seed so, but not Density or Scale.
    void clocked() { if (! mixed()) mix.reset(); }
    void blockStopped() { if (mix && mix->seed != seed) mix.reset(); }

    // Play or Regen; `drawn` is the seed a Random one drew.
    void reset (int drawn)
    {
        const Line before = shown();
        mix.reset();
        if (locked) return;
        seed = drawn;
        if (mutate <= 0) return;
        Mix next { shown(), seed, density, notes() };
        slink::TeensyRandom pick;
        pick.randomSeed ((uint32_t) seed + 5u);
        bool kept = false;
        for (size_t s = 0; s < 32; ++s)
            if (pick.between (0, 1000) >= (int) std::lround ((float) mutate * 1000.0f))
                next.line.made[s] = before.made[s], next.line.edits[s] = before.edits[s], kept = true;
        if (kept) mix = next;
    }

    // One step edited. The value it has is no edit, and there is none past Steps.
    void edit (int s, Lane lane, int value)
    {
        if (s >= steps || read (s).value[lane] == value) return;
        if (mixed()) saved[seed] = asSaved();
        mix.reset();
        auto& e = saved[seed][(size_t) s];
        (lane == pitch ? e.semitones : e.set[lane]) = value;
        locked = true;
    }

    // What the seed makes of a step's lane, and the lanes that read otherwise now.
    int own (int s, Lane lane) const { return lane == pitch ? 0 : seedsOwn()[(size_t) s].on[(size_t) lane]; }
    std::vector<std::pair<int, Lane>> changed() const
    {
        std::vector<std::pair<int, Lane>> out;
        const auto now = readings();
        const auto made = seedsOwn();
        for (int s = 0; s < steps; ++s)
            for (int lane = pitch; lane < lanes; ++lane)
                if (now[(size_t) s].value[(size_t) lane] != (lane == pitch ? 0 : (int) made[(size_t) s].on[(size_t) lane])) out.push_back ({ s, Lane (lane) });
        return out;
    }
    // Whether an edit left the seed's saved edits as `before` had them, the mix it was made in undone.
    bool savedAs (const Model& before) const
    {
        Model old = before;
        old.mix.reset();
        const auto x = readings(), y = old.readings();
        for (size_t s = 0; s < 32; ++s)
            if (x[s].value != y[s].value) return false;
        return true;
    }

    Reading read (int s) const { return readings()[(size_t) s]; }
    Steps<Reading> readings() const
    {
        const Line line = shown();
        const Steps<Made> own = mixed() ? seedsOwn() : line.made;
        const Steps<Edit> edits = mixed() ? asSaved() : line.edits;
        Steps<Reading> out;
        for (size_t s = 0; s < 32; ++s)
        {
            for (int lane = gate; lane < lanes; ++lane) out[s].value[(size_t) lane] = plays (line, s, lane);
            out[s].value[pitch] = edits[s].semitones;
            out[s].savedPitch = pitchOf (own[s]) + 128 * edits[s].semitones;
            out[s].playedPitch = pitchOf (line.made[s]) + 128 * line.edits[s].semitones;
        }
        return out;
    }

private:
    struct Mix { Line line; int seed, density, notes; };
    std::optional<Mix> mix;
    slink::Quantizer quantizer; // configured as the plug-in's was: a short scale reads what a longer one left (lookup)

    int notes() const { return slink::scaleTable[scale].count; }
    static bool plays (const Line& line, size_t s, int lane)
    {
        const int set = line.edits[s].set[(size_t) lane];
        return set < 0 ? line.made[s].on[(size_t) lane] : set != 0;
    }
    Steps<Made> seedsOwn() const
    {
        slink::Tb3po t;
        t.start (1);
        t.setScale (scale), t.setDensity (density + 7), t.setSeed ((uint16_t) seed);
        t.regenerate();
        Steps<Made> out;
        for (int s = 0; s < 32; ++s)
            out[(size_t) s] = { t.note (s), t.octaveUp (s) ? 1 : t.octaveDown (s) ? -1 : 0, { false, t.gated (s), t.accented (s), t.slid (s) } };
        return out;
    }
    Line shown() const
    {
        if (mixed()) return mix->line;
        const auto found = saved.find (seed);
        return { seedsOwn(), found == saved.end() ? Steps<Edit> {} : found->second };
    }
    int pitchOf (const Made& made) const { return quantizer.lookup (std::clamp (64 + made.note + made.octave * notes(), 0, 127)); }
    // The mix as edits of its seed's own steps: a pitch to the nearest semitone, a switch where the seed's own is the other.
    Steps<Edit> asSaved() const
    {
        const Steps<Made> own = seedsOwn();
        Steps<Edit> out = mix->line.edits;
        for (size_t s = 0; s < 32; ++s)
        {
            const double away = pitchOf (mix->line.made[s]) + 128 * out[s].semitones - pitchOf (own[s]);
            out[s].semitones = std::clamp ((int) std::lround (away / 128.0), -127, 127);
            for (int lane = gate; lane < lanes; ++lane)
                if (plays (mix->line, s, lane) != own[s].on[(size_t) lane]) out[s].set[(size_t) lane] = plays (mix->line, s, lane);
        }
        return out;
    }
};

// The plug-in under test, driven as its host and its player do.
struct Player
{
    virtual ~Player() = default;
    virtual void open() = 0;                                // a new instance, stopped
    virtual void set (const char* name, double value) = 0;  // a parameter from the host
    virtual double value (const char* name) = 0;
    virtual void run (bool playing, int steps) = 0;         // steps of 1/16 (0: one short block), the song going on or stopped
    // One value of a step set, `way` choosing how a player does it; it tells the model what was really set.
    virtual void edit (Model& model, int step, Lane lane, int value, unsigned way) = 0;
    virtual std::vector<uint8_t> save() = 0;
    virtual void load (const std::vector<uint8_t>& state) = 0;
    // Whether step s reads as it should. `settled`: a block has run since a project was loaded.
    virtual bool reads (int step, const Reading& wanted, bool settled) = 0;
    // Whether it plays, stopped after an edit, as a project saved now opens. True where reads() has what plays.
    virtual bool plays (int) { return true; }
};

// What the songs came to. Each of the counts below `wrong` is a case they must have met.
struct Result { int songs = 0, wrong = 0, mixes = 0, mixesEdited = 0, editsOverMix = 0, mixesBack = 0, mixesUndone = 0, waitingMutated = 0, loads = 0; };

inline Result playSongs (Player& player, int songs, int operations)
{
    Result result;
    for (int song = 0; song < songs; ++song, ++result.songs)
    {
        std::mt19937 random ((uint32_t) song * 7919u + 3u);
        auto below = [&random] (unsigned n) { return (int) (random() % n); };
        // Few values each, so a song comes back to one soon. Two of the scales have as many notes as another.
        constexpr int densities[] = { 3, 6, 3, 6, -4 }, scales[] = { 6, 1, 6, 0, 19, 10 }, lengths[] = { 32, 32, 16, 5 };
        constexpr double mutates[] = { 0.3, 0.3, 0.05, 0.6, 0.0, 1.0, 0.96 };
        Model model;
        model.density = densities[0], model.scale = scales[0], model.mutate = mutates[song % 3 == 2 ? 6 : 0], model.seed = 1000 + song;
        model.open();
        player.open();
        auto setAll = [&] {
            player.set ("Seed Mode", model.locked), player.set ("Seed", model.seed), player.set ("Mutate", model.mutate);
            player.set ("Density", model.density), player.set ("Scale", model.scale), player.set ("Steps", model.steps);
        };
        setAll();
        player.run (false, 0);
        struct File { std::vector<uint8_t> state; Model model; };
        std::vector<File> files;
        std::vector<int> seeds { model.seed };
        std::string log;
        bool playing = false, settled = true;
        int edited = -1; // a step edited and not heard since
        for (int k = 0; k < operations; ++k)
        {
            const bool hidden = model.mixHidden();
            int what = below (24);
            if ((hidden || model.mixed()) && below (2)) what = playing ? 0 : 5 + below (13); // stopped over a mix, all meets
            if (what == 17 && below (2)) what = 23;
            if (model.mixed() && ! playing && model.changed().size() == 1 && below (4)) what = 5; // one value from the seed's own
            char name[96];
            bool block = below (2) != 0; // or the next operation comes before one runs
            if (what < 5) // Play or Stop; playing on for a while is also one
            {
                if (playing && below (3)) playing = false, block = true;
                else
                {
                    const bool started = ! playing;
                    playing = true;
                    player.run (true, 1 + below (6));
                    if (started) result.waitingMutated += hidden && ! model.locked && model.mutate > 0;
                    if (started) model.reset ((int) player.value ("Seed"));
                    model.clocked();
                    settled = true;
                    result.mixes += model.mixed();
                }
                std::snprintf (name, sizeof name, playing ? "play" : "stop");
            }
            else if (what < 10)
            {
                int s = below (32);
                const int way = below (4);
                Lane lane = Lane (below (lanes));
                const auto changed = model.changed();
                const bool back = ! changed.empty() && below (4) < (changed.size() == 1 ? 3 : 1); // a value set back to the seed's
                if (back) std::tie (s, lane) = changed[(size_t) below ((unsigned) changed.size())];
                const auto was = model.read (s).value[lane];
                const int to = back ? model.own (s, lane) : lane == pitch ? std::clamp (was + below (9) - 4, -127, 127) : below (4) ? ! was : was;
                const bool mixed = model.mixed();
                const Model before = model;
                std::snprintf (name, sizeof name, "step %d lane %d %d to %d way %d", s + 1, lane, was, to, way);
                player.edit (model, s, lane, to, (unsigned) way);
                result.mixesEdited += mixed && ! model.mixed();
                result.mixesUndone += mixed && back && lane == pitch && model.savedAs (before);
                if (s < model.steps && to != was) edited = s;
                result.editsOverMix += hidden && ! model.mixHidden();
            }
            else if (what < 15)
            {
                model.density = densities[below (5)];
                player.set ("Density", model.density);
                std::snprintf (name, sizeof name, "density %d", model.density);
            }
            else if (what < 17)
            {
                model.setScale (scales[below (6)]);
                player.set ("Scale", model.scale);
                std::snprintf (name, sizeof name, "scale %d", model.scale);
            }
            else if (what == 17)
            {
                model.steps = lengths[below (4)];
                player.set ("Steps", model.steps);
                std::snprintf (name, sizeof name, "steps %d", model.steps);
            }
            else if (what < 20)
            {
                model.locked = below (4) == 0;
                player.set ("Seed Mode", model.locked);
                std::snprintf (name, sizeof name, model.locked ? "locked" : "random");
            }
            else if (what == 20)
            {
                model.mutate = mutates[below (7)];
                player.set ("Mutate", model.mutate);
                std::snprintf (name, sizeof name, "mutate %g", model.mutate);
            }
            else if (what == 21) // a seed typed, one from before or any; or Regen
            {
                if (below (2))
                {
                    model.seed = below (3) ? seeds[(size_t) below ((unsigned) seeds.size())] : below (65535);
                    player.set ("Seed", model.seed);
                    std::snprintf (name, sizeof name, "seed %d", model.seed);
                }
                else
                {
                    player.set ("Regen", 1);
                    player.run (playing, 0);
                    model.reset ((int) player.value ("Seed"));
                    std::snprintf (name, sizeof name, "regen");
                }
                block = true;
            }
            else if (files.empty() || below (3) == 0)
            {
                files.push_back ({ player.save(), model });
                std::snprintf (name, sizeof name, "save");
            }
            else // a project opened in this instance or a new one; it holds no mix
            {
                const File& file = files[below (2) ? files.size() - 1 : (size_t) below ((unsigned) files.size())];
                const bool fresh = below (2) != 0;
                if (! settled) player.run (playing, 0); // the one before is taken first, for its scale (lookup)
                if (fresh) player.open(), playing = false;
                edited = -1;
                player.load (file.state);
                const Model here = model;
                model = file.model;
                if (fresh) model.open();
                else model.openIn (here);
                settled = false, ++result.loads;
                std::snprintf (name, sizeof name, fresh ? "load, new" : "load");
            }
            if (playing) player.run (true, 2), model.clocked(), settled = true;
            else if (block) player.run (false, 0), model.blockStopped(), settled = true;
            result.mixesBack += hidden && model.mixed() && what >= 10 && what < 17;
            seeds.push_back (model.seed);
            log += std::string (log.empty() ? "" : ", ") + name + (playing || block ? "" : " (no block)");

            const auto wanted = model.readings();
            int off = 0, first = 0;
            for (int s = 31; s >= 0; --s)
                if (s < model.steps && ! player.reads (s, wanted[(size_t) s], settled)) ++off, first = s;
            const bool lock = (player.value ("Seed Mode") != 0) == model.locked && (int) player.value ("Seed") == model.seed;
            bool plays = true;
            if (edited >= 0 && edited < model.steps && ! playing && block && ! model.mixed())
            {
                Model opened = model;
                opened.open(); // a short scale may read another pitch there (lookup): nothing to hold it to
                if (opened.read (edited).savedPitch == wanted[(size_t) edited].savedPitch) plays = player.plays (edited);
                edited = -1;
            }
            if (off == 0 && lock && plays) continue;
            if (++result.wrong <= 3)
                std::printf ("  song %d, operation %d: %d steps are not what they should be (the first: %d)%s%s; it was: ...%s\n", song, k, off,
                             first + 1, lock ? "" : ", nor the seed or its mode", plays ? "" : ", and the edited one plays another note", log.substr (log.size() > 420 ? log.size() - 420 : 0).c_str());
            break;
        }
    }
    return result;
}
} // namespace pattern_model
