#include "desktop_wrapper.h"
#include "../src/params.h"
#include "../src/seed_edits.h"
#include "panel_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <vector>

// Provided by compiling the inner MPC plugin's main .cpp with -Dclap_entry=hdslave_inner_clap_entry
extern "C" const clap_plugin_entry_t hdslave_inner_clap_entry;

namespace hdslave_desktop
{

#ifdef SLINK_VST3
constexpr bool kVst3 = true; // this shell is inside the VST3 adapter
#else
constexpr bool kVst3 = false;
#endif

// The events the inner plug-in sees: the host's, plus the panel's edits and mapped CCs, in time order (CLAP's rule;
// the plug-ins cut their blocks at each event). Lives in the DesktopPlugin; process and flush never overlap.
struct MergedInputEvents
{
    static constexpr uint32_t kMaxInjected = 4096;
    static constexpr uint32_t kMappedReserve = 512; // room the panel's edits leave for mapped CCs in a block

    const clap_input_events_t* hostIn = nullptr;
    uint32_t hostCount = 0;
    clap_event_param_value_t injected[kMaxInjected] {};
    int32_t injectedAfter[kMaxInjected] {}; // the host event it follows; -1: before them all (the panel's)
    bool injectedReplaces[kMaxInjected] {}; // it stands in for that host event (a CC MIDI Learn mapped)
    uint32_t injectedCount = 0;
    std::vector<const clap_event_header_t*> order;
    uint32_t orderCount = 0;
    bool passthrough = false; // nothing to merge or filter: the host's list as it is

    MergedInputEvents() { order.resize (8192 + kMaxInjected); }

    // Main thread, inactive: room for a host block of this many events.
    void reserve (size_t hostEvents)
    {
        if (order.size() < hostEvents + kMaxInjected) order.resize (hostEvents + kMaxInjected);
    }

    void reset (const clap_input_events_t* in)
    {
        hostIn = in;
        hostCount = (in && in->size) ? in->size (in) : 0;
        injectedCount = 0;
        orderCount = 0;
        passthrough = false;
    }

    // Whether the list can still take every host event and `more` injected ones.
    bool room (uint32_t more) const
    {
        return injectedCount + more <= kMaxInjected && size_t (hostCount) + injectedCount + more <= order.size();
    }

    bool addInjected (uint32_t time, clap_id paramId, double value, int32_t afterHost, bool replaces = false)
    {
        if (!room (1)) return false;
        injectedAfter[injectedCount] = afterHost;
        injectedReplaces[injectedCount] = replaces;
        auto& ev = injected[injectedCount++];
        ev = {};
        ev.header.size = sizeof (clap_event_param_value_t);
        ev.header.time = time;
        ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        ev.header.type = CLAP_EVENT_PARAM_VALUE;
        ev.header.flags = 0;
        ev.param_id = paramId;
        ev.cookie = nullptr;
        ev.note_id = -1;
        ev.port_index = -1;
        ev.channel = -1;
        ev.key = -1;
        ev.value = value;
        return true;
    }

    // No room left in this block: the parameter's last injected value becomes this one, so a burst ends where the
    // controller did. `afterHost`: the host event that value follows.
    bool updateLatest (clap_id paramId, double value, int32_t& afterHost)
    {
        for (uint32_t j = injectedCount; j-- > 0;)
            if (injected[j].param_id == paramId)
            {
                injected[j].value = value;
                afterHost = injectedAfter[j];
                return true;
            }
        return false;
    }

    // The panel's edits first (they were made before this block), then the host's events, each mapped CC's value
    // right after its own MIDI message (before a note on the same sample). `echoes`, if given, drops the host's
    // stale echoes of panel edits (VST3), as at `now` (the time hostValues judged them by).
    void finish (DesktopPlugin* echoes, uint64_t now)
    {
        orderCount = 0;
        passthrough = injectedCount == 0 && echoes == nullptr;
        if (passthrough) return;
        if (size_t (hostCount) + injectedCount > order.size()) { passthrough = true; return; } // nothing was injected
        uint32_t j = 0;
        while (j < injectedCount && injectedAfter[j] < 0)
            order[orderCount++] = &injected[j++].header;
        for (uint32_t h = 0; h < hostCount; ++h)
        {
            const clap_event_header_t* he = hostIn->get (hostIn, h);
            if (he != nullptr)
            {
                bool stale = false;
                if (echoes && he->space_id == CLAP_CORE_EVENT_SPACE_ID && he->type == CLAP_EVENT_PARAM_VALUE)
                {
                    const auto* pv = reinterpret_cast<const clap_event_param_value_t*> (he);
                    stale = echoes->isStaleEcho (pv->param_id, pv->value, now);
                }
                const bool replaced = j < injectedCount && injectedAfter[j] == int32_t (h) && injectedReplaces[j];
                if (!stale && !replaced) order[orderCount++] = he;
            }
            while (j < injectedCount && injectedAfter[j] == int32_t (h))
                order[orderCount++] = &injected[j++].header;
        }
        while (j < injectedCount)
            order[orderCount++] = &injected[j++].header;
    }

    static uint32_t CLAP_ABI sizeCb (const clap_input_events_t* list)
    {
        const auto* self = static_cast<const MergedInputEvents*> (list->ctx);
        return self->passthrough ? self->hostCount : self->orderCount;
    }

    static const clap_event_header_t* CLAP_ABI getCb (const clap_input_events_t* list, uint32_t index)
    {
        const auto* self = static_cast<const MergedInputEvents*> (list->ctx);
        if (self->passthrough)
            return (self->hostIn && index < self->hostCount) ? self->hostIn->get (self->hostIn, index) : nullptr;
        return index < self->orderCount ? self->order[index] : nullptr;
    }

