# Slink screen

On hdslaveOS 0.11.0, open **Stage → PANEL**. Edit shows the host’s parameter list. The Edit captures below are from hdslaveOS 0.7.1.

Each new plug-in instance opens in **Press Plate**. To audition **Blacklight Transfer**, use Plus to reach **CLOCK**, turn the wheel to **THEME** and press the encoder. Another press switches back. The choice follows this instance across its pages for the session. Project and preset files contain the instrument settings only.

Build the offline browser study with `python3 tools/sp16_thorn/build.py` and open `build/slink-thorn-crown.html`. Its editable example runs on a silent local clock. The native plug-in displays the engine’s pattern. On Pattern, tap a step number to select it and press SELECT while stopped to audition it. Drag its note vertically to change pitch, or drag along Gate, Accent or Slide to paint switches. [Razor Choir pitch lettering](../tools/sp16_thorn/razor-choir.js) · [Native artwork baker](../tools/sp16_thorn/bake_native.py)

The blue-chrome Slink wordmark starts six pixels from the left edge and spans 219 pixels of the brushed silver header on all five Press Plate pages. The lettering has three pixels of brushed silver above it and two below it before the dark edge. The brushed face grades from a soft upper-left highlight into a deeper silver at the lower right. The page name sits in the angled tab to its right. Iridescent lines run through the cobalt trim and black readout below the nameplate. The lime melting smiley sits at the right end. PATTERN uses the dark window for the four-digit seed, seed mode, transport and position. Turning the seed dial before publication shows PENDING and the seed of the score still on screen. In Notes mode the title bar reads “MIDI / SEQ MUTED”. Before the first pattern arrives the score displays “Awaiting clock”.

Each column of the punched-metal matrix shows one step's number, nearest note, gate, accent and outgoing slide. A filled rectangle opens the gate, a diamond marks an accent, and an arrow marks a slide. A small cobalt dot under a note indicates fractional-semitone CV. Zero CV is C2. The lime column follows playback. Patterns up to 16 steps use one bank. Longer patterns stack two banks so all 32 steps stay visible. The dark strip above the matrix lists scale, root, octave, density and clock division.

On the Blacklight Transfer pages, the blue-chrome Slink title sits directly on the navy panel between the smiley ticket and the lavender page tab. A curved highlight and a reflected pink edge give the dripping lime face a jelly finish. The graph sits in a shallow recess, with shaded focus rows and pot rails below. PATTERN plots notes on a pitch roll. Filled notes indicate gates, hollow notes are rests, and pink connectors mark slides. VOICE and TONE place the filter trace above two columns of controls. [Blacklight Pattern in Stage](slink-mpc-blacklight.png) · [Smiley ticket](../assets/art/blacklight-pass.png)

On the five pages shown below in both themes, two narrow slices through the smiley’s lower drips move sideways on a four-step downbeat or a gated accent. The offset grows from one native pixel to two, returns to one, and settles after 144 ms. Closely spaced hits share the current pulse. Stop clears it immediately. The motion uses Melodee’s display clock and the published sequencer position.

<a id="thorn-crown-on-freesp16"></a>
<a id="thorn-crown-on-hdslaveos-sp16"></a>

## Thorn Crown on DriftOS

The [Null Port wordmarks](../tools/sp16_thorn/media/null-port-words.png) and [supplemental glyphs](../tools/sp16_thorn/media/null-port-glyphs.png) are the original lettering masters. The [native control sheet](../tools/sp16_thorn/media/null-port.png) contains the finished control states at the SP-16’s pixel size. After editing the sheet, run `python3 tools/sp16_thorn/pack_controls.py` with Pillow installed to rebuild the linked artwork.

These six captures show the Linux ARM64 preview build of Slink 0.9.33 playing the same 16-step pattern at its native 780 × 285 resolution. Tap an image to see the lettering at full size. [Watch all six pages during playback](slink-sp16.webp), recorded with 0.9.20, before the footer had its **Sequence | Notes** switch.

