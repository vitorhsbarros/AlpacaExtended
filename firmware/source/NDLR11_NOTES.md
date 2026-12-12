# Alpaca source (build NDLR11)

These are the files Alpaca changes or adds on top of Polyend's Tracker Community Edition 1.0.0.
Everything else comes from Tracker CE unchanged.

## Build

1. Get Tracker CE from https://github.com/polyend/tracker-ce and check out the tag `v1.0.0`.
2. Copy the `core` folder from here over the `core` folder of that checkout.
3. From the folder with the top-level `Makefile`:

   ```bash
   make mini TOOLCHAIN=arm-none-eabi- BUILD_TAG=snakeleg MINI_POSTFIX=SnakeLeg_1.0.0
   ```

4. Copy the `.ptf` from `build/` to `/Firmware` on the Mini's SD card and run Config > Firmware update.

Tracker CE's own README lists the ARM toolchain it needs. Later Tracker CE versions changed the
display code, so these files are for `v1.0.0`.

## Where things are

| Path | What it is |
| --- | --- |
| `core/interface/ndlrPanel/` | The panel: clock, chords, Pad, Drone, motifs, editors, Chord Sequencer |
| `core/libs/NewDisplay/ndlrPanelControl.*` | Draws the panel, its sub screens and the editors |
| `core/source/NdlrRecorder.*` | The REC button: records the stereo mix to `/Recordings` |
| `core/source/mtSequencer.*`, `mtMidi.*` | The Tracker clock for the panel, and notes to the four synths |
| `core/synth/Synth.*` | Voice sharing between the four synths |
| `core/synth/SynthActivity.h`, `core/synth/MidiAdapter.cpp`, `core/libs/Audio/synth_PolySynth.cpp` | Idle synth parts stop rendering: no held notes and silent for ~1.5 s (test: `tests/synthActivity/run.sh`) |
| `core/synth/engines/` (SwarmSynthVoice, Fm6SynthVoice, EngineDsp.h), `core/synth/registry.cpp` | SWRM (stacked-saw virtual analog) and FM6 (6-operator FM, 32 algorithms) synth engines. Each writes its 12 factory presets to `Patches` the first time its list is opened. Host check: `tests/synthEngines/run.sh <tracker-ce>` renders every preset to WAV |
| `core/libs/Audio/effect_shortDelay.*` | Master send delay: Low cut, Analog/Tape saturation, tape Wow, gliding time changes (host test: `tests/sendDelay/run.sh`) |
| `plugins/`, `core/effector/ptfx_loader.cpp`, `tracker_plugin.h`, `mtEffectModular.h` | Snake Leg Sample Editor effects (.ptfx, copy to `/Effects` on the SD card): Delay+, Saturator, Lo-Fi, Transient Shaper, Pitch Shift, Granular Cloud, Reverse Swell, Chorus+, Flanger+, Phaser. Build: `plugins/build.sh <arm-none-eabi- prefix>`; host renders: `tests/plugins/run.sh`. The firmware adds `ext_magic`, `get_tempo` and `get_source` to the plugin host table |
| `core/interface/samplePlayback/`, `core/libs/Audio/play_memory*` | Loop setting for sample playback |
| `core/interface/sampleRecorder/` | Master Mix as a Sample Recorder source |
| the other files | Menu entries, the start screen and the settings that connect the above |

## What the panel does

- Eight dials, seven chord buttons, ALL, 1/2, Menu, Shift and four part buttons, moved between with
  the dpad. Pad on Synth 1, Drone on Synth 2, Motif 1 on Synth 3, Motif 2 on Synth 4.
- A sub screen at the top of the right-hand column that follows the dial in use: Pad, Drone,
  Tempo-Key-Mode with the notes of the key on a keyboard, and Motif.
- Forty patterns and forty rhythms. Slots 1-20 are presets and 21-40 are the user's. A pattern is
  sixteen values counted along the chord, the scale or the chromatic scale. A rhythm is thirty-two
  beats, each a velocity, a rest or a tie.
- Editor mode (Shift + Menu): the Pattern Editor on dial 5, the Rhythm Editor on dial 6 and the
  Chord Sequencer on dial 1. Shift + press dial 1 loads; Shift + press dial 5 saves.
- Quantised launches (next beat or next bar), the Tracker's clock or its own, accent patterns, and
  tap tempo on the panel's SHIFT.

## Limits

- User patterns, rhythms and sequences are kept in RAM and are lost at power-off.
- The Tonic modes, the Mod Matrix, LFO and Settings menus, and the MIDI Controller and Perlin editors
  are not in this build.

## For anyone changing the panel

- The whole panel must fit in 8172 bytes of display list per frame (see `cDisplay::step3`). It uses
  about 6300 at most. Text is the expensive part: one command per glyph.
- While the Motif sub screen or an editor is showing, the panel redraws on every motif step to move
  the playhead. `kShowPlayhead` near the top of `fNdlrPanel.cpp` turns that off.

## Licence

The same as Tracker CE: see `LICENSE` in this folder. Free to use and share, not to sell.
Fan-made and unofficial. Not made, sold or endorsed by Conductive Labs or Polyend.