    clap_input_events_t asClapList() { return clap_input_events_t { this, sizeCb, getCb }; }
};

namespace
{

DesktopPlugin& of (const clap_plugin_t* p) { return *static_cast<DesktopPlugin*> (p->plugin_data); }

// Proxy host callbacks ----------------------------------------------------------------------------------------

// The inner plug-in only ever sees proxyHost. Every host extension it asks for is a trampoline here that calls the
// real host's function with the real clap_host: handing the host's own vtable out with our proxy pointer would make
// the host read our struct as its own (FL Studio crashed in Fruity Wrapper on the first preset load that way).

DesktopPlugin* fromHost (const clap_host_t* host) { return host ? static_cast<DesktopPlugin*> (host->host_data) : nullptr; }

void proxyScreenRedraw (const void* host, uint32_t flags)
{
    auto* dp = fromHost (static_cast<const clap_host_t*> (host));
    if (!dp) return;
    dp->screenRequested.store (true, std::memory_order_release);
    if ((flags & MELODEE_SCREEN_RUN) && dp->realHost && dp->realHost->request_process)
        dp->realHost->request_process (dp->realHost);
}
const melodee_screen_host_t kProxyHostScreen { proxyScreenRedraw };

void scheduleMainThreadFlush (DesktopPlugin* dp)
{
    if (!dp || !dp->realHost) return;
    if (dp->realHost->request_callback)
    {
        if (!dp->callbackPending.exchange(true,std::memory_order_acq_rel))
            dp->realHost->request_callback (dp->realHost);
    }
    else
    {
        // Minimal hosts without request_callback: flush immediately on main thread.
        const uint32_t flags = dp->pendingRescanFlags.exchange (0, std::memory_order_acq_rel);
        if (flags != 0 && dp->hostParams && dp->hostParams->rescan)
            dp->hostParams->rescan (dp->realHost, flags);
        if (dp->pendingStateDirty.exchange (false, std::memory_order_acq_rel) && dp->hostState && dp->hostState->mark_dirty)
            dp->hostState->mark_dirty (dp->realHost);
    }
}

void CLAP_ABI tParamsRescan (const clap_host_t* h, clap_param_rescan_flags flags)
{
    auto* dp = fromHost (h);
    if (!dp) return;
    // Text-only: Cutoff's label follows Resonance, Filter and Peak Spread. Do not wipe a
    // drag's held value; ask the panel to re-read formatted text instead.
    if (flags == CLAP_PARAM_RESCAN_TEXT)
        dp->pendingTextRefresh.store (true, std::memory_order_release);
    else
        dp->markAllDirty();
    dp->pendingRescanFlags.fetch_or (flags, std::memory_order_acq_rel);
    scheduleMainThreadFlush (dp);
}
void CLAP_ABI tParamsClear (const clap_host_t* h, clap_id id, clap_param_clear_flags flags)
{
    auto* dp = fromHost (h);
    if (dp && dp->hostParams && dp->hostParams->clear) dp->hostParams->clear (dp->realHost, id, flags);
}
void CLAP_ABI tParamsRequestFlush (const clap_host_t* h)
{
    auto* dp = fromHost (h);
    if (!dp) return;
    // Only request a host flush when inactive/sleeping; when actively processing audio, process() drains right away.
    if (dp->processing.load (std::memory_order_acquire) && (nowMs() - dp->lastProcessMs.load (std::memory_order_relaxed)) <= 40)
        return;
    if (dp->hostParams && dp->hostParams->request_flush) dp->hostParams->request_flush (dp->realHost);
}
const clap_host_params_t kProxyHostParams { tParamsRescan, tParamsClear, tParamsRequestFlush };

void CLAP_ABI tPresetOnError (const clap_host_t* h, uint32_t kind, const char* location, const char* key, int32_t err, const char* msg)
{
    auto* dp = fromHost (h);
    if (!dp || (dp->inInternalPresetLoad && !kVst3)) return;
    if (dp->hostPresetLoad && dp->hostPresetLoad->on_error)
        dp->hostPresetLoad->on_error (dp->realHost, kind, location ? location : "", key ? key : "", err, msg ? msg : "");
}
void CLAP_ABI tPresetLoaded (const clap_host_t* h, uint32_t kind, const char* location, const char* key)
{
    auto* dp = fromHost (h);
    // Never call host->loaded(..., nullptr, ...) during an internal GUI preset change: FL Studio did not initiate
    // the load and can crash dereferencing a null location pointer. rescan(VALUES) + mark_dirty already sync the host.
    // The VST3 adapter is no such host: told, it moves the host's program list to the panel's preset.
    if (!dp || (dp->inInternalPresetLoad && !kVst3)) return;
    if (dp->hostPresetLoad && dp->hostPresetLoad->loaded)
        dp->hostPresetLoad->loaded (dp->realHost, kind, location ? location : "", key ? key : "");
}
const clap_host_preset_load_t kProxyHostPresetLoad { tPresetOnError, tPresetLoaded };

void CLAP_ABI tStateMarkDirty (const clap_host_t* h)
{
    auto* dp = fromHost (h);
    if (!dp) return;
    dp->pendingStateDirty.store (true, std::memory_order_release);
    scheduleMainThreadFlush (dp);
}
const clap_host_state_t kProxyHostState { tStateMarkDirty };

void CLAP_ABI tLog (const clap_host_t* h, clap_log_severity severity, const char* msg)
{
    auto* dp = fromHost (h);
    if (dp && dp->hostLog && dp->hostLog->log) dp->hostLog->log (dp->realHost, severity, msg);
}
const clap_host_log_t kProxyHostLog { tLog };

bool CLAP_ABI tIsMainThread (const clap_host_t* h)
{
    auto* dp = fromHost (h);
    return dp && dp->hostThreadCheck && dp->hostThreadCheck->is_main_thread ? dp->hostThreadCheck->is_main_thread (dp->realHost) : true;
}
bool CLAP_ABI tIsAudioThread (const clap_host_t* h)
{
    auto* dp = fromHost (h);
    return dp && dp->hostThreadCheck && dp->hostThreadCheck->is_audio_thread ? dp->hostThreadCheck->is_audio_thread (dp->realHost) : true;
}
const clap_host_thread_check_t kProxyHostThreadCheck { tIsMainThread, tIsAudioThread };

const void* CLAP_ABI proxyGetExtension (const clap_host_t* host, const char* extensionId)
{
    auto* dp = fromHost (host);
    if (!dp || !extensionId) return nullptr;
    dp->resolveHostExtensions();
    if (std::strcmp (extensionId, MELODEE_SCREEN_CLAP_HOST) == 0) return &kProxyHostScreen;
    if (std::strcmp (extensionId, CLAP_EXT_PARAMS) == 0) return dp->hostParams ? &kProxyHostParams : nullptr;
    if (std::strcmp (extensionId, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (extensionId, CLAP_EXT_PRESET_LOAD_COMPAT) == 0)
        return dp->hostPresetLoad ? &kProxyHostPresetLoad : nullptr;
    if (std::strcmp (extensionId, CLAP_EXT_STATE) == 0) return dp->hostState ? &kProxyHostState : nullptr;
    if (std::strcmp (extensionId, CLAP_EXT_LOG) == 0) return dp->hostLog ? &kProxyHostLog : nullptr;
    if (std::strcmp (extensionId, CLAP_EXT_THREAD_CHECK) == 0) return dp->hostThreadCheck ? &kProxyHostThreadCheck : nullptr;
    return nullptr; // anything else: not offered (never the real host's vtable)
}

void CLAP_ABI proxyRequestRestart (const clap_host_t* host)
{
    auto* dp = static_cast<DesktopPlugin*> (host->host_data);
    if (dp && dp->realHost && dp->realHost->request_restart)
        dp->realHost->request_restart (dp->realHost);
}

void CLAP_ABI proxyRequestProcess (const clap_host_t* host)
{
    auto* dp = static_cast<DesktopPlugin*> (host->host_data);
    if (dp && dp->realHost && dp->realHost->request_process)
        dp->realHost->request_process (dp->realHost);
}

void CLAP_ABI proxyRequestCallback (const clap_host_t* host)
{
    auto* dp = static_cast<DesktopPlugin*> (host->host_data);
    if (dp && dp->realHost && dp->realHost->request_callback)
        scheduleMainThreadFlush(dp);
}

// Preset discovery helper -------------------------------------------------------------------------------------

struct PresetCollector
{
    std::vector<PresetEntry> presets;
    bool inPreset = false;
    PresetEntry current;
};

void CLAP_ABI recvOnError (const clap_preset_discovery_metadata_receiver_t*, int32_t, const char*) {}

bool CLAP_ABI recvBeginPreset (const clap_preset_discovery_metadata_receiver_t* r, const char* name, const char* loadKey)
{
    auto* col = static_cast<PresetCollector*> (r->receiver_data);
    if (col->inPreset)
        col->presets.push_back (col->current);
    col->inPreset = true;
    col->current = { name ? name : "", loadKey ? loadKey : "" };
    return true;
}

void CLAP_ABI recvAddPluginId (const clap_preset_discovery_metadata_receiver_t*, const clap_universal_plugin_id_t*) {}
void CLAP_ABI recvSetSoundpackId (const clap_preset_discovery_metadata_receiver_t*, const char*) {}
void CLAP_ABI recvSetFlags (const clap_preset_discovery_metadata_receiver_t*, uint32_t) {}
void CLAP_ABI recvAddCreator (const clap_preset_discovery_metadata_receiver_t*, const char*) {}
void CLAP_ABI recvSetDescription (const clap_preset_discovery_metadata_receiver_t*, const char*) {}
void CLAP_ABI recvSetTimestamps (const clap_preset_discovery_metadata_receiver_t*, clap_timestamp, clap_timestamp) {}
void CLAP_ABI recvAddFeature (const clap_preset_discovery_metadata_receiver_t*, const char*) {}
void CLAP_ABI recvAddExtraInfo (const clap_preset_discovery_metadata_receiver_t*, const char*, const char*) {}

bool CLAP_ABI dummyDeclareFiletype (const clap_preset_discovery_indexer_t*, const clap_preset_discovery_filetype_t*) { return true; }
bool CLAP_ABI dummyDeclareLocation (const clap_preset_discovery_indexer_t*, const clap_preset_discovery_location_t*) { return true; }
bool CLAP_ABI dummyDeclareSoundpack (const clap_preset_discovery_indexer_t*, const clap_preset_discovery_soundpack_t*) { return true; }
const void* CLAP_ABI dummyIndexerExt (const clap_preset_discovery_indexer_t*, const char*) { return nullptr; }

void discoverFactoryPresets (DesktopPlugin& dp)
{
    dp.presets.clear();
    const auto* pf = static_cast<const clap_preset_discovery_factory_t*> (
        hdslave_inner_clap_entry.get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID));
    if (!pf)
        pf = static_cast<const clap_preset_discovery_factory_t*> (
            hdslave_inner_clap_entry.get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT));
    if (!pf || pf->count (pf) == 0)
        return;

    const auto* desc = pf->get_descriptor (pf, 0);
    if (!desc) return;

    clap_preset_discovery_indexer_t indexer {
        CLAP_VERSION, "hdslave-desktop", "hdslave", "", "1.0.0", nullptr,
        dummyDeclareFiletype, dummyDeclareLocation, dummyDeclareSoundpack, dummyIndexerExt
    };

    const auto* prov = pf->create (pf, &indexer, desc->id);
    if (!prov) return;

    if (prov->init (prov))
    {
        PresetCollector col;
        clap_preset_discovery_metadata_receiver_t recv {
            &col, recvOnError, recvBeginPreset, recvAddPluginId, recvSetSoundpackId,
            recvSetFlags, recvAddCreator, recvSetDescription, recvSetTimestamps, recvAddFeature, recvAddExtraInfo
        };
        prov->get_metadata (prov, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &recv);
        if (col.inPreset)
            col.presets.push_back (col.current);
        dp.presets = std::move (col.presets);
    }
    prov->destroy (prov);
}

// Allocation-free merged input event list for audio thread / flush --------------------------------------------

void requestOutputRetry(DesktopPlugin& dp)
{
    // VST3 supplies its output parameter list in process(). An idle flush can
    // complete panel gestures, but an unbracketed report waits for another block.
    if (!dp.pendingPanelCount && !dp.reportGestures && (kVst3 || !dp.deferredReports)) return;
    if (dp.realHost->request_callback)
    {
        dp.pendingOutputFlush.store(true,std::memory_order_release);
        if (!dp.callbackPending.exchange(true,std::memory_order_acq_rel))
            dp.realHost->request_callback(dp.realHost);
    }
    else if (dp.realHost->request_process)
        dp.realHost->request_process(dp.realHost);
}

// Wraps the host's clap_output_events so every CLAP_EVENT_PARAM_VALUE sent to FL Studio (from our UI, MIDI CC
// mapper, or any inner plug-in's tellHost/takeChange/button-release) has a valid param_id, finite clamped value,
// monotonic timestamp, and is ALWAYS bracketed by CLAP_EVENT_PARAM_GESTURE_BEGIN / END.
struct SafeOutputEvents
{
    DesktopPlugin* dp = nullptr;
    const clap_output_events_t* hostOut = nullptr;
    uint32_t maxTime = 0;
    uint32_t lastTime = 0;
    uint64_t awaitingValue = 0; // brackets whose value the host refused in this callback
    uint64_t panelValuesSent = 0; // VST3: parameters with a panel value told in this callback (each opens an echo wait)

    bool pushRaw (const clap_event_header_t* h)
    {
        if (!hostOut || !hostOut->try_push || !h) return false;
        return hostOut->try_push (hostOut, h);
    }

    uint32_t clampTime (uint32_t t)
    {
        if (t > maxTime) t = maxTime;
        if (t < lastTime) t = lastTime;
        lastTime = t;
        return t;
    }

