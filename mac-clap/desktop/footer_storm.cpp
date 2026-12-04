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

// The panorama wraps horizontally. Sample physical pixel centers across that join.
void drawPanorama(Canvas& canvas, Rect bounds, const std::vector<uint32_t>& pixels, int w, int h)
{
    const int scale = canvas.s, height = bounds.h * scale;
    const int period = (w * height + h / 2) / h;
    const Rect dest{bounds.x * scale, bounds.y * scale, bounds.w * scale, height};
    const Rect visible = dest.intersect(canvas.clip);
    if (visible.empty()) return;
    struct Column { int a, b; unsigned weight; };
    std::vector<Column> columns(std::min(visible.w, period));
    for (int x = 0; x < int(columns.size()); ++x)
    {
        const double u = ((x + visible.x - dest.x) % period + .5) * w / period - .5;
        const int i = int(std::floor(u));
        columns[x] = {(i + w) % w, (i + 1) % w, unsigned(std::lround((u - i) * 256))};
    }
    const auto lerp = [](uint32_t a, uint32_t b, unsigned weight) {
        const uint32_t rb = ((((a & 0xff00ff) * (256-weight)) + (b & 0xff00ff) * weight) >> 8) & 0xff00ff;
        const uint32_t g = ((((a & 0xff00) * (256-weight)) + (b & 0xff00) * weight) >> 8) & 0xff00;
        return 0xff000000u | rb | g;
    };
    for (int y = visible.y; y < visible.y + visible.h; ++y)
    {
        const double v = std::clamp((y - dest.y + .5) * h / height - .5, 0., double(h-1));
        const auto* a = pixels.data() + int(v) * w;
        const auto* b = pixels.data() + std::min(int(v)+1, h-1) * w;
        const unsigned fy = unsigned(std::lround((v - int(v)) * 256));
        auto* out = canvas.px + size_t(y) * canvas.pw + visible.x;
        for (const auto& col : columns)
            *out++ = lerp(lerp(a[col.a], a[col.b], col.weight), lerp(b[col.a], b[col.b], col.weight), fy);
        for (int x = period; x < visible.w; x += period)
            out = std::copy_n(out - period, std::min(period, visible.w - x), out);
    }
}

}

void clearStormCache()
{
    std::lock_guard<std::mutex> lock(stormMutex);
    stormFrames.clear();
}

Rect FooterStorm::paint(Canvas& canvas, Rect bounds, uint64_t now, bool motion, bool full)
{
    static const Film film;
    if (!film.count || bounds.empty()) return {};
    if (haveTick_ && motion && now >= lastTick_) elapsed_ += now - lastTick_;
    lastTick_ = now;
    haveTick_ = true;
    // A 60 Hz host can report 16, 33, 50 ms. Round to the nearest sample so
    // millisecond timestamps do not repeat one pose and skip the next.
    const int next = int((elapsed_ * film.fps + 500) / 1000 % film.count);
    // A box prefilter prevents subpixel lightning from aliasing on shorter displays.
    const int sampleStep = std::max(1, int(film.height) / (bounds.h * canvas.s));
    const int step = (sampleStep >= 2 && !(film.width % 2) && !(film.height % 2)) ? 2 : 1;
    if (next != frame_ || step != sampleStep_)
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
        sampleStep_ = step;
        pixels_.resize(samples / (step * step));
        if (step == 1)
            std::transform(cached->begin(), cached->end(), pixels_.begin(),
                           [&](uint8_t index) { return film.palette[index]; });
        else
        {
            for (int y = 0; y < film.height; y += 2)
                for (int x = 0; x < film.width; x += 2)
                {
                    const int pos = y * film.width + x;
                    const auto color = [&](int offset) { return film.palette[(*cached)[pos + offset]]; };
                    const uint32_t a = color(0), b = color(1), c = color(film.width), d = color(film.width + 1);
                    const auto mean = [&](int shift) {
                        return ((((a >> shift) & 255) + ((b >> shift) & 255) +
                                 ((c >> shift) & 255) + ((d >> shift) & 255) + 2) / 4) << shift;
                    };
                    pixels_[y / 2 * (film.width / 2) + x / 2] = 0xff000000u | mean(16) | mean(8) | mean(0);
                }
        }
        frame_ = next;
    }
    else if (!full) return {};

    // Anchor the print beside the key. Resizing reveals more of its continuous
    // horizon, with both axes always sampled at the scale set by strip height.
    drawPanorama(canvas, bounds, pixels_, film.width / step, film.height / step);
    slink::keys::key(bounds.x * canvas.s, bounds.y * canvas.s, bounds.w * canvas.s, bounds.h * canvas.s,
        canvas.s, slink::keys::Face::window, [&](int x, int y, int w, int h, uint32_t ink) {
            canvas.fillPhys(x, y, x + w, y + h, ink);
        }, 1);
    return bounds;
}
}
