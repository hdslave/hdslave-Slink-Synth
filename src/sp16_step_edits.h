// A step cell belongs to one seed. The audio and editor threads may change different
// lanes of the same cell. Project storage keeps only the cells that contain an edit.
#pragma once
#include "params.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <new>

namespace slink::sp16
{
enum class StepLane { number, pitch, gate, accent, slide };

struct StepEdits
{
    uint16_t seed = 0;
    std::array<uint16_t, 32> cells {};
    static constexpr unsigned flagShift(StepLane lane) { return 8 + 2*(int(lane)-int(StepLane::gate)); }
    static int pitch(uint16_t word) { return int(word & 127) - int(word & 128); }
    static bool valid(uint16_t word) { return word <= 0x3fff && (word & 255u) != 128; }
    static bool flag(uint16_t word, StepLane lane, bool generated)
    {
        const unsigned pair = word >> flagShift(lane);
        return (pair & 2) ? (pair & 1) != 0 : generated;
    }
    bool empty() const
    {
        return std::all_of(cells.begin(),cells.end(),[](uint16_t cell){ return cell==0; });
    }
};

class SeedEdits
{
public:
    using Records = std::map<uint16_t,StepEdits>;
    // Linux supplies zero-filled pages on demand. Reserve the complete address range
    // on the main thread so an encoder event can address any seed without allocating.
    bool prepare(const Records& records,uint32_t recall)
    {
        words.reset(static_cast<uint16_t*>(std::calloc(65536u*32u,sizeof(uint16_t))));
        if (!words) return false;
        if (!used) used.reset(new (std::nothrow) std::atomic<uint32_t>[2048]);
        if (!used) { words.reset(); return false; }
        for (unsigned i=0; i<2048; ++i) used[i].store(0,std::memory_order_relaxed);
        for (const auto& item : records)
        {
            std::copy(item.second.cells.begin(),item.second.cells.end(),words.get()+32u*item.first);
            markSeed(item.first);
        }
        projectRevision=recall;
        keptMix.store(0,std::memory_order_relaxed);
        notification.store(-1,std::memory_order_relaxed);
        version.store(0,std::memory_order_relaxed);
        return true;
    }
    void discard() { words.reset(); used.reset(); }

