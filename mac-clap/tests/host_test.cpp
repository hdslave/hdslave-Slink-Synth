#include <clap/clap.h>
#include "state_rescan.h"
#include "../desktop/panel_presentation.h"
#include "../desktop/console_layout.h"
#include "../desktop/touch_router.h"
#include "../src/tb3po.h"
#include <clap/ext/draft/transport-control.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

extern "C"
{
typedef struct hdslave_desktop_debug_api
{
    uint32_t version;
    bool (*ui_open) (const clap_plugin_t* plugin);
    void (*ui_close) (const clap_plugin_t* plugin);
    const uint32_t* (*ui_render) (const clap_plugin_t* plugin, int w, int h, int scale, int* physW, int* physH);
    void (*ui_mouse) (const clap_plugin_t* plugin, int kind, float x, float y, int button, uint32_t mods, float delta, int clicks);
    int (*preset_count) (const clap_plugin_t* plugin);
    bool (*preset_load) (const clap_plugin_t* plugin, int index);
    double (*ms_per_full_render) (const clap_plugin_t* plugin, int w, int h, int scale);
} hdslave_desktop_debug_api_t;
}

#ifdef __APPLE__
bool testCocoaWindow(const clap_plugin_t*,const clap_plugin_gui_t&);
#endif

namespace
{
// Stage successive projects while an audio block is still regenerating notes.
// Both the knob and the note must remain from the project that owns the block.
bool testProjectSwitch()
{
    using namespace tbmpc;
    sp16::StepEditProject<1> project;
    Tb3po seq;
    seq.start(1);
    constexpr uint16_t seed=213;
    seq.setSeed(seed);
    auto stage=[&](uint32_t revision, int pitch, float root) {
        sp16::StepEdits row{seed};
        row.setPitch(0,pitch);
        project.stage({{seed,row}},revision,&root,false);
    };
    auto matches=[&](uint32_t revision, int pitch, float root) {
        seq.regenerate();
        return project.audio().revision==revision && project.audio().values[0]==root
            && sp16::StepEdits::pitch(seq.cellEdit(0))==pitch;
    };
    seq.useStepEdits(project.audio().edits);
    stage(2,12,3);
    project.publish();
    stage(4,7,5);
    if (!matches(0,0,0) || !project.receive()) return false;
    seq.useStepEdits(project.audio().edits);
    project.publish();
    stage(6,-2,9);
    project.publish();
    if (!matches(2,12,3) || !project.receive()) return false;
    seq.useStepEdits(project.audio().edits);
    return matches(6,-2,9) && !project.receive();
}

// Replay exactly the invalidated logical rectangles into a simulated Retina window.
// Windows' WM_TOUCH contacts and the mouse it promotes from the primary finger, decided without a digitizer.
bool testTouchRouter()
{
    using hdslave_desktop::TouchPhase;
    using Router = hdslave_desktop::TouchRouter;
    using Mouse = Router::Mouse;
    struct Panel
    {
        // A pad covers x < 100; ordinary controls lie to its right.
        std::vector<std::string> log;
        bool isPadAt(float x, float) const { return x < 100; }
        bool touch(TouchPhase phase, uint64_t id, float x, float y)
        {
            log.push_back("touch " + std::to_string(int(phase)) + " " + std::to_string(id));
            (void) y;
            return phase == TouchPhase::down && isPadAt(x, y);
        }
        void releaseTouches() { log.push_back("release"); }
    };
    bool ok = true;
    const auto check = [&](bool pass, const char* what) {
        if (!pass) std::fprintf(stderr, "FAIL: touch router: %s\n", what);
        ok = ok && pass;
    };
    const auto pass = [](Router& r, Mouse kind, float x, const Panel& panel) { return r.promoted(kind, x, 10, panel); };
    {
        // The finger's own contact decides a promoted press, even when the rounded mouse point crosses the pad edge.
        Router r; Panel panel;
        const Router::Contact down{7, TouchPhase::down, true, true, 99.6f, 10};
        check(r.contacts(&down, 1, panel), "a primary finger on a pad takes focus");
        check(!pass(r, Mouse::move, 100, panel) && !pass(r, Mouse::press, 100, panel) &&
              !pass(r, Mouse::move, 130, panel) && !pass(r, Mouse::release, 130, panel),
              "a finger held on a pad keeps its promoted mouse off the control beside it");
        const Router::Contact up{7, TouchPhase::up, true, true, 130, 10};
        r.contacts(&up, 1, panel);
        const Router::Contact beside{8, TouchPhase::down, true, true, 100.4f, 10};
        check(!r.contacts(&beside, 1, panel), "a finger beside a pad leaves focus to its click");
        check(pass(r, Mouse::press, 99, panel) && pass(r, Mouse::move, 60, panel) && pass(r, Mouse::release, 60, panel),
              "a finger that landed on a control drives it through the promoted mouse");
    }
    {
        // Without a live WM_TOUCH decision the press point decides, once per press, including press-and-hold.
        Router r; Panel panel;
        check(!pass(r, Mouse::press, 50, panel) && !pass(r, Mouse::release, 50, panel), "a tap on a pad is dropped");
        check(pass(r, Mouse::press, 150, panel) && pass(r, Mouse::release, 150, panel),
              "press-and-hold on a control after a pad tap reaches the control");
        check(!pass(r, Mouse::move, 50, panel) && pass(r, Mouse::move, 150, panel),
              "a promoted move between presses never reaches a pad");
        check(pass(r, Mouse::press, 150, panel) && pass(r, Mouse::move, 50, panel) && pass(r, Mouse::release, 50, panel),
              "a control drag may cross a pad");
    }
    {
        // A double tap counts as one only when its first tap reached the control.
        Router r; Panel panel;
        Mouse kind = Mouse::press;
        r.promoted(kind, 50, 10, panel);
        r.promoted(kind = Mouse::release, 50, 10, panel);
        kind = Mouse::doublePress;
        check(r.promoted(kind, 120, 10, panel) && kind == Mouse::press,
              "tapping a pad then a control just below it is a single press, not a reset");
        r.promoted(kind = Mouse::release, 120, 10, panel);
        kind = Mouse::doublePress;
        check(r.promoted(kind, 120, 10, panel) && kind == Mouse::doublePress, "a real double tap on a control stays double");
    }
    {
        // A primary contact lands only after every contact lifted. Lifts earlier in its batch apply first.
        Router r; Panel panel;
        const Router::Contact batch[] {{5, TouchPhase::up, false, true, 40, 10},
                                       {6, TouchPhase::down, true, true, 50, 10},
                                       {9, TouchPhase::down, false, true, 60, 10},
                                       {6, TouchPhase::up, true, false, 0, 0}};
        r.contacts(batch, 4, panel);
        check(panel.log == std::vector<std::string>{"touch 2 5", "release", "touch 0 6", "touch 0 9", "touch 3 6"},
              "a new primary contact releases stale holds after its batch's lifts and before itself; an unmapped lift cancels");
    }
    return ok;
}

bool testPresentation()
{
    using namespace hdslave_desktop;
    PanelPresentation frame;
    constexpr int w = 98, h = 82, scale = 2;
    const Rect full {0, 0, w / scale, h / scale};
    std::vector<uint32_t> source (w * h, 0xff405060), window (w * h);
    std::vector<Rect> emitted;
    auto present = [&] (Rect candidate) {
        emitted.clear();
        frame.publish (source.data(), w, h, scale, candidate, [&] (Rect r) {
            emitted.push_back (r);
            for (int row = r.y * scale; row < (r.y + r.h) * scale; ++row)
            {
                const int offset = row * w + r.x * scale;
                std::copy_n (source.data() + offset, r.w * scale, window.data() + offset);
            }
        });
        return window == source && frame.pixels == source;
    };
    if (!present ({}) || emitted.size() != 1 || !present (full) || !emitted.empty()) return false;
    source[3 * w + 7] ^= 1;
    source[77 * w + 91] ^= 2;
    if (!present (full) || emitted.size() != 2) return false;
    for (Rect damage : emitted)
        if (damage.contains (w / 4, h / 4)) return false;
    source.back() ^= 4;
    if (!present ({w / scale - 1, h / scale - 1, 10, 10}) || emitted.size() != 1) return false;

    emitted.clear();
    frame.publish (source.data(), h, w, 1, {}, [&] (Rect r) { emitted.push_back (r); });
    return emitted.size() == 1 && emitted.front().w == h && emitted.front().h == w;
}

constexpr uint64_t kHostCanary = 0x4844534C5544494Full;

struct StrictHostCtx
{
    uint64_t canary = kHostCanary;
    const clap_host_t* expectedHost = nullptr;
    int badHostCalls = 0;
    int paramRescans = 0;
    int flushRequests = 0;
    int presetLoadedCalls = 0;
    int stateDirtyCalls = 0;
    int callbackRequests = 0;
    int transportRequests = 0;
    std::set<clap_id> openGestures;
    uint32_t lastOutTime = 0;
    int bareParamValues = 0;
    int outParamValues = 0;
    std::set<clap_id> edited;
};

void checkHostPtr (const clap_host_t* h, const char* fn)
{
    if (!h || !h->host_data)
    {
        std::fprintf (stderr, "FAIL: %s called with null host/host_data!\n", fn);
        std::abort();
    }
    auto* ctx = static_cast<StrictHostCtx*> (h->host_data);
    if (ctx->canary != kHostCanary || h != ctx->expectedHost)
    {
        std::fprintf (stderr, "FAIL: %s called with WRONG clap_host pointer (proxy leak — causes FL Studio crash)!\n", fn);
        std::abort();
    }
}

void CLAP_ABI hParamsRescan (const clap_host_t* h, clap_param_rescan_flags)
{
    checkHostPtr (h, "host_params.rescan");
    ++static_cast<StrictHostCtx*> (h->host_data)->paramRescans;
}
void CLAP_ABI hParamsClear (const clap_host_t* h, clap_id, clap_param_clear_flags)
{
    checkHostPtr (h, "host_params.clear");
}
void CLAP_ABI hParamsFlush (const clap_host_t* h)
{
    checkHostPtr (h, "host_params.request_flush");
    ++static_cast<StrictHostCtx*> (h->host_data)->flushRequests;
}
const clap_host_params_t kHostParams { hParamsRescan, hParamsClear, hParamsFlush };

void CLAP_ABI hPresetError (const clap_host_t* h, uint32_t, const char* loc, const char* key, int32_t, const char*)
{
    checkHostPtr (h, "host_preset_load.on_error");
    if (!loc || !key)
    {
        std::fprintf (stderr, "FAIL: host_preset_load.on_error received NULL string!\n");
        std::abort();
    }
}
void CLAP_ABI hPresetLoaded (const clap_host_t* h, uint32_t, const char* loc, const char* key)
{
    checkHostPtr (h, "host_preset_load.loaded");
    if (!loc || !key)
    {
        std::fprintf (stderr, "FAIL: host_preset_load.loaded received NULL location/key (crashes FL Studio)!\n");
        std::abort();
    }
    ++static_cast<StrictHostCtx*> (h->host_data)->presetLoadedCalls;
}
const clap_host_preset_load_t kHostPresetLoad { hPresetError, hPresetLoaded };

void CLAP_ABI hStateDirty (const clap_host_t* h)
{
    checkHostPtr (h, "host_state.mark_dirty");
    ++static_cast<StrictHostCtx*> (h->host_data)->stateDirtyCalls;
}
const clap_host_state_t kHostState { hStateDirty };

const void* CLAP_ABI hostGetExtension (const clap_host_t* h, const char* id)
{
    checkHostPtr (h, "host.get_extension");
    if (!id) return nullptr;
    if (std::strcmp (id, CLAP_EXT_TRANSPORT_CONTROL) == 0)
    {
        static const clap_host_transport_control_t transport = [] {
            clap_host_transport_control_t ext {};
            ext.request_toggle_play = [] (const clap_host_t* host) {
                checkHostPtr (host, "transport.request_toggle_play");
                ++static_cast<StrictHostCtx*> (host->host_data)->transportRequests;
            };
            return ext;
        }();
        return &transport;
    }
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &kHostParams;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0) return &kHostPresetLoad;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0) return &kHostState;
    return nullptr;
}
void CLAP_ABI hostRequestRestart (const clap_host_t* h) { checkHostPtr (h, "host.request_restart"); }
void CLAP_ABI hostRequestProcess (const clap_host_t* h) { checkHostPtr (h, "host.request_process"); }
void CLAP_ABI hostRequestCallback (const clap_host_t* h)
{
    checkHostPtr (h, "host.request_callback");
    ++static_cast<StrictHostCtx*> (h->host_data)->callbackRequests;
}

