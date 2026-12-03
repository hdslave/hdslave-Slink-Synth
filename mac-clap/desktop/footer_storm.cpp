#include "footer_storm.h"
#include "../../src/pulse_keys.h"
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

#define STB_IMAGE_STATIC
#define STBI_ONLY_ZLIB
#define STBI_SUPPORT_ZLIB
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"

#ifdef _WIN32
const uint8_t* desktopFooterBank();
#else
extern "C" const uint8_t slink_footer_storm[];
static const uint8_t* desktopFooterBank() { return slink_footer_storm; }
#endif

namespace
{
std::atomic<int> stormInflates {0};
std::mutex stormMutex;
std::vector<std::shared_ptr<const std::vector<uint8_t>>> stormFrames;
}

int hdslaveStormInflates() { return stormInflates.load(std::memory_order_relaxed); }

namespace hdslave_desktop
{
namespace
{
// The embedded bank starts with its dimensions, rate, BGRA palette and frame offsets.
// Each independently compressed frame expands to one palette index per pixel.
struct Film
{
    const uint8_t* data = desktopFooterBank();
    uint16_t width = 0, height = 0, count = 0, fps = 0;
    std::array<uint32_t, 256> palette{};
    static constexpr size_t headerSize = 12, indexStart = headerSize + sizeof(palette);

    Film()
    {
        if (!data || SLINK_FOOTER_BANK_SIZE < indexStart || std::memcmp(data, "SFP3", 4)) return;
        std::memcpy(&width, data + 4, 2);
        std::memcpy(&height, data + 6, 2);
        std::memcpy(&count, data + 8, 2);
        std::memcpy(&fps, data + 10, 2);
        if (!width || !height || width > 4096 || height > 256 || !fps ||
            indexStart + (size_t(count) + 1) * 4 > SLINK_FOOTER_BANK_SIZE)
            count = 0;
        std::memcpy(palette.data(), data + headerSize, sizeof(palette));
    }

    uint32_t offset(int frame) const
    {
        uint32_t at;
        std::memcpy(&at, data + indexStart + size_t(frame) * 4, sizeof(at));
        return at;
    }
};
}

void clearStormCache()
{
    std::lock_guard<std::mutex> lock(stormMutex);
    stormFrames.clear();
}

Rect FooterStorm::paint(Canvas& canvas, Rect bounds, uint64_t now, bool motion, bool full)
{
    static const Film film;
    const Rect opening = bounds.inset(slink::keys::windowInset);
    if (!film.count || opening.empty()) return {};
    if (haveTick_ && motion && now >= lastTick_) elapsed_ += now - lastTick_;
    lastTick_ = now;
    haveTick_ = true;
    // A 60 Hz host can report 16, 33, 50 ms. Round to the nearest sample so
    // millisecond timestamps do not repeat one pose and skip the next.
    const int next = int((elapsed_ * film.fps + 500) / 1000 % film.count);
    if (next != frame_)
    {
        const uint32_t begin = film.offset(next), end = film.offset(next + 1);
        if (end <= begin || end > SLINK_FOOTER_BANK_SIZE) return {};
        const int samples = int(film.width) * film.height;
        std::shared_ptr<const std::vector<uint8_t>> cached;
        {
            std::lock_guard<std::mutex> lock(stormMutex);
            if (int(stormFrames.size()) != film.count) stormFrames.assign(film.count, {});
            cached = stormFrames[size_t(next)];
        }
        if (!cached || int(cached->size()) != samples)
        {
            auto decoded = std::make_shared<std::vector<uint8_t>>(size_t(samples), 0);
            const int size = stbi_zlib_decode_buffer(reinterpret_cast<char*>(decoded->data()), samples,
                                                     reinterpret_cast<const char*>(film.data + begin), int(end - begin));
            stormInflates.fetch_add(1, std::memory_order_relaxed);
            if (size != samples) return {};
            std::lock_guard<std::mutex> lock(stormMutex);
            if (int(stormFrames.size()) != film.count) stormFrames.assign(film.count, {});
            if (!stormFrames[size_t(next)])
                stormFrames[size_t(next)] = decoded;
            cached = stormFrames[size_t(next)];
        }
        pixels_.resize(samples);
        std::transform(cached->begin(), cached->end(), pixels_.begin(),
                       [&](uint8_t index) { return film.palette[index]; });
        frame_ = next;
    }
    else if (!full) return {};

    // Anchor the print beside the key. Resizing reveals more of its continuous
    // horizon, with both axes always sampled at the scale set by strip height.
    Canvas strip = canvas;
    strip.setClip(opening);
    strip.clip = strip.clip.intersect(canvas.clip);
    const int period = std::max(1, (film.width * opening.h + film.height / 2) / film.height);
    for (int x = opening.x; x < opening.x + opening.w; x += period)
        strip.blitSharp(pixels_.data(), film.width, film.height, {x, opening.y, period, opening.h});
    slink::keys::key(bounds.x * canvas.s, bounds.y * canvas.s, bounds.w * canvas.s, bounds.h * canvas.s,
        canvas.s, slink::keys::Face::window, [&](int x, int y, int w, int h, uint32_t ink) {
            canvas.fillPhys(x, y, x + w, y + h, ink);
        });
    return bounds;
}
}
