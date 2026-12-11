# TOMBA-1

TOMBA-1 turns the M-VAVE FM-1 into a deep drone that evolves. Press a key and the drone starts in that key. Press
another and it moves there slowly: the notes both keys share keep sounding, and the rest cross over one at a time.
It never sits still. Each part drifts in level, brightness, place and pitch, and now and then one is traded for
another tone of the chord. A long, bright room and a ping-pong echo sit around it. Hold ARP to add a soft, low pulse
under it and a glitchy hi-hat of digital ticks over it. Turn up RAIN and a storm comes and goes around all of it, and
its thunder sets the ticks off. A tape runs under everything if you want it. It can play through Bluetooth
headphones or a speaker.

![The drone in A: the key in big dots in a stone doorway, five candle flames on the floor labelled A1 A2 E3 A3 E4, and FILTER, REVERB, EVOLVE and TAPE along the bottom](img/screen-drone.png "TOMBA-1 playing a drone in A")

---

## Contents

1. Install
2. Playing it
3. The screen
4. Controls
5. Saving
6. MIDI and audio
7. Troubleshooting

---

## 1. Install

To try it first, open the emulator. It runs the same code in your browser, with sound.

To install it from the browser, use Chrome or Edge. Connect the FM-1 by USB, open the installer and press Install.
The browser asks once to allow MIDI, so allow it. Don't unplug the cable while it writes.

To install it from a terminal, run `python3 tools/fm1_install.py tomba-VERSION.fwsc` from fm1-base.

To go back to the stock firmware, use the installer's last section, which writes M-VAVE's own firmware back.

---

## 2. Playing it

TOMBA-1 is silent when you switch it on.

- **Press a key.** The drone starts in that key and swells in over a few seconds. A3 gives five parts: A1 and A2
  for the floor, E3 (the fifth), A3 and E4 on top.
- **Press a different key.** The drone moves to the new key over MORPH (20 seconds at first). Notes the old and new
  chords share stay where they are; the others fade out and in one at a time.
- **Press the drone's own key.** The drone lets go and fades out. The next key starts a new one.
- **Turn EVOLVE (K3).** At 0 the drone holds still. Turned up, every part drifts, and over a few minutes parts are
  traded for other tones of the chord. **SPEED (K4)** makes all of that slower or faster.
- **Hold ARP: the pulse, the ticks and the rain.** All three are off at power-on. PULSE (K4) is a soft, low kick on
  every beat. TICKS (K1) is a glitchy hi-hat made of digital ticks. Turned up, it plays while the drone sounds and
  grooves with a little swing. Every eighth bar ends in a fill, and the rolls and fills are thrown
  into the echo while the groove stays dry. EVOLVE moves it to another groove now and then. GLITCH (FX + K4) sets how
  busy the ticks are, how many ghost notes and rolls play, and turns more of them into stutters, zaps and crushed bursts.
- **Turn RAIN (ARP + K3).** Rain comes in around the drone: a fine hiss of drops, drops tapping on things, drops
  plinking into water. It moves like weather. Fronts pass every half minute or so, from a lull to steady rain to a
  squall, and EVOLVE sets how far they swing. Once it pours, thunder rolls in, sometimes close with a crack. Thunder
  usually sets off a surge in the ticks. They drop out, build back from nothing over a few bars into a big groove,
  then die away slowly. With RAIN up, some of the ticks turn into water drops too. The rain is always in the room,
  whatever REVERB is set to.
- **Turn TAPE (K4).** Everything goes onto a worn tape. A little gives a slow waver in pitch and softer peaks.
  More gives a stronger wow and flutter and a darker top. Past half, the tape now and then lifts off the head for a
  moment.
- **Press EDIT** to start over. The drone, the memory and the pulse stop and the room rings out. If you are paused,
  it clears at once, so PLAY finds silence.

---

## 3. The screen

The screen is a stone doorway. The key of the drone is carved inside it in big dots. During a key change the old
letter's dots go out and the new one's come in, one by one, over the length of the change.

![A key change from A to E: the letter half A and half E, eight flames, the leaving and arriving ones dim](img/screen-morph.png "A key change in progress")

- **Header:** the drone's kind (OPEN FIFTH, LOW PAD, FIFTHS, CLUSTER), the tempo (CLK when MIDI clock drives it)
  and a square that flashes on the beat. It turns grey when paused and ice blue when frozen.
- **Flames:** one for each part of the drone, lowest on the left, with its note under it. Parts on their way in or
  out are dim.
- **Bottom row:** the four knobs of the page you are on, each with its name, value and a bar. Each page has its own
  colour.