uint32_t CLAP_ABI emptyInSize (const clap_input_events_t*) { return 0; }
const clap_event_header_t* CLAP_ABI emptyInGet (const clap_input_events_t*, uint32_t) { return nullptr; }
bool CLAP_ABI strictOutPush (const clap_output_events_t* list, const clap_event_header_t* h)
{
    auto* ctx = static_cast<StrictHostCtx*> (list->ctx);
    if (!ctx || !h) return false;
    if (h->time < ctx->lastOutTime)
    {
        std::fprintf (stderr, "FAIL: out_events non-monotonic time (%u < %u)!\n", h->time, ctx->lastOutTime);
        std::abort();
    }
    ctx->lastOutTime = h->time;
    if (h->space_id == CLAP_CORE_EVENT_SPACE_ID)
    {
        if (h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN)
        {
            const clap_id id = reinterpret_cast<const clap_event_param_gesture_t*> (h)->param_id;
            if (!ctx->openGestures.insert (id).second)
            {
                std::fprintf (stderr, "FAIL: CLAP_EVENT_PARAM_GESTURE_BEGIN for a gesture already open (id=%u)!\n", id);
                std::abort();
            }
        }
        else if (h->type == CLAP_EVENT_PARAM_GESTURE_END)
            ctx->openGestures.erase (reinterpret_cast<const clap_event_param_gesture_t*> (h)->param_id);
        else if (h->type == CLAP_EVENT_PARAM_VALUE)
        {
            ++ctx->outParamValues;
            const auto* pv = reinterpret_cast<const clap_event_param_value_t*> (h);
            ctx->edited.insert (pv->param_id);
            if (!ctx->openGestures.count (pv->param_id))
            {
                ++ctx->bareParamValues;
                std::fprintf (stderr, "FAIL: bare CLAP_EVENT_PARAM_VALUE without gesture (id=%u)!\n", pv->param_id);
                std::abort();
            }
        }
    }
    return true;
}

struct MemStream
{
    std::vector<uint8_t> data;
    size_t readPos = 0;

    static int64_t CLAP_ABI write (const clap_ostream_t* s, const void* buf, uint64_t size)
    {
        auto* self = static_cast<MemStream*> (s->ctx);
        const auto* b = static_cast<const uint8_t*> (buf);
        self->data.insert (self->data.end(), b, b + size);
        return int64_t (size);
    }

    static int64_t CLAP_ABI read (const clap_istream_t* s, void* buf, uint64_t size)
    {
        auto* self = static_cast<MemStream*> (s->ctx);
        size_t avail = (self->readPos < self->data.size()) ? (self->data.size() - self->readPos) : 0;
        size_t n = avail < size ? avail : size_t (size);
        if (n > 0)
        {
            std::memcpy (buf, self->data.data() + self->readPos, n);
            self->readPos += n;
        }
        return int64_t (n);
    }
};

void writePpm (const std::string& path, const uint32_t* argb, int w, int h)
{
    FILE* f = std::fopen (path.c_str(), "wb");
    if (!f) return;
    std::fprintf (f, "P6\n%d %d\n255\n", w, h);
    std::vector<uint8_t> row (size_t (w) * 3);
    for (int y = 0; y < h; ++y)
    {
        const uint32_t* src = argb + size_t (y) * size_t (w);
        for (int x = 0; x < w; ++x)
        {
            const uint32_t p = src[x];
            row[size_t (x) * 3 + 0] = uint8_t ((p >> 16) & 0xFFu);
            row[size_t (x) * 3 + 1] = uint8_t ((p >> 8) & 0xFFu);
            row[size_t (x) * 3 + 2] = uint8_t (p & 0xFFu);
        }
        std::fwrite (row.data(), 1, row.size(), f);
    }
    std::fclose (f);
}

std::string resolveBinaryPath (const std::string& clapPath, std::string& baseOut)
{
    size_t slash = clapPath.find_last_of ("/\\");
    std::string base = (slash == std::string::npos) ? clapPath : clapPath.substr (slash + 1);
    if (base.size() > 5 && base.substr (base.size() - 5) == ".clap")
        base = base.substr (0, base.size() - 5);
    baseOut = base;
#ifdef __APPLE__
    return clapPath + "/Contents/MacOS/Slink";
#else
    return clapPath;
#endif
}

