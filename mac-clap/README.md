# hdslave Slink desktop CLAP and VST3 plug-in

This checkout builds desktop Slink 0.9.31 for macOS and Windows. Harmonic Minor and Melodic Minor Asc are available after the pentatonics. If the host restarts the plug-in during a long drag while it is too busy to keep up with the drag's edits, the VST3 still records the drag as automation, with each edit begun and ended once. Since 0.9.23, a double-click that picks a control for MIDI Learn no longer changes it, an arrow key pressed during a drag no longer reaches the host, a drag survives the host restarting the plug-in, and on Windows a double-click or a cancelled drag handles the mouse correctly. Since 0.9.22, two fingers on a touch screen can play two XY pads at once, and the Voice section no longer repeats the Perform filter pad. The existing plug-in identifiers and saved parameter ranges carry forward from 0.9.14. Loading a project during playback switches its synth settings and saved step edits together at the next audio block. Release the pointer and start a fresh drag to edit the recalled pattern.

Separate desktop build of **hdslave Slink**, as a CLAP and a VST3 instrument, for **FL Studio** (2024+) and any other CLAP or VST3 host on macOS (Apple Silicon / Intel) and Windows (x64). Both formats hold the same synth and editor and can be installed side by side.

![Slink playing a 16-step pattern on macOS, with the chrome crest, turning smiley and six control groups](assets/thorn-crown-desktop.png)

[Annotated desktop control guide](../docs/slink-desktop-control-map.webp)

[Watch 20 seconds with audio](assets/slink-desktop-playback.mp4?raw=1) · [See the turning chrome smiley at Retina resolution](assets/chrome-smiley.webp) · [View the 32-step pattern](assets/thorn-crown-desktop-32.png) · [View the silent playback GIF](assets/desktop-preview.gif) · [Watch the full-width storm at 60 fps](assets/footer-storm.mp4) · [Preview the footer as a GIF](assets/footer-detail.gif) · [View the Windows editor under CrossOver](assets/windows-preview.png)

The desktop editor uses the Thorn Crown faceplate. The chrome logo sits above the seed and barcode, the thorn camera fills the center, and the glass step counter shares its panel with a blue-violet transport key bearing a heart and a moving step contact. Click the smiley or its **Regen** caption to roll a fresh pattern seed, including in Locked mode. The chrome smiley turns through 33 poses rebuilt from the original 600-pixel painting. The desktop blends adjacent poses at display resolution. The crest is rendered from its mesh at 1328 × 360 inside its bezel. The glass counter and transport use four-times-resolution artwork, and the control labels use Barlow masks sized for the display. All 36 parameters in this checkout fit in one resizable window, down to 960 × 540.

The pitch ribbon and chrome note keys line up with the Gate, Accent and Slide rows. One cobalt column follows the current step. The active steps fill the score at every length, from a single step to all 32 in one row. Beside the editable key and scale, the original SP-16 whip shapes lead into new curls and staggered lightning forks. The chrome rim lines up with the scale key. Widening the window reveals more of the animation at the same proportions. The eight-second desktop loop uses 480 frames rendered at 2240 × 80.

| Section | Controls |
| --- | --- |
| Perform | Cutoff/resonance and envelope modulation/decay XY pads, individual controls, accent and volume |
| Voice | Waveform, tuning, drive, filter and peak spread |
| Glide | TB-3PO or 303 slide mode, 303 slide time, gate length and accent decay |
| LFO | Pitch and cutoff LFOs, each with five frameless waveform selectors, an XY pad, axis locks, depth and rate |
| Pattern | Seed mode, mutation, density, root, scale and transposition |
| Clock | Sequence or Notes mode, clock division, swing, reset interval, step count and octave |