Whenever you turn a knob, its setting fills the whole screen for two seconds: the name, the value in big dots, a
bar, and where the control lives (K3, FX + K1, SELECT). Messages such as START OVER and SAVED fill the screen too.

![EVOLVE at 70 %, filling the screen](img/screen-zoom.png "A knob turn fills the screen")

---

## 4. Controls

| Control | Does |
| --- | --- |
| Keys | The first key starts the drone. Another key moves it there over MORPH. The drone's key lets it go. OCT− and OCT+ shift the keys by up to two octaves. |
| K1 | FILTER. The middle is OPEN, where it starts at power-on. Left is a lowpass. Right is a highpass up to 1.2 kHz. |
| K2 | REVERB: how much of the drone goes into the room (18 % at power-on). Turned down, the room rings out. |
| K3 | EVOLVE: how far the parts drift and how often one is traded (50 %) |
| K4 | TAPE: wow, flutter, saturation and a darker top (off at power-on) |
| FX + K1..K4 | DECAY (the room's length, 4–30 s, 14 at power-on) · DELAY (the echo's level) · TIME (the echo's note value: 1/16, 1/8T, 1/8, 3/16, 1/4; at power-on 3/16 or the triplet 1/8T, picked at random) · GLITCH (how busy the ticks are, their ghosts, rolls and fills, and how many stutter, zap or crush; 40 %) |
| ENV + K1..K4 | SWELL (how long a new drone takes to come in; it takes half as long again to leave) · SPEED (how fast EVOLVE and the storm move, 0.25× to 4×) · DRONE (its level) · COLOR (pure sines to brighter waves) |
| LFO + K1..K4 | CLOUD (grains read back from a seven-second memory of the drone) · STRUCTURE · TIMBRE · MEMORY (how much the memory keeps each lap) |
| ARP + K1..K4 | TICKS (the hi-hat's level, off at power-on) · TEMPO (as ALGO) · RAIN (the storm's size, off at power-on) · PULSE (the soft kick on every beat, off at power-on) |
| SELECT | MORPH: how long a key change takes, 2 to 120 seconds |
| ALGO | TEMPO, 40–200 BPM, for the pulse and the echo: 66.6 at every power-on, a BPM a step from there. MIDI clock takes it over. |
| PRESET | The drone's kind: OPEN FIFTH, LOW PAD, FIFTHS, CLUSTER. A sounding drone moves into the new kind. CLUSTER at every power-on. |
| EDIT | Start over |
| HOME | The drone lets go; press again and the last one returns |
| PLAY | Play or pause. Pausing lets the room ring out. |
| REC | Freeze: the memory stops recording and only the grain cloud plays. PLAY thaws it. |
| SEQ | A new seed for the grain cloud |
| SAVE | Keeps your settings across a power cycle. It is lit while there are unsaved changes. |
| GLO | Bluetooth MIDI devices: press to list them, ALGO picks one, press again to connect. Hold for a second to switch Bluetooth off or on. |
| SEL | Bluetooth speakers and headphones: press to list them, ALGO picks one, press again to connect. Press while connected to let it go. Hold for a second on the list to forget the one picked. |
| MASTER | Volume |

---

## 5. Saving

SAVE keeps every knob, the drone's kind, the octave, the seed and the Bluetooth device you connected. The drone
itself is not kept: TOMBA-1 always starts silent.

---

## 6. MIDI and audio

- MIDI in over USB, TRS or Bluetooth plays the keys the same way and its clock sets the tempo (Start marks the
  downbeat). Any pitch wheel is INTENSITY and any mod wheel is CLOUD (see below).
- The keys go out as notes over USB and Bluetooth.
- Over USB the FM-1 is also an audio interface: the computer can record TOMBA-1.
- With nothing in the headphone jack, the low end is rolled off below about 200 Hz so the built-in speaker stays
  clean. Headphones and line out get the full range, and so does the computer while it records the FM-1 over USB.
  The USB input has four channels: TOMBA-1 is on 1 and 2; 3 and 4 are silent.

### A 37-key keyboard

TOMBA-1 knows M-VAVE's SMK-37 Pro and keyboards built like it, such as EROK's MKE-P37, as they come from the box, on
their first knob and fader bank. In the browser, choose the keyboard's port 1 as MIDI in and MIDI out. On the FM-1,
connect it over Bluetooth with GLO. The map is the same on every MIDI input.

| Control | What it does |
|---|---|
| Keys | The drone's key, as the FM-1's keys |
| Faders 1–4 | REVERB, TICKS, PULSE, RAIN. All four down is the drone alone. |
| Encoders 1–4 (top row) | FILTER (64 is open), EVOLVE, SPEED, TEMPO (a BPM a click) |
| Encoders 5–8 (bottom row) | DECAY, DELAY, TAPE, GLITCH (with BUSY: one value) |
| Mod wheel | CLOUD |
| Pitch wheel | INTENSITY |
| Pads, top row | OPEN FIFTH, LOW PAD, FIFTHS, CLUSTER · AUTO (on / off) · the echo's TIME: 1/8, 3/16, 1/4 |
| Pads, bottom row | PLAY, FREEZE, LET GO / BACK, START OVER · THUNDER, NEW SEED, TAP TEMPO, SAVE |

AUTO (the top row's fifth pad) plays by itself. From the key sounding (or A, with none) it goes round the circle of
fourths, a fourth up or a fifth down at a time, whichever stays nearer the first key: A D G C F B♭ E♭ A♭ D♭ G♭ B E
and home to A, 8 bars on each (longer if MORPH is, so a crossing always finishes). Then it plays any key at any
time: 3 to 20 bars apart, each crossing a MORPH of 3 to 45 s, for 6 to 12 keys, and then round the circle again
from wherever it is, and so on. All the while the settings drift, one every few
seconds gliding somewhere new over 8 to 24 s (FILTER, REVERB, EVOLVE, TAPE, DECAY, DELAY, GLITCH, SPEED, COLOR,
CLOUD, STRUCTURE, TIMBRE, TICKS, PULSE, RAIN; TICKS, PULSE, RAIN and TAPE now and then off). The drone's kind and the
echo's time change now and then, and thunder comes, often in rain and now and then without. TEMPO, the volume, SWELL,
MEMORY and the drone's level stay yours. A setting you touch is left alone until AUTO starts again; a key you play
becomes home and the circle starts from it; letting the drone go (its key, HOME, START OVER) or the pad again stops
AUTO. Paused or frozen, it waits. The header reads AUTO while it plays, and a wraith haunts the doorway: its arms rise
on each beat, it fades through itself while the key moves, and the key is carved in the keystone. Power-on is never AUTO.

TOMBA-1 sends its settings to the encoders, so the keyboard's screen shows them and a turn carries on from where the
setting is. The first turn after the keyboard is switched on only lines them up. The faders take over from where they
sit as soon as you move them. The keyboard's second bank talks to music software instead, and TOMBA-1 leaves it
alone.

**INTENSITY** is the pitch wheel. In the middle, the patch plays as you set it. Push it up and more comes: the
ticks, the pulse and the rain come in, and EVOLVE's changes come sooner and go further. All the way up brings
thunder. Pull it down and it thins out: the ticks go first, then the pulse and the rain, with less room, echo and
cloud, and EVOLVE goes still. It moves over a few seconds and settles back to the patch when you let go. It never
changes what SAVE keeps.

**THUNDER** on its pad: hit it hard for a crack overhead, softly for a far roll.

### Bluetooth speakers and headphones

TOMBA-1 can play through Bluetooth headphones or a Bluetooth speaker.

1. Put the speaker or headphones in pairing mode.
2. Press **SEL**. The list shows the ones TOMBA-1 remembers first (with a dot), then the ones it finds around it.
3. Turn **ALGO** to pick one and press **SEL** again. CONNECTED fills the screen and a blue dot sits in the header.

While it plays there, the FM-1's own speaker and outputs are quiet. The sound reaches your ears 150 to 300 ms after a
key, which a drone doesn't mind. Press **SEL** while it plays to let it go and bring the sound back to the FM-1.

Press SAVE and TOMBA-1 connects to that speaker again at power-on, and again if it drops out. Let it go with SEL and
it stops doing that. If a speaker you used before refuses to connect, hold SEL on its name to forget it, then pair it
again. Holding GLO to switch Bluetooth off switches the speaker off too.

TOMBA-1 also tells a screen reader what is on its screen, through the
[FM-1 Screen Reader](https://charlesvestal.github.io/fm1-reader/).

---

## 7. Troubleshooting

If you hear nothing, press a key and turn MASTER up. TOMBA-1 starts silent.

If the installer doesn't find the FM-1, use Chrome or Edge and allow MIDI when the browser asks. Close any other
programs that use the FM-1's MIDI port.

If the FM-1 doesn't start after an install, it starts in SAFE MODE after two failed starts. USB still works, so the
web installer can reach it: install again, or put the stock firmware back from the same page.