// Drive the one-screen editor through the same pointer events the native host sends.
bool testIntegratedPanel (const clap_plugin_t* plug, const hdslave_desktop_debug_api_t& ui,
                          const clap_plugin_params_t& params, const clap_plugin_state_t& state,
                          clap_process_t& block, const std::string& snapDir,bool captureMotion)
{
    using namespace hdslave_desktop;
    constexpr int scale=2;
    ConsoleLayout desk;
    desk.arrange(960,540);
    int width=0,height=0;
    auto render=[&] { return ui.ui_render(plug,960,540,scale,&width,&height); };
    auto mouse=[&](int kind,float x,float y,uint32_t mods=0,float delta=0,int button=0) {
        ui.ui_mouse(plug,kind,x,y,button,mods,delta,1);
    };
    auto click=[&](float x,float y,uint32_t mods=0) {
        mouse(0,x,y,mods); mouse(2,x,y,mods);
    };
    auto press=[&](Rect r,uint32_t mods=0) {
        click(r.x+r.w/2,r.y+r.h/2,mods);
        render();
    };
    auto drag=[&](int x,int y,int x1,int y1) {
        mouse(0,x,y); mouse(1,x1,y1); mouse(2,x1,y1);
    };
    auto dragSlot=[&](int slot,int deltaX,int deltaY) {
        const auto r=desk.slots[slot];
        const int x=r.x+r.w/2,y=r.y+r.h/2;
        drag(x,y,x+deltaX,y+deltaY);
    };
    auto sweepPlot=[&](int slot) {
        const auto p=desk.plotArea(slot);
        drag(p.x,p.y+p.h-1,p.x+p.w-1,p.y);
    };
    auto& ctx=*static_cast<StrictHostCtx*>(block.out_events->ctx);
    auto process=[&] {
        ctx.lastOutTime=0;
        block.steady_time+=block.frames_count;
        plug->process(plug,&block);
        plug->on_main_thread(plug);
    };
    auto find=[&](const char* name) {
        for(uint32_t i=0;i<params.count(plug);++i)
        {
            clap_param_info_t info {};
            if(params.get_info(plug,i,&info) && !std::strcmp(name,info.name)) return info;
        }
        clap_param_info_t info {};
        info.id=CLAP_INVALID_ID;
        return info;
    };
    auto value=[&](const char* name) {
        double v=-1;
        params.get_value(plug,find(name).id,&v);
        return v;
    };
    auto set=[&](const char* name,double value) {
        clap_event_param_value_t event {};
        event.header={sizeof(event),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_PARAM_VALUE,0};
        event.param_id=find(name).id;
        event.note_id=event.port_index=event.channel=event.key=-1;
        event.value=value;
        clap_input_events_t events {&event.header,[](const clap_input_events_t*) -> uint32_t { return 1; },
            [](const clap_input_events_t* e,uint32_t) { return static_cast<const clap_event_header_t*>(e->ctx); }};
        const auto* before=block.in_events;
        block.in_events=&events;
        process();
        block.in_events=before;
        render();
    };
    auto area=[&](Rect r) {
        const auto* data=render();
        std::vector<uint32_t> sample;
        for(int y=r.y*scale;y<(r.y+r.h)*scale;y+=3)
            for(int x=r.x*scale;x<(r.x+r.w)*scale;x+=3) sample.push_back(data[y*width+x]);
        return sample;
    };
    auto snap=[&](const char* page, int w=1352, int h=708, int density=1) {
        if (snapDir.empty()) return;
        int sw=0,sh=0;
        const auto* frame=ui.ui_render(plug,w,h,density,&sw,&sh);
        writePpm(snapDir+"/Slink-"+page+".ppm",frame,sw,sh);
        render();
    };
    auto check=[](bool ok,const char* name) {
        if (!ok) std::fprintf(stderr,"FAIL: desktop panel: %s\n",name);
        return ok;
    };
    if (!check(render() && width==1920 && height==1080,"Retina buffer")) return false;
    const auto art=area(desk.crest);
    if (!check(std::set<uint32_t>(art.begin(),art.end()).size()>100,"chrome artwork bank rendered")) return false;
    const auto logo=area({desk.logo.x,desk.logo.y,desk.logo.w*2/3,desk.logo.h});
    if (!check(std::count_if(logo.begin(),logo.end(),[](uint32_t px) { return ((px>>8)&255)>145; })>50,
               "highlights from the desktop wordmark are visible")) return false;
    for (const auto size : {std::pair{960,540},std::pair{1352,708},std::pair{960,1100},std::pair{2400,540}})
    {
        ConsoleLayout layout;
        layout.arrange(size.first,size.second);
        int pw=0,ph=0;
        const auto* resized=ui.ui_render(plug,size.first,size.second,1,&pw,&ph);
        if (!check(resized && pw==size.first && ph==size.second,"the faceplate renders at each tested aspect ratio")) return false;
        const int left=layout.toolbar.x, right=pw-left-1;
        const auto aligned=[&](int x,int y,int outside) {
            return resized[y*pw+x] != 0xff080812u && resized[y*pw+outside] == 0xff080812u;
        };
        const auto regenKey=layout.regenKey;
        const int keyY=regenKey.y+regenKey.h/2;
        if (!check(aligned(left,keyY,left-1) && aligned(right,keyY,right+1),
                   "the seed plate and Regen key meet the toolbar margins")) return false;
        const Rect header[]{layout.brand,layout.crest,layout.transport,layout.facePanel};
        const int gap=ConsoleLayout::headerGap;
        if (!check(std::abs(layout.brand.w-layout.transport.w)<=1 && regenKey.y==layout.facePanel.y+layout.facePanel.h-regenKey.h &&
                   regenKey.y+regenKey.h==layout.brand.y+layout.brand.h &&
                   layout.hitSlot(regenKey.x+regenKey.w/2,regenKey.y-1)==int(id::regen),
                   "balanced side plates and one continuous smiley Regen button")) return false;
        // Wide windows open room between Seed Back and the seed barcode. Neither control may claim it.
        const Rect seedBack=layout.slots[id::seedBack], seed=layout.slots[id::seed];
        const int room=layout.brand.w-ConsoleLayout::printWidth(layout.brand);
        if (!check(seedBack.x+seedBack.w+std::max(room,0)<=seed.x &&
                   (room<=0 || (layout.hitSlot(seed.x-room/2,seed.y+seed.h/2)!=int(id::seedBack) &&
                                layout.hitSlot(seed.x-room/2,seed.y+seed.h/2)!=int(id::seed))),
                   "the seed plate's widened middle belongs to neither Seed Back nor the seed")) return false;
        const Rect opening=layout.crest.inset(slink::keys::windowInset);
        if (!check(std::abs(opening.w*headerArt::crest.h-opening.h*headerArt::crest.w)<=headerArt::crest.h/2,
                   "camera aperture follows the full native frame at every window size")) return false;
        for (int i=1;i<4;++i)
        {
            const int after=header[i-1].x+header[i-1].w;
            if (!check(header[i].x==after+gap && header[i].y==header[0].y,"uniform header panel spacing")) return false;
            for (int y=layout.brand.y;y<layout.brand.y+layout.brand.h;++y)
                for (int x=after;x<header[i].x;++x)
                    if (!check(resized[y*pw+x]==0xff080812u,"header artwork stays inside its panel")) return false;
        }
        for (int row : {0,3})
        {
            const int headingY=layout.heading(row).y+layout.headerHeight/2;
            const Rect leftControl=layout.slots[sections[row].slots[0]];
            const Rect rightControl=layout.slots[sections[row+2].slots[sections[row+2].columns-1]];
            if (!check(aligned(left,headingY,left-1) && aligned(right,headingY,right+1) &&
                       aligned(left,leftControl.y+leftControl.h/2,left-1) &&
                       aligned(right,rightControl.y+rightControl.h/2,right+1),
                       "the control banks and their headings share both outer edges")) return false;
        }
        for (size_t bank=0;bank<std::size(sections);++bank)
            for (int j=0;j<sections[bank].targets();++j)
            {
                const int slot=sections[bank].slots[j];
                if (slot>=int(id::count)) continue;
                const auto kind=tbmpc::paramTable[tbmpc::paramIndex(slot)].kind;
                if (kind!=tbmpc::Kind::continuous && kind!=tbmpc::Kind::integer) continue;
                const Rect face=layout.controlKey(slot,layout.groups[bank]);
                const int y=face.y+face.h-5;
                const auto railPixel=[&](uint32_t px) {
                    return px==0xff393247 || px==0xff7389c9 || px==0xff32323b || px==0xff61616c || px==0xff96b7ff;
                };
                const auto railAt=[&](int x) {
                    return railPixel(resized[y*pw+x]) && resized[y*pw+x]==resized[(y+1)*pw+x];
                };
                int left=face.x+face.w/2, right=left;
                if (!check(railAt(left),"each parameter meter remains visible")) return false;
                while (left>face.x && railAt(left-1)) --left;
                while (right<face.x+face.w-1 && railAt(right+1)) ++right;
                const int shoulder=std::min({14,face.w/5,face.h/2});
                if (!check(left>face.x+shoulder && right<face.x+face.w-1-shoulder,
                           "the full meter rail clears both button corners")) return false;
            }
        for (int slot : {pitchPlot, cutoffPlot, performFilterPlot, envelopePlot})
        {
            const Rect pad=layout.plotArea(slot);
            if (!check(pad.w>=110 && pad.h>=12 && layout.hitSlot(pad.x,pad.y)==slot &&
                       layout.hitSlot(pad.x+pad.w-1,pad.y+pad.h-1)==slot,"full usable XY pad at each size")) return false;
        }
        for (int plot : {pitchPlot,cutoffPlot})
        {
            const Rect pad=layout.slots[plot], strip=layout.slots[shapeFor(plot)];
            if (!check(strip.x==pad.x && strip.w==pad.w && strip.y==pad.y+pad.h &&
                       strip.y+strip.h==layout.slots[axesFor(plot).y].y,
                       "each LFO shape selector fits between its plot and depth control")) return false;
            if (!check(layout.hitSlot(pad.x+6,pad.y+5)==-1,"the LFO title can focus the bank without editing its axes")) return false;
        }
        if (!check(layout.storm.x==layout.keyScale.x+layout.keyScale.w+4 &&
                   layout.storm.x+layout.storm.w==layout.footer.x+layout.footer.w &&
                   layout.storm.y==layout.keyScale.y && layout.storm.h==layout.keyScale.h &&
                   layout.storm.intersect(layout.keyScale).empty(),"one storm fills the footer beside the editable key")) return false;
        const Rect regen=layout.slots[id::regen];
        const Rect visibleFace=layout.face.intersect(layout.mast);
        if (!check(regen.contains(visibleFace.x,visibleFace.y) &&
                   regen.contains(visibleFace.x+visibleFace.w-1,visibleFace.y+visibleFace.h-1) &&
                   layout.mast.contains(layout.play.x,layout.play.y) &&
                   layout.mast.contains(layout.play.x+layout.play.w-1,layout.play.y+layout.play.h-1) &&
                   layout.counter.x>layout.crest.x+layout.crest.w && layout.face.x>layout.play.x+layout.play.w,
                   "hardware header order and interactive plates")) return false;
        for (int i=0;i<slotCount;++i)
        {
            const Rect r=layout.slots[i];
            if (!check(r.w>=40 && r.h>=20 && r.x>=0 && r.y>=0 && r.x+r.w<=size.first && r.y+r.h<=size.second
                       && layout.hitSlot(r.x+r.w/2,r.y+r.h/2)==i,"every parameter and XY plot has a visible hit target")) return false;
            if (!check(r.intersect(layout.crest).empty() && r.intersect(layout.play).empty(),
                       "camera and transport do not intercept parameter edits")) return false;
            for (int j=0;j<i;++j)
                if (!check(r.intersect(layout.slots[j]).empty(),"control hit targets do not overlap")) return false;
        }
    }
    render();
    mouse(1,0,0);
    for (int plot : {pitchPlot,cutoffPlot})
    {
        const int param=shapeFor(plot);
        const char* name=tbmpc::paramTable[tbmpc::paramIndex(param)].name;
        const Rect strip=desk.slots[param], other=desk.slots[shapeFor(plot==pitchPlot ? cutoffPlot : pitchPlot)];
        const auto before=area(strip), otherBefore=area(other);
        set(name,int(tbmpc::LfoShape::rampDown));
        if (!check(area(strip)!=before && area(other)==otherBefore,
                   "host automation updates only the selected LFO's shape buttons")) return false;
        set(name,int(tbmpc::LfoShape::sine));
        if (!check(area(strip)==before,"automating back to sine restores its original selection")) return false;
    }
    if (!snapDir.empty())
    {
        if (!ui.preset_load(plug,1)) return false;
        process();
        set("Pitch LFO Amount",.31);
        set("Pitch LFO Speed",4./3.);
        set("Pitch LFO Shape",int(tbmpc::LfoShape::square));
        set("Cutoff LFO Amt",.48);
        set("Cutoff LFO Speed",2.);
        set("Cutoff LFO Shape",int(tbmpc::LfoShape::rampDown));
        press(desk.play);
        for (int i=0;i<110;++i) process();
        snap("console");
        snap("console-retina",1352,708,2);
        render();
        press(desk.axisLock(pitchPlot,0));
        press(desk.axisLock(cutoffPlot,1));
        mouse(1,0,0);
        snap("locked-axes",1352,708,2);
        render();
        press(desk.axisLock(pitchPlot,0));
        press(desk.axisLock(cutoffPlot,1));
        snap("compact",960,540,2);
        snap("wide",2400,540,1);
        if (captureMotion)
        {
            // Capture five seconds of desktop playback from the 48 kHz host.
            constexpr int fps=25;
            int64_t rendered=0;
            const auto start=std::chrono::steady_clock::now();
            for (int i=0;i<5*fps;++i)
            {
                std::this_thread::sleep_until(start+std::chrono::microseconds(1000000LL*i/fps));
                while (rendered<48000LL*i/fps) { process(); rendered+=block.frames_count; }
                char name[32]; std::snprintf(name,sizeof(name),"motion-%03d",i);
                int sw=0,sh=0;
                const auto* frame=ui.ui_render(plug,1352,708,1,&sw,&sh);
                writePpm(snapDir+"/Slink-"+name+".ppm",frame,sw,sh);
            }
            render();
        }
        set("Steps",32);
        for (int i=0;i<505;++i) process();
        snap("32-steps");
        press(desk.play);
        process();
        if (!ui.preset_load(plug,0)) return false;
        plug->reset(plug);
        process();
        render();
    }
    // Each visible section header focuses the readouts, and the print has no input targets.
    if (!ui.preset_load(plug,0)) return false;
    process(); render();
    const int oldCutoff=int(value("Cutoff")*1000);
    for (int bank=0;bank<6;++bank)
    {
        mouse(1,0,0);
        const auto scoreBefore=area(desk.grid);
        press(desk.heading(bank));
        ctx.edited.clear();
        const int stormX=desk.storm.x+desk.storm.w*(2*bank+1)/12;
        click(stormX,desk.storm.y+desk.storm.h/2);
        process();
        if (!check(ctx.edited.empty() && desk.hitSlot(stormX,desk.storm.y+desk.storm.h/2)==-1,
                   "clicking the artwork leaves the focused bank and parameters alone")) return false;
        if (!check(area(desk.grid)==scoreBefore,"changing bank preserves the single score")) return false;
        for (int j=0;j<2;++j)
        {
            const Rect r=desk.ribbon[j];
            const int param=ribbonParams[bank][j], x=r.x+r.w/2, y=r.y+r.h/2;
            const auto& spec=tbmpc::paramTable[tbmpc::paramIndex(param)];
            ctx.edited.clear();
            drag(x,y,x,y+(value(spec.name)>(spec.min+spec.max)/2?22:-22));
            process();
            if (!check(ctx.edited.count(param),"bank readout automates its corresponding parameter")) return false;
        }
        if (!ui.preset_load(plug,0)) return false;
        process(); render();
    }
    if (!check(int(value("Cutoff")*1000)==oldCutoff,"preset recall after ribbon edits")) return false;
    for (int i=0;i<2;++i)
    {
        const Rect r=desk.keyFields[i];
        const int x=r.x+r.w/2, y=r.y+r.h/2;
        ctx.edited.clear();
        drag(x,y,x,y-24);
        process();
        if (!check(ctx.edited.count(i?id::scale:id::root),"the footer edits root and scale")) return false;
    }
    if (!ui.preset_load(plug,0)) return false;
    process(); render();
    press(desk.heading(0));
    // Every non-momentary parameter can send an automation event directly from this screen.
    for (int i=0;i<int(id::count);++i)
    {
        if (i==int(id::regen) || i==int(id::seedBack)) continue;
        const auto& spec=tbmpc::paramTable[tbmpc::paramIndex(i)];
        const double before=value(spec.name);
        const int dy=before>(spec.min+spec.max)/2?24:-24;
        ctx.edited.clear();
        dragSlot(i,0,i==int(id::filter)?-8:dy); // Select Twin Peak before exercising its spread.
        process();
        if (!check(value(spec.name)!=before && ctx.edited.count(i),spec.name)) return false;
    }
    // Clear short-lived drag readouts before a new patch is exercised.
    if (!ui.preset_load(plug,0)) return false;
    process();
    render();
    auto brightText=[&](Rect r) {
        const auto pixels=area(r);
        return std::any_of(pixels.begin(),pixels.end(),[](uint32_t px) {
            return ((px>>16)&255)>185 && ((px>>8)&255)>185 && (px&255)>185;
        });
    };
    auto tryInactive=[&](Rect r) {
        const int x=r.x+r.w/2,y=r.y+r.h/2;
        drag(x,y,x,y-20);
        mouse(3,x,y,0,2);
        ui.ui_mouse(plug,0,x,y,0,0,0,2);
        mouse(2,x,y);
        process();
    };
    set("Peak Spread",2.25);
    for (auto filter : {tbmpc::filter303,tbmpc::filter18dB,tbmpc::filterTwinPeak})
    {
        set("Filter",filter);
        const Rect spread=desk.slots[id::peakSpread];
        const bool active=filter==tbmpc::filterTwinPeak;
        if (!check(brightText(spread)==active,"Peak Spread follows the filter model")) return false;
        ctx.edited.clear();
        if (active) { dragSlot(id::peakSpread,0,-12); process(); }
        else tryInactive(spread);
        if (!check(bool(ctx.edited.count(id::peakSpread))==active && (active || value("Peak Spread")==2.25),
                   "only Twin Peak admits direct spread edits")) return false;
    }
    press(desk.heading(2));
    set("Slide Time",.625);
    for (int mode : {0,1})
        for (int slide : {0,1})
        {
            set("Mode",mode);
            set("Slide",slide);
            const bool active=mode==1 || slide==1;
            const Rect time=desk.slots[id::slideTime], readout=desk.ribbon[1];
            if (!check(brightText(time)==active && brightText(readout)==active,
                       "both 303 Time readouts follow the slide and note modes")) return false;
            if (!active)
            {
                ctx.edited.clear();
                tryInactive(time);
                tryInactive(readout);
                if (!check(!ctx.edited.count(id::slideTime) && value("Slide Time")==.625,
                           "inactive time retains its automated value")) return false;
            }
        }
    if (!ui.preset_load(plug,0)) return false;
    process(); render();
    const auto glide=desk.slots[id::glide];
    click(glide.x+glide.w*3/4,glide.y+glide.h*3/4); process();
    if (!check(value("Slide")==1,"303 slide has a direct button")) return false;
    click(glide.x+glide.w/4,glide.y+glide.h*3/4); process();
    if (!check(value("Slide")==0,"TB-3PO slide has a direct button")) return false;
    press(desk.tools[size_t(Item::Learn)]);
    press(desk.slots[id::slideTime]);
    press(desk.slots[id::cutoff]);
    clap_event_midi_t cc {};
    cc.header={sizeof(cc),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_MIDI,0};
    cc.data[0]=0xb0; cc.data[1]=74; cc.data[2]=95;
    clap_input_events_t midi {&cc.header,[](const clap_input_events_t*) -> uint32_t { return 1; },
        [](const clap_input_events_t* e,uint32_t) { return static_cast<const clap_event_header_t*>(e->ctx); }};
    const auto* input=block.in_events;
    block.in_events=&midi;
    process(); // learn
    cc.data[2]=102;
    process(); // control
    block.in_events=input;
    if (!check(std::abs(value("Cutoff")-102.0/127.0)<.0001,"MIDI learn still controls desktop parameters")) return false;

    ctx.edited.clear();
    sweepPlot(performFilterPlot);
    process();
    if (!check(value("Cutoff")>.94 && value("Resonance")>.8 &&
        ctx.edited.count(find("Cutoff").id) && ctx.edited.count(find("Resonance").id),"filter XY automation")) return false;
    ctx.edited.clear();
    sweepPlot(pitchPlot);
    sweepPlot(cutoffPlot);
    process();
    if (!check(value("Pitch LFO Amount")>.75 && value("Cutoff LFO Amt")>.75 &&
        ctx.edited.count(find("Pitch LFO Speed").id) && ctx.edited.count(find("Cutoff LFO Speed").id),"both LFO XY plots automate")) return false;

    // Overlapping real-time automation gestures must remain paired with the owning finger.
    const auto contact = [&](int phase, int finger, int plot, double x, double y) {
        const Rect r=desk.plotArea(plot);
        ui.ui_mouse(plug,phase+5,r.x+x*(r.w-1),r.y+y*(r.h-1),finger,0,0,1);
    };
    for (auto [a,b] : {std::pair{pitchPlot,cutoffPlot},std::pair{performFilterPlot,envelopePlot}})
    {
        const auto aAxes=axesFor(a), bAxes=axesFor(b);
        contact(0,17,a,.1,.2);
        contact(0,93,b,.9,.8);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(aAxes.x),clap_id(aAxes.y),clap_id(bAxes.x),clap_id(bAxes.y)},
                   "two fingers open four independent host automation gestures")) return false;
        // The first finger crosses into the second pad; its original pad retains ownership.
        contact(1,17,b,.5,.25);
        contact(1,93,b,.3,.9);
        process();
        auto read=[&](int param) { return value(tbmpc::paramTable[tbmpc::paramIndex(param)].name); };
        if (!check(std::abs(read(aAxes.y)-.75)<.001 && std::abs(read(bAxes.y)-.1)<.001,
                   "crossing fingers stay assigned to the original pads")) return false;
        contact(0,62,b,.2,.2);
        contact(2,62,b,.4,.4);
        contact(2,17,b,.5,.25);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(bAxes.x),clap_id(bAxes.y)},
                   "lifting a finger releases only that pad, including after a spare finger touched it")) return false;
        contact(1,17,a,1,1);
        contact(1,93,b,.6,.1);
        contact(3,93,b,0,1);
        process();
        if (!check(ctx.openGestures.empty() && std::abs(read(aAxes.y)-.75)<.001 && std::abs(read(bAxes.y)-.9)<.001,
                   "the other pad keeps moving until cancellation and stale moves cannot restart it")) return false;
    }
    press(desk.axisLock(pitchPlot,0));
    contact(0,17,pitchPlot,.1,.2);
    contact(0,93,cutoffPlot,.7,.5);
    process();
    if (!check(!ctx.openGestures.count(id::pitchLfoSpeed) && ctx.openGestures.size()==3,
               "touch automation respects each pad's axis locks")) return false;
    mouse(4,0,0);
    process();
    if (!check(ctx.openGestures.empty(),"losing capture ends all live touch axes")) return false;
    press(desk.axisLock(pitchPlot,0));

    contact(0,17,performFilterPlot,.2,.3);
    contact(0,93,envelopePlot,.8,.7);
    process();
    if (!check(ctx.openGestures.size()==4,"both Perform pads are held before the resize")) return false;
    ui.ui_render(plug,1352,708,1,&width,&height);
    process();
    if (!check(ctx.openGestures.empty(),"resizing closes all active pad gestures")) return false;
    render();
    ctx.edited.clear();
    contact(1,17,performFilterPlot,1,1);
    contact(1,93,envelopePlot,0,0);
    process();
    if (!check(ctx.openGestures.empty() && ctx.edited.empty(),"moves after a resize require a fresh touch down")) return false;

    // A platform may reuse a contact ID whose lift it lost. The new contact must not inherit the stale pad or control.
    {
        const auto pitch=axesFor(pitchPlot), cutoff=axesFor(cutoffPlot);
        contact(0,17,pitchPlot,.2,.2);
        process();
        contact(0,17,cutoffPlot,.8,.8);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(cutoff.x),clap_id(cutoff.y)},
                   "a reused contact ID releases the pad its lost lift left behind")) return false;
        contact(2,17,cutoffPlot,.8,.8);
        const Rect knob=desk.slots[id::accent];
        ui.ui_mouse(plug,5,knob.x+knob.w/2,knob.y+knob.h/2,41,0,0,1);
        ui.ui_mouse(plug,6,knob.x+knob.w/2,knob.y+knob.h/2-10,41,0,0,1);
        process();
        contact(0,41,pitchPlot,.6,.6);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(pitch.x),clap_id(pitch.y)},
                   "a reused contact ID ends the control drag its lost lift left behind")) return false;
        contact(2,41,pitchPlot,.6,.6);
        process();
        if (!check(ctx.openGestures.empty(),"the reused contacts lift cleanly")) return false;
    }

    // A platform's next first contact means every finger has lifted. Whatever lost lifts hold lets go; the mouse keeps its drag.
    {
        const auto pitch=axesFor(pitchPlot), cutoff=axesFor(cutoffPlot);
        const Rect area=desk.plotArea(cutoffPlot);
        mouse(0,area.x+area.w/4,area.y+area.h/4);
        contact(0,17,pitchPlot,.3,.3);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(pitch.x),clap_id(pitch.y),clap_id(cutoff.x),clap_id(cutoff.y)},
                   "a finger and the mouse hold one pad each")) return false;
        mouse(10,0,0);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(cutoff.x),clap_id(cutoff.y)},
                   "a new first contact releases the pad a lost lift held and leaves the mouse drag")) return false;
        mouse(2,area.x+area.w/4,area.y+area.h/4);
        const Rect knob=desk.slots[id::accent];
        ui.ui_mouse(plug,5,knob.x+knob.w/2,knob.y+knob.h/2,41,0,0,1);
        ui.ui_mouse(plug,6,knob.x+knob.w/2,knob.y+knob.h/2+10,41,0,0,1);
        process();
        mouse(10,0,0);
        process();
        const double accent=value("Accent");
        mouse(0,knob.x+knob.w/2,knob.y+knob.h/2);
        mouse(1,knob.x+knob.w/2,knob.y+knob.h/2+20);
        mouse(2,knob.x+knob.w/2,knob.y+knob.h/2+20);
        process();
        if (!check(ctx.openGestures.empty() && value("Accent")<accent,
                   "a new first contact frees the mouse from a control a lost lift held")) return false;
    }

    // An axis lock toggled under a held finger ends or resumes only that axis, and the mouse cannot take the pad.
    {
        const auto pitch=axesFor(pitchPlot);
        contact(0,17,pitchPlot,.4,.4);
        process();
        press(desk.axisLock(pitchPlot,1));
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(pitch.x)},"locking a held pad's axis ends its gesture")) return false;
        press(desk.axisLock(pitchPlot,1));
        process();
        const double held=value(tbmpc::paramTable[tbmpc::paramIndex(pitch.y)].name);
        const Rect area=desk.plotArea(pitchPlot);
        drag(area.x+2,area.y+2,area.x+3,area.y+3);
        process();
        if (!check(ctx.openGestures==std::set<clap_id>{clap_id(pitch.x),clap_id(pitch.y)} &&
                   value(tbmpc::paramTable[tbmpc::paramIndex(pitch.y)].name)==held,
                   "unlocking resumes the axis and the mouse leaves a finger's pad alone")) return false;
        contact(2,17,pitchPlot,.4,.4);
        process();
        if (!check(ctx.openGestures.empty(),"the finger lifts cleanly after the lock changes")) return false;
    }

    // An open list scrolls wherever it lies, even over the readout of a pad a finger is holding.
    {
        const Rect filter=desk.plotArea(performFilterPlot), field=desk.keyFields[1], readout=desk.ribbon[0];
        const int px=std::max(field.x,readout.x)+6, py=readout.y+readout.h/2;
        contact(0,17,performFilterPlot,.5,.5);
        process();
        const double cutoff=value("Cutoff");
        if (!check(px<std::min(field.x+field.w,readout.x+readout.w) &&
                   desk.hitSlot(px,py,desk.groupAt(filter.x,filter.y))==id::cutoff,
                   "the scale list's test point lies over the held pad's Cutoff readout")) return false;
        press(field);
        auto listRows=[&] {
            const uint32_t* pixels=render();
            std::vector<uint32_t> rows;
            for (int y=(py-30)*scale;y<(py+30)*scale;++y)
                rows.insert(rows.end(),pixels+size_t(y)*width+(px-4)*scale,pixels+size_t(y)*width+(px+90)*scale);
            return rows;
        };
        const auto before=listRows();
        mouse(3,px,py,0,-3);
        const auto after=listRows();
        process();
        if (!check(before!=after && value("Cutoff")==cutoff,"a held pad leaves an open list free to scroll")) return false;
        click(desk.storm.x+desk.storm.w/2,desk.storm.y+desk.storm.h/2);
        contact(2,17,performFilterPlot,.5,.5);
        process();
        if (!check(ctx.openGestures.empty(),"the list closes and the pad lifts cleanly")) return false;
    }

    // A dragged control belongs to its drag: the wheel and the arrow keys leave it alone until release.
    {
        const Rect knob=desk.slots[id::accent];
        const float x=knob.x+knob.w/2, y=knob.y+knob.h/2;
        mouse(0,x,y);
        mouse(1,x,y-12);
        process();
        const double dragged=value("Accent");
        mouse(3,x,y-12,0,2);
        process();
        if (!check(value("Accent")==dragged && ctx.openGestures.count(id::accent),
                   "the wheel leaves a dragged control to its drag")) return false;
        mouse(9,0,0,0,0,2);
        process();
        if (!check(value("Accent")==dragged && ctx.openGestures.count(id::accent),
                   "the arrow keys leave a dragged control to its drag")) return false;
        mouse(2,x,y-12);
        process();
        if (!check(ctx.openGestures.empty(),"the drag ends its own gesture")) return false;
    }

    // A host may deactivate and reactivate the plug-in mid-drag (an audio device change). In CLAP the drag keeps its
    // gesture; the rest of its values arrive inside it, and its release ends it.
    {
        const Rect knob=desk.slots[id::accent];
        const float x=knob.x+knob.w/2, y=knob.y+knob.h/2;
        mouse(0,x,y);
        mouse(1,x,y+12);
        process();
        plug->stop_processing(plug);
        plug->deactivate(plug);
        if (!check(plug->activate(plug,48000.0,32,512) && plug->start_processing(plug),"the plug-in reactivates")) return false;
        const double held=value("Accent");
        mouse(1,x,y+30);
        process();
        if (!check(value("Accent")<held && ctx.openGestures.count(id::accent),
                   "a drag keeps its CLAP gesture across a host restart")) return false;
        mouse(2,x,y+30);
        process();
        if (!check(ctx.openGestures.empty(),"the drag ends its gesture after a host restart")) return false;
    }

    // A double-click that picks a control for MIDI Learn changes nothing: its second click only finishes the pick.
    // Without that, a knob reset to its default and Regen rolled a new seed.
    for (const int slot : {int(id::accent), int(id::regen)})
    {
        const Rect r=desk.slots[size_t(slot)];
        const float x=r.x+r.w/2, y=r.y+r.h/2;
        const double accent=value("Accent"), seed=value("Seed");
        if (!check(accent!=find("Accent").default_value,"Accent is away from its default")) return false;
        ctx.edited.clear();
        press(desk.tools[size_t(Item::Learn)]);
        mouse(0,x,y); mouse(2,x,y);
        ui.ui_mouse(plug,0,x,y,0,0,0,2); mouse(2,x,y);
        process();
        render();
        const bool unchanged=value("Accent")==accent && value("Seed")==seed && ctx.edited.empty();
        bool reset=true;
        if (slot==int(id::accent))
        {
            // Once picked, the control still resets on a later double-click while Learn waits for its controller.
            mouse(0,x,y); mouse(2,x,y);
            ui.ui_mouse(plug,0,x,y,0,0,0,2); mouse(2,x,y);
            process();
            reset=value("Accent")==find("Accent").default_value;
            set("Accent",accent);
        }
        press(desk.tools[size_t(Item::Learn)]);
        process();
        if (!check(unchanged,"a double-click that picks a control for MIDI Learn changes nothing")) return false;
        if (!check(reset,"a later double-click resets the control MIDI Learn waits for")) return false;
    }

    for (int slot : {pitchPlot, cutoffPlot})
    {
        const int shapeParam=shapeFor(slot);
        const char* shapeName=tbmpc::paramTable[tbmpc::paramIndex(shapeParam)].name;
        std::vector<uint32_t> lastTrace;
        for (int shape=0;shape<int(tbmpc::LfoShape::count);++shape)
        {
            press(desk.shapeCell(shapeParam,shape));
            process();
            const auto trace=area(desk.plotArea(slot));
            if (!check(value(shapeName)==shape && trace!=lastTrace,"waveform icon selects and draws its shape")) return false;
            lastTrace=trace;
        }
        const auto axes=axesFor(slot);
        for (int axis=0;axis<2;++axis)
        {
            const char* name=tbmpc::paramTable[tbmpc::paramIndex(axis ? axes.y : axes.x)].name;
            const double before=value(name);
            const Rect lock=desk.axisLock(slot,axis);
            const Rect icon{lock.x+(lock.w-16)/2,lock.y+(lock.h-7)/2,7,7};
            const auto unlocked=area(icon);
            press(lock);
            if (!check(area(icon)!=unlocked,"an engaged axis shows a lock")) return false;
            ctx.edited.clear();
            sweepPlot(slot);
            process();
            if (!check(value(name)==before && !ctx.edited.count(axis ? axes.y : axes.x) &&
                       ctx.edited.count(axis ? axes.x : axes.y),"locked LFO axis emits no edits")) return false;
            press(lock);
            mouse(1,0,0);
            if (!check(area(icon)==unlocked,"unlocking clears the padlock")) return false;
        }
        press(desk.shapeCell(shapeParam,0));
    }
    for (int slot : {performFilterPlot,envelopePlot})
    {
        const auto axes=axesFor(slot);
        ctx.edited.clear();
        sweepPlot(slot);
        process();
        if (!check(ctx.edited.count(axes.x) && ctx.edited.count(axes.y) &&
                   value(tbmpc::paramTable[tbmpc::paramIndex(axes.x)].name)==1 &&
                   value(tbmpc::paramTable[tbmpc::paramIndex(axes.y)].name)==1,"Perform pad reaches both endpoints")) return false;
    }

    for (int mode : {1,0})
    {
        set("Seed Mode",mode);
        for (int taps=1;taps<=6;++taps)
        {
            const double previous=value("Seed");
            const Rect target=taps%2 ? desk.face : desk.regenKey;
            const int x=target.x+target.w/2, y=target.y+target.h/2;
            ui.ui_mouse(plug,0,x,y,0,0,0,taps);
            ui.ui_mouse(plug,2,x,y,0,0,0,taps);
            process();
            if (!check(previous!=value("Seed"),"each repeated smiley or caption press rolls a new seed")) return false;
        }
    }
    set("Seed Mode",1);
    const double beforeBarcode=value("Seed");
    const Rect barcode=desk.slots[id::seed];
    const int bx=barcode.x+barcode.w/2,by=barcode.y+barcode.h/2;
    const auto beforeSeedDigits=area(desk.slots[id::seedBack]);
    mouse(0,bx,by); mouse(1,bx+35,by);
    if (!check(area(desk.slots[id::seedBack])!=beforeSeedDigits,"seed display follows a barcode drag before host flush")) return false;
    mouse(2,bx+35,by);
    process();
    if (!check(beforeBarcode!=value("Seed"),"seed barcode drag")) return false;
    const auto scaleBox=desk.slots[id::scale];
    press(scaleBox);
    mouse(3,scaleBox.x,scaleBox.y,0,-1000);
    // The scale list opens above this row. Select the last visible choice.
    click(scaleBox.x+35,scaleBox.y-18);
    process();
    if (!check(value("Scale")==find("Scale").max_value,"last scale reachable from desktop menu")) return false;

    set("Steps",9);
    const Rect ninth=desk.column(8,9).intersect(desk.lane(0));
    const auto restingHeader=area(ninth);
    click(desk.grid.x+desk.grid.w-2,ninth.y+ninth.h/2);
    mouse(1,0,0);
    if (!check(area(ninth)!=restingHeader,"the ninth step of a short pattern is selectable at the far edge")) return false;
    set("Steps",32);
    auto cell=[&](int i,int lane) { return desk.column(i,32).intersect(desk.lane(lane)); };
    const auto last=cell(31,1), first=cell(0,1);
    const int fx=first.x+first.w/2,fy=first.y+first.h/2;
    const int lx=last.x+last.w/2,ly=last.y+last.h/2;
    mouse(3,lx,ly,0,-2); // Two scroll detents lower the last step two semitones.
    process();
    set("Seed Mode",0);
    const auto pitchBefore=area(first);
    const int marks=ctx.stateDirtyCalls;
    drag(fx,fy,fx,fy-21);
    const Rect gate=cell(0,2),to=cell(3,2);
    drag(fx,gate.y+gate.h/2,to.x+to.w/2,gate.y+gate.h/2);
    press(cell(0,3));
    press(cell(0,4));
    process();
    const auto pitchEdited=area(first);
    if (!check(value("Seed Mode")==1 && ctx.stateDirtyCalls>marks && pitchEdited!=pitchBefore,
               "step edits lock random seed, notify host and repaint pitch")) return false;
    mouse(1,0,0);

    MemStream saved;
    clap_ostream_t out {&saved,MemStream::write};
    if (!check(state.save(plug,&out),"save edited project")) return false;
    auto word=[&](size_t offset) {
        uint32_t v=0;
        if(offset+4<=saved.data.size()) std::memcpy(&v,saved.data.data()+offset,4);
        return v;
    };
    auto record=[&](uint32_t id) -> int {
        for(size_t off=24;off+8<=12+word(8);off+=8)
            if(word(off)==id) { float f; const auto v=word(off+4);std::memcpy(&f,&v,4);return int(f); }
        return -1;
    };
    const int step=record(0x534c0001);
    if (!check((record(0x534c0020)&255)==254 && step>=0 && (step&255)==3 && (step&0x2a00)==0x2a00 &&
             (record(0x534c0004)&0x300)==(step&0x300),"pitch, gate paint, accent and slide persist as SP-16 records")) return false;
    if (!ui.preset_load(plug,0)) return false;
    process();
    clap_istream_t in {&saved,MemStream::read};
    if (!state.load(plug,&in)) return false;
    process();
    if (!check(area(first)==pitchEdited,"edited pattern restored after preset load")) return false;
    auto raw=saved;
    raw.readPos=0;
    raw.data=std::vector<uint8_t>(saved.data.begin()+12,saved.data.begin()+12+word(8));
    clap_istream_t rawIn {&raw,MemStream::read};
    if (!check(state.load(plug,&rawIn),"raw SP-16 state import")) return false;
    process();

    // Edits made on another seed must survive switching and a desktop project round trip.
    const int seedA=int(value("Seed")), seedB=seedA^0x3000;
    set("Seed",seedB);
    mouse(3,fx,fy,0,5);
    process();
    set("Seed",seedA);
    MemStream bank;
    clap_ostream_t bankOut {&bank,MemStream::write};
    if (!check(state.save(plug,&bankOut),"save two edited seeds")) return false;
    auto hasRecord=[](const MemStream& data, uint32_t wanted, int pitch) {
        uint32_t inner=0;
        if (data.data.size()<24) return false;
        std::memcpy(&inner,data.data.data()+8,4);
        for (size_t i=24;i+8<=std::min(data.data.size(),size_t(12)+inner);i+=8)
        {
            uint32_t id; float packed;
            std::memcpy(&id,data.data.data()+i,4);
            std::memcpy(&packed,data.data.data()+i+4,4);
            if (id==wanted) return (int(packed)&255)==pitch;
        }
        return false;
    };
    if (!check(hasRecord(bank,0x534c0001u,3) && hasRecord(bank,0x60000000u+32u*seedB,5),
               "desktop seeds have independent pitch records")) return false;
    if (!ui.preset_load(plug,0)) return false;
    clap_istream_t bankIn {&bank,MemStream::read};
    if (!state.load(plug,&bankIn)) return false;
    set("Seed",seedB);
    mouse(3,fx,fy,0,1);
    process();
    MemStream recalled;
    clap_ostream_t recalledOut {&recalled,MemStream::write};
    if (!check(state.save(plug,&recalledOut) && hasRecord(recalled,0x534c0001u,6)
               && hasRecord(recalled,0x60000000u+32u*seedA,3),"reopened seed picks up its own saved pitch")) return false;
    raw.readPos=0;
    if (!state.load(plug,&rawIn)) return false;
    process();
    render();
    mouse(0,fx,fy);
    raw.readPos=0;
    if (!state.load(plug,&rawIn)) return false;
    mouse(1,fx,fy-35);
    mouse(2,fx,fy-35);
    process();
    MemStream afterDrag;
    clap_ostream_t afterDragOut{&afterDrag,MemStream::write};
    if (!check(state.save(plug,&afterDragOut) && hasRecord(afterDrag,0x534c0001u,3),
               "a held pitch drag cannot cross a same-seed project recall")) return false;
    drag(fx,fy,fx,fy-7);
    process();
    afterDrag.data.clear();
    if (!check(state.save(plug,&afterDragOut) && hasRecord(afterDrag,0x534c0001u,4),
               "a fresh pitch drag edits the recalled project")) return false;
    // A valid multi-seed project can exceed the previous 4096-record single-pattern limit.
    MemStream large;
    const uint32_t count=4100, header[]={0x50334254u,2u,count};
    large.data.resize(sizeof(header)+count*8);
    std::memcpy(large.data.data(),header,sizeof(header));
    for (uint32_t n=0;n<count;++n)
    {
        const uint32_t id=0x60000000u+n;
        const float offset=1;
        std::memcpy(large.data.data()+12+n*8,&id,4);
        std::memcpy(large.data.data()+16+n*8,&offset,4);
    }
    clap_istream_t manyIn {&large,MemStream::read};
    if (!check(state.load(plug,&manyIn),"import large SP-16 seed bank")) return false;
    const float invalid=128; // signed pitch -128 is outside the released edit range.
    std::memcpy(large.data.data()+16+(count-1)*8,&invalid,4);
    large.readPos=0;
    if (!check(!state.load(plug,&manyIn),"reject malformed packed pitch")) return false;
    raw.readPos=0;
    if (!state.load(plug,&rawIn)) return false;
    process();
    const auto distant=cell(15,1);
    const auto heldTrace=area(distant);
    drag(fx,fy,fx,fy-700); // Push the first step far above this pattern.
    process();
    if (!check(area(distant)==heldTrace,"editing an extreme pitch leaves other pitch lines in place")) return false;
    raw.readPos=0;
    if (!state.load(plug,&rawIn)) return false;
    process();

    auto peak=[&] {
        double peak=0;
        for(uint32_t i=0;i<block.frames_count;++i)
            peak=std::max(peak,std::abs(double(block.audio_outputs[0].data32[0][i])));
        return peak;
    };
    plug->reset(plug);
    process();
    if (!check(peak()==0,"idle is silent before audition")) return false;
    const Rect auditionCell=cell(0,3);
    const int ax=auditionCell.x+auditionCell.w/2, ay=auditionCell.y+auditionCell.h/2;
    mouse(0,ax,ay,0,0,1); mouse(2,ax,ay,0,0,1);
    process();
    if (!check(peak()>.0001,"numbered step audibly auditions while stopped")) return false;

    clap_event_transport_t transport {};
    transport.flags=CLAP_TRANSPORT_HAS_TEMPO|CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
    transport.tempo=120;
    block.transport=&transport;
    plug->reset(plug);
    process();
    render();
    // The contact rail follows the current step independently of the transport legend.
    const Rect legend{desk.play.x+desk.play.w*3/10, desk.play.y,
                      desk.play.w*13/20, desk.play.h*4/5-2};
    const auto stopped=area(legend);
    press(desk.play,1);
    if (!check(ctx.transportRequests==1,"Shift-Play requests DAW transport when supported")) return false;
    press(desk.play);
    double previewPeak=0;
    // Play draws a fresh seed from the frames rendered so far, and that pattern may open with rests.
    // Listen for at least 72 blocks, then until its first note, for up to one 32-step pattern at 120 BPM.
    for(int i=0;i<750 && (i<72 || previewPeak<=.0001);++i) { process(); previewPeak=std::max(previewPeak,peak()); }
    const auto preview=area(legend);
    if (!check(preview!=stopped && previewPeak>.0001,"local Play sends audio and shows Stop without running host")) return false;
    MemStream beforeBrowsing;
    clap_ostream_t savedBrowse {&beforeBrowsing,MemStream::write};
    if (!state.save(plug,&savedBrowse)) return false;
    const int callbacksBefore=ctx.callbackRequests;
    const int programs=ui.preset_count(plug);
    if (!check(programs>=8,"factory bass patches listed")) return false;
    for (int i=0;i<3*programs;++i)
        if (!ui.preset_load(plug,i%programs)) return false;
    if (!check(ctx.callbackRequests-callbacksBefore<=1,"rapid recalls share a pending host callback")) return false;
    // Browse through the MIDI-only presets while local playback is armed.
    // Returning to a sequence must produce sustained audio without another click.
    for (int lap=0;lap<3;++lap)
        for (int index=0;index<programs;++index)
        {
            if (!ui.preset_load(plug,lap%2 ? programs-1-index : index)) return false;
            process();
        }
    if (!ui.preset_load(plug,5)) return false;
    for (int i=0;i<200;++i) process();
    if (!check(peak()<.00001,"Note Bass waits for MIDI during internal preset browsing")) return false;
    if (!ui.preset_load(plug,1)) return false;
    double resumedPeak=0;
    for (int i=0;i<200;++i)
    {
        process();
        if (i>=150) resumedPeak=std::max(resumedPeak,peak());
    }
    if (!check(area(legend)==preview && resumedPeak>.0001,"sequence audio resumes after rapid preset browsing")) return false;
    // Find a sounding boundary, then verify that switching the waveform joins to it.
    float tail=0;
    for (int i=0;i<180 && std::abs(tail)<.005f;++i)
    {
        process();
        tail=block.audio_outputs[0].data32[0][block.frames_count-1];
    }
    if (!check(std::abs(tail)>=.005f && ui.preset_load(plug,3),"sounding preset transition")) return false;
    process();
    if (!check(std::abs(block.audio_outputs[0].data32[0][0]-tail)<1.e-6f,"continuous sample at live preset boundary")) return false;
    press(desk.play);
    process();
    if (!check(area(legend)==stopped,"local Stop releases preview control")) return false;
    press(desk.play);
    process();
    transport.flags|=CLAP_TRANSPORT_IS_PLAYING;
    transport.song_pos_beats=8ull*CLAP_BEATTIME_FACTOR;
    process();
    const auto synced=area(legend);
    if (!check(synced!=preview && synced!=stopped,"DAW start replaces preview and displays Sync")) return false;
    // Exercise the live host clock across late song positions, short blocks and preset bursts.
    // A MIDI-only patch may rest until a note arrives. Each sequenced patch must sound again.
    int64_t hostFrame=0;
    const auto hostBlock=[&] {
        transport.song_pos_beats=8ll*CLAP_BEATTIME_FACTOR+hostFrame*CLAP_BEATTIME_FACTOR/24000;
        process();
        hostFrame+=block.frames_count;
        for (uint32_t channel=0;channel<2;++channel)
            for (uint32_t i=0;i<block.frames_count;++i)
                if (!std::isfinite(block.audio_outputs[0].data32[channel][i])) return false;
        return true;
    };
    if (!ui.preset_load(plug,5)) return false;
    for (int i=0;i<200;++i)
        if (!hostBlock()) return false;
    const auto midiPrompt=area(legend);
    if (!check(peak()<.00001 && midiPrompt!=synced && midiPrompt!=stopped && midiPrompt!=preview,
               "Note Bass waits silently with a distinct MIDI prompt during DAW playback")) return false;
    const auto quietEnvelope=area(desk.plotArea(envelopePlot));
    clap_event_note_t bassNote {};
    bassNote.header={sizeof(bassNote),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_NOTE_ON,0};
    bassNote.note_id=-1;
    bassNote.key=48;
    bassNote.velocity=.85;
    clap_input_events_t bassInput {&bassNote.header,midi.size,midi.get};
    block.in_events=&bassInput;
    if (!hostBlock() || !check(peak()>.0001,"Note Bass sounds on an incoming MIDI note")) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(70));
    if (!check(area(desk.plotArea(envelopePlot))!=quietEnvelope,"the Perform envelope responds to a sounding MIDI note")) return false;
    bassNote.header.type=CLAP_EVENT_NOTE_OFF;
    if (!hostBlock()) return false;
    block.in_events=input;
    for (int lap=0;lap<8;++lap)
    {
        for (int i=0;i<12;++i)
        {
            if (!ui.preset_load(plug,(i+lap)%programs) || !hostBlock()) return false;
        }
        const int finalPreset=lap%5;
        if (!ui.preset_load(plug,finalPreset)) return false;
        double level=0;
        for (int i=0;i<480;++i)
        {
            if (!hostBlock()) return false;
            if (i>=120) level=std::max(level,peak());
        }
        if (!check(level>.0001,"FL-style transport keeps sequenced presets audible after browsing")) return false;
    }
    transport.flags&=~CLAP_TRANSPORT_IS_PLAYING;
    process();
    if (!check(area(legend)==stopped,"host stop does not resume preview")) return false;
    block.transport=nullptr;

    clap_istream_t restoreBrowse {&beforeBrowsing,MemStream::read};
    if (!state.load(plug,&restoreBrowse)) return false;
    process();

    // Two seeds must actually sound before the sequencer offers the earlier one for recall.
    set("Seed Mode",1);
    press(desk.play);
    for (int i=0;i<80;++i) process();
    const double playedSeed=value("Seed");
    press(desk.slots[id::regen]);
    for (int i=0;i<80;++i) process();
    press(desk.play);
    process();
    if (!check(value("Seed")!=playedSeed,"the regenerated seed played")) return false;
    press(desk.slots[id::seedBack]);
    process();
    if (!check(value("Seed")==playedSeed,"Recall restores the previous played seed")) return false;

    press(cell(0,0));
    const auto crest=[&] { return area(desk.crest); };
    const auto storm=[&] { return area(desk.storm); };
    const auto smile=[&] { return area(desk.face); };
    const auto stormSamples=[&] {
        std::array<std::vector<uint32_t>,3> result;
        constexpr int samples[][2]={{2,24},{38,62},{77,98}};
        for (size_t i=0;i<result.size();++i)
            result[i]=area({desk.storm.x+desk.storm.w*samples[i][0]/100,desk.storm.y,
                            desk.storm.w*(samples[i][1]-samples[i][0])/100,desk.storm.h});
        return result;
    };
    press(desk.crest);
    const auto held=crest(), moving=storm(), turning=smile(), nextCap=area(cell(1,0));
    const auto movingParts=stormSamples();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const auto laterParts=stormSamples();
    for (size_t i=0;i<laterParts.size();++i)
        if (!check(laterParts[i]!=movingParts[i],"both ends and the crossing of the panoramic storm animate during camera hold")) return false;
    if (!check(crest()==held && storm()!=moving && smile()!=turning && area(cell(1,0))==nextCap,
               "the held crest, turning smiley and moving footer have independent regions")) return false;
    press(desk.crest);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    if (!check(crest()!=held,"crest resumes")) return false;
    press(desk.tools[size_t(Item::Motion)]);
    const auto frozenCrest=crest(), frozenStorm=storm(), frozenFace=smile();
    // The film stays anchored on resize. Only the trailing bezel moves.
    Rect print = desk.storm;
    print.w -= 24;
    const auto frozenPrint = area(print);
    auto framed = [&](const uint32_t* pixels, int stride, Rect r) {
        const int x = r.x * scale, y = r.y * scale;
        const int w = r.w * scale, h = r.h * scale;
        return pixels[y*stride + x+w-1] == 0xff080812u &&
               pixels[(y+h-1)*stride + x] == 0xff080812u &&
               pixels[y*stride + x+w/2] == 0xff696579u;
    };
    if (!check(framed(render(),width,desk.storm),"footer has a swept control bezel")) return false;
    ConsoleLayout wideDesk;
    wideDesk.arrange(1920,540);
    int wideWidth=0,wideHeight=0;
    const auto* wide=ui.ui_render(plug,1920,540,scale,&wideWidth,&wideHeight);
    if (!check(wide && wideWidth==1920*scale && wideHeight==540*scale,"wide Retina resize")) return false;
    if (!check(framed(wide,wideWidth,wideDesk.storm),"footer bezel follows the resized window")) return false;
    std::vector<uint32_t> commonStorm;
    for (int y=0;y<desk.storm.h*scale;y+=3)
        for (int x=0;x<print.w*scale;x+=3)
            commonStorm.push_back(wide[(wideDesk.storm.y*scale+y)*wideWidth+wideDesk.storm.x*scale+x]);
    if (!check(commonStorm==frozenPrint,"widening the editor reveals the next whips at the same scale")) return false;
    render();
    set("Resonance",.28);
    mouse(1,0,0);
    // Give the live envelope display time to settle at this held audio frame.
    std::this_thread::sleep_for(std::chrono::milliseconds(430));
    const auto* partial=render();
    const std::vector<uint32_t> expected(partial,partial+size_t(width)*height);
    ui.ms_per_full_render(plug,960,540,scale);
    if (!check(std::equal(expected.begin(),expected.end(),render()),"partial and full paints match at Retina scale")) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(130));
    if (!check(crest()==frozenCrest && storm()==frozenStorm && smile()==frozenFace,"global motion hold")) return false;
    press(desk.crest,1);
    if (!check(crest()!=frozenCrest && storm()==frozenStorm,"manual cut while global motion is held")) return false;
    const auto lastCap=area(cell(31,0)), firstCap=area(cell(0,0)), firstCounter=area(desk.counter);
    press(cell(31,0)); mouse(1,0,0);
    if (!check(storm()==frozenStorm && area(cell(31,0))!=lastCap && area(desk.counter)!=firstCounter,
               "the hardware step counter and score follow selection while artwork is frozen")) return false;
    press(cell(0,0)); mouse(1,0,0);
    if (!check(area(cell(0,0))==firstCap && area(cell(31,0))==lastCap && area(desk.counter)==firstCounter,
               "returning to step one restores both the ruler and hardware counter")) return false;
    const auto step17=area(cell(16,0));
    press(desk.counter);
    if (!check(area(cell(16,0))!=step17 && area(desk.counter)!=firstCounter,"step counter jumps to the second half")) return false;
    press(desk.counter);
    if (!check(area(cell(16,0))==step17 && area(desk.counter)==firstCounter,"step counter returns to the first half")) return false;
    press(desk.tools[size_t(Item::Motion)]);
    std::this_thread::sleep_for(std::chrono::milliseconds(140));
    if (!check(storm()!=frozenStorm,"the storm resumes after a global motion hold")) return false;

    // A cutoff-text refresh must not drop a drag, and losing capture must end it.
    const auto volume = desk.slots[id::volume];
    const int vx = volume.x + volume.w / 2, vy = volume.y + volume.h / 2;
    const auto beforeDrag = area(volume);
    {
        clap_event_param_value_t event {};
        event.header = {sizeof(event), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        event.param_id = find("Resonance").id;
        event.note_id = event.port_index = event.channel = event.key = -1;
        event.value = 0.91;
        clap_input_events_t events {&event.header, [](const clap_input_events_t*) -> uint32_t { return 1; },
            [](const clap_input_events_t* e, uint32_t) { return static_cast<const clap_event_header_t*>(e->ctx); }};
        const auto* saved = block.in_events;
        block.in_events = &events;
        ctx.lastOutTime = 0;
        block.steady_time += block.frames_count;
        plug->process(plug, &block);
        block.in_events = saved;
    }
    mouse(0, vx, vy);
    mouse(1, vx, vy - 140);
    auto dragged = area(volume);
    if (dragged == beforeDrag)
    {
        mouse(1, vx, vy + 140);
        dragged = area(volume);
    }
    if (!check(dragged != beforeDrag, "the volume drag moves its readout")) return false;
    if (plug->on_main_thread) plug->on_main_thread(plug);
    if (!check(area(volume) == dragged, "a cutoff-text refresh leaves a drag where it is")) return false;
    process();
    const double draggedValue = value("Volume");
    mouse(4, vx, vy);
    mouse(1, vx, vy - 220);
    process();
    if (!check(value("Volume") == draggedValue, "losing mouse capture ends the drag")) return false;
    mouse(2, vx, vy);

    // Changing Resonance from the panel still refreshes Cutoff's Hz readout after audio processes it.
    const auto cutoffRect = desk.slots[id::cutoff];
    const auto resRect = desk.slots[id::resonance];
    const int rx = resRect.x + resRect.w / 2, ry = resRect.y + resRect.h / 2;
    process();
    if (plug->on_main_thread) plug->on_main_thread(plug);
    const auto cutoffBeforeRes = area(cutoffRect);
    mouse(0, rx, ry);
    mouse(1, rx, ry + 200);
    mouse(2, rx, ry + 200);
    area(cutoffRect); // renders panel before audio drains the resonance edit
    process();
    if (plug->on_main_thread) plug->on_main_thread(plug);
    if (!check(area(cutoffRect) != cutoffBeforeRes, "a panel resonance edit refreshes Cutoff's Hz readout")) return false;

    // A mutated pattern (Seed Mode: Random, Mutate) is no seed's own. Its first step edit keeps the rest of what plays:
    // at once, after Play makes the pattern again, and in a saved project. Mutate goes on from it in Random.
    for (int trial=0;trial<5;++trial)
    {
        if (!ui.preset_load(plug,0)) return false;
        set("Seed Mode",0);
        set("Mutate",.3);
        set("Density",3);
        set("Steps",32);
        const auto playAndStop=[&] {
            press(desk.play);
            for (int i=0;i<60;++i) process();
            press(desk.play);
            process();
        };
        const int edited=20+trial;  // away from the play head
        press(cell(edited,0)); // the score marks the picked step
        process();
        for (int i=0;i<4;++i) playAndStop();
        // Each step's pitch, gate, accent and slide as the score shows them, with the play head where every stop leaves it.
        const auto score=[&] {
            mouse(1,0,0);
            std::vector<std::vector<uint32_t>> steps;
            for (int i=0;i<32;++i)
                for (int lane=1;lane<5;++lane)
                {
                    const auto shown=area(cell(i,lane));
                    if (lane==1) steps.push_back(shown);
                    else steps.back().insert(steps.back().end(),shown.begin(),shown.end());
                }
            return steps;
        };
        const auto apart=[&](const auto& a,const auto& b) {
            int n=0;
            for (size_t i=0;i<a.size();++i) n+=a[i]!=b[i];
            return n;
        };
        if (trial==2 || trial==4)
        {
            // A project holds no unedited mix: loaded over one, its seed's own pattern plays, and an edit adds to that.
            MemStream unedited;
            clap_ostream_t uneditedOut {&unedited,MemStream::write};
            clap_istream_t uneditedIn {&unedited,MemStream::read};
            if (!state.save(plug,&uneditedOut) || !state.load(plug,&uneditedIn)) return false;
            process();
            press(cell(edited,0));
        }
        const auto mixed=score();
        if (trial==4)
        {
            set("Mutate",.05);
            playAndStop();
            if (!check(apart(mixed,score())<=8,"Mutate goes on from a project loaded over a mutated pattern")) return false;
            continue;
        }
        press(cell(edited,3));
        MemStream project;
        clap_ostream_t projectOut {&project,MemStream::write};
        clap_istream_t projectIn {&project,MemStream::read};
        if (!state.save(plug,&projectOut)) return false;
        if (trial%2)
        {
            // Back into the plug-in that made it, over the mix it still plays.
            if (!state.load(plug,&projectIn)) return false;
            project.readPos=0;
            press(cell(edited,0));
        }
        process();
        const auto after=score();
        if (!check(value("Seed Mode")==1 && apart(mixed,after)==1 && mixed[edited]!=after[edited],
                   "a mutated pattern's first edit changes its own step alone")) return false;
        playAndStop();
        if (!check(apart(after,score())==0,"an edited mutated pattern stays when Play makes it again")) return false;
        if (!ui.preset_load(plug,0)) return false;
        process();
        if (!state.load(plug,&projectIn)) return false;
        process();
        press(cell(edited,0));
        playAndStop();
        if (!check(apart(after,score())==0,"a saved project holds the whole mutated pattern")) return false;
        press(cell(edited,3)); // and further edits leave it alone too
        process();
        playAndStop();
        if (!check(apart(mixed,score())==0,"taking the edit back leaves the mutated pattern as it was")) return false;
        set("Seed Mode",0);
        set("Mutate",.05);
        playAndStop();
        if (!check(apart(mixed,score())<=8,"Mutate goes on from an edited pattern, not from the seed's own")) return false;
    }
    return true;
}

