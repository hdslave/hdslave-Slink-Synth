#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <new>
#include <vector>

#include "desktop_wrapper.h"
#include "panel_ui.h"
#include "panel_presentation.h"

#ifndef HDSLAVE_WIN32_CLASS_NAME
#define HDSLAVE_WIN32_CLASS_NAME L"HdslaveDesktopClapView"
#endif

namespace hdslave_desktop
{

struct PlatformGui
{
    DesktopPlugin* plugin = nullptr;
    HWND hwnd = nullptr;
    PanelPresentation presented;
    float logicalPerPixelX = 1.f, logicalPerPixelY = 1.f;
    int lastClientW = 0, lastClientH = 0;
    bool trackingMouse = false;
    bool releasingCapture = false;
    bool registeredTouch = false;
    hdslave_desktop::TouchRouter touchRouter;
    bool movePending = false;
    float moveX = 0.f, moveY = 0.f;
    uint32_t moveMods = 0;
    uint64_t consumedKeys[4] {};
};

namespace
{
constexpr UINT_PTR kTimerId = 1;
constexpr LPARAM kTouchSignatureMask = 0xFFFFFF00L;
constexpr LPARAM kTouchSignature = 0xFF515700L;
// Promoted from a finger (the 0x80 bit), not a pen.
constexpr LPARAM kFingerSignatureMask = 0xFFFFFF80L;
constexpr LPARAM kFingerSignature = 0xFF515780L;
#ifndef WM_TABLET_QUERYSYSTEMGESTURESTATUS
#define WM_TABLET_QUERYSYSTEMGESTURESTATUS 0x02CC
#endif
#ifndef TABLET_DISABLE_PRESSANDHOLD
#define TABLET_DISABLE_PRESSANDHOLD 0x00000001
#endif
#ifndef TABLET_DISABLE_FLICKS
#define TABLET_DISABLE_FLICKS 0x00010000
#endif

struct KeyForwardGuard
{
    static thread_local HWND active;
    HWND previous;
    explicit KeyForwardGuard (HWND hwnd) : previous (active) { active = hwnd; }
    ~KeyForwardGuard() { active = previous; }
};
thread_local HWND KeyForwardGuard::active = nullptr;

bool testAndClearConsumedKey (PlatformGui* gui, WPARAM key)
{
    if (!gui || key >= 256) return false;
    const uint64_t bit = uint64_t (1) << (key & 63u);
    auto& word = gui->consumedKeys[key >> 6u];
    const bool was = (word & bit) != 0;
    word &= ~bit;
    return was;
}

void markConsumedKey (PlatformGui* gui, WPARAM key)
{
    if (!gui || key >= 256) return;
    gui->consumedKeys[key >> 6u] |= uint64_t (1) << (key & 63u);
}

uint32_t currentMods()
{
    uint32_t m = 0;
    if (GetKeyState (VK_SHIFT) & 0x8000) m |= kModShift;
    if (GetKeyState (VK_MENU) & 0x8000) m |= kModAlt;
    if (GetKeyState (VK_CONTROL) & 0x8000) m |= kModCmd;
    if ((GetMessageExtraInfo() & kTouchSignatureMask) == kTouchSignature) m |= kModTouch;
    return m;
}

float dpiScaleForWindow (HWND hwnd)
{
    using GetDpiFn = UINT (WINAPI*) (HWND);
    static GetDpiFn fn = reinterpret_cast<GetDpiFn> (GetProcAddress (GetModuleHandleW (L"user32.dll"), "GetDpiForWindow"));
    const UINT dpi = fn ? fn (hwnd) : 96u;
    return dpi ? dpi / 96.f : 1.f;
}

// TOUCHINPUT reports physical screen pixels. A DPI-virtualized window expects its own logical screen coordinates.
void physicalToLogical (HWND hwnd, POINT& pt)
{
    using ConvertFn = BOOL (WINAPI*) (HWND, LPPOINT);
    static ConvertFn fn = reinterpret_cast<ConvertFn> (
        GetProcAddress (GetModuleHandleW (L"user32.dll"), "PhysicalToLogicalPointForPerMonitorDPI"));
    POINT logical = pt;
    if (fn && fn (hwnd, &logical)) pt = logical;
}

void applyPendingMove (PlatformGui* gui)
{
    if (!gui->movePending || !gui->plugin || !gui->plugin->ui) return;
    gui->movePending = false;
    gui->plugin->ui->mouseMove (gui->moveX, gui->moveY, gui->moveMods);
}

void syncAndPump (PlatformGui* gui)
{
    if (!gui || !gui->hwnd || !gui->plugin || !gui->plugin->ui) return;
    // A host that hides the frame without removed() must not keep decoding the films.
    if (!IsWindowVisible (gui->hwnd)) return;
    applyPendingMove (gui);
    RECT rc {};
    GetClientRect (gui->hwnd, &rc);
    const int pw = std::max (1, int (rc.right - rc.left));
    const int ph = std::max (1, int (rc.bottom - rc.top));
    auto &ui = *gui->plugin->ui;
    // Pick the highest integer density whose rounded logical size fits within the panel's bounds.
    const int dpiDensity = std::clamp (int (std::lround (dpiScaleForWindow (gui->hwnd))), 1, 3);
    int density = 1, lw = std::clamp (pw, int (kMinGuiWidth), int (kMaxGuiWidth));
    int lh = std::clamp (ph, int (kMinGuiHeight), int (kMaxGuiHeight));
    for (int d = dpiDensity; d >= 2; --d)
    {
        const int candW = int (std::lround (float (pw) / d));
        const int candH = int (std::lround (float (ph) / d));
        if (candW >= int (kMinGuiWidth) && candH >= int (kMinGuiHeight) &&
            candW <= int (kMaxGuiWidth) && candH <= int (kMaxGuiHeight))
        {
            density = d;
            lw = candW;
            lh = candH;
            break;
        }
    }
    ui.setSize (lw, lh, density);
    gui->lastClientW = pw;
    gui->lastClientH = ph;
    gui->logicalPerPixelX = float (lw) / pw;
    gui->logicalPerPixelY = float (lh) / ph;

    const Rect dirty = ui.update (nowMs());
    const int logicalW = ui.physWidth() / ui.scale(), logicalH = ui.physHeight() / ui.scale();
    gui->presented.publish (ui.pixels(), ui.physWidth(), ui.physHeight(), ui.scale(), dirty,
        [=] (Rect r) {
            RECT inv {r.x * pw / logicalW, r.y * ph / logicalH,
                      ((r.x + r.w) * pw + logicalW - 1) / logicalW,
                      ((r.y + r.h) * ph + logicalH - 1) / logicalH};
            InvalidateRect (gui->hwnd, &inv, FALSE);
        });
}

LRESULT CALLBACK wndProc (HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* gui = reinterpret_cast<PlatformGui*> (GetWindowLongPtrW (hwnd, GWLP_USERDATA));

    // Windows promotes the primary finger to legacy mouse messages as well as WM_TOUCH.
    // Keep promotion for ordinary controls (including double-tap and press-and-hold).
    // A pad uses its native contact ID for the whole drag.
    if (gui && gui->registeredTouch && gui->plugin && gui->plugin->ui &&
        msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST &&
        (GetMessageExtraInfo() & kFingerSignatureMask) == kFingerSignature)
    {
        using Mouse = hdslave_desktop::TouchRouter::Mouse;
        const bool doublePress = msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK || msg == WM_MBUTTONDBLCLK;
        auto kind = doublePress ? Mouse::doublePress
                  : msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN ? Mouse::press
                  : msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP ? Mouse::release
                  : Mouse::move;
        if (!gui->touchRouter.promoted(kind, GET_X_LPARAM(lParam) * gui->logicalPerPixelX,
                                       GET_Y_LPARAM(lParam) * gui->logicalPerPixelY, *gui->plugin->ui))
            return 0;
        // The first tap of this double tap went to a pad, so the control sees a single press.
        if (doublePress && kind == Mouse::press)
            msg = msg == WM_LBUTTONDBLCLK ? WM_LBUTTONDOWN : msg == WM_RBUTTONDBLCLK ? WM_RBUTTONDOWN : WM_MBUTTONDOWN;
    }

    switch (msg)
    {
    case WM_TOUCH:
        if (gui && gui->registeredTouch && gui->plugin && gui->plugin->ui)
        {
            const auto handle = reinterpret_cast<HTOUCHINPUT>(lParam);
            std::vector<TOUCHINPUT> inputs(LOWORD(wParam));
            if (inputs.empty() || !GetTouchInputInfo(handle, UINT(inputs.size()), inputs.data(), sizeof(TOUCHINPUT)))
                break; // DefWindowProc takes ownership of the handle.
            CloseTouchInputHandle(handle);
            std::vector<hdslave_desktop::TouchRouter::Contact> contacts;
            contacts.reserve(inputs.size());
            for (const auto& input : inputs)
            {
                POINT pt{TOUCH_COORD_TO_PIXEL(input.x), TOUCH_COORD_TO_PIXEL(input.y)};
                physicalToLogical(hwnd, pt);
                const bool located = ScreenToClient(hwnd, &pt) != FALSE;
                contacts.push_back({uint64_t(input.dwID) + 1,
                                    (input.dwFlags & TOUCHEVENTF_UP) ? TouchPhase::up :
                                    (input.dwFlags & TOUCHEVENTF_DOWN) ? TouchPhase::down : TouchPhase::move,
                                    (input.dwFlags & TOUCHEVENTF_PRIMARY) != 0, located,
                                    pt.x * gui->logicalPerPixelX, pt.y * gui->logicalPerPixelY});
            }
            // Promoted mouse is dropped on pads, so the finger takes focus as a click would.
            if (gui->touchRouter.contacts(contacts.data(), contacts.size(), *gui->plugin->ui)) SetFocus(hwnd);
            // Apply audio edits immediately; the existing display timer presents the whole batch.
            return 0;
        }
        break;
    case WM_TABLET_QUERYSYSTEMGESTURESTATUS:
        // A finger resting on a pad is half of a two-finger move, not a request for a right-click.
        if (gui && gui->plugin && gui->plugin->ui)
        {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (ScreenToClient(hwnd, &pt) &&
                gui->plugin->ui->isPadAt(pt.x * gui->logicalPerPixelX, pt.y * gui->logicalPerPixelY))
                return TABLET_DISABLE_PRESSANDHOLD | TABLET_DISABLE_FLICKS;
        }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerId)
            syncAndPump (gui);
        return 0;

    case WM_SIZE:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            gui->plugin->ui->invalidateAll();
            syncAndPump (gui);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT ps {};
        HDC hdc = BeginPaint (hwnd, &ps);
        if (gui && gui->plugin && gui->plugin->ui)
        {
            RECT client {};
            GetClientRect (hwnd, &client);
            const int dstW = std::max (1, int (client.right - client.left));
            const int dstH = std::max (1, int (client.bottom - client.top));
            if (gui->presented.pixels.empty() || gui->lastClientW != dstW || gui->lastClientH != dstH)
                syncAndPump (gui);

            const uint32_t* px = gui->presented.pixels.data();
            const int pw = gui->presented.width;
            const int ph = gui->presented.height;
            if (px && pw > 0 && ph > 0)
            {
                BITMAPINFO bmi {};
                bmi.bmiHeader.biSize = sizeof (BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = pw;
                bmi.bmiHeader.biHeight = -ph; // top-down DIB
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;

                RECT dst = ps.rcPaint;
                if (!IntersectRect (&dst, &dst, &client) || dst.right <= dst.left || dst.bottom <= dst.top)
                    dst = client;

                if (pw == dstW && ph == dstH)
                {
                    // Slice vertically by row pointer so ySrc is always 0: GDI's StretchDIBits
                    // measures non-zero ySrc from the bottom even for top-down (negative biHeight) DIBs.
                    const int sx = std::clamp (int (dst.left), 0, pw - 1);
                    const int sy = std::clamp (int (dst.top), 0, ph - 1);
                    const int sw = std::clamp (int (dst.right) - sx, 1, pw - sx);
                    const int sh = std::clamp (int (dst.bottom) - sy, 1, ph - sy);
                    bmi.bmiHeader.biHeight = -sh;
                    StretchDIBits (hdc, sx, sy, sw, sh, sx, 0, sw, sh,
                                   px + size_t (sy) * size_t (pw), &bmi, DIB_RGB_COLORS, SRCCOPY);
                }
                else
                {
                    // Scaled client: BeginPaint clips hdc to ps.rcPaint while preserving exact filter phase.
                    StretchDIBits (hdc, 0, 0, dstW, dstH, 0, 0, pw, ph,
                                   px, &bmi, DIB_RGB_COLORS, SRCCOPY);
                }
            }
        }
        EndPaint (hwnd, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            SetFocus (hwnd);
            SetCapture (hwnd);
            gui->movePending = false;
            const float lx = float (GET_X_LPARAM (lParam)) * gui->logicalPerPixelX;
            const float ly = float (GET_Y_LPARAM (lParam)) * gui->logicalPerPixelY;
            gui->plugin->ui->mouseDown (lx, ly, 0, currentMods(), 1);
            syncAndPump (gui);
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            // The second press of a double-click can start a pad or step drag: without capture, a release
            // outside the editor would leave it held.
            SetCapture (hwnd);
            gui->movePending = false;
            const float lx = float (GET_X_LPARAM (lParam)) * gui->logicalPerPixelX;
            const float ly = float (GET_Y_LPARAM (lParam)) * gui->logicalPerPixelY;
            gui->plugin->ui->mouseDown (lx, ly, 0, currentMods(), 2);
            syncAndPump (gui);
        }
        return 0;

    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK: // a quick second right-click opens or closes the menu like the first, as on macOS
        if (gui && gui->plugin && gui->plugin->ui)
        {
            SetFocus (hwnd);
            gui->movePending = false;
            const float lx = float (GET_X_LPARAM (lParam)) * gui->logicalPerPixelX;
            const float ly = float (GET_Y_LPARAM (lParam)) * gui->logicalPerPixelY;
            gui->plugin->ui->mouseDown (lx, ly, 1, currentMods(), msg == WM_RBUTTONDBLCLK ? 2 : 1);
            syncAndPump (gui);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            if (!gui->trackingMouse)
            {
                TRACKMOUSEEVENT tme { sizeof (tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent (&tme);
                gui->trackingMouse = true;
            }
            gui->moveX = float (GET_X_LPARAM (lParam)) * gui->logicalPerPixelX;
            gui->moveY = float (GET_Y_LPARAM (lParam)) * gui->logicalPerPixelY;
            gui->moveMods = currentMods();
            gui->movePending = true;
        }
        return 0;

    case WM_MOUSELEAVE:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            gui->movePending = false;
            gui->trackingMouse = false;
            gui->plugin->ui->mouseExit();
            syncAndPump (gui);
        }
        return 0;

    case WM_LBUTTONUP:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            applyPendingMove (gui);
            const float lx = float (GET_X_LPARAM (lParam)) * gui->logicalPerPixelX;
            const float ly = float (GET_Y_LPARAM (lParam)) * gui->logicalPerPixelY;
            gui->plugin->ui->mouseUp (lx, ly, 0, currentMods());
            if (GetCapture() == hwnd)
            {
                gui->releasingCapture = true;
                ReleaseCapture();
                gui->releasingCapture = false;
            }
            syncAndPump (gui);
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            gui->movePending = false;
            POINT pt { GET_X_LPARAM (lParam), GET_Y_LPARAM (lParam) };
            ScreenToClient (hwnd, &pt);
            const float lx = float (pt.x) * gui->logicalPerPixelX;
            const float ly = float (pt.y) * gui->logicalPerPixelY;
            const float delta = float (GET_WHEEL_DELTA_WPARAM (wParam)) / float (WHEEL_DELTA);
            gui->plugin->ui->wheel (lx, ly, 0.0f, delta, false, currentMods());
            syncAndPump (gui);
        }
        return 0;

    case WM_KEYDOWN:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            int k = -1;
            switch (wParam)
            {
                case VK_LEFT: k = 0; break;
                case VK_RIGHT: k = 1; break;
                case VK_UP: k = 2; break;
                case VK_DOWN: k = 3; break;
                case VK_RETURN: case VK_SPACE: k = 4; break;
                case VK_ESCAPE: k = 5; break;
                default: break;
            }
            if (k >= 0 && gui->plugin->ui->key (k))
            {
                markConsumedKey (gui, wParam);
                syncAndPump (gui);
                return 0;
            }
        }
        if (KeyForwardGuard::active != hwnd)
            if (HWND parent = GetParent (hwnd))
            {
                KeyForwardGuard guard (hwnd);
                return SendMessageW (parent, msg, wParam, lParam);
            }
        break;

    case WM_KEYUP:
        if (testAndClearConsumedKey (gui, wParam))
            return 0;
        if (KeyForwardGuard::active != hwnd)
            if (HWND parent = GetParent (hwnd))
            {
                KeyForwardGuard guard (hwnd);
                return SendMessageW (parent, msg, wParam, lParam);
            }
        break;

    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND> (lParam) == hwnd || (gui && gui->releasingCapture))
            return 0;
        // fall through
    case WM_CANCELMODE:
        if (gui && gui->plugin && gui->plugin->ui)
        {
            gui->movePending = false;
            gui->plugin->ui->cancelPointer();
            if (msg == WM_CANCELMODE && GetCapture() == hwnd)
            {
                // As DefWindowProc would: the cancelled drag gives the mouse back.
                gui->releasingCapture = true;
                ReleaseCapture();
                gui->releasingCapture = false;
            }
            syncAndPump (gui);
        }
        return 0;

