# Sienna 16

A 16-voice FM synthesiser in the style of the Yamaha DX7, for the **Waveshare
ESP32-P4-WIFI6-Touch-LCD-7B**. You play it from any class-compliant USB MIDI keyboard, and the board's
7" touchscreen is its front panel. It's Amber 16's sibling, on the same hardware.

**Work in progress.** The FM engine has all of the DX7's voice: six operators, the 32 algorithms,
feedback, the envelopes, velocity sensitivity, keyboard level and rate scaling, the LFO (vibrato and
tremolo; the mod wheel adds vibrato) and the pitch envelope. It plays DX7 patch banks (`.syx` files)
from the microSD card, chosen on the screen or by program change, as well as eight built-in sounds.
After the voices come a chorus, a ping-pong delay and a plate reverb. Eight sound controls (Brightness,
Attack, Release, Decay, Vibrato, Vibrato speed, Detune, Velocity) work on any patch. The KeyLab's knobs
1-9 set the sound controls and the stereo width, faders 1-8 the effects, and fader 9 the volume. A look-ahead limiter keeps
16 loud notes clean, and a click guard smooths the very fastest envelopes. Notes are spread across
the stereo field by key, low to the left and high to the right; Width on the Effects page sets how far
(0 is mono).

**Editing:** the Edit button opens a patch editor: the algorithm drawn (tap an operator to edit it),
each operator's frequency, level, sensitivities, envelope (drag its points) and level scaling, the
pitch envelope, the LFO, transpose and name. Changes are heard at once, even on held notes; Compare
plays the voice as it was. Save puts it into a slot of `sienna/User.syx`, an ordinary DX7 bank.
While the editor is open the KeyLab follows it: each page's knobs are marked K1-K9 on screen, and
faders 1-4 set the shown envelope's rates and 5-8 its levels. Knobs and faders a page doesn't use keep
their usual jobs, and fader 9 stays volume.

**The loop recorder:** the Loop button opens a page to record what you play (notes, the pedal, the
bend and the wheel) against a tempo, in a loop of 1 to 8 bars that plays round and round. Record
gives a bar of count-in; the first time round makes the loop, and Record while it plays adds a layer
on top. Undo takes off the last layer. A metronome clicks on every beat (louder on the bar), and
notes can be quantised to eighths or sixteenths as they're recorded.

**Analogue sounds:** any part can play an analogue sound instead of an FM one: Amber 16's engine (two
oscillators with sync and ring modulation, a sub-oscillator and noise, four filters including a 24 dB
ladder, drive, two LFOs and a six-route modulation matrix; poly, mono or legato, with glide and
unison). The Analogue bank, next to Built-in, holds 32 of Amber 16's sounds, and Amber 16's own
backup (`synth/patches.txt`, made by its Backup button) shows up as banks of your Amber sounds, as
does any such backup file put in `sienna` or its folders. Edit on an analogue sound opens its own
page: the oscillators, the filter and LFO 1, both envelopes, and how it's played (poly, mono or legato,
unison, glide, level), with the KeyLab's knobs and faders as on Amber 16. Save puts it into a slot of
`sienna/User analogue.txt`, a backup file of Amber's kind. The sound controls work on
them too, and the parts share the 16 voices whichever kind they play.

**Strings sounds:** a third kind of sound for any part: strings made the Karplus-Strong way (a delay
line a period long, fed back through a gentle low-pass, tuned exactly between samples). A string can
be plucked (noise), picked (pulled into a triangle), struck (a hammer) or bowed (for as long as the key
is held), at a place along it from the end to the middle, with its decay, damping and release, a
second string a little out of tune or an octave up, and a body's resonances. The Strings bank, after
Analogue, holds 21 sounds: guitars, a 12-string, harps, koto, banjo, mandolin, harpsichord, dulcimer,
basses, pizzicato and bowed strings among them. The delay lines are in PSRAM. Brightness, Decay,
Release, Vibrato, Detune and Velocity work on them; Attack sets how a bowed string speaks. Edit on a
strings sound opens its own page (how it's played, the string, the second string and the body, the
level), with the KeyLab's knobs 1-9 and faders 1-2 on it; Save puts it into a slot of
`sienna/User strings.txt`, a text file of sounds that shows up as the "User strings" bank.

**Chord memory:** hold a chord and tap Chord (top right): from then on each key plays that chord,
its lowest note on the key pressed (up to 8 notes). Tap Chord with no keys down to switch it off and on
again. The arpeggiator, the loop recorder and the parts all get the chord's notes; the step sequencer's
Rec takes the key itself. The chord is kept for next time. (The version is now at the bottom.)