    bool pushGesture (uint32_t time, clap_id id, bool begin)
    {
        if (!dp || !hostOut || !hostOut->try_push) return false;
        const int idx = dp->findParamIndex (id);
        if (idx < 0 || size_t (idx) >= 64) return false;
        const uint64_t bit = uint64_t (1) << idx;
        if (begin)
        {
            if ((dp->openGestures & bit) != 0) return true;
        }
        else if ((dp->openGestures & bit) == 0)
        {
            dp->lapsedGestures &= ~bit; // the adapter has ended it already
            return true;
        }
        clap_event_param_gesture_t ev {};
        ev.header.size = sizeof (ev);
        ev.header.time = clampTime (time);
        ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        ev.header.type = begin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END;
        ev.header.flags = 0;
        ev.param_id = id;
        const bool ok = pushRaw (&ev.header);
        if (ok) dp->openGestures = begin ? (dp->openGestures | bit) : (dp->openGestures & ~bit);
        if (ok) dp->lapsedGestures &= ~bit;
        if (ok && !begin) dp->reportGestures &= ~bit;
        return ok;
    }

    bool deliverPanel (const UiParamEvent& edit)
    {
        const clap_id id = edit.paramId;
        const int idx = dp->findParamIndex(id);
        if (idx < 0 || size_t(idx) >= kMaxTrackedParams) return true;
        if (edit.kind == UiEventKind::GestureBegin)
        {
            // A drag on the same parameter takes ownership of an existing report bracket.
            dp->reportGestures &= ~(uint64_t(1) << idx);
            return pushGesture(0,id,true);
        }
        if (edit.kind == UiEventKind::GestureEnd) return pushGesture(0,id,false);
        // A drag that outlived a VST3 deactivation opens a new edit for the rest of its values. Without one, the
        // adapter would pass them to the host as plain reports, not as automation.
        if ((dp->lapsedGestures & (uint64_t(1) << idx)) && !pushGesture(0,id,true)) return false;
        const auto& p = dp->params[size_t(idx)];
        const double value = std::clamp(std::isfinite(edit.value) ? edit.value : p.defVal,p.minVal,p.maxVal);

        clap_event_param_value_t ev {};
        ev.header.size = sizeof (ev);
        ev.header.time = clampTime(0);
        ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        ev.header.type = CLAP_EVENT_PARAM_VALUE;
        ev.header.flags = 0;
        ev.param_id = id;
        ev.cookie = nullptr;
        ev.note_id = -1;
        ev.port_index = -1;
        ev.channel = -1;
        ev.key = -1;
        ev.value = value;
        const bool ok = pushRaw (&ev.header);
        if (ok && kVst3)
        {
            panelValuesSent |= uint64_t (1) << idx;
            dp->echoValue[idx] = value;
            dp->echoUntilMs[idx] = dp->echoSweepMs = nowMs() + 1000;
            dp->echoPending |= uint64_t (1) << idx;
        }
        return ok;
    }

    void reportPanel(UiEventKind kind, clap_id id, double value = 0)
    {
        const UiParamEvent edit {kind,id,value};
        if (dp->pendingPanelCount == 0 && deliverPanel(edit)) return;

        // Once the ordered prefix fills, coalesce only its overflow. Replacing a value at
        // the tail preserves the relative order of the last edits across both axes of a pad.
        auto& pending = dp->pendingPanel;
        if (dp->pendingPanelCount >= dp->orderedPanelEdits && kind != UiEventKind::GestureEnd)
        {
            auto first = pending.begin() + dp->orderedPanelEdits;
            auto last = pending.begin() + dp->pendingPanelCount;
            const auto replace = kind == UiEventKind::Value ? kind : UiEventKind::GestureEnd;
            const auto prior = std::find_if(first,last,[&](const UiParamEvent& e) {
                return e.paramId == id && e.kind == replace;
            });
            if (prior != last)
            {
                std::move(prior+1,last,prior);
                --dp->pendingPanelCount;
                if (kind == UiEventKind::GestureBegin) return; // continue the previous gesture
            }
        }
        pending[dp->pendingPanelCount++] = edit;
    }

    // The host set these parameters after the panel's waiting edits of them were made: their values are not told
    // (the inner plug-in ends on the host's, and the host's copy would end on the panel's). A begin and end left
    // with nothing between them go too; an end whose begin went out already stays.
    void dropPanelValues (uint64_t bits)
    {
        auto& pending = dp->pendingPanel;
        size_t kept = 0;
        for (size_t i = 0; i < dp->pendingPanelCount; ++i)
        {
            const UiParamEvent edit = pending[i];
            const int index = dp->findParamIndex (edit.paramId);
            const bool dropped = index >= 0 && size_t (index) < kMaxTrackedParams && ((bits >> index) & 1u) != 0;
            if (dropped && edit.kind == UiEventKind::Value) continue;
            if (dropped && edit.kind == UiEventKind::GestureEnd && kept > 0
                && pending[kept - 1].kind == UiEventKind::GestureBegin && pending[kept - 1].paramId == edit.paramId)
            {
                --kept;
                continue;
            }
            pending[kept++] = edit;
        }
        dp->pendingPanelCount = kept;
    }

    void flushPanel()
    {
        size_t sent = 0;
        while (sent < dp->pendingPanelCount && deliverPanel(dp->pendingPanel[sent])) ++sent;
        if (sent)
        {
            std::move(dp->pendingPanel.begin()+sent,dp->pendingPanel.begin()+dp->pendingPanelCount,dp->pendingPanel.begin());
            dp->pendingPanelCount -= sent;
        }
    }

    // CLAP keeps a report bracket open across calls when the host has only one free
    // output slot. VST3 accepts these reports directly without an edit gesture.
    bool deliverReport(const clap_event_param_value_t& value)
    {
        if (dp->pendingPanelCount) return false; // the host must see the earlier panel edits first
        auto event = value;
        event.header.time = clampTime(value.header.time);
        if (kVst3) return pushRaw(&event.header);
        const int index = dp->findParamIndex(event.param_id);
        if (index < 0 || index >= 64) return false;
        const uint64_t bit = uint64_t(1) << index;
        if (!(dp->openGestures & bit))
        {
            if (dp->openGestures || !pushGesture(event.header.time,event.param_id,true)) return false;
            dp->reportGestures |= bit;
        }
        if (!pushRaw(&event.header))
        {
            awaitingValue |= bit;
            return false;
        }
        awaitingValue &= ~bit;
        if (dp->reportGestures & bit) pushGesture(event.header.time,event.param_id,false);
        return true;
    }

    void finishReports()
    {
        flushDeferred();
        uint64_t bits = dp->reportGestures & ~awaitingValue;
        for (size_t i=0; bits; ++i,bits>>=1)
            if (bits & 1u) pushGesture(lastTime,dp->params[i].id,false);
        requestOutputRetry(*dp);
    }

    // Button releases and learned CC values have no second producer call if a
    // host refuses them. Hold the latest value of each until delivery succeeds.
    bool pushReported(uint32_t time, clap_id id, double value)
    {
        const int index = dp->findParamIndex(id);
        if (index < 0 || size_t(index) >= kMaxTrackedParams) return false;
        const auto& param = dp->params[size_t(index)];
        const uint64_t bit = uint64_t(1) << index;
        clap_event_param_value_t event {};
        event.header = {sizeof(event),time,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_PARAM_VALUE,0};
        event.param_id = id;
        event.note_id = event.port_index = event.channel = event.key = -1;
        event.value = std::clamp(std::isfinite(value) ? value : param.defVal,param.minVal,param.maxVal);
        if (deliverReport(event)) dp->deferredReports &= ~bit;
        else
        {
            dp->deferredValue[index] = event.value;
            dp->deferredReports |= bit;
        }
        return true;
    }

    void flushDeferred()
    {
        uint64_t bits = dp->deferredReports;
        for (size_t i=0; bits; ++i,bits>>=1)
            if (bits & 1u) pushReported(lastTime,dp->params[i].id,dp->deferredValue[i]);
    }

    static bool CLAP_ABI tryPushCb (const clap_output_events_t* list, const clap_event_header_t* h)
    {
        auto* self = static_cast<SafeOutputEvents*> (list->ctx);
        if (!self || !h) return false;
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID)
        {
            if (h->type == CLAP_EVENT_PARAM_VALUE)
            {
                const auto* pv = reinterpret_cast<const clap_event_param_value_t*> (h);
                if (h->flags & CLAP_EVENT_DONT_RECORD) return self->deliverReport(*pv);
                return self->pushReported (h->time, pv->param_id, pv->value);
            }
            if (h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN)
            {
                const auto* pg = reinterpret_cast<const clap_event_param_gesture_t*> (h);
                return self->pushGesture (h->time, pg->param_id, true);
            }
            if (h->type == CLAP_EVENT_PARAM_GESTURE_END)
            {
                const auto* pg = reinterpret_cast<const clap_event_param_gesture_t*> (h);
                return self->pushGesture (h->time, pg->param_id, false);
            }
        }
        return self->pushRaw (h);
    }

    clap_output_events_t asClapList() { return clap_output_events_t { this, tryPushCb }; }
};

// MIDI channel-mode messages (All Sound Off, Reset All Controllers, Local Control, All Notes Off, the mode changes)
// reach the instrument as they are: MIDI Learn never takes CC 120 - 127, and a map saved with one of them ignores
// these command values.
bool channelModeCommand (uint8_t cc, uint8_t value)
{
    return cc >= 120 && (value == 0 || (cc == 122 && value == 127) || (cc == 126 && value <= 16));
}