#ifdef _WIN32
// The host window's own procedure: counts the key presses the editor passes on to it.
int forwardedKeys = 0;
WNDPROC hostProc = nullptr;
LRESULT CALLBACK countingHostProc (HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_KEYDOWN) ++forwardedKeys;
    return CallWindowProcW (hostProc, hwnd, msg, wParam, lParam);
}

bool testWin32Window (const clap_plugin_t* plug, const clap_plugin_gui_t& gui,
                      const clap_plugin_params_t& params, clap_process_t& block)
{
    // The editor suspends its layout while a host window is hidden. Exercise a visible, offscreen host.
    HWND parent = CreateWindowExW (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP | WS_VISIBLE,
                                   GetSystemMetrics (SM_XVIRTUALSCREEN) - 1352, 0, 1352, 708, nullptr, nullptr,
                                   GetModuleHandleW (nullptr), nullptr);
    if (!parent) return false;
    const bool created = gui.create (plug, CLAP_WINDOW_API_WIN32, false);
    clap_window_t window {};
    window.api = CLAP_WINDOW_API_WIN32;
    window.win32 = parent;
    bool ok = created && gui.set_size (plug, 1352, 708) && gui.set_parent (plug, &window) && gui.show (plug);
    HWND child = GetWindow (parent, GW_CHILD);
    RECT bounds {};
    ok = ok && child && GetClientRect (child, &bounds) && bounds.right == 1352 && bounds.bottom == 708;
    ok = ok && gui.set_size (plug, 960, 540) && GetClientRect (child, &bounds)
            && bounds.right == 960 && bounds.bottom == 540;
    if (ok)
    {
        clap_id seed = CLAP_INVALID_ID;
        for (uint32_t i = 0; i < params.count (plug); ++i)
        {
            clap_param_info_t info {};
            if (params.get_info (plug, i, &info) && std::strcmp (info.name, "Seed") == 0) seed = info.id;
        }
        double before = 0, after = 0;
        ok = params.get_value (plug, seed, &before);
        hdslave_desktop::ConsoleLayout desk;
        desk.arrange(960,540);
        const auto r=desk.slots[tbmpc::ParamId::regen];
        const auto point=MAKELPARAM(r.x+r.w/2,r.y+r.h/2);
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW (child, WM_LBUTTONUP, 0, point);
        static_cast<StrictHostCtx*> (block.out_events->ctx)->lastOutTime = 0;
        block.steady_time += block.frames_count;
        plug->process (plug, &block);
        ok = ok && params.get_value (plug, seed, &after) && before != after;
        if (!ok) std::fprintf (stderr, "FAIL: Win32 child creation, physical resize or Regen hit test\n");

        // A host may take keyboard focus back mid-drag. The drag holds mouse capture and must carry on.
        const clap_id accent = tbmpc::ParamId::accent;
        const auto knob = desk.slots[accent];
        const int x = knob.x + knob.w / 2, y = knob.y + knob.h / 2;
        double start = 0, end = 0;
        const bool read = params.get_value (plug, accent, &start);
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (x, y));
        SendMessageW (child, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM (x, y - 10));
        SendMessageW (child, WM_KILLFOCUS, 0, 0);
        SendMessageW (child, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM (x, y - 30));
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (x, y - 30));
        static_cast<StrictHostCtx*> (block.out_events->ctx)->lastOutTime = 0;
        block.steady_time += block.frames_count;
        plug->process (plug, &block);
        const bool dragged = read && params.get_value (plug, accent, &end) && end > start;
        if (!dragged) std::fprintf (stderr, "FAIL: losing keyboard focus cut off a Win32 mouse drag (%g -> %g)\n", start, end);
        ok = ok && dragged;

        // Windows promotes the primary finger to mouse messages marked with the pen/touch signature.
        // On a pad WM_TOUCH drives the drag, so the promoted press must change nothing. That press must
        // neither swallow a later press-and-hold right-click on a knob nor end a real mouse drag.
        const auto pump = [&] {
            static_cast<StrictHostCtx*> (block.out_events->ctx)->lastOutTime = 0;
            block.steady_time += block.frames_count;
            plug->process (plug, &block);
        };
        const auto finger = [&] (UINT msg, WPARAM keys, int fx, int fy) {
            SetMessageExtraInfo (LPARAM (0xFF515780));
            SendMessageW (child, msg, keys, MAKELPARAM (fx, fy));
            SetMessageExtraInfo (0);
        };
        const auto valueOf = [&] (clap_id id) { double v = 0; params.get_value (plug, id, &v); return v; };
        const auto pad = desk.plotArea (hdslave_desktop::envelopePlot);
        const auto padAxes = hdslave_desktop::axesFor (hdslave_desktop::envelopePlot);
        const int px = pad.x + pad.w / 2, py = pad.y + pad.h / 2;
        const double padX = valueOf (clap_id (padAxes.x)), padY = valueOf (clap_id (padAxes.y));
        finger (WM_LBUTTONDOWN, MK_LBUTTON, px, py);
        finger (WM_MOUSEMOVE, MK_LBUTTON, px + pad.w / 3, py - pad.h / 3);
        finger (WM_LBUTTONUP, 0, px + pad.w / 3, py - pad.h / 3);
        pump();
        const bool padLeft = valueOf (clap_id (padAxes.x)) == padX && valueOf (clap_id (padAxes.y)) == padY;
        if (!padLeft) std::fprintf (stderr, "FAIL: a promoted finger press moved a Win32 pad\n");

        finger (WM_RBUTTONDOWN, MK_RBUTTON, x, y);
        finger (WM_RBUTTONUP, 0, x, y);
        const double seedBefore = valueOf (seed);
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW (child, WM_LBUTTONUP, 0, point);
        pump();
        const bool menuOpened = valueOf (seed) == seedBefore;
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW (child, WM_LBUTTONUP, 0, point);
        pump();
        const bool menuClosed = valueOf (seed) != seedBefore;
        if (!menuOpened || !menuClosed)
            std::fprintf (stderr, "FAIL: a finger's pad press swallowed a later Win32 press-and-hold on a knob\n");

        const double accentStart = valueOf (accent);
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (x, y));
        // The display timer applies the latest pointer move.
        SendMessageW (child, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM (x, y + 10));
        SendMessageW (child, WM_TIMER, 1, 0);
        pump();
        const double accentMid = valueOf (accent);
        finger (WM_LBUTTONDOWN, MK_LBUTTON, px, py);
        finger (WM_LBUTTONUP, 0, px, py);
        SendMessageW (child, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM (x, y + 30));
        SendMessageW (child, WM_TIMER, 1, 0);
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (x, y + 30));
        pump();
        const bool mouseKept = accentMid < accentStart && valueOf (accent) < accentMid;
        if (!mouseKept)
            std::fprintf (stderr, "FAIL: a finger lifting off a Win32 pad ended a mouse drag (%g, %g, %g)\n",
                          accentStart, accentMid, valueOf (accent));
        // A finger hovering onto a pad must not steer a real mouse drag, even when its last tap was on a control.
        finger (WM_LBUTTONDOWN, MK_LBUTTON, x, y);
        finger (WM_LBUTTONUP, 0, x, y);
        pump();
        const double accentHeld = valueOf (accent);
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (x, y));
        finger (WM_MOUSEMOVE, 0, px, py);
        SendMessageW (child, WM_TIMER, 1, 0);
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (x, y));
        pump();
        const bool notSteered = valueOf (accent) == accentHeld;
        if (!notSteered) std::fprintf (stderr, "FAIL: a finger moving over a Win32 pad steered a mouse drag\n");

        // Tapping the envelope pad, then the Env mod knob just below it, is not a double-click reset.
        const auto envKnob = desk.slots[tbmpc::ParamId::envMod];
        const int ex = envKnob.x + envKnob.w / 2, ey = envKnob.y + envKnob.h / 2;
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (ex, ey));
        SendMessageW (child, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM (ex, ey + 25));
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (ex, ey + 25));
        pump();
        const double envSet = valueOf (tbmpc::ParamId::envMod);
        finger (WM_LBUTTONDOWN, MK_LBUTTON, px, py);
        finger (WM_LBUTTONUP, 0, px, py);
        finger (WM_LBUTTONDBLCLK, MK_LBUTTON, ex, ey);
        finger (WM_LBUTTONUP, 0, ex, ey);
        pump();
        const bool noReset = valueOf (tbmpc::ParamId::envMod) == envSet;
        if (!noReset) std::fprintf (stderr, "FAIL: a pad tap then a Win32 knob tap reset the knob as a double-click\n");

        // Mouse capture. The second press of a double-click can start a pad drag, so it takes the mouse as the first
        // press does, and its release gives it back. A cancelled drag (a dialog opening) gives it back too.
        const auto captured = [&] { return GetCapture() == child; };
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (px, py));
        bool capture = captured();
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (px, py));
        capture = capture && !captured();
        SendMessageW (child, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM (px, py));
        capture = capture && captured();
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (px, py));
        capture = capture && !captured();
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (px, py));
        SendMessageW (child, WM_CANCELMODE, 0, 0);
        capture = capture && !captured();
        if (captured()) ReleaseCapture();
        pump();
        if (!capture) std::fprintf (stderr, "FAIL: a Win32 double-click or a cancelled drag mishandled mouse capture\n");

        // A quick second right-click arrives as WM_RBUTTONDBLCLK. It closes the menu the first one opened, so the
        // next click reaches Regen.
        SendMessageW (child, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM (x, y));
        SendMessageW (child, WM_RBUTTONUP, 0, MAKELPARAM (x, y));
        SendMessageW (child, WM_RBUTTONDBLCLK, MK_RBUTTON, MAKELPARAM (x, y));
        SendMessageW (child, WM_RBUTTONUP, 0, MAKELPARAM (x, y));
        const double seedShut = valueOf (seed);
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW (child, WM_LBUTTONUP, 0, point);
        pump();
        const bool menuShut = valueOf (seed) != seedShut;
        if (!menuShut) std::fprintf (stderr, "FAIL: a quick second Win32 right-click left the knob menu open\n");

        // An arrow key the drag blocks stays with the editor, so the host's selection does not move. With nothing
        // held, Escape still goes on to the host.
        forwardedKeys = 0;
        hostProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (parent, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (countingHostProc)));
        SendMessageW (child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (x, y));
        SendMessageW (child, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM (x, y - 10));
        SendMessageW (child, WM_TIMER, 1, 0);
        SendMessageW (child, WM_KEYDOWN, VK_UP, 0);
        SendMessageW (child, WM_KEYUP, VK_UP, 0);
        const int duringDrag = forwardedKeys;
        SendMessageW (child, WM_LBUTTONUP, 0, MAKELPARAM (x, y - 10));
        SendMessageW (child, WM_KEYDOWN, VK_ESCAPE, 0);
        SendMessageW (child, WM_KEYUP, VK_ESCAPE, 0);
        SetWindowLongPtrW (parent, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (hostProc));
        pump();
        const bool keyKept = duringDrag == 0 && forwardedKeys == 1;
        if (!keyKept)
            std::fprintf (stderr, "FAIL: Win32 arrow key during a drag went to the host (%d, %d)\n", duringDrag, forwardedKeys);
        ok = ok && padLeft && menuOpened && menuClosed && mouseKept && notSteered && noReset && capture && menuShut && keyKept;
    }
    else std::fprintf (stderr, "FAIL: Win32 child creation or physical resize\n");
    if (created) gui.destroy (plug);
    DestroyWindow (parent);
    return ok;
}
#endif