| Pattern | Voice |
| --- | --- |
| [![Pattern with a pitch trace above chrome notes on black keys, gate pulses, accent diamonds and slide arrows](slink-sp16-thorn.webp)](slink-sp16-thorn.webp) | [![Voice with the cutoff and resonance cursor over the Twin Peak filter response](slink-sp16-voice.webp)](slink-sp16-voice.webp) |
| **Perform** | **Slide** |
| [![Perform with two XY pads and a compact sequence](slink-sp16-perform.webp)](slink-sp16-perform.webp) | [![Slide with TB-3PO and 303 buttons, pitch transitions and gate lengths](slink-sp16-glide.webp)](slink-sp16-glide.webp) |
| **LFO** | **Clock** |
| [![LFO with two modulation pads, five waveform indicators per pad and axis locks](slink-sp16-lfo.webp)](slink-sp16-lfo.webp) | [![Clock with a swing ruler, transport settings and the playing steps](slink-sp16-clock.webp)](slink-sp16-clock.webp) |

**Pattern** opens with the generated score and any edits saved for its seed. Solid pitch marks indicate gates, dashed marks indicate rests, and connectors show slides. Tap a header or turn SELECT to choose a step. The four bottom encoders change pitch, gate, accent and slide. Press SELECT while stopped to audition in Sequence mode. Pattern and Perform save their edits under the current seed. Dialing Seed or pressing Regen recalls that seed’s own notes. Project saves retain edits for every seed you changed.

**Perform** shows cutoff and resonance on the left XY pad, with the filter response behind the cursor. The right pad controls Env Mod and Decay. Its circle grows with the filter envelope. Below the pads, the sequence fits one row through 16 steps. A longer pattern adds a second row. Turn SELECT to browse steps. Tap a step or press SELECT to frame it. Turn to change its pitch and press again to resume browsing.

**LFO** offers five waveforms for each of the pitch and cutoff modulators. Touch the waveform itself to select it. Touch X or Y to lock an axis for finer movement on the other. **Voice** shows the selected filter’s response, **Slide** shows gate lengths and pitch transitions, and **Clock** shows each swing offset against the straight timing grid.

**Sequence | Notes** in the footer of every page says what plays the voice. Tap either key to change it. The lightning keeps the left end of its window. When the host sends a note in Sequence mode, the lit key says for a second and a half what it did: the step it played, or the semitones it moves the pattern by while it is held.

| Notes mode | A key that transposes |
| --- | --- |
| [![Pattern in Notes mode, with the seed, Regen and scale asleep and a plate saying that the pattern is off](control-guides/sp16/notes.webp)](control-guides/sp16/notes.webp) | [![The lit Sequence key reads Key -12](slink-sp16-key.webp)](slink-sp16-key.webp) |

A control that cannot be heard looks asleep and still turns. In Notes that is everything that only shapes the pattern. With a locked seed it is Mutate, which the Pattern page says while Edit has it on an encoder.

