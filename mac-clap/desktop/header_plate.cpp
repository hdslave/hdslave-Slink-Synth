#include "header_plate.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"

namespace
{
std::atomic<int> plateDecodes {0};
std::mutex plateMutex;

// Box-filter the JPEG or PNG down, then bilinear-sample it. One decode is kept for every
// pose of a bank, so a looping film does not Huffman-decode again on the next pass.
bool decodePlate(const uint8_t* packet, int packetBytes, int dw, int dh, hdslave_desktop::Rect crop,
                 std::vector<uint32_t>& pixels)
{
    int w = 0, h = 0, components = 0;
    auto* image = stbi_load_from_memory(packet, packetBytes, &w, &h, &components, 4);
    if (!image) return false;
    plateDecodes.fetch_add(1, std::memory_order_relaxed);
    const hdslave_desktop::Rect whole{0, 0, w, h};
    crop = crop.empty() ? whole : crop.intersect(whole);
    if (crop.empty())
    {
        stbi_image_free(image);
        return false;
    }
    int stride = w;
    auto* src = image + 4 * (crop.y * stride + crop.x);
    w = crop.w;
    h = crop.h;
    while (w >= 2 * dw || h >= 2 * dh)
    {
        const int sx = w >= 2 * dw ? 2 : 1, sy = h >= 2 * dh ? 2 : 1;
        const int nw = (w + sx - 1) / sx, nh = (h + sy - 1) / sy;
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
            {
                const int a = 4 * (y * sy * stride + x * sx);
                const int b = a + (sx == 2 && x * sx + 1 < w ? 4 : 0);
                const int down = sy == 2 && y * sy + 1 < h ? 4 * stride : 0;
                for (int c = 0; c < 3; ++c)
                    src[4 * (y * nw + x) + c] = uint8_t((src[a + c] + src[b + c] + src[a + down + c] + src[b + down + c] + 2) / 4);
            }
        w = nw;
        h = nh;
        stride = nw;
    }
    struct Sample { int first, next, weight; };
    const auto position = [](int i, int from, int to) {
        const double q = std::clamp((i + .5) * from / to - .5, 0., double(from - 1));
        return Sample{int(q), std::min(int(q) + 1, from - 1), int((q - int(q)) * 256 + .5)};
    };
    std::vector<Sample> cols(dw);
    for (int x = 0; x < dw; ++x) cols[x] = position(x, w, dw);
    pixels.resize(size_t(dw) * dh);
    for (int y = 0; y < dh; ++y)
    {
        const auto row = position(y, h, dh);
        for (int x = 0; x < dw; ++x)
        {
            const auto col = cols[x];
            const auto channel = [&](int k) {
                const auto horizontal = [&](int r) {
                    const auto* line = src + 4 * r * stride + k;
                    return line[4 * col.first] * (256 - col.weight) + line[4 * col.next] * col.weight;
                };
                return unsigned((horizontal(row.first) * (256 - row.weight) + horizontal(row.next) * row.weight + 32768) >> 16);
            };
            pixels[size_t(y) * dw + x] = 0xff000000u | (channel(0) << 16) | (channel(1) << 8) | channel(2);
        }
    }
    stbi_image_free(image);
    return true;
}

struct PlateCache
{
    const uint8_t* bank = nullptr;
    uint32_t bytes = 0;
    int cw = 0, ch = 0, count = 0;
    uint64_t lastUsed = 0;
    int populated = 0;
    size_t bytesUsed = 0;
    std::vector<std::shared_ptr<const std::vector<uint32_t>>> frames;
};

// One global budget across every bank and display size: 264 MiB holds all 600 crest poses
// at default 1x plus the brand, LCD and smiley plates, while capping Retina RAM.
constexpr size_t kGlobalPlateBudget = 264u << 20;
constexpr int kSmallPlateLimit = 48;
std::vector<PlateCache> caches;
size_t totalPlateBytes = 0;
uint64_t plateUseClock = 1;

PlateCache& findOrCreateCache(const uint8_t* bank, uint32_t bytes, int cw, int ch, int count)
{
    for (auto& cache : caches)
        if (cache.bank == bank && cache.bytes == bytes && cache.cw == cw && cache.ch == ch && cache.count == count)
            return cache;
    PlateCache created;
    created.bank = bank;
    created.bytes = bytes;
    created.cw = cw;
    created.ch = ch;
    created.count = count;
    created.frames.assign(size_t(count), {});
    caches.push_back(std::move(created));
    return caches.back();
}

void dropCache(PlateCache& cache)
{
    for (auto& frame : cache.frames)
        if (frame)
        {
            const size_t n = frame->size() * sizeof(uint32_t);
            totalPlateBytes -= std::min(totalPlateBytes, n);
            frame.reset();
        }
    cache.populated = 0;
    cache.bytesUsed = 0;
}

// Reclaim memory from stale sizes first. For a single large sequential loop (600 crest poses
// at Retina) that exceeds the budget, pin the already-cached poses instead of LRU-thrashing
// them to a 0% hit rate; small plates (brand, LCD, smiley) can always reclaim from a large one.
bool makeRoomForPlate(const PlateCache& target, size_t needed)
{
    const bool targetIsSmall = target.populated < kSmallPlateLimit;
    while (totalPlateBytes + needed > kGlobalPlateBudget)
    {
        int victim = -1;
        uint64_t oldest = ~uint64_t(0);
        for (int i = 0; i < int(caches.size()); ++i)
        {
            const auto& c = caches[size_t(i)];
            if (&c == &target || c.bytesUsed == 0) continue;
            if (c.populated >= kSmallPlateLimit && c.lastUsed < oldest)
            {
                oldest = c.lastUsed;
                victim = i;
            }
        }
        if (victim >= 0)
        {
            if (targetIsSmall)
            {
                auto& c = caches[size_t(victim)];
                for (int f = c.count - 1; f >= 0 && totalPlateBytes + needed > kGlobalPlateBudget; --f)
                {
                    if (!c.frames[size_t(f)]) continue;
                    const size_t n = c.frames[size_t(f)]->size() * sizeof(uint32_t);
                    c.frames[size_t(f)].reset();
                    c.populated = std::max(0, c.populated - 1);
                    c.bytesUsed -= std::min(c.bytesUsed, n);
                    totalPlateBytes -= std::min(totalPlateBytes, n);
                }
                continue;
            }
            dropCache(caches[size_t(victim)]);
            continue;
        }
        victim = -1;
        oldest = ~uint64_t(0);
        for (int i = 0; i < int(caches.size()); ++i)
        {
            const auto& c = caches[size_t(i)];
            if (&c == &target || c.bytesUsed == 0) continue;
            if (plateUseClock - c.lastUsed > 4096 && c.lastUsed < oldest)
            {
                oldest = c.lastUsed;
                victim = i;
            }
        }
        if (victim >= 0)
        {
            dropCache(caches[size_t(victim)]);
            continue;
        }
        return false;
    }
    return true;
}
}