// The parameters whose value from the host reaches the inner plug-in in this callback, and in `last` the place of
// the last such value of each. The host's value is newer than any panel edit still to be told (made before this
// callback) and than a learned CC before it, so the host's wins: those are not told, since the host's copy would end
// on them while the inner plug-in plays the host's. On VST3 a value the echo filter drops (MergedInputEvents::finish)
// does not count: the filter is walked as isStaleEcho will walk it at `now`, without changing it. `waiting`: the
// parameters among them whose echo wait is open (drainUiAndMidiEvents says how those are judged).
uint64_t hostValues (const DesktopPlugin& dp, const clap_input_events_t* in, uint32_t count, uint64_t now, int32_t* last,
                     uint64_t& waiting)
{
    uint64_t set = 0;
    uint64_t echoes = kVst3 ? dp.echoPending : 0;
    for (uint64_t open = echoes; open != 0; open &= open - 1)
        if (now > dp.echoUntilMs[size_t (__builtin_ctzll (open))]) echoes &= ~(open & (~open + 1));
    waiting = echoes;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* h = in->get (in, i);
        if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_PARAM_VALUE) continue;
        const auto* pv = reinterpret_cast<const clap_event_param_value_t*> (h);
        const int index = dp.findParamIndex (pv->param_id);
        if (index < 0 || size_t (index) >= kMaxTrackedParams) continue;
        const uint64_t bit = uint64_t (1) << index;
        if (echoes & bit)
        {
            if (std::fabs (pv->value - dp.echoValue[index]) <= 1.0e-5 * dp.params[size_t (index)].range())
                echoes &= ~bit; // the last edit's echo: dropped, and the wait ends
            continue;
        }
        set |= bit;
        last[index] = int32_t (i);
    }
    return set;
}

// `hostSet`: the parameters the host sets later in this callback (hostValues).
void applyUiEvent (DesktopPlugin& dp, MergedInputEvents& merged, SafeOutputEvents& out, UiEventKind kind, clap_id id,
                   double value, bool current, uint64_t hostSet)
{
    if (!current) return;
    const int index = dp.findParamIndex(id);
    if (index < 0 || size_t(index) >= kMaxTrackedParams) return;
    const uint64_t bit = uint64_t(1) << index;
    if (kind == UiEventKind::GestureBegin)
    {
        if (dp.panelGestures & bit) return;
        dp.panelGestures |= bit;
    }
    else if (kind == UiEventKind::GestureEnd)
    {
        if (!(dp.panelGestures & bit)) return;
        dp.panelGestures &= ~bit;
    }
    else
    {
        if (!merged.addInjected(0,id,value,-1)) return;
        dp.deferredReports &= ~bit; // the user's edit supersedes an older pending report
        if (hostSet & bit) return; // the host's later value wins; a drag's begin and end are still told
        if (!(dp.panelGestures & bit))
        {
            out.reportPanel(UiEventKind::GestureBegin,id);
            out.reportPanel(kind,id,value);
            out.reportPanel(UiEventKind::GestureEnd,id);
            return;
        }
    }
    out.reportPanel(kind,id,value);
}

void drainUiAndMidiEvents (DesktopPlugin& dp, MergedInputEvents& merged, const clap_input_events_t* in, SafeOutputEvents& out)
{
    merged.reset (in);

    // 1. The panel's edits: to the inner plug-in, and to the host with their gestures (automation, Last Tweaked).
    //    Values made before the last state or preset load are dropped. Room stays for this block's mapped CCs; what
    //    does not fit waits in the queue for the next block.
    const uint32_t generation = dp.editGeneration.load (std::memory_order_acquire);
    if (generation != dp.reportGeneration)
    {
        dp.pendingPanelCount = 0;
        dp.panelGestures = 0;
        dp.lapsedGestures = 0;
        uint64_t open = dp.openGestures & ~dp.reportGestures;
        for (size_t i=0; open; ++i,open>>=1)
            if (open & 1u) out.reportPanel(UiEventKind::GestureEnd,dp.params[i].id);
        dp.deferredReports = 0;
        dp.echoPending = 0;
        dp.reportGeneration = generation;
    }
    // The host's own values in this callback win over what the panel and learned CCs set before them (hostValues).
    // On VST3 a parameter still waiting for the echoes of the panel's edits keeps the panel's newer value instead: its
    // edits are told as before, and the echo filter judges the host's values against the newest one (a host may hand
    // back a whole tick of edits at once, one of them a value a drag came back to). Only if none of its values is told
    // in this callback does the filter judge them as hostValues did; one it passes wins then too (`late`, below).
    const uint64_t now = kVst3 ? nowMs() : 0;
    int32_t hostLast[kMaxTrackedParams];
    uint64_t waiting = 0;
    const uint64_t hostSeen = hostValues (dp, in, merged.hostCount, now, hostLast, waiting);
    uint64_t hostSet = hostSeen & ~waiting;
    if (hostSet != 0)
    {
        dp.deferredReports &= ~hostSet;
        out.dropPanelValues (hostSet);
    }
    out.flushPanel();
    bool drained = true;
    UiParamEvent uev {};
    for (;;)
    {
        if (!merged.room (MergedInputEvents::kMappedReserve + 1)) { drained = false; break; }
        if (!dp.uiToAudio.pop (uev)) break;
        applyUiEvent (dp, merged, out, uev.kind, uev.paramId, uev.value, uev.generation == generation, hostSet);
    }
    // Then what the queue had no room for, in each parameter's order: begin, latest value, end.
    if (drained && dp.uiSpilled.load (std::memory_order_acquire))
    {
        dp.uiSpilled.store (false, std::memory_order_release);
        const uint64_t begins = dp.spillBegin.exchange (0, std::memory_order_acq_rel);
        const uint64_t values = dp.spillValue.exchange (0, std::memory_order_acq_rel);
        const uint64_t ends = dp.spillEnd.exchange (0, std::memory_order_acq_rel);
        const bool current = dp.spillGeneration.load (std::memory_order_acquire) == generation;
        for (size_t i = 0; i < dp.params.size() && i < kMaxTrackedParams; ++i)
        {
            const uint64_t bit = uint64_t (1) << i;
            const clap_id id = dp.params[i].id;
            if (begins & bit) applyUiEvent (dp, merged, out, UiEventKind::GestureBegin, id, 0.0, current, hostSet);
            if (values & bit)
                applyUiEvent (dp, merged, out, UiEventKind::Value, id, dp.spillValues[i].load (std::memory_order_relaxed),
                              current, hostSet);
            if (ends & bit) applyUiEvent (dp, merged, out, UiEventKind::GestureEnd, id, 0.0, current, hostSet);
        }
    }

    if (const uint64_t late = hostSeen & waiting & ~out.panelValuesSent; late != 0)
    {
        hostSet |= late;
        dp.deferredReports &= ~late;
        out.dropPanelValues (late);
    }

    // 2. MIDI CCs: learn, then mapped CC -> parameter right after the CC's own message.
    for (uint32_t i = 0; i < merged.hostCount; ++i)
    {
        const auto* h = in->get (in, i);
        if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_MIDI) continue;
        const auto* m = reinterpret_cast<const clap_event_midi_t*> (h);
        if ((m->data[0] & 0xF0u) != 0xB0u) continue;

        const uint8_t cc = m->data[1] & 0x7Fu;
        const uint8_t val = m->data[2] & 0x7Fu;

        const uint32_t target = dp.midiLearnTarget.load (std::memory_order_acquire);
        if (cc < 120 && target != CLAP_INVALID_ID && target != DesktopPlugin::kLearnArmedNoParam)
        {
            for (int c = 0; c < 128; ++c)
                if (dp.ccMap[c].load (std::memory_order_relaxed) == target) dp.ccMap[c].store (CLAP_INVALID_ID, std::memory_order_relaxed);
            dp.ccMap[cc].store (target, std::memory_order_release);
            dp.midiLearnTarget.store (CLAP_INVALID_ID, std::memory_order_release);
            dp.notifyMappingChanged();
        }
        if (channelModeCommand (cc, val)) continue;

        const clap_id mappedId = dp.ccMap[cc].load (std::memory_order_acquire);
        if (mappedId == CLAP_INVALID_ID) continue;
        const int idx = dp.findParamIndex (mappedId);
        if (idx < 0) continue;
        const auto& p = dp.params[size_t (idx)];
        double v = p.minVal + (double (val) / 127.0) * p.range();
        if (p.isStepped()) v = std::clamp (std::round (v), p.minVal, p.maxVal);
        // The mapped value stands in for the CC: a learned CC 1 moves its parameter, not the mod wheel too.
        int32_t at = int32_t (i);
        if (!merged.addInjected (h->time, mappedId, v, at, true) && !merged.updateLatest (mappedId, v, at)) continue;
        // A value the host sets after it in this callback wins.
        if (size_t (idx) < kMaxTrackedParams && ((hostSet >> idx) & 1u) != 0 && hostLast[idx] > at) continue;
        out.pushReported (h->time, mappedId, v);
    }

    // Every wait has run out, with no value for its parameter since: the filter stops running.
    if (kVst3 && dp.echoPending != 0 && now > dp.echoSweepMs) dp.echoPending = 0;
    merged.finish (kVst3 && dp.echoPending != 0 ? &dp : nullptr, now);
}

// Memory stream helpers for CLAP_EXT_STATE envelope -----------------------------------------------------------

struct MemOStream
{
    std::vector<uint8_t> data;
    static int64_t CLAP_ABI writeCb (const clap_ostream_t* s, const void* buf, uint64_t size)
    {
        auto* self = static_cast<MemOStream*> (s->ctx);
        const auto* bytes = static_cast<const uint8_t*> (buf);
        self->data.insert (self->data.end(), bytes, bytes + size);
        return int64_t (size);
    }
};

struct MemIStream
{
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    static int64_t CLAP_ABI readCb (const clap_istream_t* s, void* buf, uint64_t count)
    {
        auto* self = static_cast<MemIStream*> (s->ctx);
        size_t avail = (self->pos < self->size) ? (self->size - self->pos) : 0;
        size_t n = std::min (avail, size_t (count));
        if (n > 0)
        {
            std::memcpy (buf, self->data + self->pos, n);
            self->pos += n;
        }
        return int64_t (n);
    }
};

