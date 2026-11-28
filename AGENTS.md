# Notes for coding agents

**hdslave Slink** is a 303-style bass synth played by a port of the TB-3PO random acid sequencer: a CLAP instrument for hdslaveOS on MPC Sample, freesp16 on SP-16, macOS and Windows, and a VST3 instrument for macOS and Windows. The MPC and SP-16 targets share the root engine. The desktop build lives in `mac-clap/`. Its CLAP id is `com.hdslave.tb-mpc-3-p-0`, and it builds to `build/Slink.clap`.

## Read the workspace guide first

On the author's machine, this repository sits in one folder beside the other hdslave projects. That folder's `../AGENTS.md` and `../Workflow/` hold the shared workflow:
- building in the Linux VM;
- what hdslaveOS does to plug-ins;
- screen pages;
- reviews;
- publishing, the hub repository and staging for the SD card.

Read `../AGENTS.md`, then `../Workflow/plugins.md` and `../Workflow/host-facts.md`, before you change anything. The rules below hold either way.

## Build and test

- `./build.sh` builds the plug-in in a Linux arm64 container (image `melodee-builder`, Colima VM `melodee`). It runs `make all test`: the host tests in `tests/host.cpp` and the sound's fingerprint. Pass make targets to run others (`./build.sh scales` regenerates `src/scales.h` with `tools/gen_scales.py`).
- The freesp16 toolchain’s `make sp16-test` target exercises the ARMv7 SP-16 build under QEMU. See the README for the target and panel controls.
- `./build.sh sanitize` runs the tests and the fingerprint's scenarios under AddressSanitizer and UBSan.
- `tools/bench.sh` counts the instructions of a 128-frame block with callgrind. A block is about 4.8 M cycles on one of the MPC's Cortex-A55 cores.
- Check the build's own exit code: `./build.sh | grep …` hides a failure.

## Rules

- **Fixed for saved projects.** Parameter ids, preset keys and choice orders never change once released, because saved projects and presets refer to them.
  - Add new ones at the end.
  - Ranges stay as they are too: the host stores bindings normalized to the range.
- **The sound is held to the bit** by `tests/fingerprint.txt`.
  - A refactor or speed-up must leave every hash unchanged. With `-ffp-contract=fast`, even reshaping a loop can change the last bit, so check after every edit.
  - Only a change meant to change the sound runs `make fingerprint-update`, and its commit says which hashes moved and why.
- **Real-time and determinism.** The output is the same at every block size. No allocation, locks or file I/O on the audio thread.
- **Notes** must survive how hdslaveOS sends them:
  - every MIDI event of a block arrives at frame 0;
  - a re-pressed key arrives as on, on, off;
  - CC 120 and 123 arrive at 0 on every channel when the host silences.
- **Commits** are made as `hdslave <111106843+hdslave@users.noreply.github.com>`, with Conventional Commits. Never push, publish or stage for the card without the owner's word.
- **Other agents' work.** Others may be working here. Check `git status` and `git worktree list`, and never edit, commit or reset files you did not change.
- **Names and art.** No trademarked names in the plug-in's names, presets, UI text or art. Art is original; fonts are OFL, with their licences in `licenses/`.
- **Read the README** before you change the sound. It lists the sources, the inferred values and the deliberate deviations. Keep it current: version, costs, and "not yet run on the MPC" until it has been.

## This plug-in

- **The desktop VST3.** `mac-clap/` builds it with `-DSLINK_BUILD_VST3=ON` (`mac-clap/build-vst3-macos.sh` builds, signs and checks it). It links the desktop CLAP's instrument and editor into clap-wrapper 0.18.0 and the VST 3 SDK 3.8.0, pinned in `mac-clap/cmake/SlinkVST3.cmake`.
  - Fixed for saved projects: the class id `F5FB73B2A7C154008D946DD1F0FFE249` (derived from the CLAP id), the parameter ids (the CLAP's), and the program numbers, which follow the factory presets' order in `presets.h`. Add factory presets at the end only.
  - The state is the CLAP's, byte for byte, so a project moves between the formats.
  - Several adapter files are compiled from patched copies. Each patch states what it fixes and fails the configure if its text is missing: review every one when clap-wrapper is updated.
  - `mac-clap/tests/vst3_test.cpp` holds the VST3 to the CLAP sample for sample at six block sizes and drives both editors. It must pass on both architectures. The shell's VST3-only behaviour is under `kVst3` in `desktop/desktop_wrapper.cpp`.

- **The applet reference.** `tests/reference.cpp` ticks the original applet's `Controller()` (`tests/applet.h`, copied from `tools/oc-source/`) against the plug-in's engine. Rerun it after any change to `src/tb3po.h` or `src/engine.h`: it must report 0 failed.
- **Firmware quirks kept on purpose.** Upward slides don't move, the quantizer's extra octave drop, octave bits drift, and the first step after a reset is index 1. Don't "fix" them without asking. The README lists them, and the deliberate deviations too.
- **The pads.** In Mode: TB-3PO, notes 36 .. 36 + max (16, Steps) - 1 (pads A01 - A16 at hdslaveOS's defaults) each play their step once (`Engine::note`, `playPad`) without moving the play head, seed or transposition; other notes transpose; Mode: Notes is the chromatic keyboard. `testStepPads` in `tests/host.cpp` holds it.
- **The page.** It is designed on branch `screen`, which owns `src/screen.h`, `src/ui/`, `assets/`, `tools/ui_preview/` and `docs/screen.md`. The glue in `src/tbmpc.cpp`, the DSP, `tests/` and `Makefile` belong to `main`'s engine work.
- `src/ui/page.h` began as a copy of Anvil's and has since diverged (114 changed lines when last diffed): they are not in sync, and neither is a copy of the other now.

## Release packaging

Every release ZIP includes the full repository `LICENSE.txt` beside the third-party notices, outside signed plug-in bundles. Preserve both when packaging the plug-in for another project.