int hdslavePlateDecodes() { return plateDecodes.load(std::memory_order_relaxed); }

#ifdef _WIN32
const uint8_t* desktopPitchBank();
const uint8_t* desktopHeaderBank();
const uint8_t* desktopSmileyBank();
const uint8_t* desktopFontBank();
#else
extern "C" const uint8_t slink_desktop_pitch[], slink_desktop_header[], slink_desktop_type[], slink_desktop_smiley[];
static const uint8_t* desktopPitchBank() { return slink_desktop_pitch; }
static const uint8_t* desktopSmileyBank() { return slink_desktop_smiley; }
static const uint8_t* desktopHeaderBank() { return slink_desktop_header; }
static const uint8_t* desktopFontBank() { return slink_desktop_type; }
#endif

namespace hdslave_desktop
{
const uint8_t* desktopTypeMasks() { return desktopFontBank(); }

void clearPlateCaches()
{
    std::lock_guard<std::mutex> lock(plateMutex);
    caches.clear();
    totalPlateBytes = 0;
}

bool HeaderPlate::paint(Canvas& canvas, int index, Rect bounds)
{
    if (bounds.empty()) return false;
    // The bank is authored at 4x. Extract the complete aperture of each plate.
    const auto tile = [](Rect art, int tileX) {
        return Rect{4 * (art.x - tileX), 4 * art.y, 4 * art.w, 4 * art.h};
    };
    Rect crop;
    if (index < 600) crop = tile(headerArt::crest, 182);
    else if (index < 633) crop = tile(headerArt::transport, 522);
    else if (index == 637) crop = tile(headerArt::brand, 0);
    if (!prepare(desktopHeaderBank(), SLINK_HEADER_BYTES, 639, index,
                 bounds.w * canvas.s, bounds.h * canvas.s, crop)) return false;
    draw(canvas, bounds);
    return true;
}

bool HeaderPlate::paintPitch(Canvas& canvas, int cv, Rect bounds)
{
    const int index = std::clamp(int(std::lround(cv / 128.0)) + 256, 0, 512);
    if (!prepare(desktopPitchBank(), SLINK_PITCH_BYTES, 513, index, bounds.w * canvas.s, bounds.h * canvas.s))
        return false;
    draw(canvas, bounds);
    return true;
}

bool HeaderPlate::prepare(const uint8_t* bank, uint32_t bytes, int count, int index, int dw, int dh, Rect crop)
{
    if (!bank || dw <= 0 || dh <= 0 || index < 0 || index >= count) return false;
    if (index == index_ && dw == width_ && dh == height_ && pixels_) return true;

    std::shared_ptr<const std::vector<uint32_t>> hit;
    {
        std::lock_guard<std::mutex> lock(plateMutex);
        auto& cache = findOrCreateCache(bank, bytes, dw, dh, count);
        cache.lastUsed = plateUseClock++;
        hit = cache.frames[size_t(index)];
    }
    if (!hit)
    {
        uint32_t range[2];
        std::memcpy(range, bank + 4 * index, sizeof(range));
        if (range[0] < (count + 1) * sizeof(uint32_t) || range[1] <= range[0] || range[1] > bytes) return false;
        auto made = std::make_shared<std::vector<uint32_t>>();
        if (!decodePlate(bank + range[0], int(range[1] - range[0]), dw, dh, crop, *made)) return false;
        const size_t madeBytes = made->size() * sizeof(uint32_t);
        std::lock_guard<std::mutex> lock(plateMutex);
        auto& cache = findOrCreateCache(bank, bytes, dw, dh, count);
        cache.lastUsed = plateUseClock++;
        if (cache.frames[size_t(index)])
            hit = cache.frames[size_t(index)];
        else
        {
            hit = made;
            if (makeRoomForPlate(cache, madeBytes))
            {
                cache.frames[size_t(index)] = hit;
                ++cache.populated;
                cache.bytesUsed += madeBytes;
                totalPlateBytes += madeBytes;
            }
        }
    }
    pixels_ = std::move(hit);
    index_ = index;
    width_ = dw;
    height_ = dh;
    return pixels_ && !pixels_->empty();
}

void HeaderPlate::draw(Canvas& canvas, Rect bounds, const HeaderPlate* next, unsigned weight) const
{
    const int x0 = bounds.x * canvas.s, y0 = bounds.y * canvas.s;
    const Rect dst = canvas.clip.intersect({x0, y0, width_, height_});
    if (dst.empty() || !pixels_) return;
    const auto& pixels = *pixels_;
    for (int y = dst.y; y < dst.y + dst.h; ++y)
    {
        const size_t start = size_t(y - y0) * width_ + dst.x - x0;
        auto* out = canvas.px + size_t(y) * canvas.pw + dst.x;
        if (!next || !next->pixels_)
            std::copy_n(pixels.data() + start, dst.w, out);
        else
            for (int x = 0; x < dst.w; ++x)
            {
                const uint32_t a = pixels[start + x], b = (*next->pixels_)[start + x];
                const auto blend = [&](uint32_t mask) {
                    return ((((a & mask) * (256-weight) + (b & mask) * weight) >> 8) & mask);
                };
                out[x] = 0xff000000 | blend(0xff00ff) | blend(0x00ff00);
            }
    }
}

void Smiley::paint(Canvas& canvas, int position, Rect bounds)
{
    constexpr int count = 33;
    position = std::clamp(position, 0, (count - 1) * 256);
    const int low = position / 256, weight = position % 256;
    const auto load = [&](int frame) {
        return poses_[frame % 2].prepare(desktopSmileyBank(), SLINK_SMILEY_BYTES, count,
                                         frame, bounds.w * canvas.s, bounds.h * canvas.s);
    };
    if (!load(low) || (weight && !load(low+1))) return;
    poses_[low % 2].draw(canvas, bounds, weight ? &poses_[(low+1) % 2] : nullptr, weight);
}
}
