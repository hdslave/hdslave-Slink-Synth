cmake_minimum_required(VERSION 3.20)
project(slink_mac_clap LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CLAP_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/../third_party/clap/include")
set(DESKTOP_DIR "${CMAKE_SOURCE_DIR}/desktop")
set(TARGET_NAME "Slink")
set(SLUG "slink")

# Compile inner plugin DSP/screen with clap_entry renamed to hdslave_inner_clap_entry
add_library(${SLUG}_inner OBJECT
    "${CMAKE_SOURCE_DIR}/src/slink.cpp"
)
target_compile_definitions(${SLUG}_inner PRIVATE clap_entry=hdslave_inner_clap_entry SLINK_DESKTOP=1 CLAP_EXPORT=)
target_include_directories(${SLUG}_inner PRIVATE
    "${CLAP_INCLUDE_DIR}"
    "${CMAKE_SOURCE_DIR}/src"
    "${DESKTOP_DIR}"
)
set_target_properties(${SLUG}_inner PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MINGW)
    target_compile_definitions(${SLUG}_inner PRIVATE _USE_MATH_DEFINES)
endif()

if(MSVC)
    target_include_directories(${SLUG}_inner PRIVATE "${DESKTOP_DIR}/win32/compat")
    target_compile_options(${SLUG}_inner PRIVATE /O2 /EHsc /W2 /FI"${DESKTOP_DIR}/win32/compat/msvc_compat.h" /wd4244 /wd4267 /wd4305 /wd4996)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${SLUG}_inner PRIVATE -Wno-c++11-narrowing -Wno-deprecated-declarations -Wno-unused-command-line-argument)
    endif()
else()
    target_compile_options(${SLUG}_inner PRIVATE -O3 -ffp-contract=fast -fno-math-errno -fno-trapping-math -fvisibility=hidden)
    if(MINGW)
        target_compile_options(${SLUG}_inner PRIVATE -g0)
    endif()
endif()

# Native desktop editor
set(SHELL_SRCS
    "${DESKTOP_DIR}/desktop_wrapper.cpp"
    "${DESKTOP_DIR}/panel_ui.cpp"
    "${DESKTOP_DIR}/console_paint.cpp"
    "${DESKTOP_DIR}/header_plate.cpp"
    "${DESKTOP_DIR}/footer_storm.cpp"
)
set(THORN_BANK "${CMAKE_SOURCE_DIR}/assets/native-panel/panel.bank")
set(THORN_WORDMARK "${CMAKE_SOURCE_DIR}/assets/thorn-wordmark.bgra")
set(FOOTER_BANK "${CMAKE_SOURCE_DIR}/assets/footer-storm.bank")
set(PITCH_BANK "${CMAKE_SOURCE_DIR}/assets/desktop-pitch.bank")
file(SIZE "${PITCH_BANK}" PITCH_BYTES)
set(HEADER_BANK "${CMAKE_SOURCE_DIR}/assets/desktop-header.bank")
set(SMILEY_BANK "${CMAKE_SOURCE_DIR}/assets/desktop-smiley.bank")
file(SIZE "${SMILEY_BANK}" SMILEY_BYTES)
set(TYPE_BANK "${CMAKE_SOURCE_DIR}/assets/desktop-type.alpha")
file(SIZE "${HEADER_BANK}" HEADER_BYTES)
file(SIZE "${TYPE_BANK}" TYPE_BYTES)
if(NOT TYPE_BYTES EQUAL 2872800)
    message(FATAL_ERROR "Unexpected desktop type atlas size")
endif()
file(SIZE "${FOOTER_BANK}" FOOTER_BANK_SIZE)
file(SIZE "${THORN_WORDMARK}" WORDMARK_BYTES)
if(NOT WORDMARK_BYTES EQUAL 293760)
    message(FATAL_ERROR "Expected the 680 x 108 BGRA Slink wordmark")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PITCH_BANK}" "${SMILEY_BANK}" "${HEADER_BANK}" "${TYPE_BANK}" "${THORN_WORDMARK}" "${FOOTER_BANK}")
if(APPLE)
    enable_language(ASM)
    set(BANK_SRC "${CMAKE_BINARY_DIR}/thorn_bank.S")
    configure_file("${DESKTOP_DIR}/thorn_bank.S.in" "${BANK_SRC}" @ONLY)
    list(APPEND SHELL_SRCS "${DESKTOP_DIR}/gui_macos.mm")