bool writeAll (const clap_ostream_t* out, const void* buf, size_t size)
{
    const auto* p = static_cast<const uint8_t*> (buf);
    size_t done = 0;
    while (done < size)
    {
        int64_t n = out->write (out, p + done, uint64_t (size - done));
        if (n <= 0 || uint64_t(n)>size-done) return false;
        done += size_t (n);
    }
    return true;
}

// Wrapped CLAP extensions -------------------------------------------------------------------------------------

// 1. Params extension
uint32_t CLAP_ABI wrapParamsCount (const clap_plugin_t* p)
{
    auto& dp = of (p);
    return dp.innerParams ? dp.innerParams->count (dp.inner) : 0;
}

bool CLAP_ABI wrapParamsInfo (const clap_plugin_t* p, uint32_t idx, clap_param_info_t* info)
{
    auto& dp = of (p);
    return dp.innerParams && dp.innerParams->get_info (dp.inner, idx, info);
}

bool CLAP_ABI wrapParamsValue (const clap_plugin_t* p, clap_id id, double* out)
{
    auto& dp = of (p);
    return dp.innerParams && dp.innerParams->get_value (dp.inner, id, out);
}

bool CLAP_ABI wrapParamsValueToText (const clap_plugin_t* p, clap_id id, double v, char* buf, uint32_t size)
{
    auto& dp = of (p);
    return dp.innerParams && dp.innerParams->value_to_text (dp.inner, id, v, buf, size);
}

bool CLAP_ABI wrapParamsTextToValue (const clap_plugin_t* p, clap_id id, const char* text, double* out)
{
    auto& dp = of (p);
    return dp.innerParams && dp.innerParams->text_to_value (dp.inner, id, text, out);
}

void CLAP_ABI wrapParamsFlush (const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out)
{
    auto& dp = of (p);
    if (!dp.innerParams) return;
    // Never race a main-thread flush against an in-flight audio-thread process() call.
    if (dp.inAudioCall.exchange (true, std::memory_order_acq_rel))
        return;
    SafeOutputEvents safeOut { &dp, out, 0, 0 };
    drainUiAndMidiEvents (dp, *dp.mergedFlush, in, safeOut);
    clap_input_events_t inList = dp.mergedFlush->asClapList();
    clap_output_events_t outList = safeOut.asClapList();
    dp.innerParams->flush (dp.inner, &inList, &outList);
    safeOut.finishReports();
    dp.inAudioCall.store (false, std::memory_order_release);
}

const clap_plugin_params_t kWrapParamsExt {
    wrapParamsCount, wrapParamsInfo, wrapParamsValue, wrapParamsValueToText, wrapParamsTextToValue, wrapParamsFlush
};

// 2. State extension (wraps inner state + 128-entry MIDI CC map with "HDSD" magic header)
bool CLAP_ABI wrapStateSave (const clap_plugin_t* p, const clap_ostream_t* stream)
{
    auto& dp = of (p);
    if (!dp.innerState) return false;

    MemOStream innerBuf;
    clap_ostream_t memStream { &innerBuf, MemOStream::writeCb };
    if (!dp.innerState->save (dp.inner, &memStream))
        return false;

    const uint8_t magic[4] = { 'H', 'D', 'S', 'D' };
    const uint32_t version = 1;
    const uint32_t innerSize = uint32_t (innerBuf.data.size());
    uint32_t ccTable[128];
    for (int i = 0; i < 128; ++i)
        ccTable[i] = dp.ccMap[i].load (std::memory_order_relaxed);

    if (!writeAll (stream, magic, 4)) return false;
    if (!writeAll (stream, &version, sizeof (version))) return false;
    if (!writeAll (stream, &innerSize, sizeof (innerSize))) return false;
    if (innerSize > 0 && !writeAll (stream, innerBuf.data.data(), innerSize)) return false;
    if (!writeAll (stream, ccTable, sizeof (ccTable))) return false;
    return true;
}

bool loadDesktopState (const clap_plugin_t* p, const clap_istream_t* stream)
{
    auto& dp = of (p);
    if (!dp.innerState) return false;

    // HDSD wraps the TB3P records and the desktop MIDI Learn map.
    constexpr size_t maxStateSize = 12 + 12 + tbmpc::sp16::maxStateRecords * 8 + 128 * sizeof(uint32_t);
    std::vector<uint8_t> raw;
    uint8_t chunk[4096];
    for (;;)
    {
        int64_t n = stream->read (stream, chunk, sizeof (chunk));
        if (n < 0 || uint64_t(n)>sizeof(chunk) || raw.size()+size_t(n)>maxStateSize) return false;
        if (n == 0) break;
        raw.insert (raw.end(), chunk, chunk + size_t (n));
    }

    if (raw.size() >= 12 && std::memcmp (raw.data(), "HDSD", 4) == 0)
    {
        uint32_t version = 0, innerSize = 0;
        std::memcpy (&version, raw.data() + 4, 4);
        std::memcpy (&innerSize, raw.data() + 8, 4);
        if (version == 1 && innerSize <= raw.size()-12)
        {
            const size_t ccOffset = size_t(12)+innerSize;
            const size_t mapSize = raw.size()-ccOffset;
            if (mapSize != 0 && mapSize < 128*sizeof(uint32_t)) return false;
            MemIStream innerIn { raw.data() + 12, innerSize, 0 };
            clap_istream_t memIn { &innerIn, MemIStream::readCb };
            if (!dp.innerState->load (dp.inner, &memIn))
                return false;

            if (mapSize)
            {
                uint32_t ccTable[128];
                std::memcpy (ccTable, raw.data() + ccOffset, sizeof (ccTable));
                for (int i = 0; i < 128; ++i)
                    dp.ccMap[i].store (ccTable[i], std::memory_order_release);
            }
            else
                for (auto& cc : dp.ccMap) cc.store(CLAP_INVALID_ID,std::memory_order_release);
            dp.currentPresetIndex = -1;
            dp.midiLearnTarget.store (CLAP_INVALID_ID, std::memory_order_release); // another project: Learn disarmed
            dp.invalidateQueuedEdits();
            dp.markAllDirty();
            return true;
        }
    }

    // Raw MPC state fallback
    MemIStream innerIn { raw.data(), raw.size(), 0 };
    clap_istream_t memIn { &innerIn, MemIStream::readCb };
    bool ok = dp.innerState->load (dp.inner, &memIn);
    if (ok)
    {
        // A state saved without the desktop's envelope (the MPC or SP-16 build's) has no MIDI Learn map.
        for (auto& cc : dp.ccMap)
            cc.store (CLAP_INVALID_ID, std::memory_order_release);
        dp.midiLearnTarget.store (CLAP_INVALID_ID, std::memory_order_release);
        dp.currentPresetIndex = -1;
        dp.invalidateQueuedEdits();
        dp.markAllDirty();
    }
    return ok;
}

// The host loaded a state (a project, a copied instance, its own preset): every value it holds may have moved, so it
// is told to read them again (rescan VALUES) on its next main-thread callback, as after a preset the panel loads.
// The state is not marked dirty: it is the one the host just gave, and it replaces a change still waiting to be
// reported (a panel preset pick whose callback has not come yet). That is dropped before the load, so a change made
// after it is kept, and put back if the load fails.
// The VST3 adapter brings the host's values up to date inside setState itself: there a rescan would only restart
// the host's parameters after a project opens.
bool CLAP_ABI wrapStateLoad (const clap_plugin_t* p, const clap_istream_t* stream)
{
    auto& dp = of (p);
    const bool waiting = dp.pendingStateDirty.exchange (false, std::memory_order_acq_rel);
    if (!loadDesktopState (p, stream))
    {
        if (waiting)
            dp.pendingStateDirty.store (true, std::memory_order_release);
        return false;
    }
    if (!kVst3)
    {
        dp.pendingRescanFlags.fetch_or (CLAP_PARAM_RESCAN_VALUES, std::memory_order_acq_rel);
        scheduleMainThreadFlush (&dp);
    }
    return true;
}

const clap_plugin_state_t kWrapStateExt { wrapStateSave, wrapStateLoad };

// 3. Preset load extension
bool CLAP_ABI wrapPresetLoadFromLocation (const clap_plugin_t* p, uint32_t locationKind, const char* location, const char* loadKey)
{
    auto& dp = of (p);
    if (!dp.innerPresetLoad) return false;
    bool ok = dp.innerPresetLoad->from_location (dp.inner, locationKind, location, loadKey);
    if (ok)
    {
        dp.currentPresetIndex = -1;
        for (size_t i = 0; loadKey && i < dp.presets.size(); ++i)
            if (dp.presets[i].loadKey == loadKey) { dp.currentPresetIndex = int (i); break; }
        dp.invalidateQueuedEdits();
        dp.markAllDirty();
    }
    return ok;
}

const clap_plugin_preset_load_t kWrapPresetLoadExt { wrapPresetLoadFromLocation };

// 4. Audio Ports / Note Ports / Note Name forwarding
uint32_t CLAP_ABI wrapAudioPortsCount (const clap_plugin_t* p, bool isInput)
{
    auto& dp = of (p);
    const auto* ext = static_cast<const clap_plugin_audio_ports_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_AUDIO_PORTS));
    return ext ? ext->count (dp.inner, isInput) : 0;
}

bool CLAP_ABI wrapAudioPortsGet (const clap_plugin_t* p, uint32_t idx, bool isInput, clap_audio_port_info_t* info)
{
    auto& dp = of (p);
    const auto* ext = static_cast<const clap_plugin_audio_ports_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_AUDIO_PORTS));
    return ext && ext->get (dp.inner, idx, isInput, info);
}

const clap_plugin_audio_ports_t kWrapAudioPortsExt { wrapAudioPortsCount, wrapAudioPortsGet };

