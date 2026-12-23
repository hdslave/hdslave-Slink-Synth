// Desktop editor writes; the audio thread reads the current seed without allocating.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <map>
#include <utility>

namespace tbmpc::sp16
{
enum class StepLane { number, pitch, gate, accent, slide };

struct StepEdits
{
    uint16_t seed = 0;
    std::array<uint16_t, 32> cells {};
    // Bits 0..7 hold a signed semitone offset. Each switch uses an override bit and a value bit.
    static constexpr unsigned flagShift(StepLane lane) { return 8 + 2*(int(lane)-int(StepLane::gate)); }
    static int pitch(uint16_t word) { return int(word & 127) - int(word & 128); }
    static bool flag(uint16_t word, StepLane lane, bool generated)
    {
        const unsigned pair = word >> flagShift(lane);
        return (pair & 2) ? (pair & 1) != 0 : generated;
    }
    void setPitch(int step, int semitones)
    {
        cells[step] = (cells[step] & 0xff00) | (std::clamp(semitones,-127,127) & 255);
    }
    void setFlag(int step, StepLane lane, bool on)
    {
        const int shift = flagShift(lane);
        cells[step] = (cells[step] & ~(3u << shift)) | ((2u + unsigned(on)) << shift);
    }
};

inline constexpr uint32_t seedCellRecord = 0x60000000;
inline constexpr uint32_t maxStateRecords = 4096u + 65536u * 32u;
inline bool validStepWord(float value)
{
    return value >= 0 && value <= 16383 && value == int(value) && (int(value) & 255) != 128;
}

class SeedEdits
{
public:
    using Records = std::map<uint16_t,StepEdits>;

    ~SeedEdits()
    {
        for (auto& page : pages) delete page.load(std::memory_order_relaxed);
    }
    const Records& records() const { return saved; }
    StepEdits forSeed(uint16_t seed) const
    {
        const auto it = saved.find(seed);
        return it == saved.end() ? StepEdits{seed} : it->second;
    }
    // `mix`: the mutated pattern these edits hold whole (Tb3po::reset counts them), 0 for none. Its other edits, and
    // the audio thread, then read it from here (kept).
    void publish(const StepEdits& edits, uint32_t mix = 0)
    {
        const bool empty = std::all_of(edits.cells.begin(),edits.cells.end(),[](uint16_t w){ return w == 0; });
        if (empty) saved.erase(edits.seed);
        else saved[edits.seed] = edits;
        beginWrite();
        write(edits);
        if (!kept(mix)) keptMix.store(mix,std::memory_order_relaxed);
        endWrite();
    }
    // `mix`: the newest mutated pattern so far. None of them belongs to the project these records come from.
    void replace(Records records, uint32_t mix = 0)
    {
        beginWrite();
        keptMix.store(mix,std::memory_order_relaxed);
        for (const auto& item : saved)
            if (!records.count(item.first)) write(StepEdits{item.first});
        for (const auto& item : records) write(item.second);
        endWrite();
        saved = std::move(records);
    }
    bool kept(uint32_t mix) const { return keptMix.load(std::memory_order_relaxed) >= mix; } // 0, no mix: always
    uint32_t revision() const { return version.load(std::memory_order_acquire); }

    bool readIfChanged(uint16_t seed, uint32_t& last, StepEdits& edits) const
    {
        const uint32_t before = revision();
        if ((before & 1u) || (last == before && edits.seed == seed)) return false;
        StepEdits next{seed};
        if (const auto* page = pages[seed >> 8].load(std::memory_order_acquire))
            if (const auto* row = page->rows[seed & 255].load(std::memory_order_acquire))
                for (size_t i=0; i<32; ++i)
                    next.cells[i] = row->cells[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (version.load(std::memory_order_relaxed) != before) return false;
        last = before;
        if (edits.seed == seed && edits.cells == next.cells) return false;
        edits = next;
        return true;
    }

private:
    struct Row { std::array<std::atomic<uint16_t>,32> cells{}; };
    struct Page
    {
        std::array<std::atomic<Row*>,256> rows{};
        ~Page() { for (auto& row : rows) delete row.load(std::memory_order_relaxed); }
    };
    std::array<std::atomic<Page*>,256> pages{};
    std::atomic<uint32_t> version{0}, keptMix{0};
    Records saved;

    // A single main-thread writer owns both records and page allocation. Published
    // addresses live until destruction, so audio can defer a concurrent write for one block.
    void beginWrite()
    {
        version.store(version.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
    }
    void endWrite() { version.store(version.load(std::memory_order_relaxed)+1,std::memory_order_release); }
    void write(const StepEdits& edits)
    {
        auto& pageSlot = pages[edits.seed >> 8];
        auto* page = pageSlot.load(std::memory_order_relaxed);
        if (!page) { page = new Page{}; pageSlot.store(page,std::memory_order_release); }
        auto& rowSlot = page->rows[edits.seed & 255];
        auto* row = rowSlot.load(std::memory_order_relaxed);
        if (!row) { row = new Row{}; rowSlot.store(row,std::memory_order_release); }
        for (size_t i=0; i<32; ++i) row->cells[i].store(edits.cells[i],std::memory_order_relaxed);
    }
};
// The editor stages a complete project in a spare slot. Only a block boundary
// can give the audio thread a different bank, even across several rapid recalls.
template<size_t N>
class StepEditProject
{
public:
    struct Slot
    {
        SeedEdits edits;
        std::array<float,N> values{};
        uint32_t revision=0;
        bool preset=false;
    };

    Slot& editor() { return slots[editorIndex]; }
    const Slot& audio() const { return slots[audioIndex]; }

    void stage(SeedEdits::Records rows, uint32_t revision, const float* values, bool preset, uint32_t mix = 0)
    {
        auto& next=slots[spare];
        next.edits.replace(std::move(rows),mix);
        std::copy_n(values,N,next.values.begin());
        next.revision=revision;
        next.preset=preset;
    }

    void publish()
    {
        editorIndex=spare;
        spare=middle.exchange(editorIndex | pending,std::memory_order_acq_rel) & 3u;
    }

    bool receive()
    {
        if (!(middle.load(std::memory_order_acquire) & pending)) return false;
        audioIndex=middle.exchange(audioIndex,std::memory_order_acq_rel) & 3u;
        return true;
    }

private:
    static constexpr unsigned pending=4;
    std::array<Slot,3> slots{};
    unsigned editorIndex=0, spare=1; // main thread
    unsigned audioIndex=0;           // serialized process or flush
    std::atomic<unsigned> middle{2};
};
} // namespace tbmpc::sp16
