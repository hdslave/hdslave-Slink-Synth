# hdslave Slink Synthesizer

**Downloads** · [MPC Sample 0.9.33](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/v0.9.33/hdslave-Slink-MPC-Sample-v0.9.33.zip) · [SP-16 0.9.34](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/sp16-v0.9.34/Slink-0.9.34-SP-16.zip)

**Desktop 0.9.31** · Mac [CLAP](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-macOS-universal-CLAP.zip) · [VST3](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-macOS-universal-VST3.zip) · Windows [CLAP](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-Windows-x64-CLAP.zip) · [VST3](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-Windows-x64-VST3.zip)

**SP-16 and MPC Sample 0.9.31** reduce aliasing on driven bass notes at low cutoff. The SP-16 build also reduces audio processing work between oscillator transitions.

**MPC Sample 0.9.33** adds **MUTE** and **ERASE** to STEP EDIT and keeps your edits to mutated patterns.

**SP-16 0.9.34** uses `com.hdslave.slink`. Back up projects and presets before upgrading. Open a copy in [DriftOS with project and preset migration](https://github.com/hdslave/DriftOS/commit/551c9fffe91e823f1a82366228bdad1638352390) or a later build. Your earlier user presets remain available. Saving an edit creates a copy under the new ID.

**SP-16 0.9.33** introduced a choice when playing Slink from an SP-16's notes. One tap switches between Slink's own pattern and your notes, on every page. A key that transposes the pattern does so only while it is held, chords and repeated notes strike as they should, and the plug-in file is now `Plugins/Slink.clap`. [What changed on SP-16](#sp-16-0933)

> **Work in progress.**

**A 303-style acid bass synthesizer driven by a tick-accurate port of Ornament & Crime's TB-3PO generative sequencer, for the Akai MPC Sample, DriftOS on SP-16, and macOS and Windows as CLAP and VST3.**

<table>
  <tr>
    <th width="26%">MPC Sample</th>
    <th width="26%">SP-16 · DriftOS</th>
    <th width="48%">macOS and Windows · CLAP and VST3</th>
  </tr>
  <tr>
    <td align="center"><a href="docs/control-guides/mpc/pages.webp"><img src="docs/control-guides/mpc/pages.webp" alt="Slink 0.9.25 playing through six MPC pages, with a square cutoff LFO on Voice and a rising pitch LFO on Tone"></a></td>
    <td align="center"><a href="docs/slink-sp16-control-map.webp"><img src="docs/slink-sp16-compact-perform.webp" alt="Slink on the SP-16 Perform page with its compact header, two touch pads and the Sequence and Notes keys in the footer"></a></td>
    <td align="center"><a href="mac-clap/assets/thorn-crown-desktop.png"><img src="docs/slink-desktop-panel.webp" alt="Slink on macOS with the chrome smiley, 16-step sequencer and six control groups"></a></td>
  </tr>
</table>

[Annotated control guides](#annotated-interface) · [See all six SP-16 pages](docs/screen.md#thorn-crown-on-driftos) · [Watch the SP-16 panel in motion](docs/slink-sp16.webp) · [See the silver MPC panel](docs/screen.md#silver-panel-on-mpc) · [View Blacklight Transfer](docs/slink-mpc-blacklight.png)

## Donate

If you'd like to support the work on these plug-ins, you can donate at [ko-fi.com/hdslave](https://ko-fi.com/hdslave).

## hdslave plug-in license

You may use these plug-ins to make, perform, record and sell music, including paid client work, without royalties or credit to hdslave. You may share complete, unchanged official releases for free with their notices intact. Selling the software, including it in a paid product or subscription, or distributing a modified version requires prior written permission from hdslave. Third-party components keep their own licenses. [Full plug-in license](LICENSE.txt).

## Downloads

| Platform | Packaged build |
| --- | --- |
| MPC Sample with hdslaveOS or Melodee | [Slink 0.9.33 for MPC Sample](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/v0.9.33/hdslave-Slink-MPC-Sample-v0.9.33.zip) |
| SP-16 with DriftOS | [Slink 0.9.34 for DriftOS](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/sp16-v0.9.34/Slink-0.9.34-SP-16.zip) |
| macOS, Apple Silicon and Intel | 0.9.31 · [CLAP](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-macOS-universal-CLAP.zip) · [VST3](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-macOS-universal-VST3.zip) |
| Windows x64 | 0.9.31 · [CLAP](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-Windows-x64-CLAP.zip) · [VST3](https://github.com/hdslave/hdslave-Slink-Synth/releases/download/desktop-v0.9.31/Slink-0.9.31-Windows-x64-VST3.zip) |

Release notes are available for [MPC Sample 0.9.33](https://github.com/hdslave/hdslave-Slink-Synth/releases/tag/v0.9.33), [SP-16 0.9.34](https://github.com/hdslave/hdslave-Slink-Synth/releases/tag/sp16-v0.9.34) and [desktop 0.9.31](https://github.com/hdslave/hdslave-Slink-Synth/releases/tag/desktop-v0.9.31). Each release includes checksums.

Slink 0.9.21 saves edited notes, gates, accents and slides with each seed on every edition. Dial to a fresh seed or press Regen for its generated pattern. Revisit a seed to hear your edits again, including after reopening the project.

On MPC, open **Step Edit** to select and edit steps; the pads play steps 1–16. On SP-16, tap a step in **Perform** and turn SELECT to change its pitch, or press SELECT on **Pattern** to audition while stopped. On desktop, the Perform pads control cutoff and resonance, or envelope modulation and decay. The pitch and cutoff LFOs each have five waveforms. Desktop 0.9.22 lets a touch screen play two XY pads at once, one finger each. [Desktop controls and installation](mac-clap/README.md)

Built for the Akai MPC Sample running [Melodee](https://github.com/keremimo/melodee-sample) / [hdslaveOS](https://github.com/hdslave/hdslaveOS) (64-bit ARM Linux, Cortex-A55); it runs in any Linux `arm64` CLAP host. Hosts list this MPC build as **hdslave Slink** (id `com.hdslave.tb-mpc-3-p-0`, version 0.9.32).

On hdslaveOS 0.11.0, select **Stage → PANEL** to open Slink’s custom screen. Edit opens the host parameter list. On hdslaveOS 0.7.1, the custom screen also opens directly in Edit. Both use the `melodee.screen/1` extension. An MPC instance that has never received a screen callback uses 413,832 fewer bytes than in 0.5.3. It creates the page on first use.

TB-3PO's pattern generator, RNG, quantizer, and step/gate/accent/slide logic are ported line-for-line from Ornament & Crime's Hemisphere firmware (as in the Benisphere Suite): the same seed, density, and scale produce the exact same acid line as on the Eurorack module, verified tick-by-tick in the test suite (see [Tests](#tests)). The host transport drives clock and reset; the pads play the pattern's steps one at a time, on any bank an octave apart (see [MIDI notes and pads](#midi-notes-and-pads)). Under **hdslaveOS**, its **Press Plate** screen displays every step's note, gate, accent, and slide — with a **Blacklight Transfer** theme one press away (see [The screen](#the-screen)).

## Signal flow

```
host transport ──clock (Clock Div)──► TB-3PO ──pitch CV (with its slide)──► VCO (saw or square)
               ──reset (Reset)─────►        ──gate (3 V; 5 V = accent)──► MEG, VEG, accent
Transpose knob ──transpose (as CV 1)───►
pad (any key: (key - 36) mod 16) ──its step, once: the step's pitch (an octave per bank) and gate──► the voice (the play head stays)

VCO ──► Filter: Diode ladder / Twin Peak / 18 dB (cutoff: Cutoff, Env Mod x MEG, accent sweep)
    ──► VCA (VEG + accent) ──► Drive ──► Volume ──► out
```

On the MPC it draws its own page on the screen (see [The screen](#the-screen)).

Not yet run on the MPC itself: tested in hdslaveOS's own CLAP host code (`clap_check`) and this repository's tests.
The drum map and bank rule of 0.9.0 (see [MIDI notes and pads](#midi-notes-and-pads)) are untested on the device too.

## Controls

### Annotated interface

**MPC Sample 0.9.28.** On Voice, scroll to **LFO Shape** to select the cutoff waveform. On Tone, the same row selects the pitch waveform. Each LFO offers sine, triangle, square, rising ramp and falling ramp. The guide shows a square cutoff LFO and a rising pitch LFO. [Open the MPC control guide and parameter sheets](docs/control-guides/mpc/README.md).

[![Slink MPC Pattern and Step Edit screens with side labels, plus Voice and Tone scrolled to their independent LFO Shape controls](docs/control-guides/mpc/overview.webp)](docs/control-guides/mpc/README.md)

The desktop CLAP and VST3 panel shows all 36 synth parameters in one window. The panel captured in desktop 0.9.22 has the same control layout in 0.9.28, with side labels pointing to the seed and transport controls, step editor and each parameter in Perform, Voice, Glide, LFO, Pattern and Clock. Each bank is enlarged below the full panel for readability.

[![Annotated Slink desktop interface with arrows to each of the 36 synth parameters and step-editing controls](docs/slink-desktop-control-map.webp)](docs/slink-desktop-control-map.webp)

*Click the image for the full-size guide.* The parameter functions carry across editions. On SP-16 the same controls are the touch page plus six encoders, and the smiley folds the header:

[![Annotated Slink SP-16 page, with the full header, the compact strip, and the encoders for every page](docs/slink-sp16-control-map.webp)](docs/slink-sp16-control-map.webp)

The map shows 0.9.25. Since 0.9.33 the footer also has the **Sequence | Notes** switch ([SP-16 guide](docs/control-guides/sp16/README.md)).

*Click the image for the full-size SP-16 guide.* [Hardware screen gallery and navigation](docs/screen.md)

The tables below follow the order Melodee's Edit page lists the controls, three to a page.

### The voice (the 303's panel)

| Control | Range | What it does |
|---|---|---|
| Tuning | ±12 semitones | The VCO's pitch. 0 V from the sequencer is C2 (65.4 Hz). |
| Cutoff | 7 octaves | The filter's cutoff before the envelope and accent open it, calibrated as the 303's service notes set the 303's: at its middle, with Resonance full, the resonant peak is at 500 Hz, in each filter. It reads what you hear (see [Filter](#filter)), so its text moves with Resonance and Filter. |
| Resonance | 0 – 100 % | The filter's feedback: the 303's and Twin Peak's up to just short of self-oscillation, 18 dB's into it at the top (from 86 %); the passband thins (about -6 dB) as on a 303. It also slows the accent sweep. |
| Env Mod | 0 – 100 % | How far the MEG opens the filter (up to 4.5 octaves) and how far it lowers the cutoff's floor (up to 1.3 octaves), as on the 303. |
| Decay | 200 ms – 2 s | The MEG's decay (to -40 dB). An accented step takes Accent Decay's (by default the shortest, as on the 303), slid into or not; a plain step takes this one, even slid into from an accent. |
| Accent | 0 – 100 % | How much an accented step (TB-3PO's 5 V gate) lifts the VCA (up to +7 dB) and opens the filter through the accent sweep. Accents in a row at high resonance build up. |
| Waveform | Saw / Square | |
| Volume | 0 – 100 % | |
| Slide | TB-3PO / 303 | **TB-3PO** uses the applet’s tick-based slide. **303** glides in both directions and uses Slide Time. |
| Slide Time | 15 – 600 ms | — (new): the 303 glide's time to arrive (95 %), for **303** slides and glides in **Notes** mode. 60 ms (a time constant of 20 ms) is the 303's and the default. The applet's slide keeps its own speed. |
| Accent Decay | 200 ms – 2 s | — (new): the MEG's decay on an accented step. Its default, the shortest, is the 303's, whose accented steps always take it; longer lets an accent's sweep hang. |
| Accent From | 1 – 127 | — (new): in Mode: Notes, the velocity a note is accented from. 100 on the MPC Sample, as it always was, and 101 for a new Slink on SP-16, where a step nobody gave a velocity plays at 100. A project saved before 0.9.33 keeps 100. The pattern and the step pads do not use it, and the macOS and Windows build accents from 100. |
| Drive | 0 – 100 % | — (new): after the VCA, a soft clipper driven up to +30 dB, anti-aliased (first-order antiderivative). Its level is made up so a playing pattern stays within about -2 to +3 dB of the dry voice; a held, dark note (few harmonics of its own) still grows louder as it gains them, up to about +12 dB. 0 is no drive at all. |
| Filter | Diode / Twin Peak / 18 dB | — (new): see [Filter](#filter). |
| Peak Spread | 0.5 – 4 octaves | — (new): Twin Peak's upper peak, this far over the lower (Cutoff's). |

The VCA's own envelope is fixed, as on the 303: it opens in 1 ms, decays slowly while the gate is held and closes
in a few ms when the gate shuts.

### Pitch and cutoff LFOs

**TONE** has a pitch LFO for vibrato. **Amount** sets the depth from zero to ±2 semitones. At the bottom of
**VOICE**, a separate LFO sweeps filter cutoff by up to ±3 octaves. In VOICE, Tuning sits directly above Volume.

Each **Speed** knob goes from four beats per cycle to an eighth of a beat per cycle and follows the host BPM.
Virtual detents lock the cycle to **1/1**, **3/4**, **1/2**, or **1/3** of a beat, with continuous speeds in between.
Both LFOs run when playing notes with transport stopped. Each Amount starts at zero.
Since MPC 0.9.21, each LFO also has a Shape row. Select it with the wheel or turn the assigned pot to choose sine, triangle, square, rising ramp or falling ramp. The panel shows one cycle of the selected wave. Older projects open with both shapes set to sine.

While the song plays they keep to its place: a Play or a jump sets them on it, and so does the place drifting more
than 0.0025 of a quarter from their own count (MTC's speed trim adds up; before 0.8.2 they drifted off the song
without limit, about a sixth of a cycle by beat 32 at 1 cycle a beat). Told a place behind their count (a plug-in two
tracks play is run twice a block), they hold until the song is past it, so they still go round once a beat of the song.

### Filter

- **Diode**: the 303's 4-pole diode ladder (as before). Its stages are coupled, so with Resonance at 0 its passband
  ends at about a ninth of its nominal frequency (an octave or so of 6 dB/octave slope first); from about 10 %
  Resonance on, the feedback flattens it out close to the resonant peak. Its range is 38 Hz – 4.9 kHz nominal: the
  top where it was before the calibration, more room at the bottom. (The presets kept their sound: their Cutoff
  moved to where the same filter now sits. So do projects saved by 0.1 - 0.3: their Cutoff is moved as they load. A
  host's automation of Cutoff recorded before 0.4 is not, and plays about an octave darker.)
- **Twin Peak**: two 4-pole transistor-style ladders on the same input, each with its own feedback and clip, the
  lower subtracted from the upper, after Rob Hordijk's TwinPeak arrangement. Below both they cancel; between them the
  band passes, a resonant peak at each edge (Cutoff the lower, Peak Spread the upper); above, 24 dB/octave. At the
  very top the lower peak stops half an octave under the upper's ceiling, so the band never closes. Vowel-like
  with resonance, thin in the bass by design. About as loud as the 303 filter (-1.6 dB on the tests' pattern).
- **18 dB**: three equal stages in a loop, the 18 dB/octave ladder of acid filters such as Doepfer's A-103. Brighter
  than the diode ladder with Resonance low, and it self-oscillates at the top of Resonance (from 86 %), at about
  the peak's pitch.

With Drive on, clipping the oscillator's smoothed edges in the filter can put faint tones between the
harmonics of a bass note. The source build compensates at the two samples around each jump, before the
filter feeds back. The correction follows Drive's wet mix and fades away as the pitch rises from 140 to
280 Hz or the ladder opens from roughly 550 Hz to 1.1 kHz. Each side of Twin Peak follows its own cutoff.
The 18 dB correction also fades out before self-oscillation. Drive's curve and gain stay the same.

Each filter is cleared once the VCA has closed, so a gate after silence starts it clean, however long the note before
it was held. (Before 0.8.1, after a gate held until its filter envelope had died away, about 1.3 s at the default
Decay, as a long note in Mode: Notes or a long slid gate, the next attack began on the old note's filter state and
differed from a clean start by up to 0.15 for its first 7 – 20 ms.)

Calibration: the 303's service notes ask for the resonance to sit at about 500 Hz with Cutoff at its middle and
Resonance full. Each filter is placed so (Env Mod at 0; the tests play C1 and find the strongest harmonic at 490 Hz,
the nearest to 500 of C1's, in all three). Cutoff's text is the frequency you hear as the edge, worked out from the
filter's response with Resonance as it is and Env Mod at 0: the top of the passband (3 dB under its highest point)
for Diode and 18 dB, the band's lower edge for Twin Peak. So with Resonance at 0 a Diode Cutoff at its middle reads
51 Hz, at 60 % 490 Hz. (Env Mod lowers the floor further, as on the 303; the mod wheel raises it.)

### TB-3PO

| Control | Range | The applet's |
|---|---|---|
| Mode | Sequence / Notes | — (new). The sequencer on or off. **Sequence** plays the voice, and pads 1-16 play its steps (see [MIDI notes and pads](#midi-notes-and-pads)). **Notes**: your MIDI notes play it instead, the pads too, chromatic (see [Mode: Notes](#mode-notes)); TB-3PO goes on counting unheard, so switching back lands in time. |
| Seed Mode | Random / Locked | New instances start **Locked**. **Random**: every reset picks a new seed (a new pattern); the Seed shows it. **Locked**: the seed stays. |
| Seed | 0000 – ffff | The 16-bit seed, shown in hex as on the module. While stopped, an edit updates the score immediately. During playback it takes effect on the next clock. |
| Regen | button | A reset pulse. Pressing Regen on the instrument panel explicitly picks a fresh seed, including in Locked mode. |
| Mutate | 0 – 100 % | — (new): at a reset that brings a new seed (Seed Mode: Random), only this share of the steps take the new seed's pattern; the rest keep the one playing, so the line changes a little each time. Which steps change comes from the new seed. 0 % is the applet. Seed and Seed Back give a seed's own pattern, not the mutated mix. The first step edit saves the mix as you hear it, as edits of its seed (in a scale with notes between the semitones, a kept note goes to the nearest one). Turning Density or Scale while stopped shows the seed's own pattern; turned back, the mix returns, unless you edited a step meanwhile: then the seed's own pattern stays, with the edit. |
| Seed Back | button | — (new): back to the seed before, and Seed Mode to Locked so the next Play keeps it. It remembers the last 16 seeds whose patterns played (a knob turned through seeds remembers only the ones that played); press again to go further back. |
| Density | -7 – +7 | Density. Its distance from 0 sets how many steps play (0: 10 %, ±7: all); left of +1, fewer different pitches and more repeated notes (-7: the root alone). |
| Scale | 128 scales | Harmonic Minor and Melodic Minor Asc follow the pentatonics in 0.9.28. Starts on Gunakri, as the applet does. |
| Root | C – B | The root, a step of the scale (a scale with fewer than 12 notes has that many roots). |
| Octave | -3 – +3 | The octave offset (one span of the scale). |
| Steps | 1 – 32 | The pattern's length. The pads reach steps 1 – 16; steps 17 – 32 are the sequencer's and Step Edit's wheel's (before 0.9.0, notes 52 on played them). |
| Gate | 10 – 95 % | — (new): how long a step's gate stays open, as a share of the step (50 %: the applet's half clock). A pad's step lasts as long. |
| Transpose | ±36 semitones | CV 1, quantized to the scale from C, as the applet does with its transpose CV. Since 0.9.0 no MIDI note transposes on the MPC: every key is a step pad, and the pads leave the transposition as it is. (On SP-16, a key outside its step pads adds to it while it is held, C4 as it is.) |

Saved scale selections keep their tuning. **6-ED2** and **Bohlen-Pierce =** recall as **Whole tone** and **13-ED (2 or 3)**, respectively. Host automation for **Folk**, **Japanese**, or either retired duplicate needs updating if it stores the old numeric value. If you open a new minor-scale patch in an older build, Harmonic Minor plays as Aeolian and Melodic Minor Asc plays as Dorian.

CV 2 (density) has no control of its own: a host's automation of Density does what it did.

Pitch bend (±2 semitones) and the mod wheel (up to 3 octaves more cutoff) work in either mode: from a keyboard, or from
the MPC's faders (Melodee's fader can send both to a plug-in track). Reset all controllers (CC 121) centres both.

### The clock

| Control | Range | What it does |
|---|---|---|
| Clock Div | 1/2 – 1/64, with triplets | One clock a step, on every multiple of this from the song's top while the host plays. 1/16 by default. Changed while playing, the clocks count on the new grid from there (from where they got to, while the place is held behind them); one due on that frame comes. |
| Swing | 50 – 75 % | The second clock of each pair comes late, at that share of the pair, as an MPC's swing does (66 %: a triplet shuffle). A swung step's gate is half of its own length. Melodee's own swing moves only its notes, so set this to match. |
| Reset | Play / 1, 2, 4, 8 Bars / Off | The applet's Regen input. **Play**: a reset when the host starts. **N Bars**: a reset on every N bars from the song's top; a Play or a jump between them places the pattern as if it had run from the last one. **Off**: only Regen resets. |

A loop that wraps inside a block is told only at the next block (Melodee tells the song's place at its own blocks,
even when it plays a plug-in in smaller parts), so the clocks run on to the loop's end, which is its start: the clock
played there stands for the downbeat, and the pattern does not step twice (a bar reset the downbeat would have made
comes when the host tells, at most a block late). A tempo change inside a block moves the host's place a few frames
from where the clocks counted: followed as it is, no clock played twice.

So does a place a little off its line, either way, by up to a 64th note: hdslaveOS works the place out from its
ticks, so a swung tick, a tick on a block's edge or MTC's trim puts it up to 0.0021 of a quarter off from block to
block, and a plug-in two tracks play is run twice a block (its next block's first call told a block back). A step back
holds the clocks already played until the song is past them again. Before 0.8.2 a step back of more than the call's
own frames counted as a jump: with the calls in parts, at slow tempos or run twice a block, a clock could come twice or
be lost and the pattern step out of place (at 40 BPM with the place up to 0.002 of a quarter off, only the first 9 of
65 notes stayed in place). A move of more than a 64th note is a jump, as before (exactly a 64th, as hdslaveOS has it,
is not), and so is one on past two clocks (Swing 75 at 1/64): the clock the song landed on comes, and the pattern steps
once, not twice on one frame.

## MIDI notes and pads

This section describes the MPC Sample build. The SP-16 build keeps a window of step pads from note 60. On macOS and Windows (CLAP and VST3), every key transposes the pattern in Mode: Sequence, and there are no step pads ([desktop MIDI](mac-clap/README.md#midi)).

The plug-in carries Melodee's drum map (`"pad_layout":"drums"`, sixteen voices **Step 1** – **Step 16** on notes
36 – 51). With it, hdslaveOS plays a plug-in track on Slink as **Drums**: pads A01 – A16 send notes 36 – 51 whatever
the track's octave, key or scale, pad 1 at the bottom left, and the Keys page names them. **−** / **+** then move the
**bank** instead of the octave: bank B sends 52 – 67, C 68 – 83, D 84 – 99.

**The bank rule (Mode: Sequence).** Every key is read as a step pad: its slot is (key − 36) mod 16, and its bank
(key − 36) / 16 rounded down, held to −2 .. +3. Each bank plays the same sixteen steps, an octave apart: bank B one
octave above A, C two, D three.

**Sequencer on (Mode: Sequence): pads 1-16 play steps 1-16, on any bank; off (Mode: Notes): the pads play notes.**

- **A pad plays its step once**, as the sequencer plays that step: its pitch (with the scale, root, octave, its own
  octave jump and the transposition, plus 12 semitones a bank), its accent (or the pad's, hit at velocity 100 or
  more), for Gate's share of a step at the tempo, at once (no slide). A rest plays too. Use it with the host stopped to
  hear a pattern step by step, or while it plays. Bank B's pad 1 (52) plays step 1 an octave up: never another step,
  never silence.
- **Nothing moves.** The play head, the seed, Seed Back's memory and the transposition stay as they were. While the
  host plays, the sequencer's next step takes the voice back, as it would have played. A pad hit on the very frame a
  step comes (Play, say) gives way to that step.
- **The pattern that will play.** Changing Seed while stopped updates the score and the steps you can audition. Density and scale-size edits take
  effect on the next clock. The pads already audition the steps that clock will play.
- **Letting go does nothing**: the step plays to its end. A pad hit again while its step sounds strikes again (both
  envelopes from the start). Two pads at once (in one block): the louder plays, once; on a tie, the later. A host's
  choke of the pad, or All Sound Off (CC 120), stops it; all notes off (CC 123) does not. All Sound Off (and a choke
  of every key) also stops a sequencer gate still sounding, slid steps included, until the next step.
- **Steps over 16** have no pad: the pads stay on steps 1 – 16 in every bank, so that an unnoticed − / + never moves a
  pad to another step. To hear steps 17 – 32 on their own, turn Step Edit's wheel while stopped: each plays as the wheel
  reaches it.
- **No note transposes.** The Transpose knob does.

What the bank rule replaced (0.8.2 and before): in Mode: Sequence, notes 36 – 51 were the step pads, notes 52 on
played steps 17 on when Steps was over 16, and every other note transposed the pattern from the next step (C4 as it
is), held until the next note. A − / + on the MPC therefore turned the pads into transposing notes.

Mode: Notes is untouched: the keyboard below, chromatic, every note at its own pitch, as in 0.8.2 to the bit. Pads
A01 – A16 play C2 – D#3; on bank B, pad 1 (52) plays E3, 16 semitones above pad 1 of bank A, and so on up.

On **SP-16** (DriftOS) there are no banks: notes 60 – 75 (up to 91 with a longer pattern) audition the steps, any other
key transposes the pattern while it is held, and Mode: Notes is chromatic ([the SP-16 key map](#sp-16-keys)). The macOS and Windows build (`mac-clap/`) keeps its own engine
and its keyboard mapping as before: a desktop keyboard has no banks.

## Mode: Notes

Melodee's notes (its roll, its pads, a keyboard) play the voice, the way MIDI-played 303-style synths do:

- A note on its own opens the gate (both envelopes start) at its pitch: C2 (MIDI 36) is the sequencer's 0 V.
- A note played while another is held glides to its pitch with the Glide (whatever Slide is set to) and keeps the
  gate open: no new envelope, as a 303's slide.
- A note at **Accent From** or louder is accented: from velocity 100, or 101 for a new Slink on SP-16.
- A key played again while it is still held (a host retriggering it before its note off: Melodee then sends a single
  note off for both) is a new note, as if let go first: on its own it strikes again, both envelopes from the start at
  its velocity; over another held key it glides as above. Its one note off lets it go. (Before 0.4.4 it ran into the
  note before, with no new envelope.)
- Letting go of the newest note glides back to the newest one still held; letting go of the last closes the gate.
- A note let go on the frame it started (hdslaveOS sends a note shorter than its 128-frame block that way, its on and
  off together), struck or slid to over a held one, sounds for 128 frames, as a note one block long; then the voice
  glides back to the newest key still held, or the gate closes. A choke ends the short note at once. All Notes Off
  and All Sound Off release the notes on their MIDI channel. Switching Mode closes the gate. (Before 0.8.1 it played nothing.)
- The host stopping does not stop a held note. Switching Mode stops the note sounding.
- Since 0.9.33 a key sent again under a note id of its own strikes again, even while another key is held, and each of
  the two ends with its own note off.
- **On SP-16**, since 0.9.33: a chord (its notes on one frame) strikes once, at the last note's pitch, with no glide
  between its notes. On the MPC every event of a block arrives on its first frame, so notes that share one still glide
  there, as before.

Tuning, the voice's knobs and Accent work as in TB-3PO mode; Transpose, Octave and the pattern's settings do not.

## How TB-3PO plays

A reset makes the pattern from the seed (a new seed first, in Random mode) and goes back to step 0. Each clock moves
to the next step, so the first step played after a reset is the pattern's second (index 1), as on the module. A step
plays its note if it is gated; a gate lasts half a clock, unless the step slides, when it stays open into the next
step (legato: no new envelope, but the step's own accent and decay). Accented steps send the voice a 5 V gate. The
pattern holds 32 steps of notes, gates, slides, accents and octave flags; Steps sets how many play.

The pattern is made again from the seed at the next clock when Density, the scale's number of notes or the seed
changes during playback. A seed edited while stopped updates the pattern immediately. Root, Octave, Transpose and a scale of the same size only move its pitches.

### What the module does, kept

These come from the applet's code and are kept so the plug-in plays what the module plays:

- **Slides only go down.** The applet's slide was meant as an exponential glide; its integer arithmetic moves down by
  3/128 semitone each 1/16666 s (an octave in about 31 ms) and never moves up: a step slid into from below holds the
  step before's pitch. The **303** mode glides in both directions.
- **Some low notes drop an extra octave.** The quantizer gives a note exactly a whole number of octaves below the
  root (an octave-down root note, or the root with Octave below 0) one octave too low, plus whatever note a longer
  scale chosen earlier left in its table.
- **Octave flags drift from their steps.** The octave-up/down bits move on only for new notes, but are read by step.

### Where it differs from the module, and why

- **Steps land on the clock.** The applet waits 2 ms after a clock for its CV inputs to settle; here the inputs are
  exact.
- **The gate's length comes from the tempo.** The applet measures half a clock from the last two clocks: the same
  while the tempo holds (on the module the first note after the clock starts is long).
- **While stopped, an edit updates the score immediately. During playback it takes effect on the next clock.** On the module a typed-in seed waits for a Regen pulse (its later
  firmware changed this too).
- **The host stopping shuts the gate.** The module would hold a sliding step's gate until the next clock.
- **A scale change requantizes the transposition.** The module's quantizer keeps the cell it chose in the old
  scale until CV 1 moves out of it; here CV 1 is a knob and a held note, so the held transposition is quantized
  into the new scale at once, as if it had just been played there.
- **Root keeps its knob.** The applet moves its root setting into a shorter scale's range; here the knob stays and
  the root used is limited.
- **The tempo is held to 1 – 1000 BPM.** A host that told 0.0001 BPM (or none, or an endless one) would overflow the
  gate's frame count, or make every clock due at once: the sequencer and the pads take their tempo clamped, so an
  absurd setting plays as at the nearest bound. No real tempo moves.

## The screen

The controls below apply to Slink 0.9.23 for MPC Sample.

Slink’s MPC panel opens in **Press Plate**: a stamped cobalt and aluminium panel with a lime melting smiley, whose drips jump on a
four-step downbeat or an accented gate. A wide blue-chrome Slink wordmark fills the header. The silver surfaces have a fine horizontal grain, with antialiased labels and readouts. The three satin-chrome dials have a white pointer and a cobalt value arc. **Blacklight Transfer** pairs the chrome title with a navy header, a glossy lime smiley ticket and a recessed pitch roll. Antialiased type and shaded control panels carry across the dark pages.
On CLOCK, select THEME and Push to switch. Push again to go back. The theme holds for this
instance on every page, in Edit and Stage, until Melodee restarts; projects and presets keep only the sound.

- **PATTERN**, TB-3PO's own screen: the seed (locked or random), the transport and the step in the dark window; then
  the scale, root, octave, density and division; then one column a step with its number, nearest note, gate (a
  filled block; a rest is hollow), accent (a diamond) and outgoing slide (an arrow), the playing column lit. A
  32-step pattern stacks two banks of 16. The wheel dials the seed and locks it, so the pattern you dial is kept; a stopped edit updates the score immediately. During playback the window reads PENDING until the next clock; Push is Regen;
  Seed Back is a row of SEQUENCER. K1-K3: Cutoff, Resonance, Env Mod. [docs/screen.md](docs/screen.md) has the details.
- **STEP EDIT** opens with Minus from Pattern. Turn the wheel to select any active step, including steps 17–32. K1 sets pitch, K2 sets accent and K3 sets slide. Shift + wheel changes pitch by one semitone. Push toggles the gate. In Sequence mode the pads play steps 1–16; steps 17–32 have no pad, so while stopped each plays as the wheel reaches it. Plus returns to Pattern. The first edit locks a random pattern to its seed, and keeps a mutated one as it plays. Projects save these edits, and the physical pads keep their bank and octave assignments. hdslaveOS and Melodee keep Shift + Push (Back) and Shift + Minus or Plus (undo, redo) for themselves; from a host that sends them, Shift + Push is Seed Back on PATTERN and plays the selected step here while stopped, and Shift + Minus or Plus changes pitch.
  Since 0.9.32 the MPC's **MUTE** key also toggles the gate and **ERASE** clears the step (pitch, gate, accent and slide). Slink takes the two keys on this page alone, on a host that offers them (hdslaveOS, Melodee 1.1). Not yet run on the MPC.
- **VOICE** and **TONE**: the voice's knobs, beside the filter's response (Cutoff's reading marked). VOICE ends with the cutoff LFO. TONE ends with the pitch LFO.
- **SEQUENCER** and **CLOCK**: SEQUENCER pairs its settings with the score. On the silver CLOCK page, Clock Div, Swing, Reset and Theme sit above a full-width score.

On a list the controls are hdslave Machine's: the wheel moves a row; Push edits it (the wheel then changes it: a
choice a step, a knob 1/128, 1/1024 with Shift; Push again leaves), or presses a button; Minus / Plus change group
(while editing, a choice or a whole number a step, a knob a sixteenth of its range); K1-K3 turn the cursor's row and the two under it, with Melodee's takeover
(a hollow mark shows where to move a pot). Hold Shift for these. Another host never asks for the page.

## Presets

| Preset | Seed | Patch |
|---|---|---|
| Default | 3039 | Gunakri, density +5, 16 steps. Play restarts the same pattern. |
| Acid Line | 5a17 | Aeolian, density +5, low cutoff, high resonance and accent. |
| Root Pulse | 0303 | Semitone, density -7: every step plays, the root alone, with octave jumps and full accent. |
| Square Lead | beef | Phrygian, square wave an octave up, the 303 glide. |
| Dub Steps | 1d0b | Dorian, density +3, 12 steps an octave down, long decay. |
| Note Bass | — | Mode: Notes: a dark, resonant bass to play from Melodee's notes (glides and accents as above). |
| Velvet Saw Alt | — | Play MIDI notes for a rounded saw bass. Low resonance and a longer decay leave room for a lead. |
| Wire Square Alt | — | Play MIDI notes for a high, resonant square sweep. The lower volume keeps accents in check. |

All the TB-3PO presets lock their seed, so they play the same pattern every time.

The last two patches use the diode ladder. Their settings were tuned against the octave-band balance of
recorded acid bass lines, with a separate set of loops used to check the result. Both run entirely in the synth.
Use **Note Bass** for the original MIDI sound. Choose **Velvet Saw Alt** or **Wire Square Alt** for alternate voicings. All three use the same MIDI note mode.

## Cost

The benchmark recorded at `d03ba80` used the following instructions per 128-frame block at 48 kHz, measured with the four-second Callgrind benchmark (`tools/bench.sh`).

| Case | Instructions | Share of a block on one A55 core |
|---|---|---|
| Worst: every step gated at 1/64, full resonance, accent and decay, sliding | 33,711 | 0.70 % |
| The same through Twin Peak (two ladders), Drive full | 41,853 | 0.87 % |
| The same through 18 dB, Drive full | 32,548 | 0.68 % |
| Twin Peak, full Drive, both LFOs at full depth | 57,719 | 1.20 % |
| Typical: the default patch | 20,548 | 0.43 % |
| Stopped | 619 | 0.01 % |

The voice runs at the host's rate. A sounding sample costs one exp2 for the cutoff and one division: the diode
ladder's zero-delay solve has five denominators that are polynomials in the cutoff, so their reciprocals come from
one division of their product (about 107 cycles a sample on llvm-mca's Cortex-A55 model, against 140 with a
division each). The pitch's exp2 runs while the pitch slides, Tuning moves, or the pitch LFO is active; with the VCA shut only the
envelopes run, then nothing. The voice's sample is compiled into the run's loop rather than called. A pad costs
nothing until it is hit (then a step's pitch, or a pattern made again once when one waits for its clock).

<a id="freesp16-on-sp-16"></a>
<a id="hdslaveos-sp16"></a>

## DriftOS

**[The SP-16 guide](docs/control-guides/sp16/README.md)** has the install steps, the key map, the pages and the encoders. The release ZIP carries it in `Slink/docs/`.

From 0.9.33, unzip the release on your computer and drag `Slink.clap` and the `Slink` folder into the `Plugins` folder at the root of the USB stick. From an earlier ZIP, copy only the `.clap` file into that folder: its own `Plugins` folder would replace yours on a Mac and delete your other plug-ins. Then open **Track Type → Plugin → Select Plugin → hdslave Slink → Open UI**. From 0.9.33 the plug-in is `Plugins/Slink.clap`. It replaces `Plugins/TB-MPC-3-P-0.clap`, the name until then: **delete that file** when you update. The id inside is the same, so projects find the new file. Older projects retain their saved settings and single-seed edits. Projects that predate the LFO shape controls open with sine waves.

**Pattern** opens first. Turn SELECT or tap a numbered header to select a step. The first four bottom encoders edit its pitch, gate, accent and slide. Pitch reads as a note and octave. Press SELECT while stopped in Sequence mode to audition it. Drag a pitch mark or note key vertically to change pitch, or paint across a Gate, Accent or Slide row. The first manual edit locks a random pattern to its displayed seed. Pattern and Perform share each seed’s step edits. A fresh seed starts at its generated pitches. Returning to an edited seed restores its notes, including after a project reload. For a long pattern, tap the large step counter to switch halves.

**Perform** has two touch pads above the sequence. Drag the left pad to change cutoff and resonance against the filter response. The right pad controls Env Mod and Decay. Its glow follows the filter envelope, and a faint crosshair marks the touch position. The sequence uses one row for up to 16 steps and a second for longer patterns. Turn SELECT to browse. Tap a step, or press SELECT on the highlighted step, to frame it in blue. Turn to change its pitch by semitones. Press SELECT again to browse. The fixed pitch scale makes each edit visible against its neighbours.

**Pattern Generation** is available from every page. Tap **Edit** beneath **Regen** to put Seed Mode, Seed, Mutate, Density, Scale and Root on the bottom encoders. Edit starts off whenever the screen opens. Tap it again to return to the page’s encoders. **Play** starts a local preview at the host tempo. **Stop** ends it. Starting the host transport takes over and the button reads **Sync**. Tap the seed value to go back, drag its barcode to adjust it, or tap **Regen** for a fresh seed.

**Compact view.** Tap the smiley at the top right to fold the artwork away. The header becomes one strip with the SLINK wordmark and seed on one key, a framed crown, the step counter, **Play**, **Regen** and **Edit**, and every page gains 66 pixels of height: the Perform pads, the Voice and LFO graphs and the Pattern pitch rows grow into it. The lightning stays in the footer. Tap the smiley again to bring the artwork back. The view lasts while the plug-in stays loaded; projects do not store it. [Pictures of all six compact pages](docs/screen.md#compact-view).

**LFO** has separate pitch and cutoff pads. Tap a single-cycle waveform to choose sine, triangle, square, rising ramp or falling ramp. Drag horizontally for rate or vertically for depth. Tap the X or Y lock to hold that axis. With one axis locked, the other moves at quarter sensitivity. The assigned encoders still cover the full range.

**Voice** plots the filter response. Drag across the graph to change cutoff, and upward to increase resonance. Peak Spread is available with Twin Peak. Touch the tabs to change pages. Desktop preview hosts that support Slink’s pointer extension also let you right-click a step to press SELECT at that position and use the wheel for a detent.

On **Slide**, tap **TB-3PO** or **303** above the pitch ribbon. The connectors preview the first 60 ms of each slide. Thin blue bars show the gate fraction and violet bars mark gates held through a slide. Drag **Gate Length**, **Octave** or **Transpose** to edit it directly. **303 Time** is active with **303** slide or in **Notes** mode.

On **Clock**, the timing ruler marks each step pair. The dim line shows its straight midpoint and the blue tick moves with **Swing**. Wider ticks mark four-quarter-note boundaries from the start of the pattern. Drag **Division**, **Swing**, **Reset**, **Steps**, **Mode** or **Accent From** to change it.

| Bank | Encoders 1–6 |
| --- | --- |
| Perform | Cutoff, Resonance, Env Mod, Decay, Accent, Volume |
| Voice | Waveform, Tuning, Filter, Peak Spread, Drive, Accent Decay |
| Slide | Slide, Slide Time, Gate, Octave, Transpose |
| LFO | Pitch Amount, Pitch Speed, Cutoff Amount, Cutoff Speed, Pitch Shape, Cutoff Shape |
| Pattern | Pitch, Gate, Accent, Slide |
| Pattern Generation | Seed Mode, Seed, Mutate, Density, Scale, Root |
| Clock | Clock Div, Swing, Reset, Steps, Mode, Accent From |

The panel supports the sp16plugins 0.2 screen and remote-control extensions and the version 1 screen fallback.

While stopped, turning **Density** updates the displayed steps immediately. Press SELECT on Pattern to audition the note shown. During playback, the grid follows the sequencer as it applies Density on the next clock.

<a id="sp-16-keys"></a>

**Sequence or Notes.** The switch in the footer of every page says what plays the voice, and one tap changes it. New instances start in **Sequence**, so a player who wants Slink to play their own notes taps **Notes** first. Saved projects keep the mode they have.

| Key (MIDI note) | Mode: Sequence | Mode: Notes |
| --- | --- | --- |
| 60 – 75, or up to 91 with **Steps** above 16 | Plays its step once, the play head staying where it is | Its own pitch |
| Any other key | Shifts the running pattern from the next step while held. The newest held key sets the shift. | Its own pitch |

**Sequence transpose limits.** Slink adds the held key’s offset from MIDI note 60 to the
**Transpose** knob setting. It limits the sum to **−36 through +72 semitones** before
quantizing to the selected scale. With **Transpose** at 0, MIDI notes 0 and 24 reach the
same lower limit. Release all transpose keys to return to the knob setting.

While Sequence is on, the lit key says for a moment what a note from the host did: **Step 5**, or **Key -12** for a transposition. In Notes the controls that only shape the pattern look asleep and still turn, and the Pattern page says that the pattern is off. A step pad hit at velocity 100 or more is accented, and a note in Notes from **Accent From**, 101 in a new Slink.

The physical pads play the steps in the host’s **Scale** pad mode with the chromatic scale, centre window and zero key shift. On Pattern in Sequence mode, tap a numbered header to select a step. Press SELECT while stopped to hear it, or scrub across the headers to hear successive steps. **Regen** resets the generator and **Seed back** recalls a previous seed. The eight factory patches are under the host’s **Presets** menu.

The freesp16 toolchain builds and tests the device plug-in with this command.

```sh
docker --context colima run --rm --ulimit stack=268435456 -v "$PWD:/work" -w /work \
    sp16-toolchain:gcc11-egl make -j2 sp16-test
```

The output is `build/sp16/Slink.clap`. The test loads that binary under Cortex-A9 QEMU and checks 87 audio fingerprints against the SP-16 reference. The DriftOS Linux preview also exercised the custom page, saved-project recall, pad audio and transport playback. Physical SP-16 playback and real-time load await a unit trial.

**0.9.28** keeps the 0.9.27 SP-16 voice render. On MPC Sample and desktop, a settled release batches the same envelope steps up to the next knob update instead of calling the per-sample idle path. Callgrind on the MPC build, 375 blocks of 128 frames, counted 623 instructions after stopping (630 without the batch), 15,375 on a typical sequence (16,405), and the same 40,044 and 56,009 on Twin Peak and both-LFO playback. Audio fingerprints were unchanged: 77 on MPC Sample and 85 on SP-16, 0 changed and 0 new.

<a id="sp-16-0933"></a>

### SP-16 0.9.33

- **A transposing key ends with its note.** Before, a key played outside the step pads moved the pattern until another such key came or the plug-in was loaded again, and nothing on the page said so. Now its note off, a choke, All Notes Off, a reset or a change of Mode ends it, and the pattern plays as if the key had never been sent.
- **Mode in sight.** The **Sequence | Notes** switch on every page, the word on what a key did, and controls that look asleep when they cannot be heard.
- **Notes as they are sent.** A chord is one strike at its last note. A repeat of a held key under a new note id strikes again, and each ends with its own note off.
- **A host's steps on the pattern's own.** A step key sent with a step of the running pattern could reach Slink one frame before it: it ticked through the pattern's rests and struck its slides again. The pattern's step is now the only one heard.
- **Decay in Notes.** DriftOS plays a step nobody gave a velocity at 100, which was an accent, and an accent takes Accent Decay: every note was accented and Decay did nothing. **Accent From**, on encoder 6 of Clock, sets the velocity an accent starts at. A new Slink starts at 101. A project saved before it keeps 100 and its sound.
- **Pitch bend.** The wheel or strip of a host that sends CLAP notes (channel-wide Tuning, as DriftOS does) bends the voice, as MIDI pitch bend does.
- **Track transpose** (`org.sixteen.transpose/1`): a host that supports it hands Slink its track transpose. The value moves the pattern, the step pads and Mode: Notes alike by semitones, on top of Scale and Transpose, and the keys go on picking the same steps. Notes already sounding keep their pitch. At 0 the sound is the same to the bit.
- Each tap on a tab suggests that page to the host's encoders again, the page already shown included.
- The file is `Plugins/Slink.clap`, the ZIP carries an SP-16 guide, and the code of the MPC's page is no longer compiled into this build.

The one new parameter is Accent From. No preset changed, and saved projects load as they were. Four of the SP-16 fingerprints moved, all of them step-pad scenarios that also send a transposing key: the key's transposition now ends with it. The MPC Sample build's recorded sounds are unchanged; there too, a held key sent again under a note id of its own strikes again, and a host that sends no ids hears no difference. 0.9.33 has run under Cortex-A9 QEMU only, not on a physical SP-16.

### SP-16 performance

Slink 0.9.31 on SP-16 checks four oscillator samples together between transitions. It advances phase
in the same order and marks only samples that need the ladder correction. The diode filter checks the group
before processing individual edges. All 87 corrected audio fingerprints stayed identical.

Cortex-A9 QEMU counted guest instructions around the CLAP process call at 44.1 kHz, 64 frames per block.
A four-bar bass line at 125 BPM with 70% Drive, 32% Cutoff, 66% Resonance and 15% Env Mod gave the following
results over 5,292 blocks. The maximum is the busiest single block.

| Diode | 0.9.30 mean | Corrected mean | Optimized mean | 0.9.30 maximum | Optimized maximum |
| --- | ---: | ---: | ---: | ---: | ---: |
| Square | 13,557 | 15,087 | 12,382 | 19,306 | 18,710 |
| Saw | 12,729 | 14,582 | 12,411 | 18,245 | 18,693 |

Compared with 0.9.30, very high pitches and short spans still cost more. MIDI 127 added 10.6% on average
and repeated Cutoff events one sample apart added 2.8%. Stopped playback was unchanged. These counts
measure emulated work. Physical SP-16 timing remains unverified.

In **0.9.27**, a second SP-16 Cortex-A9 pass tightened 32 B cache-line packing and `.text.hot.*` placement across `Plugin`, `Engine`, `Voice`, and `StepEditProject`, added chunked silent envelope decay, in-place NEON LFO tile evaluation, 4-sample NEON filter/drive rendering (with a pure-scalar VFP fallback when the host enters with non-RN FPSCR rounding), compact palette-indexed `StormRimCache` (`.bss` reduced from 12,412 B to 2,804 B, −77.4%; `.text` is 217,856 B vs 186,440 B), a 12-instruction Thumb-2 `strd` RLE literal decoder, zero-`snprintf` exact parameter/readout formatting, incremental header/footer tab repainting on page switches, fused single-pass banded curve rasterizers (`traceVoiceBand` with precomputed `coreOnGlow` and `traceLfoBand`), zero-overdraw plate/key/score rendering, value-only readout slicing, and binary search across all three filter modes in `cutoffEdgeRatio`. All 85 SP-16 audio fingerprints remain bit-identical (`0 changed, 0 new`) and all 1,286 tested panel frames remain pixel- and dirty-rect-identical (`0` violations) to released `sp16-v0.9.26` (baseline SHA-256 `42b2e166cacf4e977d5fba39645c0d861c791ae98df5f6c5215919868507e9b1`, 0.9.27 SHA-256 `93681dd278adaff7d0af4aaa0eea9f56415b56ba6d47925cf51af37b0a327598`).

Under Cortex-A9 QEMU with a simulated 32 KiB 4-way 32 B-line L1I/L1D model (`CACHE_LAYOUT=slink`, verified on a second stack alignment; 64-frame audio callbacks at 44.1 kHz with L1 flushed between callbacks; 780×285 `screen/2` panel renders over 40 frames):

| Scenario | 0.9.26 insns | 0.9.27 insns | Delta | L1D misses | L1D delta | L1I misses |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Audio · Stopped | 703.0 | 568.0 | −19.2% | 71.0 → 49.0 | −31.0% | 97.0 → 74.0 |
| Audio · Typical sequence | 6,608.1 | 4,355.9 | −34.1% | 77.4 → 60.6 | −21.7% | 112.8 → 106.4 |
| Audio · Dense 303 sequence | 16,036.5 | 12,826.0 | −20.0% | 87.4 → 77.8 | −11.0% | 154.5 → 154.9 |
| Audio · 18 dB + Drive | 14,878.1 | 11,991.2 | −19.4% | 87.9 → 77.9 | −11.4% | 163.3 → 163.1 |
| Audio · Twin Peak + Drive | 15,815.4 | 13,955.2 | −11.8% | 88.9 → 80.6 | −9.3% | 166.7 → 193.7 |
| Audio · Twin Peak + both LFOs | 21,899.2 | 18,256.4 | −16.6% | 107.5 → 96.7 | −10.0% | 199.2 → 256.6 |
| Audio · Twin Peak + LFO shapes | 22,309.0 | 17,856.1 | −20.0% | 107.3 → 96.7 | −9.9% | 187.6 → 255.8 |
| Audio · Notes MIDI | 20,498.7 | 17,623.0 | −14.0% | 97.0 → 86.9 | −10.4% | 206.4 → 229.3 |
| Audio · Automation split | 76,488.6 | 72,093.3 | −5.7% | 166.7 → 159.1 | −4.6% | 458.7 → 419.2 |
| Audio · Regen | 15,369.4 | 11,982.9 | −22.0% | 87.8 → 77.5 | −11.7% | 154.4 → 151.5 |
| UI · Pattern full animation | 200,721.5 | 142,971.9 | −28.8% | 6,220.2 → 5,981.3 | −3.8% | 4.5 → 4.3 |
| UI · Pattern compact animation | 267,480.9 | 191,941.2 | −28.2% | 2,541.1 → 2,276.4 | −10.4% | 16.2 → 17.2 |
| UI · Perform envelope glow | 231,069.4 | 170,777.8 | −26.1% | 7,135.1 → 6,890.2 | −3.4% | 36.4 → 17.7 |
| UI · Perform XY drag | 455,493.0 | 301,917.4 | −33.7% | 13,010.2 → 10,781.7 | −17.1% | 251.3 → 120.6 |
| UI · Voice filter drag | 709,999.9 | 533,943.3 | −24.8% | 16,607.6 → 14,670.2 | −11.7% | 461.9 → 105.6 |
| UI · Voice Twin Peak drag | 689,634.9 | 525,887.7 | −23.7% | 16,558.0 → 14,664.8 | −11.4% | 454.2 → 122.5 |
| UI · LFO pad drag | 418,394.0 | 359,043.3 | −14.2% | 11,430.9 → 10,521.8 | −8.0% | 15.4 → 14.9 |
| UI · Slide playhead step | 336,733.4 | 254,937.4 | −24.3% | 9,716.4 → 9,429.8 | −2.9% | 125.2 → 84.1 |
| UI · Clock playhead step | 294,614.5 | 218,396.0 | −25.9% | 8,786.7 → 8,510.2 | −3.1% | 61.3 → 55.6 |
| UI · Page switch | 2,124,096.5 | 994,486.3 | −53.2% | 78,872.6 → 29,156.2 | −63.0% | 685.9 → 427.9 |

With warm L1 (`flush=0`), audio instruction counts match the table above, L1D misses stay at 0.0 across all 10 cases, and Automation split L1I misses drop from 43.9 to 4.7 (−89.3%). Peak single-frame L1D misses dropped from 71,243 to 21,694 (−69.5%) on Perform XY drag and from 88,635 to 42,672 (−51.9%) on Page switch. Physical SP-16 callback timing, frame pacing, and audio playback by ear remain unmeasured.

In **0.9.26**, audio DSP, cache layout, and panel rendering were optimized for the SP-16’s i.MX6 Cortex-A9 (32 KiB 4-way 32 B-line L1I and L1D, ARMv7-A VFPv3/NEON) while holding all 85 SP-16 audio fingerprints bit-identical to 0.9.25 and all 1,174 tested panel frames pixel-identical. The stripped binary’s `.text` section dropped from 237,048 B to 186,440 B (−21.4%). Under Cortex-A9 QEMU with a simulated 32 KiB L1I/L1D model (64-frame audio callbacks at 44.1 kHz with L1 flushed between callbacks; 780×285 panel renders over 40 frames):

| Scenario | 0.9.25 insns | 0.9.26 insns | Delta | L1I misses | L1D misses |
| --- | ---: | ---: | ---: | ---: | ---: |
| Audio · Stopped | 845 | 690 | −18.3% | 110 → 96 | 79 → 69 |
| Audio · Typical sequence | 15,361 | 8,953 | −41.7% | 135 → 122 | 89 → 78 |
| Audio · Dense 303 sequence | 31,337 | 16,120 | −48.6% | 178 → 153 | 94 → 84 |
| Audio · 18 dB + Drive | 31,079 | 14,958 | −51.9% | 181 → 162 | 95 → 85 |
| Audio · Twin Peak + Drive | 38,066 | 15,897 | −58.2% | 195 → 166 | 97 → 85 |
| Audio · Twin Peak + both LFOs | 67,603 | 21,990 | −67.5% | 230 → 198 | 105 → 104 |
| Audio · Notes MIDI | 38,983 | 20,398 | −47.7% | 220 → 199 | 102 → 95 |
| UI · Pattern full animation | 234,825 | 207,942 | −11.4% | 7.6 → 7.0 | 7,044 → 7,068 |
| UI · Pattern compact animation | 1,209,311 | 287,209 | −76.3% | 58.1 → 28.9 | 9,854 → 2,843 |
| UI · Perform envelope glow | 299,027 | 244,677 | −18.2% | 65.8 → 60.1 | 7,645 → 7,671 |
| UI · Perform XY drag | 1,612,935 | 498,177 | −69.1% | 769 → 441 | 19,986 → 14,456 |
| UI · Voice filter drag | 3,005,910 | 719,136 | −76.1% | 1,040 → 496 | 35,821 → 17,453 |
| UI · LFO pad drag | 757,728 | 425,699 | −43.8% | 181 → 20 | 19,518 → 12,269 |
| UI · Slide playhead step | 766,149 | 248,397 | −67.6% | 112 → 36 | 17,062 → 7,597 |
| UI · Clock playhead step | 750,673 | 249,047 | −66.8% | 104 → 35 | 16,315 → 7,696 |

Physical SP-16 callback timing and frame pacing remain unmeasured.

Compared with 0.9.21, 0.9.25 took 999 ARM instructions per 128-frame callback after stopping on an upward TB-3PO slide, down from 11,917 once the envelopes settle. With Twin Peak and both LFOs active, the average fell from 137,999 to 133,152. Typical and dense diode-filter playback rose by 0.10% and 0.24%, respectively. Cortex-A9 QEMU counted 375 callbacks per case at 48 kHz.

On Cortex-A9 QEMU, reading all 128 step controls took about 12,452 ARM instructions in 0.9.21, down from 58,626 in the preceding per-seed preview. Reading the 32 pitches took 1,730 instructions, down from 14,402. The host read all controls 100 times across a project containing 16 edited seeds and received identical values on both builds.

For the earlier 0.9.20 audio optimization, Cortex-A9 QEMU counted the following average ARM instructions inside Slink’s audio callback at 48 kHz and 128 frames per block. Each run used 375 blocks. The baseline is `5e2d831`.

| Patch | Baseline | Optimized |
| --- | ---: | ---: |
| Typical sequence | 46,486 | 28,058 |
| Dense 303 sequence | 102,675 | 59,800 |
| Driven Twin Peak | 154,471 | 73,637 |
| Driven Twin Peak with both LFOs | 246,500 | 137,289 |
| Stopped and silent | 923 | 1,011 |

A separate Pattern test advanced through 160 steps at 120 BPM and switched between the two banks of a 32-step sequence. With artwork time held fixed to isolate the playhead and selection, the average render fell from 244,372 to 84,587 instructions. The baseline and optimized framebuffers matched. Physical SP-16 timing remains unmeasured.

## Install

Slink was previously named TB-MPC-3-P-0. The CLAP and preset-provider IDs, preset keys and state format carry across the rename.

On macOS and Windows, install the CLAP, the VST3 or both from the [desktop ZIPs](#downloads). Each archive's `INSTALL.txt` names the folders.

Copy `build/Slink.clap` to the MPC's card as `Melodee/Plugins/hdslave/hdslave TB-MPC-3-P-0.clap`. The MPC archive keeps its previous device filename because projects can store the file path. On SP-16 the file is `Plugins/Slink.clap` from 0.9.33 on: delete `Plugins/TB-MPC-3-P-0.clap`, which it replaces ([DriftOS](#driftos)). Both hosts list a newly selected instrument as **hdslave Slink**. Replace an existing copy in place. Older projects may retain their saved track label.

Copy `assets/picker.png` beside it as `hdslave TB-MPC-3-P-0.png`: hdslaveOS 1.1 shows it in the Plug-ins picker. Other hosts
ignore it.

## Build

```sh
colima start melodee            # the Docker VM with Melodee's build images
./build.sh                      # builds build/Slink.clap and runs the tests
./build.sh sanitize             # the tests under AddressSanitizer and UBSan (build/asan)
tools/bench.sh                  # instruction counts (needs Melodee's melodee-profiler image)
make scales                     # remakes src/scales.h from tools/oc-source/ (any machine with Python 3)
```

The macOS and Windows CLAP and VST3 builds share the desktop source in this checkout. [Desktop build guide](mac-clap/README.md#build-vst3-macos)

`build.sh` runs `make` in Melodee's arm64 build image (Debian bookworm, g++ 12): the plug-in links libstdc++ and libgcc
statically and needs only the MPC's libc and libm.

## Tests

`make test` runs all three:

- `tests/reference.cpp` holds the port against the applet: `tests/applet.h` is the applet's `Controller()` and the
  code it calls, copied from the module's source with only the hardware replaced, ticked 16,667 times a second with
  clock and reset pulses. It checks the random numbers (against Park and Miller's published value) and the
  quantizer; the pattern of 13,860 seed, density and scale settings, field by field; and 192 whole runs with settings
  changed mid-run (density, scale, root, octave, length, the transpose CV, resets every bar): the same steps,
  pitches, slides and gate changes at the same frames, and the slide's pitch every tick. It also checks that a
  mismatch would be caught.
- `tests/host.cpp` loads the plug-in as a host does: ports, parameters and their text, state, presets, every note
  where the pattern puts it at several tempos and rates, gates half a step long, stop, restart and jumps, a loop
  wrapping inside a block and told a block late (every note where a song with no loop puts it, and the very sound of a
  host telling the wrap on its frame, in whole blocks and in Melodee's smaller parts, with Reset at Play and every
  bar), a tempo change inside a block, the place off its line (up to 0.002 of a quarter either way, also in parts;
  swing 60's ticks; run twice a block; at 127 and 40 BPM: every note where the pattern puts it) and moved back under
  and over a 64th note, Clock Div changed on a downbeat, a button pressed through a flush and one
  stamped past its block, the same output for any block size, Random and Locked seeds and Regen, Seed Back (locked and random, twice, with nothing to go
  back to), Swing (notes and gate lengths), Mode: Notes (a note's pitch, a glide without a new note, back to a held
  note, the accent at velocity 100, Accent From (its default in each build, its edges, a project saved before it), a key played again while held, TB-3PO silent, a switch back), Gate (20 and 90 %),
  Mutate (each step from the new seed's pattern or the old one's, as the new seed picks; 0 and 100 % whole; Locked
  unchanged; going on from an edited pattern, and from a project loaded over a mutated one), a step's switch turned after
  Density while stopped (also over a mutated pattern, with Density turned back), a mutated pattern's one step set back to
  the seed's own (it plays that at once), 200 random songs of play, stop, Mutate,
  Density, Scale, Steps, Seed Mode, step edits by parameter and page, saving and loading (after each move every step is
  held against the plain model in `tests/pattern_model.h`), pitch bend and the mod wheel (the same sound as Tuning and
  Cutoff turned as far; all notes off),
  transposing by knob, the accent, Cutoff, both slides, Drive (brighter as it turns, its level within
  -3 .. +6 dB of the dry voice), Slide Time (15 ms there, 600 ms under half way, 100 ms on), Accent Decay (and Decay's
  after a slide out of an accent), the filters (the 500 Hz calibration in each, Twin Peak's band, their levels,
  Cutoff's text by Resonance and Filter and the host asked to read it again), the screen's page (it draws, its
  controls set the values the host then hears, its buttons press; pictures in `build/screen-*.png`), the step pads
  (each of 16 steps, rests too, the same to the bit as Mode: Notes playing the step's pitch for Gate's share of a step,
  and on banks B, C, D, past D and below, an octave a bank held to -2 .. +3, Steps 24 too,
  accented as the step or the pad's velocity says, its note off doing nothing; the steps a pattern waiting for its
  clock will play; two pads on one frame; on, on, off; chokes, notes off and Melodee's silence; while the host plays
  and as it stops; the play head and the transposition left as they were, every sequenced note where and at the pitch
  it was; Play's frame and a clock's frame; keys outside 36 – 51 transposing nothing; Mode: Notes
  chromatic (52, 68, 84 and 35 at their own pitches, as 0.8.2) and the switches between the modes; the drum map in the binary (16
  steps on 36 – 51); any block size), the tempo's bounds (0.0001, 120, 1000, 5000 BPM and
  none, the sequencer and the pads: the same to the bit as at the nearest bound, and the output a number within full
  scale), the 0.5.2 fixes (All Sound Off closing a sequencer gate, a scale change requantizing the transposition,
  the seed told DONT_RECORD, nan and inf refused as text, a null flush, CC 121 centring bend and the wheel, a
  state settling as it lands over a sounding note, Play's window the same at every block size, a state from a
  newer version refused, and no rate at all), the 0.8.1 fixes (the attack after a note held until its filter
  envelope died the same to the bit as a clean one, in each filter; in Mode: Notes a note on and off in one block the
  same to the bit as one a block long, at any block size, on, on, off too, two keys at once, one slid to over a held
  note in either order of the offs, one over a key held on, and a choke, All Notes Off, All Sound Off, a new note or a
  Mode switch inside it), bounded output at random settings, and the demo renders of the presets.
- `tests/fingerprint.cpp` renders 87 fixed scenarios (each preset, the bench's patches, 24 random patches with Regen,
  MIDI and knobs moving, other block sizes and rates, stop and jumps with both kinds of reset, Swing, Seed Back, a
  MIDI line in Mode: Notes and a switch between the modes, Gate, pitch bend and the mod wheel, Drive, each filter and
  switches between them, Twin Peak's spread moving, 18 dB ringing, Slide Time, Accent Decay, random 0.4 patches, a
  loop wrapping inside a block in whole blocks and in parts, the step pads stopped and playing), every
  seed locked,
  and hashes every output sample's bits against `tests/fingerprint.txt`: work meant to keep the sound, such as a
  speed-up, must leave every hash as it is. A change meant to change the sound updates them with
  `make fingerprint-update` (inside the build image). The hashes hold for Melodee's build image and these flags.

`make sanitize` (`./build.sh sanitize`) builds all three and the plug-in with AddressSanitizer and UBSan and runs them,
every fingerprint scenario too: a report stops it.

## Credits

- TB-3PO: Logarhythm, for the Hemisphere Suite (Benisphere Suite), MIT license.
- The quantizer and its scales: Emilie Gillet (Mutable Instruments Braids), re-implemented by Bryan Head; the
  Hemisphere framework: Jason Justian. MIT license; see `licenses/MIT-oc-firmware.txt`.
- The diode ladder's linear model and the zero-delay ladders: Vadim Zavalishin, *The Art of VA Filter Design*.
- The screen's type: Departure Mono (copyright 2022–2024 Helena Zhang), Barlow SemiBold and Barlow Condensed Bold Italic (copyright 2017
  The Barlow Project Authors) and Michroma (copyright 2011 The Michroma Project Authors), each SIL Open Font License
  1.1 (`licenses/OFL-*.txt`). The glyph bakers are in `tools/ui_preview/`.
  The artwork's origins are listed in
  [THIRD_PARTY.md](THIRD_PARTY.md). The screen extension's headers, `src/melodee_screen.h` and `src/sample_screen.h`, are Melodee's (`melodee.screen/1`, Sample Plugin SDK), MIT.
- CLAP headers: MIT license, `third_party/clap/LICENSE`.

TB-303 is a trademark of Roland Corporation and MPC of inMusic Brands; this project is not affiliated with either.
