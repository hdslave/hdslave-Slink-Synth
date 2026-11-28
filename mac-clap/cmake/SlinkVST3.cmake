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

# 11. Parameter flushes the host never processes. A host may leave processing on but stop calling process (a
#     suspended track): the flush the editor asked for then waits for no block. Each idle tick that finds no block
#     since the last one flushes on the main thread instead. And a zero-sample process call while not processing,
#     the SDK's way of handing over parameter changes then, is a flush rather than refused.
slink_patch(processor [=[    _requestedFlush = false;
    if (!_processing || !_processEverCalled)
    {]=]
    [=[    if (!_processing || !_processEverCalled.exchange(false))
    {
      _requestedFlush = false;]=]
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

  // The window after a state load in which the host's preset selector is adopted, counted in processed audio.
  for (auto armed = _presetLoadRequest.load(); armed <= kAdoptNextPresetValue;)
  {
    const int64_t next = std::min<int64_t>(kNoPresetRequest, armed + std::max<int64_t>(1, data.numSamples / 128));
    if (_presetLoadRequest.compare_exchange_weak(armed, next)) break;
  }
]=]
    "the VST3 process entry")

# 12. After a state load the host's next preset selector value is where its selector stands, not a preset to load
#     (the adapter's guard against reloading a preset over a restored project). The guard now lasts the first two
#     seconds of audio after the load (750 blocks of 128 samples): a host that sends the selector only when the user
#     picks no longer loses the first pick after a project opens.
slink_patch(processor "    _presetLoadRequest.store(kAdoptNextPresetValue);"
    "    _presetLoadRequest.store(kAdoptNextPresetValue - 750);" "the VST3 preset adoption")
slink_patch(processor [=[    if (current == kAdoptNextPresetValue)
    {]=]
    [=[    if (current <= kAdoptNextPresetValue)
    {]=]
    "the VST3 preset adoption")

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

# Keep quoted includes relative to the original translation unit. Adding its directory to the compiler's search
# path would shadow the Windows <process.h>.
string(REPLACE "#include \"" "#include \"detail/vst3/" events "${events}")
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
list(REMOVE_ITEM adapter_sources "${events_src}" "${view_src}" "${processor_src}" "${parameter_src}")
set_property(TARGET ${adapter_target} PROPERTY SOURCES ${adapter_sources} "${adapted_events}" "${adapted_view}"
    "${adapted_processor}" "${adapted_parameter}")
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