On any page, **Edit** below **Regen** switches the encoders to Pattern Generation. Turn Density while stopped to preview the score, or during playback to apply the change on the next clock. Tap Edit again to resume the page’s assignments. [Complete controls and encoder assignments](../README.md#driftos)

### Compact view

Slink folds the artwork away when the smiley is tapped. These six captures are the same 16-step pattern as above, at 780 × 285, with the header as one strip: the SLINK wordmark and seed on one key, the crown filling its plate, then the step counter, Play, Regen, Edit and a half-size smiley.

| Pattern | Voice |
| --- | --- |
| [![Compact Pattern with the shared Slink and seed key, the framed crown and the step score](slink-sp16-compact-pattern.webp)](slink-sp16-compact-pattern.webp) | [![Compact Voice with the filter response grown into the header’s rows](slink-sp16-compact-voice.webp)](slink-sp16-compact-voice.webp) |
| **Perform** | **Slide** |
| [![Compact Perform with the wordmark, seed, crown and the two XY pads](slink-sp16-compact-perform.webp)](slink-sp16-compact-perform.webp) | [![Compact Slide with pitch transitions and gate lengths](slink-sp16-compact-slide.webp)](slink-sp16-compact-slide.webp) |
| **LFO** | **Clock** |
| [![Compact LFO with two modulation pads](slink-sp16-compact-lfo.webp)](slink-sp16-compact-lfo.webp) | [![Compact Clock with the swing ruler](slink-sp16-compact-clock.webp)](slink-sp16-compact-clock.webp) |

## Silver panel on MPC

These captures show all six pages in Slink 0.9.25. [Watch the six-page playback](control-guides/mpc/pages.webp). On Voice and Tone, turn the wheel down to **LFO Shape**. Turn K1 to choose the waveform for that page. [Annotated MPC guide and parameter sheets](control-guides/mpc/README.md)

<table>
  <tr><th>Pattern</th><th>Step Edit</th></tr>
  <tr>
    <td><a href="control-guides/mpc/pattern.webp"><img src="control-guides/mpc/pattern.webp" alt="A generated 16-step pattern with note, gate, accent and slide lanes." width="320"></a></td>
    <td><a href="control-guides/mpc/step-edit.webp"><img src="control-guides/mpc/step-edit.webp" alt="A selected note with pitch, accent and slide on K1–K3." width="320"></a></td>
  </tr>
  <tr><th>Voice · cutoff LFO</th><th>Tone · pitch LFO</th></tr>
  <tr>
    <td><a href="control-guides/mpc/cutoff-lfo-shape.webp"><img src="control-guides/mpc/cutoff-lfo-shape.webp" alt="The LFO Shape row is selected, with a square wave in the Voice header and K1 card." width="320"></a></td>
    <td><a href="control-guides/mpc/pitch-lfo-shape.webp"><img src="control-guides/mpc/pitch-lfo-shape.webp" alt="The LFO Shape row is selected, with a rising ramp in the Tone header and K1 card." width="320"></a></td>
  </tr>
  <tr><th>TB-3PO</th><th>Clock</th></tr>
  <tr>
    <td><a href="control-guides/mpc/sequencer.webp"><img src="control-guides/mpc/sequencer.webp" alt="Seed and pattern generation settings beside the step sequence." width="320"></a></td>
    <td><a href="control-guides/mpc/clock.webp"><img src="control-guides/mpc/clock.webp" alt="Clock division, swing, reset and theme above the step timings." width="320"></a></td>
  </tr>
</table>

<details>
<summary>Earlier animated gallery · Slink 0.8.0 in hdslaveOS Stage</summary>


<table>
  <tr><th>Pattern</th><th>Voice</th></tr>
  <tr>
    <td><a href="slink-mpc-pattern.webp"><img src="slink-mpc-pattern.webp" alt="Pattern playing on the silver panel, with Cutoff, Resonance and Env Mod below the step grid" width="320"></a></td>
    <td><a href="slink-mpc-voice.webp"><img src="slink-mpc-voice.webp" alt="Voice page with the selected cutoff, filter response and three satin-chrome knobs" width="320"></a></td>
  </tr>
  <tr><th>Tone</th><th>Sequencer</th></tr>
  <tr>
    <td><a href="slink-mpc-tone.webp"><img src="slink-mpc-tone.webp" alt="Tone controls beside the filter response on charcoal" width="320"></a></td>
    <td><a href="slink-mpc-sequencer.webp"><img src="slink-mpc-sequencer.webp" alt="Sequencer settings beside the playing score" width="320"></a></td>
  </tr>
  <tr><th colspan="2">Clock</th></tr>
  <tr>
    <td colspan="2" align="center"><a href="slink-mpc-clock.webp"><img src="slink-mpc-clock.webp" alt="Clock division, swing, reset and theme above the score" width="320"></a></td>
  </tr>
</table>

These images show Slink 0.8.0 in hdslaveOS Stage at twice the native resolution. [Watch all five pages in motion](slink-screen.webp) A faint horizontal grain runs through the silver title plate, step cells, parameter rows and knob panels. On Pattern, K1–K3 control Cutoff, Resonance and Env Mod. On Voice, they follow the selected row and the two below it.

</details>

Voice and Tone draw the filter response in lime on a plain charcoal field. The 1 kHz mark sits on the lower scale. Sequencer and Clock use the same charcoal behind the notes. Sequencer pairs the settings with a taller note display. Clock arranges its four settings in one row above a full-width score and swing indicator.

## Controls

| Group | Rows or performance controls |
|---|---|
| PATTERN | K1 Cutoff, K2 Resonance, K3 Env Mod. Wheel changes Seed by one per detent, or sixteen with Shift. Turning locks a Random seed. Push presses Regen. Seed Back is a row of the TB-3PO list. Minus / Plus changes group. |
| VOICE | Cutoff, Resonance, Env Mod, Decay, Accent, Accent Decay, Waveform, Tuning, Volume, Cutoff LFO Amount, Cutoff LFO Speed, Cutoff LFO Shape |
| TONE | Slide (TB-3PO or 303), 303 Time, Filter, Peak Spread, Drive, Pitch LFO Amount, Pitch LFO Speed, Pitch LFO Shape, Accent From |
| TB-3PO | Mode, Seed Mode, Seed, Regen, Seed Back, Mutate, Density, Scale, Root, Octave, Steps, Gate, Transpose |
| CLOCK | Clock Div, Swing, Reset, Theme |
| STEP EDIT | Wheel selects the step. K1 sets pitch, K2 accent and K3 slide. Push toggles the gate. Shift + wheel tunes by one semitone. In Sequence mode the pads play steps 1–16; while stopped, each of steps 17–32 plays as the wheel reaches it. |

Minus from Pattern opens Step Edit directly. Plus returns to Pattern. The grid fills one row for up to 16 steps and uses two rows for longer patterns. Each step shows its note and octave. A framed cell marks the selection and the lit bar shows an enabled gate. The first edit locks the displayed seed. Each seed keeps its own edits when you switch away or reopen the project.

On a list the wheel moves one row per detent and stops at the ends. Push enters or leaves editing. On Regen and Seed Back it presses the button. On Theme it switches the display immediately. While editing, a detent moves a choice or integer by one, or a continuous value by 1/128 of its range. Shift gives 1/1024 for a continuous value. Minus / Plus moves an edited choice or integer by one and a continuous value by 1/16. Outside editing it jumps to the first row of the neighbouring group.

The pots turn the selected row and the two below it. Buttons, Theme and empty rows have no pot binding. Press Plate uses a satin-chrome dial with a cobalt arc, a white pointer and a track-colour mark below it. The face catches the light from the upper left as the pointer moves through 49 positions. Blacklight Transfer uses a track-coloured rail with a white pointer. A hollow square shows a known physical pot position waiting for pickup. Shift replaces the cards with the controls for the current page and edit state. Melodee and hdslaveOS keep Shift + Push (Back) and Shift + Minus / Plus (undo, redo), so no hint names them; the page still takes them from a host that sends them (Seed Back or the selected step's audition, and pitch by a semitone). Melodee owns pot takeover, its soft keys, and Shift + wheel when the host uses it to fine-edit the last touched pot.

VOICE and TONE plot the selected filter from 20 Hz to 20 kHz on a logarithmic axis. The vertical range is −36 to +24 dB. The curve uses the synth's response equations at the current settings, before envelope, accent, and LFO modulation. The dotted vertical marker and its foot show the frequency reported by Cutoff. Twin Peak marks its lower edge. SEQUENCER and CLOCK show the published seed and score. CLOCK divides each two-step interval at Swing, with a fixed halfway tick for reference. [Parameter descriptions](../README.md#controls)

## Art and previews

The approved master supplies the 320 × 64 PATTERN plate and the 320 × 42 editor plate. The asset generator extends a straight section of rail to fill the panel and preserves the smiley’s proportions at both heights. Both plates share an indexed palette. Both MPC themes use Barlow SemiBold for labels, note names and values, with eight levels of pixel coverage at native size. Each theme has its own size of bold italic Barlow Condensed seed numerals. [Master](../assets/explore/press-plate/master.png) · [Pattern plate](../assets/art/press-hero.png) · [Editor plate](../assets/art/press-editor.png) · [Credits](../THIRD_PARTY.md)

The contact sheet covers 20 fixture states, including a dense 32-step phrase, a pending seed in MIDI Notes mode, and the screen before the first clock. Each state has native RGB, nearest-neighbour 3×, RGB565 and a 320 × 240 Edit composite. The strip follows steps 4–7. The 2× GIF follows one complete cycle sampled every 30 ms, including the frames between steps. [Contact sheet](../assets/previews/contact-sheet-2x.png) · [Step strip](../assets/previews/step-advance-strip.png) · [16-step loop](../assets/previews/step-advance.gif)

From the checkout root, run the C++17 preview host on macOS. Rendering the gallery also uses Python with Pillow or the launcher's uv fallback.

```sh
tools/ui_preview/run --render
tools/ui_preview/run --render --blacklight
tools/ui_preview/run --test
tools/ui_preview/run --bench
```

In a Pillow environment, run `python3 tools/ui_preview/assets.py` for the original art and bitmap fonts, `python3 tools/ui_preview/press_type.py` for both MPC themes’ lettering and `python3 tools/ui_preview/silver.py` for its nameplate, brushed finish and dial frames. The default gallery is written to `assets/previews`. The optional Blacklight gallery is written to `build/ui-preview/blacklight-gallery`. Both test and bench commands exercise both themes. The PNGs and glyph arrays are committed. The gallery and test runner use the same screen class as the plug-in. The hash check reads the checked-in expectations. After an intentional visual change, `--hashes` prints candidate replacements for review.

For Linux use the running Colima profile, Docker context and builder image below. Start the profile with `colima start melodee` if needed.

```sh
./build.sh
docker --context colima-melodee run --rm --platform linux/arm64 \
    -v "$PWD:/work" -w /work -e CPU_FLAGS=-mcpu=cortex-a55 melodee-builder \
    sh -c 'tools/ui_preview/run --test && tools/ui_preview/run --bench'
tools/ui_preview/melodee
```

The last command runs the built plug-in in an hdslaveOS 0.7.1 host, mounted read-only: by default the kept host build in the workspace's `../Workflow/tools/melodee-0.7.1-host` (its `build/melodee`). Set `MELODEE_SCREEN_TREE` to use another folder with a 0.7.1 `build/melodee`. Later hosts open a plug-in track on the generic EDIT page, so these steps need 0.7.1. It captures the first six prescribed states, then exercises the two other filters and both sequencer lists.

| Capture | Live host state |
|---|---|
| [1](../assets/previews/melodee/1@2x.png), [2](../assets/previews/melodee/2@2x.png) | Edit opens on seed 3039 in Random. Two wheel detents dial 303B, lock it and leave 3039 on the score. |
| [3](../assets/previews/melodee/3@2x.png), [4](../assets/previews/melodee/4@2x.png) | These earlier captures show Cutoff moving from 535 Hz to 672 Hz. VOICE now opens on Cutoff. |
| [5](../assets/previews/melodee/5@2x.png), [6](../assets/previews/melodee/6@2x.png) | Shift shows the list legend. Releasing Shift and switching to Stage restores the cards under Stage's soft keys. |
| [7](../assets/previews/melodee/7@2x.png), [8](../assets/previews/melodee/8@2x.png) | TONE selects Twin Peak, then 18 dB. The trace, marker and value follow. |
| [9](../assets/previews/melodee/9@2x.png), [10](../assets/previews/melodee/10@2x.png) | TB-3PO and CLOCK each open on their first row and retain the published score. |
| [11](../assets/previews/melodee/11@2x.png), [12](../assets/previews/melodee/12@2x.png) | On CLOCK, select Theme and press the encoder. Blacklight Transfer appears immediately and all three pots are unbound on that row. |
| [13](../assets/previews/melodee/13@2x.png), [14](../assets/previews/melodee/14@2x.png) | Stage shows the Blacklight pattern. A second press on Theme restores Press Plate, with the same seed, voice settings and pattern knob bindings after returning to Edit. |

All fourteen host reports selected `screen=1`. [Host log](../assets/previews/melodee/host.txt)

## Bench and changed pixels

Measured for MPC Slink 0.6.3 on 2026-11-25. Each entry is the mean elapsed time for 2,000 calls to `update` plus `paint`. Event preparation and the pixel comparison used for reporting are outside the timer. The M4 Max runs native Apple Clang at `-O3`. The arm64 Colima VM runs GCC 12 at `-O3 -mcpu=cortex-a55` on the same Mac.

| Operation | Press Plate Mac, ms | Press Plate Linux, ms | Blacklight Mac, ms | Blacklight Linux, ms |
|---|---:|---:|---:|---:|
| Full PATTERN, 16 steps | 0.050735 | 0.052244 | 0.030283 | 0.034921 |
| Idle | 0.000026 | 0.000047 | 0.000023 | 0.000049 |
| Partial step, 16 steps | 0.036348 | 0.035498 | 0.022877 | 0.023487 |
| Full PATTERN, 32 steps | 0.054544 | 0.056071 | 0.034243 | 0.038455 |
| Partial step, 32 steps | 0.037065 | 0.036767 | 0.023444 | 0.024477 |
| Full VOICE, Twin Peak | 0.056668 | 0.060258 | 0.043960 | 0.048177 |
| Partial VOICE cursor move | 0.031398 | 0.032566 | 0.020038 | 0.021597 |
| Full VOICE while Resonance changes | 0.059769 | 0.066098 | 0.047573 | 0.054231 |
| Partial VOICE while Resonance changes | 0.056819 | 0.060552 | 0.042610 | 0.045340 |

Peak changed pixels per paint, counted across a full clock cycle or a traversal of every editor row. Both targets produced the same counts.

| Change | Press Plate | Blacklight Transfer |
|---|---:|---:|
| Idle | 0 | 0 |
| 16-step advance | 2,761 | 2,963 |
| 32-step advance | 1,774 | 1,953 |
| 16-step advance, Notes mode | 2,761 | 2,622 |
| TB-3PO miniature advance | 1,855 | 1,599 |
| CLOCK miniature advance | 1,865 | 1,253 |
| Dense microtonal 32-step advance | 1,761 | 1,977 |
| VOICE cursor | 7,314 | 10,257 |
| TONE cursor | 7,029 | 7,795 |
| SEQUENCER cursor | 7,646 | 9,310 |
| CLOCK cursor | 7,983 | 10,033 |
| Drip motion on PATTERN | 177 | 282 |
| Drip motion on VOICE | 71 | 282 |

Paint retains the last plug-in pixels independently of host overlays. Only invalidated regions are rendered. It compares their scanlines against the retained image before writing to the host. A whole paint covers all 320 × 218 pixels and respects the supplied stride.

The Linux ARM build passed 1,246,348 host checks, 512 sequencer reference checks and all 77 sound fingerprints. The two themes share a framebuffer and one set of input and playback state. The CLAP measures 461,408 bytes. Both targets passed 20 image hashes per theme, all sixteen hex digits in all four positions, controls, bindings, allocation checks, lengths 0–32, full/partial redraw comparisons and stride guards. The switch test checks independent instances, parameter edits, pot bindings, return to the default image and allocation counts. Motion checks exercise both themes, including ordinary gates, off-beat gated accents, intermediate offsets, settling and stopping mid-pulse.

## Engine handoff and hardware status

The existing Screen calls, Host, Edits, parameter IDs, PatternView and seqlock keep their contract. The supplied response functions and pattern fields cover this page. It needs no additional engine data. This screen revision builds on main’s existing clock and silent-instrument fixes.

Physical MPC testing is outstanding for the complete page, including on-device redraw time, SPI transfer time while playing, panel colour and readability, and the feel of encoder edits and pot pickup. The RGB565 previews, desktop timing runs and Melodee captures are the available checks.