- **Edit steps.** Click or scrub numbered headers to audition. Drag a pitch vertically or scroll over it to tune in semitones. Right-click anywhere in a step to select it and audition it while stopped. The pitch trace uses a fixed C0–C5 scale so other steps stay in place. Click a Gate, Accent or Slide cell to toggle it, or drag along its row to paint several steps. The first edit to a random pattern locks its displayed seed, and keeps a mutated pattern as it plays. Each seed remembers its own edits. A fresh seed starts with its generated notes. Returning to a seed restores its edits, including after reopening the project.
- **Select a bank.** Click a section heading to bring its two editable readouts above the score. Editing a control also focuses its bank. The full score and all six banks stay visible. Click the root or scale at the left of the footer to change it. With a longer pattern stopped, click the step counter to jump between steps 1 and 17.
- **Play and recall.** Click **Play** to preview while the DAW is stopped. **Stop** ends the preview. The DAW takes over on transport start and the button reads **Sync**. Shift-click requests DAW transport in hosts that support it. Drag the barcode to set the seed, click **Regen** for a fresh pattern, or click the seed number to recall a previously played seed.
- **Shape the sound.** In Perform, drag across the filter pad for cutoff and up for resonance. The second pad controls envelope modulation horizontally and decay vertically. Its ring follows the filter envelope, and the crosshair shows the exact setting. Click a waveform button beneath the pitch or cutoff LFO plot to select sine, triangle, square, rising ramp or falling ramp. The selected button lights up, and the plot shows its name and one beat of modulation. Depth and rate sit directly below the buttons. Drag across for rate and up for depth. Click **X** or **Y** beside the pad title to hold that axis while adjusting the other. Pitch depth reads in semitones and cutoff depth in octaves. Peak Spread is editable with Twin Peak. The 303 Time control is editable for 303 slides and for legato playing in Notes mode. Inactive controls show their stored values in grey.
- **Play two XY pads together.** Put one finger on each Perform pad to control cutoff/resonance and envelope modulation/decay together, or use one finger on each LFO. A finger stays assigned to the pad it touched until lift. LFO axis locks apply independently. On Windows the fingers come from any multi-touch display. On a Mac they come from a touch display or a Sidecar iPad, as direct touches, where the host app lets AppKit deliver them to the plug-in window. Neither has been tried on touch hardware yet.
- **Use desktop controls.** Drag or scroll any value. Hold Shift or enable **Fine** for smaller adjustments. Click a choice to open its menu, double-click to reset, or right-click for reset and MIDI mapping. Left and Right select a step while stopped. Up and Down adjust the last touched parameter, unless a drag or a held pad has it.
- **Control the artwork.** Click the crest to hold its camera, or Shift-click it to cut to the next angle. **Motion off** freezes the crest, smiley and storm while the counter and playhead follow the pattern.

During internal Play, browsing through Note Bass, Velvet Saw Alt or Wire Square Alt suspends the sequence and displays **PLAY MIDI**. A sequenced preset resumes the preview. Starting the DAW takes over playback.

The CLAP ID, parameter IDs, factory preset keys, MIDI note behavior, and desktop state envelope stay compatible with previous builds. Saved scale selections keep their tuning. Older projects load without manual step edits. A raw state from the DriftOS build can also carry the shared step-edit records.

**Desktop 0.9.31** · Mac [CLAP](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-macOS-universal-CLAP.zip) · [VST3](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-macOS-universal-VST3.zip) · Windows [CLAP](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-Windows-x64-CLAP.zip) · [VST3](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-Windows-x64-VST3.zip)

## hdslave plug-in license

You may use these plug-ins to make, perform, record and sell music, including paid client work, without royalties or credit to hdslave. You may share complete, unchanged official releases for free with their notices intact. Selling the software, including it in a paid product or subscription, or distributing a modified version requires prior written permission from hdslave. Third-party components keep their own licenses. [Full plug-in license](../LICENSE.txt).

## VST3

The VST3 is the same instrument and editor as the CLAP, built from the same code. It sounds the same to the sample at every buffer size, and a project saved with either format opens in the other with the same sound and settings.

