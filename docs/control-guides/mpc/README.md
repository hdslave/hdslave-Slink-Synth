# Slink controls on MPC Sample

Program acid lines with seeded patterns, individual step edits and independent pitch and cutoff modulation.

Interface version **0.9.25**. From Pattern, Plus opens Voice and Minus opens Step Edit. On a list, turn the wheel to a row. K1–K3 follow that row and the two below.

The pictures and their text show 0.9.25. Its Shift + Push and Shift + Minus or Plus don't reach the page: Melodee and hdslaveOS use them for Back, undo and redo. Seed Back is a row of the Sequencer list, Shift + wheel or K1 changes a step's pitch, the pads play steps 1–16, and while stopped each of steps 17–32 plays as Step Edit's wheel reaches it.

[![Slink on MPC Sample with labeled controls](overview.webp)](overview.webp)

<details>
<summary>Read the image labels as text</summary>

**Read and edit the acid pattern**

| Control | What it does |
| --- | --- |
| Seed | Turn the wheel to browse seeds. Push picks a fresh seed. Shift and Push recall an earlier one. |
| Note and gate | Each column is a step. The note row gives pitch and a filled gate plays that step. |
| Cutoff | On Pattern, K1 moves filter cutoff and K2 changes resonance. |
| Transport | The count shows the playing step and pattern length. |
| Accent and slide | A diamond accents a hit. The slide mark connects its pitch to the next step. |
| Env Mod | K3 sets the depth of the filter-envelope sweep. |

**Voice · cutoff LFO**

| Control | What it does |
| --- | --- |
| Amount | Sets cutoff sweep depth up to three octaves in either direction. |
| Speed | Set the cutoff LFO’s rate against the beat. |
| Shape row | Select LFO Shape at the bottom of Voice. K1 changes the waveform when this row is selected. |
| Wave preview | This capture has Square selected. Sine, Triangle, Ramp Up and Ramp Down are also available. |
| Filter response | The graph shows the filter at the base cutoff before modulation. |
| K1 assignment | The bottom card follows the selected row and shows its waveform. |

**Tone · pitch LFO**

| Control | What it does |
| --- | --- |
| Amount | Raise the pitch LFO amount for vibrato up to two semitones either way. |
| Speed | Set the pitch modulation rate independently of the cutoff LFO. |
| Shape row | Scroll to LFO Shape on Tone. Push to edit with the wheel or use K1. |
| Wave preview | Ramp Up is selected here. The rising line distinguishes it from the falling ramp. |
| Filter response | Tone shares the filter plot with Voice. The selected pitch waveform appears above it. |
| Pitch shape | This K1 assignment changes vibrato shape independently of the Voice shape. |

**Step Edit · change one note**

| Control | What it does |
| --- | --- |
| Step grid | From Pattern, press Minus for Step Edit. Turn the wheel to select a note. |
| Gate | Push to toggle the selected step between a note and a rest. |
| Pitch | K1 sets pitch. Shift with Minus or Plus changes it by a semitone. |
| Return | Press Plus to return to Pattern. |
| Audition | While stopped in Sequence mode, Shift and Push play the selected step. |
| Accent and slide | K2 switches step accent. K3 switches the slide into the next step. |

</details>

## Parameter sheets

