#pragma once
#include <cstddef>
#include <cstdint>

namespace hdslave_desktop
{
enum class TouchPhase { down, move, up, cancel };

// Windows reports every finger through WM_TOUCH and also promotes the primary finger to legacy
// mouse messages. A pad follows the finger's own contact for the whole drag, so the router drops
// the promoted mouse there and keeps it for ordinary controls (tap, double-tap, press-and-hold).
// Platform-free so tests can feed it made-up contact batches.
class TouchRouter
{
  public:
    struct Contact
    {
        uint64_t id;
        TouchPhase phase;
        bool primary;
        bool located; // false when the point could not be mapped into the window
        float x, y;
    };
    enum class Mouse { move, press, doublePress, release };

    // Applies one batch in its delivered order. Returns true when the primary finger landed on a pad,
    // which takes keyboard focus as the dropped click would have.
    template <class Panel> bool contacts(const Contact* batch, size_t count, Panel& panel)
    {
        bool focus = false;
        for (size_t i = 0; i < count; ++i)
        {
            const Contact& c = batch[i];
            if (c.primary && c.phase == TouchPhase::down)
                panel.releaseTouches(); // a primary contact lands only after every contact has lifted
            if (c.primary && c.phase != TouchPhase::move) primaryOnPad_ = -1;
            if (!c.located)
            {
                // Never lose a lift: it would leave the pad's gestures open.
                if (c.phase == TouchPhase::up) panel.touch(TouchPhase::cancel, c.id, 0.f, 0.f);
                continue;
            }
            const bool onPad = panel.touch(c.phase, c.id, c.x, c.y);
            if (c.primary && c.phase == TouchPhase::down)
            {
                primaryOnPad_ = onPad;
                focus = focus || onPad;
            }
        }
        return focus;
    }

    // Decides whether a promoted mouse message reaches the panel. Each press is decided once, by where
    // WM_TOUCH found the finger while it is down, else by where the press lands. A double press whose
    // first press was dropped arrives as a single press. Moves between presses never reach a pad.
    template <class Panel> bool promoted(Mouse& kind, float x, float y, const Panel& panel)
    {
        if (kind == Mouse::press || kind == Mouse::doublePress)
        {
            const bool pad = primaryOnPad_ >= 0 ? primaryOnPad_ != 0 : panel.isPadAt(x, y);
            if (kind == Mouse::doublePress && lastDropped_) kind = Mouse::press;
            padPress_ = lastDropped_ = pad;
            pressed_ = true;
            return !pad;
        }
        if (pressed_)
        {
            if (kind == Mouse::release) pressed_ = false;
            return !padPress_;
        }
        if (kind == Mouse::release) return !padPress_;
        return !(primaryOnPad_ > 0 || (primaryOnPad_ < 0 && panel.isPadAt(x, y)));
    }

  private:
    int primaryOnPad_ = -1; // while the primary finger is down: whether it landed on a pad
    bool pressed_ = false, padPress_ = false, lastDropped_ = false;
};
}
