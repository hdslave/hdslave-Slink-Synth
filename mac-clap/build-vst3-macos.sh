#!/usr/bin/env bash
# Builds the universal macOS VST3 and CLAP, signs both ad hoc, and checks them:
# - the VST3 exports its three entry points and nothing else;
# - the VST3 plays, reports, saves and loads as the CLAP does (vst3_test), on Apple Silicon and, where Rosetta is
#   installed, on Intel;
# - the CLAP passes its host, preset and editor tests (host_test), and its pattern songs (pattern_test);
# - Steinberg's validator passes in extensive mode, when VST3_VALIDATOR names one.
# SLINK_VST3_DEPS may name a folder holding checkouts of the pinned commits as adapter_clap, vst_sdk and
# clap_wrapper (see cmake/SlinkVST3.cmake), for a build without network access.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$ROOT/build/vst3-universal"
ARGS=(-DCMAKE_BUILD_TYPE=Release -DSLINK_BUILD_VST3=ON "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0)
if command -v ninja >/dev/null 2>&1; then
    ARGS+=(-G Ninja)
fi
if [ -n "${SLINK_VST3_DEPS:-}" ]; then
    ARGS+=(-DFETCHCONTENT_FULLY_DISCONNECTED=ON
        "-DFETCHCONTENT_SOURCE_DIR_SLINK_ADAPTER_CLAP=$SLINK_VST3_DEPS/adapter_clap"
        "-DFETCHCONTENT_SOURCE_DIR_SLINK_VST_SDK=$SLINK_VST3_DEPS/vst_sdk"
        "-DFETCHCONTENT_SOURCE_DIR_SLINK_CLAP_WRAPPER=$SLINK_VST3_DEPS/clap_wrapper")
fi

cmake -S "$ROOT" -B "$BUILD_DIR" "${ARGS[@]}"
cmake --build "$BUILD_DIR" --parallel

VST3="$BUILD_DIR/vst3/Slink.vst3"
CLAP="$BUILD_DIR/clap/Slink.clap"
codesign --force --sign - "$VST3"
codesign --force --sign - "$CLAP"

for arch in arm64 x86_64; do
    exports=$(nm -gU -arch "$arch" "$VST3/Contents/MacOS/Slink" | awk '{print $3}' | sort | tr '\n' ' ')
    if [ "$exports" != "_GetPluginFactory _bundleEntry _bundleExit " ]; then
        echo "The $arch VST3 exports more than its entry points: $exports" >&2
        exit 1
    fi
done

"$BUILD_DIR/vst3_test" "$CLAP" "$VST3"
"$BUILD_DIR/host_test" "$CLAP"
"$BUILD_DIR/film_cache_test"
"$BUILD_DIR/pattern_test"
if arch -x86_64 /usr/bin/true 2>/dev/null; then
    arch -x86_64 "$BUILD_DIR/vst3_test" "$CLAP" "$VST3"
    arch -x86_64 "$BUILD_DIR/host_test" "$CLAP"
    arch -x86_64 "$BUILD_DIR/film_cache_test"
    arch -x86_64 "$BUILD_DIR/pattern_test"
else
    echo "Rosetta is not installed: the Intel slices were built but not run."
fi
if [ -n "${VST3_VALIDATOR:-}" ]; then
    "$VST3_VALIDATOR" -e "$VST3"
fi
echo "Built and checked $VST3 and $CLAP"