uint32_t CLAP_ABI wrapNotePortsCount (const clap_plugin_t* p, bool isInput)
{
    auto& dp = of (p);
    const auto* ext = static_cast<const clap_plugin_note_ports_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_NOTE_PORTS));
    return ext ? ext->count (dp.inner, isInput) : 0;
}

bool CLAP_ABI wrapNotePortsGet (const clap_plugin_t* p, uint32_t idx, bool isInput, clap_note_port_info_t* info)
{
    auto& dp = of (p);
    const auto* ext = static_cast<const clap_plugin_note_ports_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_NOTE_PORTS));
    return ext && ext->get (dp.inner, idx, isInput, info);
}

const clap_plugin_note_ports_t kWrapNotePortsExt { wrapNotePortsCount, wrapNotePortsGet };

uint32_t CLAP_ABI wrapNoteNameCount (const clap_plugin_t* p)
{
    auto& dp = of (p);
    const auto* ext = static_cast<const clap_plugin_note_name_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_NOTE_NAME));
    return ext ? ext->count (dp.inner) : 0;
}

bool CLAP_ABI wrapNoteNameGet (const clap_plugin_t* p, uint32_t idx, clap_note_name_t* name)
{
    auto& dp = of (p);
    const auto* ext = static_cast<const clap_plugin_note_name_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_NOTE_NAME));
    return ext && ext->get (dp.inner, idx, name);
}

const clap_plugin_note_name_t kWrapNoteNameExt { wrapNoteNameCount, wrapNoteNameGet };

// 5. CLAP_EXT_GUI (macOS Cocoa / Windows Win32 expanded high-res control panel)
bool CLAP_ABI guiIsApiSupported (const clap_plugin_t*, const char* api, bool isFloating)
{
    if (isFloating || !api) return false;
    return std::strcmp (api, platformGuiApiName()) == 0;
}

bool CLAP_ABI guiGetPreferredApi (const clap_plugin_t*, const char** api, bool* isFloating)
{
    *api = platformGuiApiName();
    *isFloating = false;
    return true;
}

bool CLAP_ABI guiCreate (const clap_plugin_t* p, const char* api, bool isFloating)
{
    if (!guiIsApiSupported (p, api, isFloating))
        return false;
    auto& dp = of (p);
    if (!dp.ui)
        dp.ui = new (std::nothrow) PanelUI (&dp);
    if (!dp.platformGui)
        dp.platformGui = createPlatformGui (&dp);
    return dp.ui != nullptr && dp.platformGui != nullptr;
}

void CLAP_ABI guiDestroy (const clap_plugin_t* p)
{
    auto& dp = of (p);
    if (dp.platformGui)
    {
        destroyPlatformGui (dp.platformGui);
        dp.platformGui = nullptr;
    }
    delete dp.ui;
    dp.ui = nullptr;
}

bool CLAP_ABI guiSetScale (const clap_plugin_t*, double) { return false; }

bool CLAP_ABI guiGetSize (const clap_plugin_t* p, uint32_t* width, uint32_t* height)
{
    auto& dp = of (p);
    *width = dp.guiWidth;
    *height = dp.guiHeight;
    return true;
}

bool CLAP_ABI guiCanResize (const clap_plugin_t*) { return true; }

bool CLAP_ABI guiGetResizeHints (const clap_plugin_t*, clap_gui_resize_hints_t* hints)
{
    if (!hints) return false;
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = false;
    hints->aspect_ratio_width = 16;
    hints->aspect_ratio_height = 10;
    return true;
}

bool CLAP_ABI guiAdjustSize (const clap_plugin_t*, uint32_t* width, uint32_t* height)
{
    if (!width || !height) return false;
    *width = std::clamp (*width, kMinGuiWidth, kMaxGuiWidth);
    *height = std::clamp (*height, kMinGuiHeight, kMaxGuiHeight);
    return true;
}

bool CLAP_ABI guiSetSize (const clap_plugin_t* p, uint32_t width, uint32_t height)
{
    auto& dp = of (p);
    dp.guiWidth = std::clamp (width, kMinGuiWidth, kMaxGuiWidth);
    dp.guiHeight = std::clamp (height, kMinGuiHeight, kMaxGuiHeight);
#ifndef _WIN32
    if (dp.ui)
        dp.ui->setSize (int (dp.guiWidth), int (dp.guiHeight), dp.ui->scale());
#endif
    if (dp.platformGui)
        return platformGuiSetSize (dp.platformGui, dp.guiWidth, dp.guiHeight);
    return true;
}

bool CLAP_ABI guiSetParent (const clap_plugin_t* p, const clap_window_t* window)
{
    auto& dp = of (p);
    return dp.platformGui && platformGuiSetParent (dp.platformGui, window);
}

bool CLAP_ABI guiSetTransient (const clap_plugin_t*, const clap_window_t*) { return false; }
void CLAP_ABI guiSuggestTitle (const clap_plugin_t*, const char*) {}

bool CLAP_ABI guiShow (const clap_plugin_t* p)
{
    auto& dp = of (p);
    if (!dp.platformGui || !dp.ui) return false;
    dp.ui->setVisible(true);
    return platformGuiShow(dp.platformGui);
}

bool CLAP_ABI guiHide (const clap_plugin_t* p)
{
    auto& dp = of (p);
    if (dp.ui) dp.ui->setVisible(false);
    return dp.platformGui && platformGuiHide (dp.platformGui);
}

const clap_plugin_gui_t kWrapGuiExt {
    guiIsApiSupported, guiGetPreferredApi, guiCreate, guiDestroy, guiSetScale, guiGetSize,
    guiCanResize, guiGetResizeHints, guiAdjustSize, guiSetSize, guiSetParent, guiSetTransient,
    guiSuggestTitle, guiShow, guiHide
};

// Plugin lifecycle callbacks ----------------------------------------------------------------------------------

bool CLAP_ABI wrapInit (const clap_plugin_t* p)
{
    auto& dp = of (p);
    if (!dp.inner || !dp.inner->init (dp.inner))
        return false;

    dp.innerParams = static_cast<const clap_plugin_params_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_PARAMS));
    dp.innerState = static_cast<const clap_plugin_state_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_STATE));
    dp.innerPresetLoad = static_cast<const clap_plugin_preset_load_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_PRESET_LOAD));
    if (!dp.innerPresetLoad)
        dp.innerPresetLoad = static_cast<const clap_plugin_preset_load_t*> (dp.inner->get_extension (dp.inner, CLAP_EXT_PRESET_LOAD_COMPAT));
    dp.panel = static_cast<const tbmpc::DesktopPanelAccess*> (dp.inner->get_extension (dp.inner,tbmpc::desktopPanelAccessId));
    if (!dp.panel) return false;

    dp.resolveHostExtensions();

    // Cache all parameter descriptors
    dp.params.clear();
    if (dp.innerParams)
    {
        const uint32_t count = dp.innerParams->count (dp.inner);
        dp.params.reserve (count);
        for (uint32_t i = 0; i < count; ++i)
        {
            clap_param_info_t info {};
            if (dp.innerParams->get_info (dp.inner, i, &info))
            {
                CachedParamInfo c;
                c.id = info.id;
                c.index = i;
                c.flags = info.flags;
                c.name = info.name;
                c.module = info.module;
                c.minVal = info.min_value;
                c.maxVal = info.max_value;
                c.defVal = info.default_value;
                dp.params.push_back (std::move (c));
            }
        }
    }
    dp.uiValue.assign (dp.params.size(), 0.0);
    dp.uiHoldUntil.assign (dp.params.size(), 0);
    for (size_t i = 0; i < dp.params.size(); ++i)
        dp.uiValue[i] = dp.getParamValue (dp.params[i].id);

    discoverFactoryPresets (dp);

    return true;
}

void CLAP_ABI wrapDestroy (const clap_plugin_t* p)
{
    auto* dp = static_cast<DesktopPlugin*> (p->plugin_data);
    if (!dp) return;
    guiDestroy (p);
    if (dp->inner)
    {
        dp->inner->destroy (dp->inner);
        dp->inner = nullptr;
    }
    delete dp;
}

bool CLAP_ABI wrapActivate (const clap_plugin_t* p, double sr, uint32_t minF, uint32_t maxF)
{
    auto& dp = of (p);
    // Room for a point at every sample for every parameter and a few controllers (the VST3 adapter sends that much
    // automation); a larger block passes through unmerged.
    dp.mergedProcess->reserve (8192 + size_t (std::min<uint32_t> (maxF, 4096)) * (dp.params.size() + 4));
    const bool ok = dp.inner && dp.inner->activate (dp.inner, sr, minF, maxF);
    dp.active.store (ok, std::memory_order_release);
    return ok;
}

void CLAP_ABI wrapDeactivate (const clap_plugin_t* p)
{
    auto& dp = of (p);
    dp.processing.store (false, std::memory_order_release);
    dp.active.store (false, std::memory_order_release);
    if (kVst3)
    {
        // The adapter ends every open edit here. A drag that still holds one opens a new edit with its next value;
        // its later end, or an end still waiting for room, goes nowhere. CLAP keeps the gesture open across.
        dp.lapsedGestures |= dp.openGestures;
        dp.openGestures = 0;
    }
    if (dp.inner) dp.inner->deactivate (dp.inner);
}

bool CLAP_ABI wrapStartProcessing (const clap_plugin_t* p)
{
    auto& dp = of (p);
    const bool ok = dp.inner && dp.inner->start_processing (dp.inner);
    dp.processing.store (ok, std::memory_order_release);
    return ok;
}

void CLAP_ABI wrapStopProcessing (const clap_plugin_t* p)
{
    auto& dp = of (p);
    dp.processing.store (false, std::memory_order_release);
    if (dp.inner) dp.inner->stop_processing (dp.inner);
    requestOutputRetry(dp);
}