    default:
        break;
    }

    return DefWindowProcW (hwnd, msg, wParam, lParam);
}

// The window class belongs to this module, not the host's, and lives only while an editor does: a host that unloads
// the plug-in and loads it again (or another copy of it) never finds a class whose window procedure has gone.
HINSTANCE moduleInstance()
{
    HMODULE module = nullptr;
    GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        reinterpret_cast<LPCWSTR> (&wndProc), &module);
    return module;
}

int liveEditors = 0; // main thread

void ensureWindowClassRegistered()
{
    if (liveEditors++ > 0) return;
    WNDCLASSEXW wc {};
    wc.cbSize = sizeof (wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = moduleInstance();
    wc.hCursor = LoadCursorW (nullptr, IDC_ARROW);
    wc.lpszClassName = HDSLAVE_WIN32_CLASS_NAME;
    RegisterClassExW (&wc);
}

void releaseWindowClass()
{
    if (liveEditors > 0 && --liveEditors == 0)
        UnregisterClassW (HDSLAVE_WIN32_CLASS_NAME, moduleInstance());
}
} // namespace

const char* platformGuiApiName()
{
    return CLAP_WINDOW_API_WIN32;
}

PlatformGui* createPlatformGui (DesktopPlugin* plugin)
{
    auto* g = new (std::nothrow) PlatformGui();
    if (!g) return nullptr;
    ensureWindowClassRegistered();
    g->plugin = plugin;
    return g;
}