[Pattern through Tone](#controls-01) · [TB-3PO sequencer through Step Edit](#controls-02)

<a id="controls-01"></a>

## Pattern through Tone

[![Slink control assignments for Pattern, Voice, Tone](controls-01.webp)](controls-01.webp)

<details>
<summary>Read the image labels as text</summary>

**Pattern**

| Control | What it does |
| --- | --- |
| How to use it | Turn the wheel to browse seeds. Push regenerates. Shift and Push recalls the previous played seed and locks it. |
| K1 · Cutoff | Move the filter’s cutoff frequency. |
| K2 · Resonance | Emphasize frequencies around the cutoff. |
| K3 · Env Mod | Set how far the filter envelope sweeps cutoff. |

**Voice**

| Control | What it does |
| --- | --- |
| How to use it | From Pattern, Plus opens Voice and Minus opens Step Edit. On a list, turn the wheel to a row. K1–K3 follow that row and the two below. |
| K1 · Cutoff | Move the filter’s cutoff frequency. |
| K2 · Resonance | Emphasize frequencies around the cutoff. |
| K3 · Env Mod | Set how far the filter envelope sweeps cutoff. |
| K1 · Decay | Set the filter-envelope fall time on ordinary notes. |
| K2 · Accent | Boost loudness and open the filter on accented steps. |
| K3 · Accent Decay | Set the filter-envelope fall time on accented notes. |
| K1 · Waveform | Choose a sawtooth or square wave for the oscillator. |
| K2 · Tuning | Transpose the oscillator up or down by as much as an octave. |
| K3 · Volume | Set the final output level. |
| K1 · Cutoff LFO Amt | Set the filter sweep depth, up to three octaves either side. |
| K2 · Cutoff LFO Speed | Set the rate of cutoff modulation relative to the beat. |
| K3 · Cutoff LFO Shape | Choose sine, triangle, square, rising ramp or falling ramp for the filter. |

**Tone**

| Control | What it does |
| --- | --- |
| How to use it | From Pattern, Plus opens Voice and Minus opens Step Edit. On a list, turn the wheel to a row. K1–K3 follow that row and the two below. |
| K1 · Slide | Choose TB-3PO pitch slewing or the 303 slide circuit. |
| K2 · Slide Time | Set the 303 slide time between connected notes. |
| K3 · Filter | Choose the circuit used to shape the oscillator. |
| K1 · Peak Spread | Set the distance between the Twin Peak filter’s two peaks. |
| K2 · Drive | Push the signal into saturation. |
| K3 · Pitch LFO Amount | Set vibrato depth, up to two semitones either side. |
| K2 · Pitch LFO Speed | Set the rate of pitch modulation relative to the beat. |
| K3 · Pitch LFO Shape | Choose sine, triangle, square, rising ramp or falling ramp for vibrato. |
| Accent From | The last row. In Mode: Notes, the velocity a note is accented from: 100 unless you change it. |

</details>

<a id="controls-02"></a>

## TB-3PO sequencer through Step Edit

[![Slink control assignments for TB-3PO sequencer, Clock, Step Edit](controls-02.webp)](controls-02.webp)

<details>
<summary>Read the image labels as text</summary>

**TB-3PO sequencer**

| Control | What it does |
| --- | --- |
| How to use it | Push Regen to pick a fresh seed. Push Seed Back to recall an earlier seed. Each seed remembers its own step edits. |
| K1 · Mode | Run the pattern or play the synth directly from MIDI notes. |
| K2 · Seed Mode | Lock the current seed or pick a fresh one on reset. |
| K3 · Seed | Recall the pattern and stored edits for this number. |
| K1 · Mutate | Set how many steps a random reseed replaces. Zero regenerates the full line. |
| K2 · Density | Move away from zero for more gates. Negative values repeat more pitches. |
| K3 · Scale | Choose the set of pitches available to the sequencer. |
| K1 · Root | Select the root degree within the chosen scale. |
| K2 · Octave | Transpose by whole octaves. |
| K3 · Steps | Set the pattern length from one to 32 steps. |
| K2 · Gate | Set how long the note stays open within a step. |
| K3 · Transpose | Shift the played pitches in semitones. |

**Clock**

| Control | What it does |
| --- | --- |
| How to use it | Scroll to Theme and push to switch between Press Plate and Blacklight Transfer. This changes the display for the session. |
| K1 · Clock Div | Choose the musical interval between sequencer steps. |
| K2 · Swing | Delay the second step of each pair to add swing. |
| K3 · Reset | Choose when the generator restarts its sequence. |

**Step Edit**

| Control | What it does |
| --- | --- |
| How to use it | Select any active step with the wheel. Push toggles its gate. Shift and Push auditions it while stopped in Sequence mode. |
| K1 · Pitch | Tune the selected step. |
| K2 · Accent | Switch accent on or off for this step. |
| K3 · Slide | Glide from this step into the following note. |

</details>

[Back to the project README](../../../README.md)