void CLAP_ABI wrapReset (const clap_plugin_t* p)
{
    auto& dp = of (p);
    if (dp.inner) dp.inner->reset (dp.inner);
}

clap_process_status CLAP_ABI wrapProcess (const clap_plugin_t* p, const clap_process_t* proc)
{
    auto& dp = of (p);
    if (!dp.inner) return CLAP_PROCESS_ERROR;

    dp.inAudioCall.store (true, std::memory_order_release);
    dp.lastProcessMs.store (nowMs(), std::memory_order_relaxed);


    const uint32_t maxTime = proc->frames_count > 0 ? proc->frames_count - 1 : 0;
    SafeOutputEvents safeOut { &dp, proc->out_events, maxTime, 0 };
    drainUiAndMidiEvents (dp, *dp.mergedProcess, proc->in_events, safeOut);

    clap_process_t wrapped = *proc;
    clap_input_events_t inList = dp.mergedProcess->asClapList();
    clap_output_events_t outList = safeOut.asClapList();
    wrapped.in_events = &inList;
    wrapped.out_events = &outList;
    const clap_process_status st = dp.inner->process (dp.inner, &wrapped);
    safeOut.finishReports();
    dp.inAudioCall.store (false, std::memory_order_release);
    return st;
}

// Test hook (com.hdslave.desktop.debug/1) for off-screen rendering & input tests in tests/host_test.cpp
bool debugUiOpen (const clap_plugin_t* p)
{
    auto& dp = of (p);
    if (!dp.ui) dp.ui = new (std::nothrow) PanelUI (&dp);
    return dp.ui != nullptr;
}
void debugUiClose (const clap_plugin_t* p)
{
    auto& dp = of (p);
    delete dp.ui;
    dp.ui = nullptr;
}
const uint32_t* debugUiRender (const clap_plugin_t* p, int w, int h, int scale, int* physW, int* physH)
{
    auto& dp = of (p);
    if (!dp.ui) return nullptr;
    dp.ui->setSize (w, h, scale);
    dp.ui->update (nowMs());
    if (physW) *physW = dp.ui->physWidth();
    if (physH) *physH = dp.ui->physHeight();
    return dp.ui->pixels();
}
void debugUiMouse (const clap_plugin_t* p, int kind, float x, float y, int button, uint32_t mods, float delta, int clicks)
{
    auto& dp = of (p);
    if (!dp.ui) return;
    if (kind == 0) dp.ui->mouseDown (x, y, button, mods, clicks);
    else if (kind == 1) dp.ui->mouseMove (x, y, mods);
    else if (kind == 2) dp.ui->mouseUp (x, y, button, mods);
    else if (kind == 3) dp.ui->wheel (x, y, 0.0f, delta, false, mods);
    else if (kind == 4) dp.ui->cancelPointer();
    else if (kind >= 5 && kind <= 8)
        dp.ui->touch(static_cast<TouchPhase>(kind - 5), uint64_t(button), x, y, true);
    else if (kind == 9) dp.ui->key (button);
    else if (kind == 10) dp.ui->releaseTouches();
}
int debugPresetCount (const clap_plugin_t* p) { return int (of (p).presets.size()); }
bool debugPresetLoad (const clap_plugin_t* p, int index) { return of (p).loadPresetByIndex (index); }
double debugMsPerRender (const clap_plugin_t* p, int w, int h, int scale)
{
    auto& dp = of (p);
    if (!dp.ui) return 0.0;
    dp.ui->setSize (w, h, scale);
    dp.ui->invalidateAll();
    dp.ui->update (nowMs());
    return dp.ui->lastRenderMs();
}
const hdslave_desktop_debug_api_t kDebugApi {
    1, debugUiOpen, debugUiClose, debugUiRender, debugUiMouse, debugPresetCount, debugPresetLoad, debugMsPerRender
};

const void* CLAP_ABI wrapGetExtension (const clap_plugin_t* p, const char* id)
{
    auto& dp = of (p);
    if (!id) return nullptr;
    if (std::strcmp (id, "com.hdslave.desktop.debug/1") == 0) return &kDebugApi;
    if (std::strcmp (id, CLAP_EXT_GUI) == 0) return &kWrapGuiExt;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &kWrapParamsExt;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0) return &kWrapStateExt;
    if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0) return &kWrapAudioPortsExt;
    if (std::strcmp (id, CLAP_EXT_NOTE_PORTS) == 0)
    {
        if (dp.inner && dp.inner->get_extension (dp.inner, CLAP_EXT_NOTE_PORTS))
            return &kWrapNotePortsExt;
        return nullptr;
    }
    if (std::strcmp (id, CLAP_EXT_NOTE_NAME) == 0)
    {
        if (dp.inner && dp.inner->get_extension (dp.inner, CLAP_EXT_NOTE_NAME))
            return &kWrapNoteNameExt;
        return nullptr;
    }
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0)
    {
        if (dp.innerPresetLoad)
            return &kWrapPresetLoadExt;
        return nullptr;
    }
    return nullptr;
}

void CLAP_ABI wrapOnMainThread (const clap_plugin_t* p)
{
    auto& dp = of (p);
    dp.callbackPending.store(false,std::memory_order_release);
    if (dp.inner && dp.inner->on_main_thread)
        dp.inner->on_main_thread (dp.inner);

    // Deliver host notifications on the main thread, including retries for a full event queue.
    if (dp.pendingOutputFlush.exchange(false,std::memory_order_acq_rel))
    {
        if (dp.hostParams && dp.hostParams->request_flush) dp.hostParams->request_flush(dp.realHost);
        else if (dp.realHost->request_process) dp.realHost->request_process(dp.realHost);
    }
    const uint32_t rescanFlags = dp.pendingRescanFlags.exchange (0, std::memory_order_acq_rel);
    if (rescanFlags != 0 && dp.hostParams && dp.hostParams->rescan)
        dp.hostParams->rescan (dp.realHost, rescanFlags);
    if (dp.pendingStateDirty.exchange (false, std::memory_order_acq_rel) && dp.hostState && dp.hostState->mark_dirty)
        dp.hostState->mark_dirty (dp.realHost);
}

// Wrapped Factory ---------------------------------------------------------------------------------------------

const clap_plugin_factory_t* innerPluginFactory()
{
    return static_cast<const clap_plugin_factory_t*> (hdslave_inner_clap_entry.get_factory (CLAP_PLUGIN_FACTORY_ID));
}

uint32_t CLAP_ABI wrapFactoryCount (const clap_plugin_factory_t*)
{
    const auto* f = innerPluginFactory();
    return f ? f->get_plugin_count (f) : 0;
}

const clap_plugin_descriptor_t* CLAP_ABI wrapFactoryDescriptor (const clap_plugin_factory_t*, uint32_t idx)
{
    const auto* f = innerPluginFactory();
    return f ? f->get_plugin_descriptor (f, idx) : nullptr;
}

const clap_plugin_t* CLAP_ABI wrapFactoryCreate (const clap_plugin_factory_t*, const clap_host_t* host, const char* pluginId)
{
    if (!host || !clap_version_is_compatible (host->clap_version))
        return nullptr;
    const auto* f = innerPluginFactory();
    if (!f) return nullptr;

    const clap_plugin_descriptor_t* desc = nullptr;
    const uint32_t count = f->get_plugin_count (f);
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* d = f->get_plugin_descriptor (f, i);
        if (d && std::strcmp (d->id, pluginId) == 0)
        {
            desc = d;
            break;
        }
    }
    if (!desc) return nullptr;

    auto* dp = new (std::nothrow) DesktopPlugin();
    if (!dp) return nullptr;

    dp->realHost = host;
    dp->proxyHost = *host;
    dp->proxyHost.host_data = dp;
    dp->proxyHost.get_extension = proxyGetExtension;
    dp->proxyHost.request_restart = proxyRequestRestart;
    dp->proxyHost.request_process = proxyRequestProcess;
    dp->proxyHost.request_callback = proxyRequestCallback;

    dp->inner = f->create_plugin (f, &dp->proxyHost, pluginId);
    if (!dp->inner)
    {
        delete dp;
        return nullptr;
    }

    dp->pluginId = desc->id ? desc->id : "";
    dp->pluginName = desc->name ? desc->name : "hdslave";
    dp->pluginVersion = desc->version ? desc->version : "1.0.0";

    dp->clap = clap_plugin_t {
        desc, dp, wrapInit, wrapDestroy, wrapActivate, wrapDeactivate,
        wrapStartProcessing, wrapStopProcessing, wrapReset, wrapProcess,
        wrapGetExtension, wrapOnMainThread
    };
    return &dp->clap;
}

const clap_plugin_factory_t kWrapFactory { wrapFactoryCount, wrapFactoryDescriptor, wrapFactoryCreate };

bool CLAP_ABI wrapEntryInit (const char* path)
{
    return hdslave_inner_clap_entry.init (path);
}

void CLAP_ABI wrapEntryDeinit()
{
    hdslave_inner_clap_entry.deinit();
}

const void* CLAP_ABI wrapEntryGetFactory (const char* factoryId)
{
    if (!factoryId) return nullptr;
    if (std::strcmp (factoryId, CLAP_PLUGIN_FACTORY_ID) == 0)
        return &kWrapFactory;
    return hdslave_inner_clap_entry.get_factory (factoryId);
}

} // namespace

// DesktopPlugin methods ---------------------------------------------------------------------------------------

uint64_t nowMs()
{
    using namespace std::chrono;
    return uint64_t (duration_cast<milliseconds> (steady_clock::now().time_since_epoch()).count());
}

DesktopPlugin::DesktopPlugin()
{
    mergedProcess = new MergedInputEvents();
    mergedFlush = new MergedInputEvents();
    for (auto& v : spillValues)
        v.store (0.0, std::memory_order_relaxed);
    for (int i = 0; i < 128; ++i)
        ccMap[i].store (CLAP_INVALID_ID, std::memory_order_relaxed);
}