void destroyPlatformGui (PlatformGui* gui)
{
    if (!gui) return;
    if (gui->hwnd)
    {
        KillTimer (gui->hwnd, kTimerId);
        DestroyWindow (gui->hwnd);
        gui->hwnd = nullptr;
    }
    delete gui;
    releaseWindowClass();
}

bool platformGuiSetParent (PlatformGui* gui, const clap_window_t* window)
{
    if (!gui || !window || !window->win32)
        return false;
    HWND parent = static_cast<HWND> (window->win32);
    if (!gui->hwnd)
    {
        gui->hwnd = CreateWindowExW (
            0, HDSLAVE_WIN32_CLASS_NAME, L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, int (gui->plugin->guiWidth), int (gui->plugin->guiHeight),
            parent, nullptr, moduleInstance(), nullptr);
        if (!gui->hwnd) return false;
        SetWindowLongPtrW (gui->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (gui));
        gui->registeredTouch = RegisterTouchWindow(gui->hwnd, 0) != FALSE;
        SetTimer (gui->hwnd, kTimerId, 16, nullptr); // ~60fps
        syncAndPump (gui);
    }
    else
    {
        SetParent (gui->hwnd, parent);
        if (gui->plugin && gui->plugin->ui) gui->plugin->ui->invalidateAll();
        syncAndPump (gui);
    }
    return true;
}

bool platformGuiShow (PlatformGui* gui)
{
    if (!gui || !gui->hwnd) return false;
    SetTimer (gui->hwnd, kTimerId, 16, nullptr);
    ShowWindow (gui->hwnd, SW_SHOW);
    if (gui->plugin && gui->plugin->ui) gui->plugin->ui->invalidateAll();
    syncAndPump (gui);
    return true;
}

bool platformGuiHide (PlatformGui* gui)
{
    if (!gui || !gui->hwnd) return false;
    KillTimer (gui->hwnd, kTimerId);
    ShowWindow (gui->hwnd, SW_HIDE);
    return true;
}

bool platformGuiSetSize (PlatformGui* gui, uint32_t width, uint32_t height)
{
    if (!gui) return false;
    if (!gui->hwnd) return true; // set_parent uses the negotiated physical size.
    if (!SetWindowPos (gui->hwnd, nullptr, 0, 0, int (width), int (height), SWP_NOZORDER | SWP_NOMOVE)) return false;
    syncAndPump (gui);
    return true;
}

} // namespace hdslave_desktop

#endif // _WIN32