**Effects kept with a sound:** on the Sound & Effects page, Keep with sound keeps the sound controls
and effects (chorus, delay, reverb, colour and motion; not the click guard, the levels or the
arpeggiator) with the sound the part shows, in `sienna/Sound effects.txt` on the card; choosing that
sound again brings them back (with the part's filter, kept too). Forget lets them go. Choosing any
sound puts the sound controls and that part's filter back to the patch as it is; the effects stay.

**Performances:** the Performance button (right of the parts) opens 32 slots, kept in
`sienna/Performances.txt` on the card. Save here keeps the whole set-up: the three parts' sounds (by
bank, place and name), every setting (sound controls, effects, levels, arpeggiator), the parts'
filters, the chord memory and the tempo. Recall brings it all back in one go (a sound that has moved
in its bank is found by name). Rename and Clear as you'd expect; saving over a slot asks first.

**The main page and System:** under the top bar, the three parts are large buttons, each showing its
sound. Tap one to play it from the keyboard and to show and change its sound below (recording
the loop, or Steps with Rec on, still plays that part while it records), with the Performance button beside them showing the
one last recalled. What's connected (the keyboard, with a readout of the last controller or program
change; the sound out; the card, with Check), how the sound is doing (voices, queue, late blocks, the
two cores' load), the memory and the version are on the System page, opened from the bottom right. The
bottom line names the keyboard, in sienna if it isn't plugged in or there's no card. The board's
speaker keeps its start-up level; it no longer has a slider.

**Loops on the card:** Save on the Loop page keeps the loop as a Standard MIDI File in `sienna/Loops`
(the keys on channel 1, the drums on channel 10, its tempo, time signature and length), which a DAW can
open. Open lists the .mid files there and loads one in place of the loop, with its bars, beats and
tempo: Sienna's own, or a DAW's (any format; notes, pedal, wheel and bend kept; longer than 8 bars, its
first 8).

**Step pattern sets:** Sets on the Steps page keeps all 8 patterns together under a name, 32 sets in
`sienna/Step patterns.txt` (a readable text file: each pattern's length, note length, swing, notes and
drums), and loads a set back in place of the sequencer's patterns.

**The arpeggiator:** the Arp button opens Amber 16's arpeggiator: hold a chord and it plays the notes
one at a time (up, down, up and down, at random or as played), over 1-4 octaves, at a note value from
1/4 to 1/32 and a note length of its own, with latch. It runs at the loop's tempo, on the transport's
beats while it runs, plays the part the keyboard plays, and the loop records what it plays.

**Drums:** Amber 16's 808-style kit (kick, snare, clap, hats, toms, conga, rimshot, claves, cowbell,
cymbal, maracas) plays from the KeyLab's pads (channel 10, the General MIDI drum notes), at its own
level on the main screen. The loop recorder records the hits.