elseif(WIN32)
    enable_language(RC)
    set(BANK_SRC "${CMAKE_BINARY_DIR}/thorn_bank.rc")
    configure_file("${DESKTOP_DIR}/thorn_bank.rc.in" "${BANK_SRC}" @ONLY)
    file(SIZE "${THORN_BANK}" THORN_BANK_SIZE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${THORN_BANK}")
    list(APPEND SHELL_SRCS "${DESKTOP_DIR}/gui_win32.cpp" "${DESKTOP_DIR}/thorn_resource.cpp")
endif()
set_source_files_properties("${BANK_SRC}" PROPERTIES OBJECT_DEPENDS "${PITCH_BANK};${SMILEY_BANK};${HEADER_BANK};${TYPE_BANK};${THORN_BANK};${THORN_WORDMARK};${FOOTER_BANK}")
list(APPEND SHELL_SRCS "${BANK_SRC}")

# The bundle, the CLAP descriptor and the VST3 class advertise the same desktop version.
set(VERSION_HEADER "${CMAKE_SOURCE_DIR}/src/params.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${VERSION_HEADER}")
file(STRINGS "${VERSION_HEADER}" VERSION_LINE REGEX "^#define SLINK_VERSION")
string(REGEX MATCH "[0-9]+[.][0-9]+[.][0-9]+" DESKTOP_VERSION "${VERSION_LINE}")

# One instrument and editor in a plug-in module. Hosts may load the CLAP and the VST3 in one process, so each
# format registers its own native view class.
function(add_slink_editor target suffix)
    add_library(${target} MODULE
        $<TARGET_OBJECTS:${SLUG}_inner>
        ${SHELL_SRCS}
    )
    target_compile_definitions(${target} PRIVATE SLINK_SMILEY_BYTES=${SMILEY_BYTES} SLINK_PITCH_BYTES=${PITCH_BYTES} SLINK_HEADER_BYTES=${HEADER_BYTES} SLINK_TYPE_BYTES=${TYPE_BYTES} SLINK_FOOTER_BANK_SIZE=${FOOTER_BANK_SIZE})
    target_include_directories(${target} PRIVATE
        "${CLAP_INCLUDE_DIR}"
        "${DESKTOP_DIR}"
    )
    if(APPLE)
        target_compile_definitions(${target} PRIVATE
            HDSLAVE_OBJC_VIEW_CLASS=HdslavePanelView_${SLUG}${suffix}
        )
        target_compile_options(${target} PRIVATE -O3 -fvisibility=hidden)
        target_link_libraries(${target} PRIVATE
            "-framework Cocoa"
            "-framework CoreGraphics"
            "-framework QuartzCore"
        )
    elseif(WIN32)
        target_compile_definitions(${target} PRIVATE
            HDSLAVE_WIN32_CLASS_NAME=L"HdslaveDesktopClapView_${SLUG}${suffix}"
            SLINK_THORN_BANK_SIZE=${THORN_BANK_SIZE}
            UNICODE
            _UNICODE
        )
        if(MSVC)
            target_include_directories(${target} PRIVATE "${DESKTOP_DIR}/win32/compat")
            target_compile_options(${target} PRIVATE /O2 /EHsc /W3 /wd4244 /wd4996)
        else()
            target_compile_options(${target} PRIVATE -O3 -g0)
        endif()
        target_link_libraries(${target} PRIVATE user32 gdi32)
    endif()
    if(MINGW)
        # Match the dependency-free CLAP distribution of the MSVC build. Drop the debug sections:
        # a Release DLL was shipping about 13 MB of them.
        target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++ -Wl,--strip-debug)
    endif()
endfunction()

add_slink_editor(${TARGET_NAME} "")

if(APPLE)
    set(BUNDLE_NAME "${TARGET_NAME}")
    set(BUNDLE_SLUG "tb_mpc_3p0") # the bundle identifier of every release: never change it
    set(PLIST_OUT "${CMAKE_BINARY_DIR}/plists/${TARGET_NAME}-Info.plist")
    configure_file("${DESKTOP_DIR}/macos/Info.plist.in" "${PLIST_OUT}" @ONLY)

    set_target_properties(${TARGET_NAME} PROPERTIES
        BUNDLE TRUE
        BUNDLE_EXTENSION "clap"
        MACOSX_BUNDLE_INFO_PLIST "${PLIST_OUT}"
        PREFIX ""
        OUTPUT_NAME "${TARGET_NAME}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/clap"
    )
elseif(WIN32)
    target_sources(${TARGET_NAME} PRIVATE "${DESKTOP_DIR}/win32/clap.def")
    set_target_properties(${TARGET_NAME} PROPERTIES
        PREFIX ""
        SUFFIX ".clap"
        OUTPUT_NAME "${TARGET_NAME}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/clap"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/clap"
    )
endif()

option(SLINK_BUILD_VST3 "Build the self-contained VST3 instrument" OFF)
if(SLINK_BUILD_VST3)
    include(cmake/SlinkVST3.cmake)
endif()

add_executable(host_test "${CMAKE_SOURCE_DIR}/tests/host_test.cpp")
target_include_directories(host_test PRIVATE "${CLAP_INCLUDE_DIR}")
if(MSVC)
    target_include_directories(host_test PRIVATE "${DESKTOP_DIR}/win32/compat")
endif()
if(APPLE)
    target_sources(host_test PRIVATE tests/cocoa_window.mm)
    target_link_libraries(host_test PRIVATE dl "-framework Cocoa")
endif()

if(MINGW)
    target_link_options(host_test PRIVATE -static -static-libgcc -static-libstdc++)
endif()

if(APPLE)
    # The crest and the footer storm used to decode again for every pose. This fails if a pose is decoded twice.
    add_executable(film_cache_test
        "${CMAKE_SOURCE_DIR}/tests/film_cache.cpp"
        "${DESKTOP_DIR}/header_plate.cpp"
        "${DESKTOP_DIR}/footer_storm.cpp"
        "${BANK_SRC}"
    )
    target_include_directories(film_cache_test PRIVATE "${DESKTOP_DIR}" "${CMAKE_SOURCE_DIR}/src")
    target_compile_definitions(film_cache_test PRIVATE
        SLINK_PITCH_BYTES=${PITCH_BYTES} SLINK_HEADER_BYTES=${HEADER_BYTES}
        SLINK_SMILEY_BYTES=${SMILEY_BYTES}
        SLINK_FOOTER_BANK_SIZE=${FOOTER_BANK_SIZE}
    )
    target_compile_options(film_cache_test PRIVATE -O2)

    # Random songs against a plain model of the pattern: the instrument itself, edited the way the editor does it.
    add_executable(pattern_test
        "${CMAKE_SOURCE_DIR}/tests/pattern_test.cpp"
        $<TARGET_OBJECTS:${SLUG}_inner>
        "${BANK_SRC}"
    )
    target_include_directories(pattern_test PRIVATE "${CLAP_INCLUDE_DIR}" "${DESKTOP_DIR}")
    target_compile_options(pattern_test PRIVATE -O2)
endif()
