# TOMBA-1

Tomba as firmware for the M-VAVE FM-1: a deep drone that evolves. It is silent at power-on. Every key is the key: the
first one starts the drone (A3 gives A1 A2 E3 A3 E4: the key an octave down with its fifth, a floor an octave under
that, the key and its fifth on top). Another key moves it there over MORPH (20 s): the notes both chords share stay,
the rest cross over one at a time. The drone's own key lets it go. It never sits still: EVOLVE drifts each part's
level, brightness, place and pitch, and now and then trades a part for another tone of the chord; SPEED makes all of
that slower or faster. Hold ARP for a low, muted pulse on every beat under it, a glitchy hi-hat of digital ticks over
it, and rain: a storm that comes and goes, its thunder setting the ticks off. At power-on all three are off and the
filter is open: the drone alone. The drone is recorded into a 7-second memory loop that a seeded grain cloud reads
back. Everything goes through a bright 14-second room at 18 % wet (nothing under 300 Hz reaches it), a ping-pong delay
and a tape. A port of Tomba, pourover's re-dreamer for the
browser.

- [Try it in the browser](https://pour-over.github.io/tomba-fm1/emu/), with sound: the same code as the FM-1.
- [Install it](https://pour-over.github.io/tomba-fm1/install/) from Chrome or Edge, with the FM-1 on USB.
- [The manual](https://pour-over.github.io/tomba-fm1/manual/)

Installing third-party firmware is at your own risk; the installer can put M-VAVE's own firmware back.

## Layout

| Path | What |
| --- | --- |
| `app/tomba_dsp.c`, `.h` | The engine: plain C99, float only, no platform calls. Builds into the firmware and into the Mac harness. |
| `app/app.c`, `app.h` | The FM-1 side: panel, screen, settings (fm1-base's app contract) |
| `app/fm1.toml` | Build settings (Bluetooth MIDI on fm1-base's own stack; `headphones = true` for the speaker mode) and the site's and hubs' metadata |
| `app/words.tsv` | The screen reader's words (fm1-reader) |
| `app/docs/MANUAL.md`, `app/site/landing.md` | The manual and the site's front page |
| `app/tools/render.c` | Mac harness: renders scenarios to WAV and measures them. Uses no fm1-base code. |
| `app/tests/basic.txt` | Script for fm1-base's host simulator (125 checks) |
| `base/` | [fm1-base](https://github.com/charlesvestal/fm1-base) `c8e0599` with felucca-bsp `18eadad`, a git submodule, MPL-2.0, unmodified |
| `build.sh` | The build: `./build.sh`, `./build.sh --host`, `./build.sh --web`, `./build.sh --release X.Y` |
| `firmware.json`, `fmhub.json` | What firmware hubs show (the build writes `firmware.json`) |

## Signal flow

```
keys ─► the key center ─► drone (OPEN FIFTH: 4 triangles + 1 sine, up to 8 voices while a morph crosses)
        EVOLVE: each voice's level, lowpass, pan and a few cents of pitch drift; now and then a voice is traded
drone ─┬───────────────────────────────────────────────────────────────────────────► linear ("now")
       └─► MEMORY 7 s loop @ 11 kHz ─► grain cloud (mulberry32, seed 7840)
linear ⊕ cloud (CLOUD) ─┬─► dry ×(1 − REVERB) ───────────────────────────────────────────────┐
                        └─► HPF 300 Hz (24 dB/oct) ×REVERB ⊕ RAIN ─► VAULT (8-line FDN, RT60 14 s) ┤
  compressor (+7 dB makeup) ─► ping-pong DELAY (L at T, R at 2T; LP 4.5 kHz, HP 150 Hz in the loop)
  ⊕ TICKS (dry; their rolls and fills also into the DELAY) ⊕ thunder's rumble (dry) ⊕ PULSE (sine kick, LP 110 Hz)
  ─► FILTER (LP .. OPEN .. HP) ─► TAPE (wow, flutter, saturation, LP) ─► speaker HPF 200 Hz (nothing in the jack only)
  ─► limiter (1.5 ms lookahead; −5 dBFS headphones, −6 dBFS speaker) ─► out
```

The engine runs at 22.05 kHz and is upsampled to 44.1 kHz at the output. The pulse fades in and out with the drone
and stops while paused or frozen. With nothing in the headphone jack (`plat_headphones()`), the output gets a 200 Hz
highpass so the built-in speaker doesn't choke on bass; it crossfades in and out over 50 ms when you plug in or out.
The MKE-P37 has no speaker: its output is always the full line, the highpass never on.
While a computer records the FM-1 over USB the highpass is off: `usb_audio_channels = 4` makes `plat_usb_ch()`
answer only then (channels 3 and 4 stay silent). The browser emulator never has it.

TICKS is a glitchy hi-hat of digital ticks: six hat patterns, each with its own swing, ghost notes and levels varied
every bar, eight-bar phrases whose last beat is a fill (rolls that speed up, triplets, stutters, a buzz, rising in
pitch and level), half-bar fills now and then on the sixteenth, rolls into the downbeat and on single hits. GLITCH
(BUSY with it) sets how many of the ghosts and rolls play. EVOLVE moves it to another groove every four bars, now and then. Each hit is
0.4–4 ms of noise held 1–3 samples or a square burst at FS/4, /6 or /8, through a one-pole highpass. GLITCH turns more
of them into stutters (2–5 copies of the same noise, 1.4–7 ms apart), zaps (a square sweeping from near Nyquist down,
or up, through the aliasing) and crushed bursts (three levels, held 4–12 samples, chopped on and off). The groove is
dry; the rolls and fills also go into the delay line. A surge now and then: the groove drops out, comes back from
nothing over 2–4 bars, louder and busier, into a fill; a big groove for 4–8 bars; then 8–16 bars dying away. Thunder
starts one more often than not; EVOLVE, rarely, on its own.

RAIN is a storm. Its parts: a sizzle of 1,200–9,700 tiny drops a second per side (each a click, through a highpass at
700 Hz and a lowpass that opens as it pours), a roar under a downpour (noise, 150–900 Hz), drops tapping on things
(two-pole resonators at 0.7–4.5 kHz, 1–13 ms), drops into water (a sine bubble at 0.9–3.6 kHz rising 1.3–2.1× as it
dies), and thunder: up to 2.5 strikes a minute once it pours, 18 s apart at least, near ones with a crack into the
room, then 3–8 peals of low noise (a lowpass at 70–300 Hz and a growl at 180–500 Hz) rolling over several seconds.
The storm moves in fronts every 20–70 s: a lull, steady rain or a squall, as far from RAIN as EVOLVE lets it, as fast
as SPEED; gusts move its level, brightness and balance. With RAIN up, some of the ticks become water drops. The rain
is heard only through the room, 100 % wet, at the same level whatever REVERB is: −35, −30 and −28 dBFS RMS at 20, 50
and 100 % (eased at the top: a full storm is 6.6 dB under 1.3.2's, a light one as it was); the thunder's rumble stays dry, since the room takes nothing under
300 Hz, and its crack goes into the room. The rain has its own random numbers, so the drone's weather is the same with
or without it.

TAPE: a modulated delay (6.8 ms at 0; wow at 0.4–0.7 Hz, a drift, flutter at 6.3 and 10.7 Hz, up to about ±25 cents
at full), a cubic saturator, a one-pole lowpass from 9.8 kHz down to 3.2 kHz, and past 45 % a dropout now and then (a
dip of 3–10 dB for 40–220 ms, duller).

## Panel

| Control | Does |
| --- | --- |
| Keys | Every key is the key. The first starts the drone (paused or frozen, it plays). Another key morphs the drone to it over MORPH. The drone's own key lets it go (over 1.5 × SWELL); the next key starts a new one (over SWELL). The drone's key stays lit. F3–G5, OCT−/OCT+ ±2 octaves. |
| K1 | FILTER: OPEN at power-on. Left is a lowpass closing toward 60 Hz; right is a highpass rising to 1.2 kHz. Crossing the middle it stops at OPEN. |
| K2 | REVERB wet 18 % (0 = OFF): the drone's send into the room, the room returned whole, so turned down it rings out. The rain goes into the room at its own level whatever REVERB is |
| K3 | EVOLVE 50 % (0 = still): how far the parts drift and how often one is traded |
| K4 | TAPE 0 % (OFF): wow, flutter, saturation, a darker top; dropouts past 45 % |
| FX held + K1..K4 | DECAY 14 s (the room's RT60, 4–30) · DELAY wet 50 % (0 = OFF) · TIME (the echo's note value: 1/16, 1/8T = an eighth-note triplet, 1/8, 3/16 = dotted 1/8, 1/4; right = longer; at power-on 3/16 or 1/8T, a coin toss at the first drone, SAVE does not keep it) · GLITCH 40 % (0 = OFF), the ticks' BUSY with it (one value): how many ghosts, rolls and fills play, and how many ticks stutter, zap or crush |
| ENV held + K1..K4 | SWELL 4 s (a drone from nothing, 0.5–30; letting go takes 1.5 × it) · SPEED 1.0X (0.25–4): how fast EVOLVE and the storm move · DRONE level 100 % (0–150) · COLOR 30 % (0 pure sines, 100 Tomba's triangles and saws) |
| LFO held + K1..K4 | CLOUD 89 % (the grains over the drone) · STRUCTURE 71 % · TIMBRE 1.62 · MEMORY 60 % kept per lap |
| ARP held + K1..K4 | TICKS 0 % (OFF): their level · TEMPO (as ALGO) · RAIN 0 % (OFF): the storm's size · PULSE 0 % (OFF): a sine kick on every beat, 100 → 44 Hz, lowpassed at 110 Hz |
| SELECT | MORPH 20 s (2–120): how long a new key takes |
| ALGO | TEMPO 66.6 BPM at every power-on (40–200, a BPM a step; SAVE does not keep it): the pulse's and the delay's. MIDI clock overrides it (the header reads CLK). On the GLO or SEL page it picks a device. |
| PRESET | The drone: OPEN FIFTH, then Tomba's three (LOW PAD, FIFTHS, CLUSTER). A sounding drone morphs into the new kind. CLUSTER at every power-on (SAVE does not keep it). |
| EDIT | Start over: the drone, the memory and the pulse go and the room rings out. Paused, it is instant, so PLAY finds silence. The next key starts afresh. |
| HOME | The drone lets go; pressed again, the last one returns. |
| PLAY | Play / pause. Pausing lets the room ring out. |
| REC | Freeze forever: the loop stops recording, the playhead is pinned, only the cloud plays. PLAY thaws it. |
| SEQ | New seed for the grain gesture |
| SAVE | Keep everything across a power cycle (lit while there are unsaved changes). The drone is not kept: power-on is always silent. |
| GLO | Bluetooth MIDI devices: press to list the ones around (ALGO picks), press again to connect. Connected, GLO lets it go and forgets it. Held a second: Bluetooth off / on. A device you connected is remembered once you SAVE, and found again at power-on or when it drops out. The GLO page also shows CPU % (bottom right). |
| SEL | Bluetooth audio out: press to list speakers and headphones (the remembered ones first, marked with a dot, then the ones a scan finds; ALGO picks), press again to connect. The sound goes to it and the FM-1's own output is muted; the header shows a blue dot. Connected, SEL lets it go. Held a second on the list: forget the remembered one picked. The last one is connected again at power-on (once you SAVE) and when it drops out, unless you let it go by hand. Expect 150–300 ms from a key to the ear. |
| ARP | Held: the page above |
| MASTER | Volume |

Settings saved by 1.0 and the TICKS builds (TMB5, TMB6) keep everything they had but TICKS; TAPE, GLITCH, BUSY, RAIN
and TICKS start at their defaults. Settings saved by the first drone machine (TMB4, the morning of 2026-12-05) keep the Bluetooth device, seed, octave,
drone kind, tempo, echo TIME, FILTER, DELAY, PULSE, COLOR and DRONE level; the rest start from the new defaults.
Older ones (TMB3) keep the Bluetooth device, seed, octave and tempo.

### A 37-key keyboard

M-VAVE's SMK-37 Pro and keyboards built like it (EROK's MKE-P37), as they come, on their first knob and fader bank:
keys on channel 1, encoders CC 48–55 on channel 6, faders CC 64–67 on channel 1, the mod wheel CC 1, the pitch wheel,
pads notes 36–51 on channel 10. The same on every MIDI input (USB, TRS, Bluetooth).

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

Once the keyboard is seen (an encoder, the mod wheel, or a fader between its ends: a sustain pedal's CC 64 is 0 or
127), TOMBA-1 sends its settings to the encoders (CC 48–55 on channel 6), which take them as their count; a count
more than 4 away from the last one (the keyboard restarted) only lines them up again. Before that, channel 10's notes
are notes. INTENSITY (any pitch wheel) shapes what goes to the engine, not the settings: up, TICKS toward 50 %, PULSE
40 %, RAIN 70 %, BUSY 75 %, GLITCH 60 %, EVOLVE 90 %, CLOUD 95 %, REVERB 35 % (none of them down), SPEED doubled, and
a thunder at the top; down, TICKS gone by halfway, PULSE and RAIN by two thirds, REVERB −75 %, DELAY −60 %, CLOUD
−60 %, EVOLVE −80 %, SPEED halved; eased over about 2.5 s.

### On the MKE-P37 itself

From 1.3.1 TOMBA-1 also runs on EROK's MKE-P37 (an SMK-37-family keyboard) in place of its firmware: the same map
as above, its buttons as the FM-1's panel, the sound on its own output and over USB. Install, way back and controls:
[docs/MKE-P37.md](docs/MKE-P37.md). Build it with `./build.sh --board mke`.

### The screen

Made to read at arm's length on the FM-1's small screen.

- The header is a solid bar: the drone's kind (or TOMBA, PAUSED, FROZEN), the tempo (or CLK), a square on the beat,
  a green dot for Bluetooth MIDI and a blue one while a Bluetooth speaker plays. It turns ice blue when frozen and grey when paused.
- The doorway shows the key in big dots. During a morph the old letter's dots go out and the new one's come in, each
  at its own moment, so the stone re-carves itself over MORPH. The keystone flashes on the beat; sparks drift with
  the grain cloud; the light follows the drone's level (cold blue when frozen).
- A flame burns for each part of the drone, lowest on the left, with its note name under the floor. Parts arriving
  or leaving in a morph are dim. "PLAY A KEY" when there is no drone.
- The bottom row is the four knobs of the page you're on (a colour per page: main, FX, ENV, LFO): name, value, bar.
- Zoom: turning anything fills the whole screen for about two seconds: its name on a coloured bar, the value in big
  dots, a wide bar, and where the control lives (K3, FX + K1, SELECT...). Messages (START OVER, SAVED, LET GO) fill
  it for a second and a half.

MIDI in (USB or TRS) plays the keys the same way (note-offs are ignored) and its clock (with Start for the downbeat)
drives the tempo. The keys also send their notes, on and off, over USB MIDI and Bluetooth (to a computer connected to
the FM-1, which advertises as "FM-1" and four hex digits, or to the device GLO connected). MIDI in over Bluetooth
plays and clocks it the same way as USB.

## What was checked on the Mac (`app/tools/render.c`, 2026-12-05)

- Morph, A to E: E3 and E4 stay, the other three cross one at a time over 20 s, the level steady between −21 and −24
  dBFS. Keys changed faster than the morph never take more than 8 voices.
- EVOLVE over 3 minutes: at 0 % the level stays within −25.0 to −21.5 dBFS and the share over 1 kHz within −18.8 to
  −16.2 dB; at 50 % −28.2 to −24.1 dBFS and −19.7 to −15.3 dB, and the voicing had become A1 A2 B3 E4 A4; at 100 %
  the brightness reaches −11.8 dB over 1 kHz. At SPEED 4X parts are traded sooner.
- Start over: no click. Paused, EDIT then PLAY leaves only the room's tail (−54.6 dBFS) and the memory empty
  (−240 dBFS); the pulse does not come back.
- Levels at the defaults: the drone between −21 and −25 dBFS RMS. Everything maxed (COLOR, REVERB, 30 s room, DELAY, PULSE,
  filter open): peaks −4.8 dBFS on headphones and −5.8 on the speaker.
- Speaker mode: unplugging crossfades without a click; the speaker gets −6.8 dB under 200 Hz (shares of the whole)
  where headphones get −3.3.
- Delay: at 90 BPM, 3/16 is 500 ms; an impulse comes back left at 0.5 s and right at 1.0 s.
- MIDI clock at 100 BPM: the tempo reads 99.8–100.8 and the delay follows it; beats closer than 0.1 s merge, so a
  clock starting just after a free-run beat doesn't flam the pulse.
- Filter: a slow sweep from LP 60 Hz to HP 1.2 kHz, no clicks.
- Cost: about 1,250 Mac instructions per 44.1 kHz frame for the drone at the defaults with EVOLVE at 50 % (1,160
  before EVOLVE) and about 2,460 with every voice, everything maxed. The FM-1 has roughly 8,160 cycles per frame.

```bash
cc -O2 -ffp-contract=off -std=c99 -Wall -Wno-unused-function -DTB_STANDALONE -Iapp -o build/render app/tools/render.c -lm && build/render build/wav
```

A single scenario: add its name (morph, evolve, startover, drone, oneshot, drop, pulse, delay, vault, speaker, levels,
filter, clock, pump, stress, long, tour, tone, ticks, tickgrid, storm; cpu_idle, cpu_boot and cpu_stress under `/usr/bin/time -l`).

## Building

```bash
git clone --recursive https://github.com/pour-over/tomba-fm1 && cd tomba-fm1
```

The firmware build needs Docker (the JieLi toolchain is Linux x86-64), the toolchain (`base/tools/get_toolchain.sh`),
the three AC79 SDK files it reads (`sh app/tools/get_sdk_min.sh`) and a Python with Pillow and fonttools. See
fm1-base's README for the details.

```bash
./build.sh
```

The host simulator runs the real app with its screen and the test script:

```bash
./build.sh --host && app/build/host/tomba_host app/tests/basic.txt app/build/host
```

The browser emulator (Emscripten 6.0.10):

```bash
./build.sh --web
```

Install over USB:

```bash
python3 base/tools/fm1_install.py app/build/tomba.fwsc
```

To go back to stock, use the installer's last section or M-VAVE's workbench, which restores the original V15. If an
install fails and the FM-1 won't start, recover with `base/bsp/tools/fm1_rescue.sh`.

## Licence

TOMBA-1 is MPL-2.0 (`LICENSE`). fm1-base and felucca-bsp are MPL-2.0 too, with their own credits in `base/`.
The MKE-P37 package also has felucca-bsp's `boards/smk37` (GPL-3.0, from DUELL, OberVave and genkigenki's SMK-37
port of Felucca), so that package is GPL-3.0 as a whole; `base` and `base/bsp` are pour-over's forks, branch smk37.
M-VAVE and FM-1 are trademarks of their owners; TOMBA-1 is not affiliated with M-VAVE.