bool testOnePlugin (const std::string& clapPath, const std::string& snapDir,bool captureMotion)
{
    std::string baseName;
    const std::string binPath = resolveBinaryPath (clapPath, baseName);

#ifdef _WIN32
    HMODULE lib = LoadLibraryA (binPath.c_str());
    if (!lib)
    {
        std::fprintf (stderr, "FAIL: LoadLibrary(%s) failed\n", binPath.c_str());
        return false;
    }
    const auto* entry = reinterpret_cast<const clap_plugin_entry_t*> (GetProcAddress (lib, "clap_entry"));
#else
    void* lib = dlopen (binPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib)
    {
        std::fprintf (stderr, "FAIL: dlopen(%s): %s\n", binPath.c_str(), dlerror());
        return false;
    }
    const auto* entry = reinterpret_cast<const clap_plugin_entry_t*> (dlsym (lib, "clap_entry"));
#endif

    if (!entry || !entry->init (clapPath.c_str()))
    {
        std::fprintf (stderr, "FAIL: entry missing or init failed for %s\n", binPath.c_str());
        return false;
    }

    const auto* factory = static_cast<const clap_plugin_factory_t*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
    if (!factory || factory->get_plugin_count (factory) == 0)
    {
        std::fprintf (stderr, "FAIL: no plugins in factory for %s\n", clapPath.c_str());
        return false;
    }

    const auto* desc = factory->get_plugin_descriptor (factory, 0);
    if (!staterescan::stateLoadRescanCheck (factory, desc->id))
    {
        std::fprintf (stderr, "FAIL: %s: the state-load checks above failed\n", desc->id);
        return false;
    }
    StrictHostCtx ctx {};
    clap_host_t host { CLAP_VERSION, &ctx, "hdslave-strict-host", "hdslave", "", "1.0.0",
                       hostGetExtension, hostRequestRestart, hostRequestProcess, hostRequestCallback };
    ctx.expectedHost = &host;

    const clap_plugin_t* plug = factory->create_plugin (factory, &host, desc->id);
    if (!plug || !plug->init (plug))
    {
        std::fprintf (stderr, "FAIL: create/init failed for %s\n", desc->id);
        return false;
    }

    // 1. Verify CLAP_EXT_GUI
    const auto* gui = static_cast<const clap_plugin_gui_t*> (plug->get_extension (plug, CLAP_EXT_GUI));
    const char* api = nullptr;
    bool floating = true;
    uint32_t gw = 0, gh = 0;
    if (!gui || !gui->get_preferred_api (plug, &api, &floating) || floating || !api || !gui->get_size (plug, &gw, &gh) || gw < 1000 || gh < 640)
    {
        std::fprintf (stderr, "FAIL: invalid GUI config for %s (%ux%u)\n", desc->id, gw, gh);
        return false;
    }

    // 2. Verify CLAP_EXT_PARAMS
    const auto* params = static_cast<const clap_plugin_params_t*> (plug->get_extension (plug, CLAP_EXT_PARAMS));
    if (!params) return false;
    struct OldChoice { const char* param;const char* text;double value; };
    constexpr OldChoice legacy[] {{"Filter","303",0},{"Slide","303",1},{"Slide","TB-3PO",0},{"Slide","Tick",0},
        {"Slide","Glide",1},{"Mode","TB-3PO",0},{"Scale","6-ED2",18},{"Scale","Bohlen-Pierce =",81}};
    for (const auto& choice : legacy)
    {
        bool parsed=false;
        for (uint32_t i=0;i<params->count(plug);++i)
        {
            clap_param_info_t info {};
            if (!params->get_info(plug,i,&info) || std::strcmp(info.name,choice.param)!=0) continue;
            double v=-1;
            parsed=params->text_to_value(plug,info.id,choice.text,&v) && v==choice.value;
            break;
        }
        if (!parsed) { std::fprintf(stderr,"FAIL: legacy %s choice %s\n",choice.param,choice.text); return false; }
    }
    const uint32_t pCount = params->count (plug);
    std::set<std::string> modules;
    for (uint32_t i = 0; i < pCount; ++i)
    {
        clap_param_info_t info {};
        if (params->get_info (plug, i, &info))
            modules.insert (info.module);
    }

    // 3. Verify CLAP_EXT_STATE round-trip
    const auto* state = static_cast<const clap_plugin_state_t*> (plug->get_extension (plug, CLAP_EXT_STATE));
    MemStream ms;
    clap_ostream_t os { &ms, MemStream::write };
    if (!state || !state->save (plug, &os) || ms.data.size() < 12 || std::memcmp (ms.data.data(), "HDSD", 4) != 0)
    {
        std::fprintf (stderr, "FAIL: state save envelope invalid for %s\n", desc->id);
        return false;
    }
    clap_istream_t is { &ms, MemStream::read };
    if (!state->load (plug, &is))
    {
        std::fprintf (stderr, "FAIL: state load failed for %s\n", desc->id);
        return false;
    }

    constexpr struct { uint32_t version; float choice; const char* name; } scaleCases[] = {
        {2, 12, "Folk"}, {2, 13, "Japanese"}, {2, 87, "Whole tone"}, {2, 115, "13-ED (2 or 3)"},
        {3, 12, "Harmonic Minor"}, {3, 13, "Melodic Minor Asc"},
    };
    for (const auto& [version, choice, name] : scaleCases)
    {
        constexpr clap_id scaleId = tbmpc::ParamId::scale;
        const struct { char tag[4]; uint32_t version, count, id; float value; }
            data {{'T', 'B', '3', 'P'}, version, 1, scaleId, choice};
        MemStream scaleState;
        const clap_ostream_t scaleOut { &scaleState, MemStream::write };
        const clap_istream_t scaleIn { &scaleState, MemStream::read };
        scaleOut.write (&scaleOut, &data, sizeof (data));
        double actual = -1;
        char text[32] = {};
        if (!state->load (plug, &scaleIn) || !params->get_value (plug, scaleId, &actual)
            || !params->value_to_text (plug, scaleId, actual, text, sizeof (text))
            || std::strcmp (text, name) != 0)
        {
            std::fprintf (stderr, "FAIL: recalling scale %s from state version %u\n", name, version);
            return false;
        }
        MemStream resaved;
        const clap_ostream_t resavedOut { &resaved, MemStream::write };
        const clap_istream_t resavedIn { &resaved, MemStream::read };
        double recalled = -1;
        if (!state->save (plug, &resavedOut) || !state->load (plug, &resavedIn)
            || !params->get_value (plug, scaleId, &recalled) || recalled != actual)
        {
            std::fprintf (stderr, "FAIL: round-tripping scale %s\n", name);
            return false;
        }
    }
    ms.readPos = 0;
    if (!state->load (plug, &is)) return false;

    // 4. Audio processing
    if (!plug->activate (plug, 48000.0, 32, 512) || !plug->start_processing (plug))
        return false;

    float inL[256] {}, inR[256] {}, outL[256] {}, outR[256] {};
    float* inPtrs[2] = { inL, inR };
    float* outPtrs[2] = { outL, outR };
    clap_audio_buffer_t inBuf { inPtrs, nullptr, 2, 0, 0 };
    clap_audio_buffer_t outBuf { outPtrs, nullptr, 2, 0, 0 };
    clap_input_events_t inEv { nullptr, emptyInSize, emptyInGet };
    clap_output_events_t outEv { &ctx, strictOutPush };

    for (int blk = 0; blk < 4; ++blk)
    {
        ctx.lastOutTime = 0;
        clap_process_t proc {};
        proc.steady_time = blk * 256;
        proc.frames_count = 256;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &inEv;
        proc.out_events = &outEv;
        plug->process (plug, &proc);
        for (int i = 0; i < 256; ++i)
        {
            if (!std::isfinite (outL[i]) || !std::isfinite (outR[i]))
                return false;
        }
    }

    // 5. Strict Preset Load stress test (exercises proxy host trampolines + deferred on_main_thread!) + UI render
    const auto* dbg = static_cast<const hdslave_desktop_debug_api_t*> (plug->get_extension (plug, "com.hdslave.desktop.debug/1"));
    int pPresets = 0;
    double renderMs = 0.0;
    if (dbg)
    {
        if (!dbg->ui_open (plug)) return false;
        pPresets = dbg->preset_count (plug);
        clap_event_note_t testNote {};
        testNote.header = { sizeof (testNote), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, 0 };
        testNote.note_id = -1;
        testNote.port_index = 0;
        testNote.channel = 0;
        testNote.key = 48;
        testNote.velocity = 0.85;
        auto oneNoteSize = [] (const clap_input_events_t*) -> uint32_t { return 1; };
        auto oneNoteGet = [] (const clap_input_events_t* l, uint32_t) -> const clap_event_header_t* {
            return static_cast<const clap_event_header_t*> (l->ctx);
        };
        clap_input_events_t noteIn { &testNote.header, oneNoteSize, oneNoteGet };

        for (int pi = 0; pi < pPresets; ++pi)
        {
            if (!dbg->preset_load (plug, pi))
            {
                std::fprintf (stderr, "FAIL: preset_load(%d) failed for %s\n", pi, desc->id);
                return false;
            }
            if (plug->on_main_thread) plug->on_main_thread (plug);

            // Render 6 blocks with a note-on + subtle audio input to catch any NaN/Inf in every single preset!
            for (int blk = 0; blk < 6; ++blk)
            {
                for (int i = 0; i < 256; ++i) inL[i] = inR[i] = 0.1f * std::sin (float (i) * 0.05f);
                ctx.lastOutTime = 0;
                clap_process_t proc {};
                proc.steady_time = (pi * 6 + blk) * 256;
                proc.frames_count = 256;
                proc.audio_inputs = &inBuf;
                proc.audio_inputs_count = 1;
                proc.audio_outputs = &outBuf;
                proc.audio_outputs_count = 1;
                proc.in_events = (blk == 0) ? &noteIn : &inEv;
                proc.out_events = &outEv;
                plug->process (plug, &proc);
                for (int i = 0; i < 256; ++i)
                {
                    if (!std::isfinite (outL[i]) || !std::isfinite (outR[i]))
                    {
                        std::fprintf (stderr, "FAIL: non-finite audio on preset %d in %s\n", pi, desc->id);
                        return false;
                    }
                }
            }
        }
        if (pPresets > 0)
        {
            dbg->preset_load (plug, 0);
            if (plug->on_main_thread) plug->on_main_thread (plug);
        }

        // Exercise live screen click/drag + process block to prove SafeOutputEvents brackets every tellHost push
        dbg->ui_mouse (plug, 0, 200, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 1, 260, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 2, 260, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 0, 200, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 2, 200, 200, 0, 0, 0, 1);
        ctx.lastOutTime = 0;
        clap_process_t proc {};
        proc.steady_time = 1024;
        proc.frames_count = 256;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &inEv;
        proc.out_events = &outEv;
        plug->process (plug, &proc);
        if (plug->on_main_thread) plug->on_main_thread (plug);

        int pw = 0, ph = 0;
        const uint32_t* px = dbg->ui_render (plug, int (gw), int (gh), 1, &pw, &ph);
        if (!px || pw != int (gw) || ph != int (gh))
        {
            std::fprintf (stderr, "FAIL: ui_render failed for %s\n", desc->id);
            return false;
        }
        renderMs = dbg->ms_per_full_render (plug, int (gw), int (gh), 1);

        if (!snapDir.empty())
            writePpm (snapDir + "/" + baseName + ".ppm", px, pw, ph);

        if (std::strcmp (desc->id, "com.hdslave.tb-mpc-3-p-0") == 0
            && !testIntegratedPanel (plug, *dbg, *params, *state, proc, snapDir,captureMotion)) return false;

        dbg->ui_close (plug);
#ifdef __APPLE__
        if (!testCocoaWindow(plug,*gui)) return false;
#elif defined(_WIN32)
        if (!testWin32Window (plug, *gui, *params, proc)) return false;
#endif
    }

    std::printf ("PASS  %-22s  gui=%s (%ux%u)  params=%3u  mods=%2zu  presets=%2d  render=%.1fms  rescans=%d\n",
                 desc->name, api, gw, gh, pCount, modules.size(), pPresets, renderMs, ctx.paramRescans);

    plug->stop_processing (plug);
    plug->deactivate (plug);
    plug->destroy (plug);
    entry->deinit();

#ifdef _WIN32
    FreeLibrary (lib);
#else
    dlclose (lib);
#endif
    return true;
}
} // namespace

