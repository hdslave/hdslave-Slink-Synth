#pragma once
#include "panel_renderer.h"
#include <memory>
#include <vector>

namespace hdslave_desktop
{
namespace headerArt
{
// Visible artwork in the hardware framebuffer, excluding the padding baked into each tile.
inline constexpr Rect brand{6, 5, 173, 92}, crest{186, 6, 332, 90}, transport{525, 5, 188, 92};
}
// A decoded desktop plate is retained until its pose or output size changes.
class HeaderPlate
{
public:
    bool paint(Canvas& canvas, int index, Rect bounds);
    bool paintPitch(Canvas& canvas, int cv, Rect bounds);
private:
    friend class Smiley;
    bool prepare(const uint8_t* bank, uint32_t bytes, int count, int index, int dw, int dh, Rect crop = {});
    void draw(Canvas& canvas, Rect bounds, const HeaderPlate* next = nullptr, unsigned weight = 0) const;
    int index_ = -1, width_ = 0, height_ = 0;
    std::shared_ptr<const std::vector<uint32_t>> pixels_;
};
class Smiley
{
public:
    void paint(Canvas& canvas, int position, Rect bounds);
private:
    HeaderPlate poses_[2];
};
const uint8_t* desktopTypeMasks();
void clearPlateCaches();
}
