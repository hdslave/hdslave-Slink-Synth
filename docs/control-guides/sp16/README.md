# Slink on SP-16

A 303-style bass voice with its own acid sequencer, for DriftOS. Version **0.9.34**.

## Install

Unzip the download on your computer. On the USB stick you start DriftOS from, open the `Plugins` folder (make it at the root of the stick if there is none) and drag `Slink.clap` and the `Slink` folder into it. If the computer asks, replace the older copies of these two. This guide and the licences are in `Slink/docs/`.

**Coming from a version before 0.9.33? Delete `Plugins/TB-MPC-3-P-0.clap`.** **SP-16 0.9.34** uses `com.hdslave.slink`. Back up projects and presets before upgrading. Open a copy in [DriftOS with project and preset migration](https://github.com/hdslave/DriftOS/commit/551c9fffe91e823f1a82366228bdad1638352390) or a later build. Your earlier user presets remain available. Saving an edit creates a copy under the new ID.

Open it with **Track Type → Plugin → Select Plugin → hdslave Slink → Open UI**.

## Sequence or Notes: what plays

Slink has a pattern of its own. The **Sequence | Notes** switch in the footer of every page says who is playing, and one tap changes it.

![The Pattern page in Mode: Sequence, with the Sequence and Notes keys in the footer](pattern.webp)

- **Sequence** (new instances start here): Slink's own pattern plays along with the host. Your keys do not play tunes. They pick steps or move the pattern, as the key map below says.
- **Notes**: your keys, the track's steps, its arpeggios and its generated patterns play the bass voice at their own pitches. Slink's own pattern is silent.

**You send notes and hear steps of a pattern instead?** Tap **Notes**. While Sequence is on, the lit key tells what each note did when it arrived: **Step 5** played step 5, **Key -12** moved the pattern an octave down.

![The Pattern page in Mode: Notes: the pattern's controls look asleep](notes.webp)

In Notes the controls that shape the pattern look asleep, because you cannot hear them: Seed, Regen, Mutate, Density, Scale, Root, Octave, Steps, Transpose, Gate, Clock Div, Swing, Reset and the Slide choice. They still turn, ready for when you switch back. The setting is saved with the project. It is also on encoder 5 of the Clock page, as **Mode**.

## The keys

| Key (MIDI note) | Sequence | Notes |
| --- | --- | --- |
| 60 – 75 | Play steps 1 – 16 once, without moving the play head. With **Steps** above 16 this goes on, up to 91 for step 32. | Their own pitch |
| Any other key | Shifts the running pattern from the next step while held. The newest held key sets the shift. | Their own pitch |

**Sequence transpose limits.** Slink adds the held key’s offset from MIDI note 60 to the
**Transpose** knob setting. It limits the sum to **−36 through +72 semitones** before
quantizing to the selected scale. With **Transpose** at 0, MIDI notes 0 and 24 reach the
same lower limit. Release all transpose keys to return to the knob setting.

In Sequence the pattern's own steps come first: a step key sounds until the pattern's next step, and one that lands right on a step of the running pattern is not heard. That is why a line of notes on the 1/16 grid does nothing there. Play it in Notes.

Middle C is 60. With the pads in **Scale** mode, a chromatic scale, the centre window and no key shift, the sixteen pads are keys 60 – 75.

**In Notes**
- One note at a time. A note played over a held one slides to it, and letting go goes back to the one still held. **Slide Time** sets the slide.
- Notes that only meet do not slide: each one strikes.
- A chord strikes once, at the last of its notes the host sends.
- The same key sent again strikes again, even while the first one is held.
- **A note at Accent From or louder is accented**, as the pattern's accents are. **Accent** sets how much. An accented note takes **Accent Decay**, the others **Decay**. Accent From is encoder 6 of the Clock page and starts at 101, just above the 100 that DriftOS gives a step without a velocity of its own. Projects from before it have it at 100, so they sound as they did. If Decay does nothing in one of them, turn it up to 101.
- In Sequence, a step pad hit at 100 or more is accented, wherever Accent From is.

**Pitch bend** moves the voice in both modes.

**Track transpose.** On a host that hands its track transpose to the plug-in, it moves the pattern, the step pads and your notes alike by that many semitones. Keys keep picking the same steps.

## Encoders

| Page | Encoders 1 – 6 |
| --- | --- |
| Perform | Cutoff, Resonance, Env Mod, Decay, Accent, Volume |
| Voice | Waveform, Tuning, Filter, Peak Spread, Drive, Accent Decay |
| Slide | Slide, Slide Time, Gate, Octave, Transpose |
| LFO | Pitch Amount, Pitch Speed, Cutoff Amount, Cutoff Speed, Pitch Shape, Cutoff Shape |
| Pattern | Pitch, Gate, Accent and Slide of the selected step |
| Clock | Clock Div, Swing, Reset, Steps, Mode, Accent From |
| Edit (on any page) | Seed Mode, Seed, Mutate, Density, Scale, Root |

## The pages

- **Pattern** opens first. Turn SELECT or tap a numbered header to pick a step, and press SELECT while stopped to hear it. Drag a note up or down to change its pitch. Paint across the Gate, Accent or Slide row. The first edit locks a random pattern to its seed. Every seed keeps its own edits, also in the project. For more than 16 steps, tap the large step counter to switch halves.
- **Perform** has a pad for cutoff and resonance and one for Env Mod and Decay, above the sequence. Tap a step, or press SELECT on it, and turn SELECT to change its pitch.
- **Voice** plots the filter. Drag across for cutoff and up for resonance.
- **Slide**: choose **TB-3PO** or **303** slides, and drag Gate, Octave or Transpose.
- **LFO** has a pad for pitch and one for cutoff: across is rate, up is depth. Tap a waveform to choose it. X and Y lock an axis.
- **Clock**: Division, Swing, Reset, Steps, Mode and Accent From.
- **Play** previews the pattern at the host's tempo. When the host plays, the key reads **Sync**. In Notes it reads **Note**.
- **Regen** makes a fresh pattern. Tap the seed's number to go back to the one before. Drag its barcode to dial one.
- **Edit** puts the pattern generator on the encoders. Tap it again to get the page's own encoders back.
- **The smiley** folds the artwork away, so every page has more room. Tap it again to bring the artwork back.

## The pattern generator

A seed, **Density**, **Scale**, **Root** and **Octave** make the whole pattern, always the same one for the same settings.

- **Seed Mode: Locked** keeps the seed. **Random** picks a new one at every reset: when Play starts, or every 1, 2, 4 or 8 bars with **Reset**.
- **Mutate** needs **Seed Mode: Random**. It is the share of steps that a new seed changes, so the line varies a little each time. At 0 % a new seed changes the whole pattern. The panel says so when you turn Mutate up on a locked seed.
- Density, Scale and Steps apply from the next step.

## Limits

Not yet run on a physical SP-16 in this version. `LICENSE.txt`, `THIRD_PARTY.md` and the `licenses` folder hold the terms of Slink and the parts it uses.