    uint16_t cell(uint16_t seed,int step) const
    {
        return __atomic_load_n(words.get()+32u*seed+step,__ATOMIC_RELAXED);
    }
    bool set(uint16_t seed,int step,StepLane lane,int value)
    {
        const bool isPitch = lane==StepLane::pitch;
        const unsigned shift = isPitch ? 0 : StepEdits::flagShift(lane);
        const unsigned mask = (isPitch ? 255u : 3u) << shift;
        const unsigned bits = isPitch ? (std::clamp(value,-127,127)&255) : (2u+unsigned(value!=0))<<shift;
        auto* address=words.get()+32u*seed+step;
        uint16_t previous=__atomic_load_n(address,__ATOMIC_RELAXED);
        for (;;)
        {
            const uint16_t next=uint16_t((previous & ~mask) | bits);
            if (previous==next) return false;
            if (__atomic_compare_exchange_n(address,&previous,next,false,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) break;
        }
        markSeed(seed);
        version.fetch_add(1,std::memory_order_release);
        if (projectEditSeq) projectEditSeq->fetch_add(1,std::memory_order_release);
        return true;
    }
    // A mutated pattern (Tb3po::reset; `mix` counts them) saved whole as its seed's edits, once: whichever thread edits
    // it first writes all 32 cells as one change, and only then counts it as kept. While the page writes them the audio
    // thread takes nothing. False: the other thread is writing one now, and an edit made meanwhile could be lost under it.
    bool keep(uint32_t mix,uint16_t seed,const uint16_t* cells)
    {
        uint32_t none=0;
        if (!writing.compare_exchange_strong(none,1,std::memory_order_acquire,std::memory_order_relaxed)) return false;
        std::atomic_thread_fence(std::memory_order_release);
        if (keptMix.load(std::memory_order_relaxed)<mix)
        {
            for (unsigned i=0;i<32;++i) __atomic_store_n(words.get()+32u*seed+i,cells[i],__ATOMIC_RELAXED);
            markSeed(seed);
            keptMix.store(mix,std::memory_order_release);
            version.fetch_add(1,std::memory_order_release);
        }
        writing.store(0,std::memory_order_release);
        if (projectEditSeq) projectEditSeq->fetch_add(1,std::memory_order_release);
        return true;
    }
    bool kept(uint32_t mix) const { return keptMix.load(std::memory_order_acquire)>=mix; } // 0, no mix: always
    StepEdits forSeed(uint16_t seed) const
    {
        StepEdits edits{seed};
        if (used && (used[seed/32].load(std::memory_order_acquire) & (1u<<(seed%32))))
            for (unsigned i=0;i<edits.cells.size();++i) edits.cells[i]=cell(seed,i);
        return edits;
    }
    Records records() const
    {
        Records result;
        if (!used) return result;
        for (unsigned group=0;group<2048;++group)
        {
            uint32_t bits=used[group].load(std::memory_order_acquire);
            while (bits)
            {
                const auto seed=uint16_t(group*32+__builtin_ctz(bits));
                auto row=forSeed(seed);
                if (!row.empty()) result.emplace(seed,row);
                bits &= bits-1;
            }
        }
        return result;
    }
    bool readIfChanged(uint16_t seed,uint32_t& last,StepEdits& current) const
    {
        for (;;)
        {
            const uint32_t revision=version.load(std::memory_order_relaxed);
            if (revision==last && current.seed==seed) return false;
            if (writing.load(std::memory_order_acquire)!=0) return false; // keep(): its end asks for another read
            std::atomic_thread_fence(std::memory_order_acquire);
            const auto next=forSeed(seed);
            std::atomic_thread_fence(std::memory_order_acquire);
            // Changed meanwhile: one keep() is read whole or not at all. `writing` first: a keep() that ends between the
            // two loads then shows in the version.
            if (writing.load(std::memory_order_acquire)!=0 || version.load(std::memory_order_relaxed)!=revision)
                continue;
            last=revision;
            if (current.seed==seed && current.cells==next.cells) return false;
            current=next;
            return true;
        }
    }
    uint32_t revision() const { return version.load(std::memory_order_acquire); }
    uint32_t projectRevision=0;
private:
    static_assert(__atomic_always_lock_free(sizeof(uint16_t),nullptr),"step writes must be lock-free");
    std::atomic<uint32_t> version{0};
    std::atomic<uint32_t> keptMix{0}, writing{0};
    std::unique_ptr<uint16_t,decltype(&std::free)> words{nullptr,&std::free};
    std::unique_ptr<std::atomic<uint32_t>[]> used;
public:
    std::atomic<int> notification{-1};
    std::atomic<uint32_t>* projectEditSeq = nullptr;
    std::array<float,paramCount> recallValues{};
private:
    void markSeed(uint16_t seed)
    {
        const uint32_t mask=1u<<(seed%32);
        auto& group=used[seed/32];
        if (!(group.load(std::memory_order_relaxed)&mask)) group.fetch_or(mask,std::memory_order_release);
    }
};

// The editor builds a recall in a spare bank. The audio thread takes the newest bank
// at a callback boundary and returns its previous bank through the same exchange.
class StepEditProject
{
public:
    StepEditProject()
    {
        for (auto& b : banks) b.projectEditSeq = &editSeq;
    }
    bool initialize(uint32_t recall) { return banks[0].prepare({},recall); }
    SeedEdits& editor() { return banks[editorIndex]; }
    SeedEdits& audio() { return banks[audioIndex]; }
    uint32_t editSequence() const { return editSeq.load(std::memory_order_relaxed); }
    bool stage(const SeedEdits::Records& records,uint32_t recall,const float* values)
    {
        if (!banks[spare].prepare(records,recall)) return false;
        std::copy_n(values,paramCount,banks[spare].recallValues.begin());
        return true;
    }
    void publish()
    {
        editorIndex=spare;
        spare=middle.exchange(editorIndex|pending,std::memory_order_acq_rel)&3u;
        banks[spare].discard();
    }
    bool receive()
    {
        if (middle.load(std::memory_order_relaxed)&pending)
        {
            audioIndex=middle.exchange(audioIndex,std::memory_order_acq_rel)&3u;
            return true;
        }
        return false;
    }
private:
    static constexpr unsigned pending=4;
    std::atomic<unsigned> middle{2};
    std::atomic<uint32_t> editSeq{0};
    unsigned audioIndex=0, editorIndex=0, spare=1;
    std::array<SeedEdits,3> banks;
};
}