**The step sequencer:** the Steps button opens 8 patterns of up to 32 steps, two bars (from Amber 16's): each
step a note or a rest, accented or tied, with each pattern's own length, note length and swing. Notes
go in from the keyboard (Rec) or with the edit buttons, and a key can transpose the pattern as it
plays. It runs on the loop recorder's clock: the same tempo and Play/Stop, so steps and loops line up.
Each pattern also has a drum part on the 14-drum kit (Drums on the Steps page shows it a drum at a
time: tap a step to put the drum there), and with Rec on the pads play into it. The page shows the
steps in two rows of 16, a bar a row; Length (drag it up or down) goes from 1 to 32, and steps past
the length are dark. Patterns kept before 32 steps, and pattern sets on the card, load as they were,
with the second bar empty.

## The plan
1. **The skeleton:** the screen, USB MIDI, the DACs and the microSD card. *Done.*
2. **The FM engine:** six operators, all 32 DX7 algorithms, feedback and 8-stage envelopes. *Done.*
3. **Patch banks:** load 32-voice DX7 banks (`.syx` files) from the microSD card, and choose sounds from them. *Done.*
4. **The rest of the voice:** keyboard scaling, velocity, the LFO and the pitch envelope, and a faster engine. *Done.*
5. **Macros and effects:** a few overall controls (brightness, attack, release) and a chorus, delay and reverb. *Done.*
6. **The patch editor.** *Done,* with the KeyLab's knobs and faders following its pages.
7. **The loop recorder and metronome.** *Done.*
8. **The step sequencer.** *Done.*
9. **Analogue sounds:** Amber 16's engine as a part's sound. *Done:* its voices, the Analogue bank, Amber's backup files and an editor page.
10. **Strings sounds:** plucked, picked, struck and bowed strings as a part's sound. *Done:* the engine, the Strings bank and an editor page.

## Hardware
- **The board:** Waveshare ESP32-P4-WIFI6-Touch-LCD-7B (ESP32-P4 revision 3 or later, 32 MB flash,
  32 MB PSRAM, 1024 × 600 touchscreen).
- **A USB MIDI keyboard** in the board's USB host port. Any class-compliant keyboard works; fader 9
  on an Arturia KeyLab Essential mk3 (or CC 7 on any keyboard) is the volume.
  An **Akai MPK Mini Play mk3** is recognised by name and its knobs (as they send for its own sounds)
  set: on the main screen, Bank A Brightness, Attack, Decay and Release, and Bank B Vibrato, Chorus,
  Delay level and Reverb level; in the Analogue editor, as on Amber 16, Bank A Cutoff, Resonance,
  Filter env and LFO > filter, and Bank B the amp envelope's attack, decay, sustain and release.
- **A microSD card** (optional, FAT-formatted), for patch banks. Put `.syx` files at the top of the
  card, in a folder called `sienna`, or in folders inside `sienna` (one level down). Standard 32-voice
  DX7 banks, single-voice dumps and bare 4096-byte banks are all read. A file holding a bank is a
  bank; the single-voice files in a folder make one bank together, named after the folder (32 voices
  to a bank, so a bigger folder makes "Organ (1)", "Organ (2)" and so on). The last bank and voice
  chosen come back at start-up.
- **Sound out:**
  - the board's own codec and speaker connector (mono); and
  - an I2S DAC for proper stereo line out, about 4 ms behind the keys. Either:
    - a **PCM5102A** board: BCK to GPIO 28, LRCK to GPIO 29 and DIN to GPIO 30, plus power and GND; or
    - an **IQaudio DAC+ (PCM5122)**, wired the same way, with SDA and SCL to the board's I2C header
      and 5 V, 3.3 V and GND. It's found on I2C at start-up and set up automatically.

## Building
1. Install **ESP-IDF 5.5** or **6.1** (the VS Code ESP-IDF extension is the easiest way).
2. Clone this repository and open the folder in VS Code.
3. Select the ESP32-P4 target, then **Build**, **Flash** (choose your board's COM port) and **Monitor**.

The board support package and LVGL are downloaded on the first build. The build also makes `sdkconfig`
from `sdkconfig.defaults`; it isn't kept in git, so the project's settings belong in `sdkconfig.defaults`.

## Tests on a PC
The sound engine is plain C, so it can be tested without the board. `fm_test` checks the engine
against theory (pitches, Bessel sidebands for a known modulation depth, envelope timings, all 32
algorithms, feedback) and writes `patches.wav`, a demo of the built-in sounds.

```
cd test
cc -O2 -I../main fm_test.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/patches.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fx.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o fm_test
./fm_test
cc -O2 -I../main synth_test.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o synth_test
./synth_test
cc -O2 -I../main fx_test.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o fx_test
./fx_test
cc -O2 -I../main looper_test.c ../main/looper.c -lm -o looper_test
./looper_test
cc -O2 -I../main steps_test.c ../main/steps.c ../main/looper.c -lm -o steps_test
./steps_test
cc -O2 -I../main parts_test.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o parts_test
./parts_test
cc -O2 -I../main reverb_test.c ../main/fx.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o reverb_test
./reverb_test
cc -O2 -I../main waves_test.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/syx.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o waves_test
./waves_test
cc -O2 -I../main filter_test.c ../main/filter.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/mixfx.c -lm -o filter_test
./filter_test
cc -O2 -I../main mixfx_test.c ../main/mixfx.c -lm -o mixfx_test
./mixfx_test
cc -O2 -I../main analog_test.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o analog_test
./analog_test
cc -O2 -I../main -DSD_ROOT='"/tmp/sienna_sd"' syx_test.c ../main/syx.c ../main/bank.c ../main/patches.c ../main/fm.c ../main/analog.c ../main/pluck.c -lm -o syx_test
./syx_test
cc -O2 -I../main -DSD_ROOT='"/tmp/sienna_amber"' amber_test.c ../main/bank.c ../main/syx.c ../main/patches.c ../main/fm.c ../main/analog.c ../main/pluck.c -lm -o amber_test
./amber_test
cc -O2 -I../main arp_test.c ../main/arp.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o arp_test
./arp_test
cc -O2 -I../main drums_test.c ../main/drums.c ../main/synth.c ../main/chordmem.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o drums_test
./drums_test
cc -O2 -I../main pluck_test.c ../main/pluck.c ../main/synth.c ../main/chordmem.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o pluck_test
./pluck_test
cc -O2 -I../main chord_test.c ../main/chordmem.c ../main/synth.c ../main/drums.c ../main/arp.c ../main/fm.c ../main/analog.c ../main/pluck.c ../main/fx.c ../main/patches.c ../main/looper.c ../main/steps.c ../main/filter.c ../main/mixfx.c -lm -o chord_test
./chord_test
cc -O2 -I../main -DSD_ROOT='"/tmp/sienna_loops"' smf_test.c ../main/smf.c ../main/loopfile.c ../main/looper.c ../main/bank.c ../main/syx.c ../main/patches.c ../main/fm.c ../main/analog.c ../main/pluck.c -lm -o smf_test
./smf_test
cc -O2 -I../main -DSD_ROOT='"/tmp/sienna_sets"' patset_test.c ../main/patset.c ../main/steps.c ../main/looper.c ../main/bank.c ../main/syx.c ../main/patches.c ../main/fm.c ../main/analog.c ../main/pluck.c -lm -o patset_test
./patset_test
```

## Licence
Apache License 2.0: see `LICENSE`, `NOTICE` and `THIRD-PARTY.md`.