- **Presets.** The host lists eight factory programs in order. Default, Acid Line, Root Pulse, Square Lead and Dub Steps play sequences. Note Bass, Velvet Saw Alt and Wire Square Alt use incoming MIDI notes. A new instance plays Default. Picking a preset on the panel moves the host's program display with it, and the pick holds while the display catches up. Reopening a project keeps the sound it was saved with, whatever program the host shows.
- **MIDI.** Notes arrive as notes. Pitch bend, the mod wheel and the channel-mode messages arrive through the host's MIDI controller mapping, on any channel. A controller or automation point and a note on the same sample arrive in that order, so automation drawn at a note's start applies to that note. See [MIDI](#midi).
- **Automation.** Every automation point arrives at its own sample. Panel edits are recorded as user edits. Values the synth sets itself, and values from a CC learned on the panel, reach the host as plain values, not as user edits. A VST3 host would hand a user edit back to the plug-in a few blocks later, over newer values. In the CLAP, a learned CC's values are reported as edits, as FL Studio needs to record them. In the current source build, both formats retry knob and XY automation when a host queue fills. A long backlog can combine intermediate movements. The host still receives the final value and the end of each active gesture. If the host deactivates the plug-in during a drag, for example after an audio device change, the rest of the drag is still recorded: in the CLAP inside the same gesture, in the VST3 as one new edit per parameter.
- **Transport.** The sequencer follows the host's song position, tempo, loop and time signature. VST3 has no way for a plug-in to start the host's transport, so the Play button previews Slink alone and shows **Sync** while the host plays.

The class id is fixed, so projects keep finding the plug-in. The VST3 bundle is `Slink.vst3`.

## MIDI

The same in the CLAP and the VST3:

- **Mode: Sequence.** Every key transposes the pattern from its next step, held until another key (C4 plays it as it is). The desktop build has no step pads, unlike the MPC Sample build.
- **Mode: Notes.** The keys play the voice: one key strikes, a key over a held one slides to it, and letting go returns to the newest key still held, up to 16. Velocity 100 or more accents. Notes on different channels or with distinct host note IDs can overlap on the same key. Releasing the newest returns to the previous held note. A note played and released on the same sample gets a 128-sample gate. A matching choke ends that gate immediately.
- **Pitch bend** is ±2 semitones. **The mod wheel** opens the cutoff by up to 3 octaves. **Reset All Controllers** (CC 121) centres both.
- **All Notes Off** (CC 123) and **All Sound Off** (CC 120) release the held keys on their MIDI channel in Mode: Notes. In Mode: Sequence, All Sound Off, or a host's choke of every key, shuts the sequencer's sounding step until the next one. A choke of one key acts as its note-off.
- **MIDI Learn.** Right-click a control, or use Learn, then move a controller: that CC now sets the control, and only the control (a learned CC 1 no longer moves the mod wheel). Learn never takes CC 120–127, and a saved map ignores their command values. The map is saved with the project. A state from the MPC or SP-16 build has none, and loading one clears it.
- **Not used:** the sustain pedal, channel and polyphonic aftertouch, program changes, note expressions and SysEx.

## Build VST3 (macOS)

Requires Xcode Command Line Tools, CMake 3.27+ and Git. The first configure fetches clap-wrapper 0.18.0 and the VST 3 SDK 3.8.0 at pinned commits. Both are MIT-licensed.

```bash
cd mac-clap
./build-vst3-macos.sh
```

The script builds `build/vst3-universal/vst3/Slink.vst3` and `build/vst3-universal/clap/Slink.clap` for Apple Silicon and Intel, then ad-hoc signs both. It then checks the following:

- The VST3 exports only its entry points.
- `vst3_test` plays the VST3 against the CLAP sample for sample at six buffer sizes. It also checks states, presets, MIDI, zero-sample calls and both editors.
- `host_test` passes for the CLAP.
- `pattern_test` plays 200 random songs of Mutate, Density, Scale, step edits, saving and loading, and checks every step against a plain model.
- These tests run on both architectures when Rosetta is installed.
- Steinberg's validator runs as well when `VST3_VALIDATOR` names its executable.

Copy `Slink.vst3` to `~/Library/Audio/Plug-Ins/VST3/` (or `/Library/Audio/Plug-Ins/VST3/`), then quit and reopen the host.

## Build VST3 (Windows x64)

With CMake 3.27+, Ninja and MinGW-w64 GCC on the path (or a cross-compiler from macOS or Linux):

```bash
cd mac-clap
cmake -S . -B build/vst3-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DSLINK_BUILD_VST3=ON -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ -DCMAKE_MODULE_LINKER_FLAGS=-static -DCMAKE_EXE_LINKER_FLAGS=-static
cmake --build build/vst3-win
```

From macOS, use `x86_64-w64-mingw32-gcc` / `-g++` as the compilers and add `-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=AMD64 -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres`. Copy the whole `build\vst3-win\vst3\Slink.vst3` folder to `C:\Program Files\Common Files\VST3\`. The build also produces `Slink.clap` and `vst3_test.exe`. Run `vst3_test.exe Slink.clap Slink.vst3\Contents\x86_64-win\Slink.vst3` on Windows to check it. A Windows release ZIP carries `licenses/*.txt` as `Slink/licenses/` and `licenses/windows/*.txt` as `Slink/licenses/windows/`: the static build contains the GCC and MinGW-w64 runtimes ([notes](../THIRD_PARTY.md#the-windows-build)).

## Build & Install CLAP (macOS)

Requires Xcode Command Line Tools and CMake 3.20+ (Ninja optional):

```bash
cd mac-clap
./build-macos.sh
./install-macos.sh
```

`install-macos.sh` builds, ad-hoc signs, tests, and installs `Slink.clap` to `/Library/Audio/Plug-Ins/CLAP/` (pass `--user` to install to `~/Library/Audio/Plug-Ins/CLAP/`). When upgrading an existing installation, the installer keeps the old bundle filename for project recall. Quit and reopen the host after installing.

## Build CLAP (Windows x64)

```powershell
cd mac-clap
.\build-windows.ps1
```

Copy `build\windows\clap\Release\Slink.clap` to `C:\Program Files\Common Files\CLAP\`.


## Shared artwork and validation

Both desktop targets embed the original Thorn Crown artwork bank in `assets/native-panel/`. The desktop editor draws the score, parameter sections and XY plots at the window’s device scale. Cocoa and Win32 present the same editor and send pointer events through the same hit targets. The step editor shares the hardware version’s audition and saved-edit logic.

Normal builds use the committed artwork. Run `python3 mac-clap/tools/bake_header.py --chromium PATH` with Pillow and Playwright to regenerate the desktop header and type masks. The desktop panel bank and its matching index are versioned together. The desktop wordmark keeps the full resolution of the original lettering. To refresh it, run `python3 mac-clap/tools/bake_wordmark.py` with Pillow installed. Run `python3 mac-clap/tools/bake_pitch.py --chromium PATH` to rebuild the four-times-resolution score notes from their original chrome artwork. Run `python3 mac-clap/tools/bake_footer.py` with Pillow and Playwright to render the desktop storm from the original artwork. Pass `--chromium PATH` to use a local Chromium executable. The silver engraving, folding checkerboard and fluorescent stencil are available as [reusable animated panels](tools/footer-art/). Artwork and font credits are in [THIRD_PARTY.md](../THIRD_PARTY.md).

The desktop host test exercises all 36 parameter targets, editing at both ends of a 32-step score, project recall, MIDI learn, filter and LFO gestures, transport takeover, motion holds and native window resizing. Run `host_test --snap <directory> <plugin>` to capture the 16-step editor, the minimum window at Retina scale and a 32-step pattern. `--film <directory>` also captures five seconds of playback at 25 fps.