DesktopPlugin::~DesktopPlugin()
{
    delete mergedProcess;
    mergedProcess = nullptr;
    delete mergedFlush;
    mergedFlush = nullptr;
}

void DesktopPlugin::resolveHostExtensions()
{
    if (hostExtsResolved || !realHost || !realHost->get_extension)
        return;
    hostExtsResolved = true;
    hostTransport = static_cast<const clap_host_transport_control_t*> (
        realHost->get_extension (realHost, CLAP_EXT_TRANSPORT_CONTROL));
    hostParams = static_cast<const clap_host_params_t*> (realHost->get_extension (realHost, CLAP_EXT_PARAMS));
    hostPresetLoad = static_cast<const clap_host_preset_load_t*> (realHost->get_extension (realHost, CLAP_EXT_PRESET_LOAD));
    if (!hostPresetLoad)
        hostPresetLoad = static_cast<const clap_host_preset_load_t*> (realHost->get_extension (realHost, CLAP_EXT_PRESET_LOAD_COMPAT));
    hostState = static_cast<const clap_host_state_t*> (realHost->get_extension (realHost, CLAP_EXT_STATE));
    hostLog = static_cast<const clap_host_log_t*> (realHost->get_extension (realHost, CLAP_EXT_LOG));
    hostThreadCheck = static_cast<const clap_host_thread_check_t*> (realHost->get_extension (realHost, CLAP_EXT_THREAD_CHECK));
}

int DesktopPlugin::findParamIndex (clap_id id) const
{
    const int index = tbmpc::paramIndex(id);
    if (index >= 0 && size_t(index) < params.size() && params[size_t(index)].id == id)
        return index;
    for (size_t i = 0; i < params.size(); ++i)
    {
        if (params[i].id == id) return int (i);
    }
    return -1;
}

double DesktopPlugin::getParamValue (clap_id id) const
{
    double v = 0.0;
    if (innerParams && innerParams->get_value (inner, id, &v))
        return v;
    return 0.0;
}

double DesktopPlugin::displayValue (int index) const
{
    if (index < 0 || index >= int (params.size()))
        return 0.0;
    if (size_t (index) < uiHoldUntil.size() && nowMs() < uiHoldUntil[size_t (index)])
        return uiValue[size_t (index)];
    return getParamValue (params[size_t (index)].id);
}

std::string DesktopPlugin::formatParamValue (clap_id id, double value) const
{
    char buf[96] {};
    if (innerParams && innerParams->value_to_text (inner, id, value, buf, sizeof (buf)))
        return std::string (buf);
    std::snprintf (buf, sizeof (buf), "%.2f", value);
    return std::string (buf);
}

void DesktopPlugin::enqueue (UiEventKind kind, clap_id id, double value)
{
    const UiParamEvent event { kind, id, value, editGeneration.load (std::memory_order_relaxed) };
    if (uiSpilled.load (std::memory_order_acquire) || !uiToAudio.push (event))
        spill (event);
    // When the audio thread is actively running process(), it drains uiToAudio on the very next audio block;
    // avoid spamming request_flush() mid-stream (which can trigger concurrent main-thread flush in some hosts).
    // The VST3 adapter only sets a flag, and flushes from its idle tick when the host stops calling process.
    const bool audioTicking = processing.load (std::memory_order_acquire)
                           && (nowMs() - lastProcessMs.load (std::memory_order_relaxed)) <= 40;
    if (kVst3 || !audioTicking)
    {
        if (hostParams && hostParams->request_flush)
            hostParams->request_flush (realHost);
        else if (realHost && realHost->request_process)
            realHost->request_process (realHost);
    }
}

// Main thread: an event the queue cannot take. Once anything spills, everything after it spills too until the audio
// side has taken it, so the order holds.
void DesktopPlugin::spill (const UiParamEvent& event)
{
    const int index = findParamIndex (event.paramId);
    if (index < 0 || size_t (index) >= kMaxTrackedParams) return;
    const uint64_t bit = uint64_t (1) << index;
    switch (event.kind)
    {
        case UiEventKind::GestureBegin:
            // A begin right after a spilled end continues that gesture.
            if ((spillEnd.fetch_and (~bit, std::memory_order_acq_rel) & bit) == 0)
                spillBegin.fetch_or (bit, std::memory_order_acq_rel);
            break;
        case UiEventKind::Value:
            spillValues[index].store (event.value, std::memory_order_relaxed);
            spillValue.fetch_or (bit, std::memory_order_acq_rel);
            break;
        case UiEventKind::GestureEnd:
            spillEnd.fetch_or (bit, std::memory_order_acq_rel);
            break;
    }
    spillGeneration.store (event.generation, std::memory_order_release);
    uiSpilled.store (true, std::memory_order_release);
}

void DesktopPlugin::invalidateQueuedEdits()
{
    if (ui) ui->cancelPointer();
    editGeneration.fetch_add (1, std::memory_order_acq_rel);
    spillBegin.store (0, std::memory_order_release);
    spillValue.store (0, std::memory_order_release);
    spillEnd.store (0, std::memory_order_release);
}

void DesktopPlugin::notifyMappingChanged()
{
    screenRequested.store (true, std::memory_order_release);
    pendingStateDirty.store (true, std::memory_order_release);
    if (realHost && realHost->request_callback && !callbackPending.exchange (true, std::memory_order_acq_rel))
        realHost->request_callback (realHost);
}

bool DesktopPlugin::isStaleEcho (clap_id id, double value, uint64_t now)
{
    const int index = findParamIndex (id);
    if (index < 0 || size_t (index) >= kMaxTrackedParams) return false;
    const uint64_t bit = uint64_t (1) << index;
    if ((echoPending & bit) == 0) return false;
    if (now > echoUntilMs[index])
    {
        echoPending &= ~bit;
        return false;
    }
    // The echo of the last edit ends the wait; it is dropped too, the plug-in has that value.
    const auto& p = params[size_t (index)];
    if (std::fabs (value - echoValue[index]) <= 1.0e-5 * p.range())
        echoPending &= ~bit;
    return true;
}

void DesktopPlugin::beginEdit (int index)
{
    if (index < 0 || index >= int (params.size())) return;
    const double cur = displayValue (index);
    if (size_t (index) < uiValue.size())
    {
        uiValue[size_t (index)] = cur;
        uiHoldUntil[size_t (index)] = nowMs() + 250;
    }
    enqueue (UiEventKind::GestureBegin, params[size_t (index)].id, cur);
}

void DesktopPlugin::setEdit (int index, double value)
{
    if (index < 0 || index >= int (params.size())) return;
    const auto& p = params[size_t (index)];
    value = std::clamp (value, p.minVal, p.maxVal);
    if (p.isStepped()) value = std::clamp (std::round (value), p.minVal, p.maxVal);
    if (size_t (index) < uiValue.size())
    {
        uiValue[size_t (index)] = value;
        uiHoldUntil[size_t (index)] = nowMs() + 250;
    }
    enqueue (UiEventKind::Value, p.id, value);
    screenRequested.store (true, std::memory_order_release);
}

void DesktopPlugin::endEdit (int index)
{
    if (index < 0 || index >= int (params.size())) return;
    const double cur = displayValue (index);
    if (size_t (index) < uiHoldUntil.size())
        uiHoldUntil[size_t (index)] = nowMs() + 150;
    enqueue (UiEventKind::GestureEnd, params[size_t (index)].id, cur);
}

void DesktopPlugin::setValueOnce (int index, double value)
{
    if (index < 0 || index >= int (params.size())) return;
    beginEdit (index);
    setEdit (index, value);
    endEdit (index);
}

bool DesktopPlugin::loadPresetByIndex (int idx)
{
    if (!innerPresetLoad || idx < 0 || idx >= int (presets.size()))
        return false;
    resolveHostExtensions();
    inInternalPresetLoad = true;
    const bool ok = innerPresetLoad->from_location (inner, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
                                                    nullptr, presets[size_t (idx)].loadKey.c_str());
    inInternalPresetLoad = false;
    if (ok)
    {
        currentPresetIndex = idx;
        invalidateQueuedEdits();
        markAllDirty();
        pendingRescanFlags.fetch_or (CLAP_PARAM_RESCAN_VALUES, std::memory_order_acq_rel);
        pendingStateDirty.store (true, std::memory_order_release);
        scheduleMainThreadFlush (this);
    }
    return ok;
}

int DesktopPlugin::findCcForParam (clap_id id) const
{
    for (int c = 0; c < 128; ++c)
    {
        if (ccMap[c].load (std::memory_order_relaxed) == id)
            return c;
    }
    return -1;
}

void DesktopPlugin::clearCcForParam (clap_id id)
{
    bool changed = false;
    for (int c = 0; c < 128; ++c)
    {
        if (ccMap[c].load (std::memory_order_relaxed) == id)
            ccMap[c].store (CLAP_INVALID_ID, std::memory_order_release), changed = true;
    }
    if (changed) notifyMappingChanged();
}

void DesktopPlugin::clearAllCc()
{
    bool changed = false;
    for (int c = 0; c < 128; ++c)
        changed |= ccMap[c].exchange (CLAP_INVALID_ID, std::memory_order_acq_rel) != CLAP_INVALID_ID;
    if (changed) notifyMappingChanged();
}

void DesktopPlugin::markAllDirty()
{
    std::fill (uiHoldUntil.begin(), uiHoldUntil.end(), 0);
    screenRequested.store (true, std::memory_order_release);
    if (ui) ui->invalidateAll();
}

} // namespace hdslave_desktop

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION,
    hdslave_desktop::wrapEntryInit,
    hdslave_desktop::wrapEntryDeinit,
    hdslave_desktop::wrapEntryGetFactory,
};