int main (int argc, char** argv)
{
    if (!testProjectSwitch())
    {
        std::fprintf(stderr,"FAIL: project recall mixed parameters and notes across a block\n");
        return 1;
    }
    if (!testTouchRouter()) return 1;
    if (!testPresentation())
    {
        std::fprintf (stderr, "FAIL: partial panel presentation\n");
        return 1;
    }
    std::string snapDir;
    bool captureMotion=false;
    std::vector<std::string> plugins;
    for (int i = 1; i < argc; ++i)
    {
        if ((!std::strcmp(argv[i],"--snap") || !std::strcmp(argv[i],"--film")) && i+1<argc)
        {
            captureMotion=!std::strcmp(argv[i],"--film");
            snapDir=argv[++i];
        }
        else
            plugins.push_back (argv[i]);
    }
    if (plugins.empty())
    {
        std::fprintf (stderr, "Usage: %s [--snap <dir> | --film <dir>] <plugin1.clap> ...\n", argv[0]);
        return 1;
    }
    int failures = 0;
    for (const auto& p : plugins)
    {
        if (!testOnePlugin (p, snapDir,captureMotion))
            ++failures;
    }
    if (failures > 0)
    {
        std::fprintf (stderr, "%d plugin(s) failed.\n", failures);
        return 1;
    }
    std::printf ("All %zu plugins passed strict host, preset & UI tests!\n", plugins.size());
    return 0;
}
