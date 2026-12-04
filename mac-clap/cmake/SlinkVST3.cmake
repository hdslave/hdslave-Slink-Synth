include(FetchContent)

if(CMAKE_VERSION VERSION_LESS 3.27)
    message(FATAL_ERROR "The VST3 build needs CMake 3.27 or later (clap-wrapper 0.18 sets policy CMP0149)")
endif()

# The adapter uses CLAP 1.2.10 headers. The instrument keeps its vendored ABI.
# Offline builds can point FETCHCONTENT_SOURCE_DIR_SLINK_ADAPTER_CLAP, _SLINK_VST_SDK and
# _SLINK_CLAP_WRAPPER at checkouts of these exact commits.
FetchContent_Declare(slink_adapter_clap
    GIT_REPOSITORY https://github.com/free-audio/clap.git
    GIT_TAG 195b42a004144fab0b3cf95e9c067187d15365b7)
FetchContent_MakeAvailable(slink_adapter_clap)

# VST 3 SDK 3.8.0 (MIT). clap-wrapper builds the SDK sources it uses; skip the SDK's example projects.
FetchContent_Declare(slink_vst_sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG 9fad9770f2ae8542ab1a548a68c1ad1ac690abe0
    GIT_SUBMODULES base public.sdk pluginterfaces cmake
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(slink_vst_sdk)
set(VST3_SDK_ROOT "${slink_vst_sdk_SOURCE_DIR}")

# clap-wrapper 0.18.0 (MIT)
FetchContent_Declare(slink_clap_wrapper
    GIT_REPOSITORY https://github.com/free-audio/clap-wrapper.git
    GIT_TAG c3a2531a5e66572b4246fc64271e2103d0de37bb)
FetchContent_MakeAvailable(slink_clap_wrapper)
target_compile_definitions(clap-wrapper-shared-detail PRIVATE STATICALLY_LINKED_CLAP_ENTRY=1)
# clap-wrapper asks MSVC for the static runtime in its own folder only; every other part of the module uses the
# default DLL runtime, and MSVC refuses to link the two.
set_property(TARGET clap-wrapper-shared-detail PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# The VST3 class id is derived from the CLAP id, com.hdslave.tb-mpc-3-p-0. Projects refer to it: never change it.
add_slink_editor(SlinkVST3 "_vst3")
target_add_vst3_wrapper(TARGET SlinkVST3 OUTPUT_NAME Slink
    BUNDLE_IDENTIFIER com.hdslave.desktop.slink.vst3
    BUNDLE_VERSION ${DESKTOP_VERSION}
    WINDOWS_FOLDER_VST3 TRUE
    ASSET_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/vst3")
set_target_properties(SlinkVST3 PROPERTIES PREFIX "")
# The shell's editor knows which format carries it (desktop_wrapper.cpp, SLINK_VST3).
target_compile_definitions(SlinkVST3 PRIVATE SLINK_VST3=1)
if(APPLE)
    # Export the VST3 entry points alone. The SDK and fmt code linked in has weak symbols, which dyld would
    # otherwise share with another plug-in's copies in the same host.
    target_link_options(SlinkVST3 PRIVATE "LINKER:-exported_symbol,_GetPluginFactory"
        "LINKER:-exported_symbol,_bundleEntry" "LINKER:-exported_symbol,_bundleExit")
endif()

# A few adapter translation units are compiled from patched copies. Each patch fails the configure when the text
# it replaces is missing, so a new clap-wrapper is reviewed rather than silently built.
set(adapter_target SlinkVST3-clap-wrapper-vst3-lib)
set(adapter_src "${slink_clap_wrapper_SOURCE_DIR}/src")
set(events_src "${adapter_src}/detail/vst3/process.cpp")
file(READ "${events_src}" events)

function(slink_patch text old new what)
    string(FIND "${${text}}" "${old}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Review ${what} for this version of clap-wrapper")
    endif()
    string(REPLACE "${old}" "${new}" patched "${${text}}")
    set(${text} "${patched}" PARENT_SCOPE)
endfunction()

# 1. Every point of a parameter queue becomes a CLAP event at its own sample, as a CLAP host sends them. The
#    adapter kept only the last point of each queue in a block, so automation sounded different at every block size.
slink_patch(events [=[          if (k->getPoint(nums - 1, offset, value) == kResultOk)
          {
            clap_multi_event_t n;
            n.param.header.type = CLAP_EVENT_PARAM_VALUE;]=]
    [=[          for (int32 point = 0; point < nums; ++point)
          {
            if (k->getPoint(point, offset, value) != kResultOk) continue;
            clap_multi_event_t n;
            n.param.header.type = CLAP_EVENT_PARAM_VALUE;]=]
    "the VST3 parameter queue conversion")

# 2. The same for the MIDI controllers the host maps to parameters (mod wheel, pitch bend, CC 120 - 127): each
#    point is one MIDI message, and the CLAP build hears every message.
slink_patch(events [=[          if (k->getPoint(nums - 1, offset, value) == kResultOk)
          {
            // create MIDI event]=]
    [=[          for (int32 point = 0; point < nums; ++point)
          {
            if (k->getPoint(point, offset, value) != kResultOk) continue;
            // create MIDI event]=]
    "the VST3 MIDI controller conversion")

# 3. Room for a point at every sample of the largest block for every instrument parameter, besides the adapter's
#    allowance for notes and MIDI, reserved at activation: the audio thread then never allocates for automation.
#    Four more a sample for the MIDI controllers (wheel, bend and two more). Blocks past 4096 samples share that
#    room, rather than reserving tens of megabytes for a host that declares a huge maximum.
slink_patch(events "  _events.reserve(8192);"
    [=[  const size_t instrumentParameters = ext_params ? ext_params->count(plugin) : 0;
  _events.reserve(8192 + size_t(std::min<uint32_t>(numSamples, 4096)) * (instrumentParameters + 4));]=]
    "the VST3 event reservation")

# 4. The adapter files every note-on in a table for note expressions and frees an entry only on NOTE_END, which
#    Slink never sends: the table grew on every note, allocating on the audio thread. Slink takes no note
#    expressions or polyphonic pressure, so the table is not kept.
slink_patch(events "addToActiveNotes(&n.note);" "" "VST3 note-expression tracking")

# 5. A host's bar position alone is no song position: CLAP's beat timeline means song_pos_beats is valid, and
#    without the host's project time in beats the sequencer counts from Play itself.
slink_patch(events [=[        ((_vstdata->processContext->state & Vst::ProcessContext::kBarPositionValid)
             ? CLAP_TRANSPORT_HAS_BEATS_TIMELINE
             : 0) |]=]
    "" "the VST3 transport conversion")

# 6. IPlugView::removed() means the host's window is going: the plug-in must take its view out of it. The adapter
#    left the panel in that window, drawing at 60 Hz, until the host released the view object. The panel is now
#    destroyed there; attached() makes a new one at the size the old one had.
set(view_src "${adapter_src}/detail/vst3/plugview.cpp")
file(READ "${view_src}" view)
slink_patch(view [=[  releaseAdditionalReferences();
  _attached = false;
  _window.ptr = nullptr;
  return kResultOk;]=]
    [=[  releaseAdditionalReferences();
  if (_created)
  {
    _extgui->destroy(_plugin);
    _created = false;
  }
  _attached = false;
  _window.ptr = nullptr;
  return kResultOk;]=]
    "the VST3 view removal")

# 7. On one sample, parameter and controller points come before notes, as a DAW means them: automation drawn at a
#    note's start (Mode, Octave, Waveform) shapes that note, and an All Notes Off sent with a note-on at a loop's
#    start does not silence it. The adapter handed every note first.
slink_patch(events [=[  processInputEvents(_vstdata->inputEvents);

  if (_vstdata->inputParameterChanges)]=]
    [=[  if (_vstdata->inputParameterChanges)]=]
    "the VST3 event order")
slink_patch(events [=[  sortEventIndices();

  bool doProcess = true;]=]
    [=[  processInputEvents(_vstdata->inputEvents);

  sortEventIndices();

  bool doProcess = true;]=]
    "the VST3 event order")

# 8. A controller's normalized value is rounded to its MIDI value, not truncated: a host whose values pass through
#    single precision (127 / 127 as 0.99999994) sent every CC one low, and a centred bend as 8191.
foreach(old IN ITEMS "n.midi.data[1] = param->asClapValue(value);" "auto val = (uint16_t)param->asClapValue(value);"
               "n.midi.data[2] = param->asClapValue(value);")
    string(REPLACE "param->asClapValue(value)"
        "std::lround(std::clamp(param->asClapValue(value), 0.0, double(param->getInfo().stepCount)))" new "${old}")
    slink_patch(events "${old}" "${new}" "the VST3 controller values")
endforeach()

# 9. The output is never flagged silent. The adapter marks the host's buffers silent while it is inactive and never
#    cleared the flags again, so a host that keeps its buffer records could go on muting the instrument.
slink_patch(events [=[    if (doProcess)
      _plugin->process(_plugin, &_processData);]=]
    [=[    if (doProcess)
    {
      _plugin->process(_plugin, &_processData);
      for (auto i = 0U; i < outbusses; ++i) _vstdata->outputs[i].silenceFlags = 0;
    }]=]
    "the VST3 output silence flags")

set(processor_src "${adapter_src}/wrapasvst3.cpp")
file(READ "${processor_src}" processor)

# 10. The main-thread idle tick runs for the instance's whole life, not only while it is active: the editor's edits,
#     a preset loaded on the panel and the deferred host notifications reach the plug-in and the host while the
#     host keeps it inactive.
slink_patch(processor [=[    if (result == kResultOk && !_plugin->_ext._params) setupParameters(_plugin->_plugin, nullptr);
  }
]=]
    [=[    if (result == kResultOk && !_plugin->_ext._params) setupParameters(_plugin->_plugin, nullptr);
  }
  if (result == kResultOk) _os_attached.on();
]=]
    "the VST3 idle attachment")
slink_patch(processor [=[  if (!state)
  {
    _os_attached.off();
]=]
    [=[  if (!state)
  {
]=]
    "the VST3 idle attachment")

# 19. The adapter ends the host edits still open only when the plug-in is really deactivated, the moment the plug-in
#     is told. It ended them on every setActive(false), even when already inactive, without telling the plug-in: a
#     drag that went on across a second deactivation then reached the host as plain values, not as an edit.
# 20. And those ends never overwrite the queue to the controller. A long drag can fill it before the host's idle tick
#     runs, and pushing onto a full queue empties it: every edit in it was lost, and the first end with them, and the
#     drag's next value began an edit the host still had open. An end that has no room waits for the edits queued
#     before it, and the idle tick hands it on right after the last of those. Until then the queue is full, so nothing
#     queued later can come before it. The whole deactivation holds the idle tick's lock: a host that deactivates off
#     the main thread can't have the tick flush the plug-in's edits between its deactivate and these ends, or use the
#     process adapter while it is deleted.
slink_patch(processor [=[    if (_active)
    {
      _plugin->deactivate();
    }
    _active = false;
    delete _processAdapter;
    _processAdapter = nullptr;

    // if the plugin didn't emit GESTURE_END for parameters still being edited,
    // end those edits towards the host now - otherwise the stale ids would
    // suppress host parameter changes after reactivation
    for (auto id : _gesturedparameters)
    {
      onEndEdit(id);
    }
    _gesturedparameters.clear();]=]
    [=[    std::lock_guard<std::recursive_mutex> mainThreadGuard(_mainThreadLock);
    const bool wasActive = _active;
    if (_active)
    {
      _plugin->deactivate();
    }
    _active = false;
    delete _processAdapter;
    _processAdapter = nullptr;

    // if the plugin didn't emit GESTURE_END for parameters still being edited,
    // end those edits towards the host now - otherwise the stale ids would
    // suppress host parameter changes after reactivation
    if (wasActive)
    {
      for (auto id : _gesturedparameters)
      {
        if (!_queueToUI.tryPush(endEvent(id)))
        {
          // Full: it holds exactly the slots a full queue holds, all of them queued before this end.
          if (_endsAfterQueued.empty()) _queuedBeforeEnds = queueSlots(_queueToUI);
          _endsAfterQueued.push_back(id);
        }
      }
      _gesturedparameters.clear();
    }]=]
    "the edits ended at deactivation")
slink_patch(processor [=[      case queueEvent::type_t::editend:
        endEdit(n._data._id);
        break;
    }]=]
    [=[      case queueEvent::type_t::editend:
        endEdit(n._data._id);
        break;
    }
    if (!_endsAfterQueued.empty() && --_queuedBeforeEnds == 0)
    {
      // Taken out first: the host's endEdit could deactivate the plug-in again and queue new waiting ends.
      const auto ends = std::move(_endsAfterQueued);
      _endsAfterQueued.clear();
      for (auto id : ends) endEdit(id);
    }]=]
    "the ends that waited for a full queue")

# 11. Parameter flushes the host never processes. A host may leave processing on but stop calling process (a
#     suspended track): the flush the editor asked for then waits for no block. When no block has come for 100 ms,
#     the idle tick flushes on the main thread instead. While blocks come it takes no lock: each block drains the
#     editor's edits itself, and a flush between them would hold the audio thread up. And a zero-sample process
#     call while not processing, the SDK's way of handing over parameter changes then, is a flush rather than
#     refused.
slink_patch(processor [=[  if (_requestedFlush)
  {
    // Lock against ::process with a spin lock
    ClapWrapper::detail::shared::SpinLockGuard everLock(_processOrFlushLock);
    // Lock against setProcess with a mutex
    std::lock_guard lock(_processingLock);

    _requestedFlush = false;
    if (!_processing || !_processEverCalled)
    {]=]
    [=[  if (_requestedFlush && (!_processing || !_processEverCalled || blocksStopped()))
  {
    // Lock against ::process with a spin lock
    ClapWrapper::detail::shared::SpinLockGuard everLock(_processOrFlushLock);
    // Lock against setProcess with a mutex
    std::lock_guard lock(_processingLock);

    _requestedFlush = false;
    if (!_processing || !_processEverCalled || blocksStopped())
    {]=]
    "the VST3 idle flush")
slink_patch(processor "  _processEverCalled = true;\n"
    "  _processEverCalled = true;\n  _lastProcessMs.store(os::getTickInMS());\n  _requestedFlush = false;  // this block drains the editor's edits\n"
    "the VST3 idle flush")
slink_patch(processor [=[  if (!_active || !_processing)
  {
    silenceOutputBuffers(data);
    return kNotInitialized;
  }

  ClapWrapper::detail::shared::SpinLockGuard spinLock(_processOrFlushLock);

  auto thisFn = _plugin->AlwaysAudioThread();
]=]
    [=[  if (_active && !_processing && data.numSamples == 0 && _processAdapter)
  {
    ClapWrapper::detail::shared::SpinLockGuard spinLock(_processOrFlushLock);
    auto thisFn = _plugin->AlwaysAudioThread();
    this->_processAdapter->process(data);
    return kResultOk;
  }
  if (!_active || !_processing)
  {
    silenceOutputBuffers(data);
    return kNotInitialized;
  }

  ClapWrapper::detail::shared::SpinLockGuard spinLock(_processOrFlushLock);

  auto thisFn = _plugin->AlwaysAudioThread();
]=]
    "the VST3 process entry")

# 12. After a state load the host's next preset selector value is where its selector stands, not a preset to load
#     (the adapter's guard against reloading a preset over a restored project). The guard now lasts the first two
#     seconds of audio the host processes after the load, at any block size and sample rate (the host may set the
#     rate after the load): a host that sends the selector only when the user picks no longer loses the first pick
#     after a project opens.
slink_patch(processor "    _presetLoadRequest.store(kAdoptNextPresetValue);"
    "    _selectorMovedTo.store(-1);\n    _adoptNanosLeft.store(2000000000);\n    _presetLoadRequest.store(kAdoptNextPresetValue);"
    "the VST3 preset adoption")
slink_patch(processor "  _plugin->setSampleRate(newSetup.sampleRate);"
    "  _plugin->setSampleRate(newSetup.sampleRate);\n  _adoptRate.store(newSetup.sampleRate);" "the VST3 preset adoption")
slink_patch(processor [=[    if (current == kAdoptNextPresetValue)
    {]=]
    [=[    if (current == kAdoptNextPresetValue && _adoptNanosLeft.load() > 0)
    {]=]
    "the VST3 preset adoption")
# The window is counted after each block, so the block that uses it up still adopts and a block of any length
# adopts when the window was open at its start. It is left armed when it closes: the next value, finding it closed,
# is an ordinary pick and replaces it.
slink_patch(processor [=[  this->_processAdapter->process(data);
  return kResultOk;
}]=]
    [=[  this->_processAdapter->process(data);
  if (data.numSamples > 0 && _presetLoadRequest.load(std::memory_order_relaxed) == kAdoptNextPresetValue &&
      _adoptNanosLeft.load(std::memory_order_relaxed) > 0)
  {
    const double rate = _adoptRate.load(std::memory_order_relaxed);
    if (rate > 0.0)
      _adoptNanosLeft.fetch_sub(static_cast<int64_t>(data.numSamples * 1.0e9 / rate));
  }
  return kResultOk;
}]=]
    "the VST3 preset adoption")

# 18. A preset picked on the plug-in's own panel moves the host's selector, and the host takes some blocks to follow.
#     A host that sends the selector in every block meanwhile still sends the programs it showed before, the panel's
#     earlier picks among them: none is a new pick, and none is loaded over the panel's. Values other than the one
#     moved to are passed over until the host sends that one, or for a second. A host value that is the preset in
#     effect withdraws an older request still waiting to load.
slink_patch(processor [=[  param.setNormalized(normalized);
  if (componentHandler)]=]
    [=[  // Only arm the settle wait when the selector actually moves for a plug-in-originated pick.
  if (_hostPick.exchange(-1) != static_cast<int64_t>(index))
  {
    _selectorSettleUntil.store(os::getTickInMS() + 1000);
    _selectorMovedTo.store(static_cast<int64_t>(index));
  }
  param.setNormalized(normalized);
  if (componentHandler)]=]
    "the VST3 preset selector")
slink_patch(processor [=[  const auto requested = static_cast<int64_t>(presetIndex);
  auto current = _presetLoadRequest.load();]=]
    [=[  const auto requested = static_cast<int64_t>(presetIndex);
  if (auto moved = _selectorMovedTo.load(); moved >= 0)
  {
    if (requested != moved && os::getTickInMS() < _selectorSettleUntil.load()) return;
    _selectorMovedTo.compare_exchange_strong(moved, -1);
  }
  auto current = _presetLoadRequest.load();]=]
    "the VST3 preset selector")
slink_patch(processor [=[        if (_presetIndex->presetAt(index, entry))
        {
          _plugin->loadPresetFromLocation(entry.locationKind,
                                          entry.location.empty() ? nullptr : entry.location.c_str(),
                                          entry.loadKey.empty() ? nullptr : entry.loadKey.c_str());
        }]=]
    [=[        if (_presetIndex->presetAt(index, entry))
        {
          _hostPick.store(static_cast<int64_t>(index));
          _plugin->loadPresetFromLocation(entry.locationKind,
                                          entry.location.empty() ? nullptr : entry.location.c_str(),
                                          entry.loadKey.empty() ? nullptr : entry.loadKey.c_str());
          _hostPick.store(-1);
        }]=]
    "the VST3 preset selector")
slink_patch(processor [=[    if (requested == _presetIndexInEffect.load(std::memory_order_relaxed))
    {
      return;
    }]=]
    [=[    if (requested == _presetIndexInEffect.load(std::memory_order_relaxed))
    {
      // The host's latest value is the preset in effect: an older request it sent is withdrawn.
      if (current >= 0 && !_presetLoadRequest.compare_exchange_weak(current, kNoPresetRequest)) continue;
      return;
    }]=]
    "the VST3 preset selector")

# 13. A second createView while the first view lives returns that view with a reference for the caller, as COM
#     requires; the adapter handed it over without one, so the host's two releases freed it under the first.
slink_patch(processor [=[    clearContextMenu();
    if (_wrappedview == nullptr)
    {]=]
    [=[    if (_wrappedview != nullptr)
    {
      _wrappedview->addRef();
      return _wrappedview;
    }
    clearContextMenu();
    if (_wrappedview == nullptr)
    {]=]
    "the VST3 view creation")

# 17. A MIDI controller's channel is checked: a host asking about a channel past 16 is told there is no mapping,
#     rather than reading past the table.
slink_patch(processor "  if (busIndex == 0)  // && channel == 0) // && midiControllerNumber == Vst::kCtrlVolume)"
    "  if (busIndex == 0 && channel >= 0 && channel < _numMidiChannels && channel < 16)"
    "the VST3 MIDI controller lookup")

# 14. A host that attaches the editor without asking its size first gets the panel at its own size, not the
#     smallest (the adapter sized it from an empty rectangle), and the view's rectangle no longer grows by a pixel.
slink_patch(view [=[    uint32_t w = _rect.getWidth();
    uint32_t h = _rect.getHeight();
    if (_extgui->adjust_size(_plugin, &w, &h))
    {
      _rect.right = _rect.left + w + 1;
      _rect.bottom = _rect.top + h + 1;
    }]=]
    [=[    uint32_t w = _rect.getWidth();
    uint32_t h = _rect.getHeight();
    if ((w == 0 || h == 0) && !_extgui->get_size(_plugin, &w, &h)) w = h = 0;
    if (_extgui->adjust_size(_plugin, &w, &h))
    {
      _rect.right = _rect.left + w;
      _rect.bottom = _rect.top + h;
    }]=]
    "the VST3 view attachment")

# 15. The pitch-bend controller rests at the centre, so a host that resets controllers to their defaults leaves
#     the pitch alone rather than bending it a whole range down.
set(parameter_src "${adapter_src}/detail/vst3/parameter.cpp")
file(READ "${parameter_src}" parameter)
slink_patch(parameter [=[    v.stepCount = 16383;]=]
    [=[    v.stepCount = 16383;
    v.defaultNormalizedValue = 8192.0 / 16383.0;]=]
    "the VST3 pitch-bend default")

# 16. Program numbers follow the order Slink lists its factory presets, which only ever grows at the end: a host
#     stores a program by number, and a new preset no longer renumbers the ones after it in key order. Default is
#     program 1, so a fresh instance's program list names what it plays.
set(presets_src "${adapter_src}/detail/clap/preset_discovery.cpp")
file(READ "${presets_src}" presets)
slink_patch(presets [=[                       return std::tie(a.locationKind, a.location, a.loadKey) <
                              std::tie(b.locationKind, b.location, b.loadKey);]=]
    [=[                       return std::tie(a.locationKind, a.location) <
                              std::tie(b.locationKind, b.location);]=]
    "the preset numbering")

# The members those patches use. Both files that see the class's layout (the processor, and the entry that constructs
# it) are compiled from copies beside this header, so they include it rather than the original.
set(class_src "${adapter_src}/wrapasvst3.h")
file(READ "${class_src}" class)

# A long knob drag can fill the audio-to-controller queue before the host's UI
# thread runs. Return its capacity to Slink's gesture retry path. Commit the
# adapter's gesture bookkeeping only after the controller event has a slot.
slink_patch(class "  static FUnknown *createInstance(void *context);"
    [=[  static FUnknown *createInstance(void *context);
  bool tryQueueEdit(const queueEvent &edit) { return _queueToUI.tryPush(edit); }]=]
    "the VST3 controller edit queue")
slink_patch(events [=[        if (std::find(_gesturedParameters->begin(), _gesturedParameters->end(), param_id) !=
            _gesturedParameters->end())
        {
          if (_automation) _automation->onPerformEdit(ev);
        }]=]
    [=[        const bool toController = _automation &&
            std::find(_gesturedParameters->begin(), _gesturedParameters->end(), param_id) != _gesturedParameters->end();
        if (toController && !static_cast<ClapAsVst3 *>(_automation)->tryQueueEdit(valueEvent(ev)))
          return false;]=] "VST3 knob automation")
# Panel edits also reach the component handler. A button release or generated
# value has only the processor's output parameter list, which can refuse a point.
slink_patch(events [=[            list->addPoint(ev->header.time, param->asVst3Value(ev->value), index2);
          }
        }
      }]=]
    [=[            if (list->addPoint(ev->header.time, param->asVst3Value(ev->value), index2) == kResultOk)
              return true;
          }
        }
        return toController;
      }]=] "VST3 parameter report delivery")
slink_patch(events [=[        _gesturedParameters->push_back(param->getInfo().id);
        if (_automation) _automation->onBeginEdit(param->getInfo().id);]=]
    [=[        const auto id = param->getInfo().id;
        if (_automation && !static_cast<ClapAsVst3 *>(_automation)->tryQueueEdit(beginEvent(id)))
          return false;
        _gesturedParameters->push_back(id);]=] "the VST3 gesture start")
slink_patch(events [=[        auto n =
            std::remove(_gesturedParameters->begin(), _gesturedParameters->end(), param->getInfo().id);
        if (n != _gesturedParameters->end())
        {
          _gesturedParameters->erase(n, _gesturedParameters->end());
          if (_automation) _automation->onEndEdit(param->getInfo().id);
        }]=]
    [=[        const auto id = param->getInfo().id;
        auto first = std::find(_gesturedParameters->begin(), _gesturedParameters->end(), id);
        if (first != _gesturedParameters->end())
        {
          if (_automation && !static_cast<ClapAsVst3 *>(_automation)->tryQueueEdit(endEvent(id)))
            return false;
          _gesturedParameters->erase(std::remove(first, _gesturedParameters->end(), id), _gesturedParameters->end());
        }]=] "the VST3 gesture end")
slink_patch(class "  std::atomic<int64_t> _presetIndexInEffect{-1};"
    [=[  std::atomic<int64_t> _presetIndexInEffect{-1};

  // Slink: when the host's last block came, and whether blocks have stopped coming; the audio after a state load
  // in which the selector is adopted (in nanoseconds of audio) and the rate it is counted at; the preset the host
  // asked for last; the selector index the plug-in's own pick moved to, and until when other values are not a pick.
  std::atomic<uint64_t> _lastProcessMs{0};
  bool blocksStopped() const { return os::getTickInMS() >= _lastProcessMs.load() + 100; }
  std::atomic<int64_t> _adoptNanosLeft{0};
  std::atomic<double> _adoptRate{48000.0};
  std::atomic<int64_t> _hostPick{-1};
  std::atomic<int64_t> _selectorMovedTo{-1};
  std::atomic<uint64_t> _selectorSettleUntil{0};

  // Slink: the edits a deactivation ended while the queue to the controller was full, and how many queued events the
  // idle tick hands on before them. Both are used under _mainThreadLock only.
  template <typename T, uint32_t Q>
  static constexpr uint32_t queueSlots(const ClapWrapper::detail::shared::fixedqueue<T, Q> &) { return Q - 1; }
  std::vector<clap_id> _endsAfterQueued;
  uint32_t _queuedBeforeEnds = 0;]=]
    "the VST3 wrapper's members")
set(entry_src "${adapter_src}/wrapasvst3_entry.cpp")
file(READ "${entry_src}" entry)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/wrapasvst3.h" CONTENT "${class}" @ONLY)
set(adapted_entry "${CMAKE_CURRENT_BINARY_DIR}/slink_vst3_entry.cpp")
file(CONFIGURE OUTPUT "${adapted_entry}" CONTENT "${entry}" @ONLY)

# Keep quoted includes relative to the original translation unit. Adding its directory to the compiler's search
# path would shadow the Windows <process.h>.
string(REPLACE "#include \"" "#include \"detail/vst3/" events "${events}")
# Both process and idle flush pass their owning ClapAsVst3 as the automation receiver.
string(PREPEND events "#include \"wrapasvst3.h\"\n")
string(REPLACE "#include \"" "#include \"detail/vst3/" view "${view}")
string(REPLACE "#include \"" "#include \"detail/vst3/" parameter "${parameter}")
set(adapted_events "${CMAKE_CURRENT_BINARY_DIR}/slink_vst3_events.cpp")
set(adapted_view "${CMAKE_CURRENT_BINARY_DIR}/slink_vst3_view.cpp")
set(adapted_processor "${CMAKE_CURRENT_BINARY_DIR}/slink_vst3_processor.cpp")
set(adapted_parameter "${CMAKE_CURRENT_BINARY_DIR}/slink_vst3_parameter.cpp")
set(adapted_presets "${CMAKE_CURRENT_BINARY_DIR}/slink_preset_discovery.cpp")
file(CONFIGURE OUTPUT "${adapted_events}" CONTENT "${events}" @ONLY)
file(CONFIGURE OUTPUT "${adapted_view}" CONTENT "${view}" @ONLY)
file(CONFIGURE OUTPUT "${adapted_processor}" CONTENT "#include <algorithm>\n${processor}" @ONLY)
file(CONFIGURE OUTPUT "${adapted_parameter}" CONTENT "${parameter}" @ONLY)
file(CONFIGURE OUTPUT "${adapted_presets}" CONTENT "${presets}" @ONLY)
get_target_property(adapter_sources ${adapter_target} SOURCES)
list(REMOVE_ITEM adapter_sources "${events_src}" "${view_src}" "${processor_src}" "${parameter_src}" "${entry_src}")
set_property(TARGET ${adapter_target} PROPERTY SOURCES ${adapter_sources} "${adapted_events}" "${adapted_view}"
    "${adapted_processor}" "${adapted_parameter}" "${adapted_entry}")
target_include_directories(${adapter_target} PRIVATE "${adapter_src}")
get_target_property(shared_sources clap-wrapper-shared-detail SOURCES)
list(FIND shared_sources "${presets_src}" presets_at)
if(presets_at EQUAL -1)
    # clap-wrapper lists it relative to its own folder
    list(FIND shared_sources "src/detail/clap/preset_discovery.cpp" presets_at)
endif()
if(presets_at EQUAL -1)
    message(FATAL_ERROR "Review where clap-wrapper compiles preset_discovery.cpp")
endif()
list(REMOVE_AT shared_sources ${presets_at})
set_property(TARGET clap-wrapper-shared-detail PROPERTY SOURCES ${shared_sources} "${adapted_presets}")

# SetWindowLongW takes a 32-bit value. On a 64-bit Windows load the window procedure does not fit, and the
# 20 ms timer then jumps to the truncated address. CreateWindowExW already installed the full pointer.
if(WIN32)
set(windows_src "${adapter_src}/detail/os/windows.cpp")
file(READ "${windows_src}" windows_cpp)
slink_patch(windows_cpp
    "  _msgWin = CreateWindowExW(0, className.c_str(), NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0);\n  SetWindowLongW(_msgWin, GWLP_WNDPROC, (LONG_PTR)&Wndproc);"
    "  _msgWin = CreateWindowExW(0, className.c_str(), NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, 0, ghInst, 0);\n  SetWindowLongPtrW(_msgWin, GWLP_WNDPROC, (LONG_PTR)&Wndproc);"
    "the Windows message-window procedure")
string(REPLACE "#include \"osutil.h\"" "#include \"detail/os/osutil.h\"" windows_cpp "${windows_cpp}")
string(REPLACE "#include \"fs.h\"" "#include \"detail/os/fs.h\"" windows_cpp "${windows_cpp}")
string(REPLACE "#include \"osutil_windows.h\"" "#include \"detail/os/osutil_windows.h\"" windows_cpp "${windows_cpp}")
set(adapted_windows "${CMAKE_CURRENT_BINARY_DIR}/slink_vst3_windows.cpp")
file(CONFIGURE OUTPUT "${adapted_windows}" CONTENT "${windows_cpp}" @ONLY)
get_target_property(adapter_sources ${adapter_target} SOURCES)
list(FIND adapter_sources "${windows_src}" windows_at)
if(windows_at EQUAL -1)
    message(FATAL_ERROR "Review where clap-wrapper compiles windows.cpp")
endif()
list(REMOVE_AT adapter_sources ${windows_at})
set_property(TARGET ${adapter_target} PROPERTY SOURCES ${adapter_sources} "${adapted_windows}")
endif()

# The test: the VST3 against the CLAP, sample for sample at many block sizes, and both editors under a host's events.
add_executable(vst3_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/vst3_test.cpp" "${VST3_SDK_ROOT}/pluginterfaces/base/funknown.cpp")
# It aims its clicks with the panel's own layout and drives the CLAP's panel through the shell's debug interface.
target_include_directories(vst3_test PRIVATE "${VST3_SDK_ROOT}" "${CLAP_INCLUDE_DIR}" "${DESKTOP_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(APPLE)
    target_sources(vst3_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/vst3_view_macos.mm")
    target_link_libraries(vst3_test PRIVATE "-framework CoreFoundation" "-framework Cocoa")
elseif(MINGW)
    target_link_options(vst3_test PRIVATE -static -static-libgcc -static-libstdc++)
endif()
