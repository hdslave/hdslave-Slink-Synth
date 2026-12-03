#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>

namespace tbmpc
{
// A project recall replaces the entire parameter table. Tag each value so an
// older audio callback cannot overwrite a recalled value, even between its
// final generation check and its store. Only the main thread changes the tag.
class ParameterValue
{
public:
    float load(std::memory_order order = std::memory_order_seq_cst) const
    {
        return unpack(word.load(order));
    }

    void recall(float value, uint32_t revision)
    {
        word.store(pack(value,revision));
    }

    // Main-thread initialization, inactive flushes, and editor changes.
    float exchange(float value, std::memory_order order)
    {
        const auto revision = uint32_t(word.load(std::memory_order_relaxed) >> 32);
        return unpack(word.exchange(pack(value,revision),order));
    }

    // Audio thread. A simultaneous main-thread edit or newer recall takes priority.
    bool publish(float value, uint32_t revision)
    {
        auto expected = word.load(std::memory_order_relaxed);
        return uint32_t(expected >> 32) == revision
            && word.compare_exchange_strong(expected,pack(value,revision),std::memory_order_relaxed);
    }

private:
    static uint64_t pack(float value, uint32_t revision)
    {
        uint32_t bits;
        std::memcpy(&bits,&value,sizeof(bits));
        return (uint64_t(revision) << 32) | bits;
    }

    static float unpack(uint64_t packed)
    {
        const auto bits = uint32_t(packed);
        float value;
        std::memcpy(&value,&bits,sizeof(value));
        return value;
    }

    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    std::atomic<uint64_t> word {0};
};
} // namespace tbmpc
