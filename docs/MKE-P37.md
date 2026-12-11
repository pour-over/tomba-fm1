# TOMBA-1 on the MKE-P37

TOMBA-1 running on the keyboard itself: EROK's MKE-P37, a keyboard of M-VAVE's SMK-37 family (37 keys, 16 pads,
8 knobs, 4 faders, two wheels, a 240 × 240 screen). The same drone as on the FM-1, played from the keyboard's own
controls. Its package is `tomba-X.Y-smk37-mke.fwsc` in each release, from 1.3.1. It is for the MKE-P37 only: there is
no package for the SMK-37 Pro or Elite.

## Install

In Chrome or Edge: **[pour-over.github.io/tomba-fm1/mke/](https://pour-over.github.io/tomba-fm1/mke/)**. Connect the
keyboard by USB and press Install. With M-VAVE's own firmware the keyboard answers on its port `MKE-P37-Private`;
with TOMBA-1 its port is `Felucca`. The page asks both.

Or from a computer with Python (fm1-base's tool, in `base/tools`):

```bash
python3 base/tools/fm1_install.py tomba-1.3.2-smk37-mke.fwsc --port MKE-P37-Private
```

(`--port Felucca` when TOMBA-1 or another firmware on fm1-base runs.) The keyboard restarts as `MKE-P37_71` and the
version's digits (1.3.2: `MKE-P37_71010302`).

The install writes only the app area (0x04000–0x9CFFF) and the update staging (0xBB000–0xBFFFF). The boot head, the
Bluetooth pairing, the factory trim and the keyboard's own data stay as they are. TOMBA-1 keeps its settings at
0xC2000–0xC7FFF. Your sounds in M-VAVE's firmware can't be backed up over USB; they are in a region TOMBA-1 does not
write, but M-VAVE's firmware may not find them again after another firmware has run.

## Back to M-VAVE's firmware

Use **M-UPGRADE**, M-VAVE's updater (www.m-vave.com/download), with the MKE-P37's firmware. To install another
firmware, use its installer: TOMBA-1 takes any package for the MKE-P37 that has its own update loader.

If the keyboard won't start: the boot head and the chip's own update mode are never written, so M-UPGRADE's
recovery mode can still put M-VAVE's firmware back.

## The controls

As in the README's table for a 37-key keyboard, with the keyboard's buttons as the FM-1's panel:

| Control | What it does |
|---|---|
| Keys | The drone's key, as the FM-1's keys (37 of them). OCT− / OCT+ move them. |
| Faders 1–4 | REVERB, TICKS, PULSE, RAIN. All four down is the drone alone. |
| Knobs 1–4 (top row) | FILTER (the middle is open), EVOLVE, SPEED, TEMPO: a BPM a click, 66.6 at every power-on |
| Knobs 5–8 (bottom row) | DECAY, DELAY, TAPE, GLITCH (how busy and how glitchy the ticks are: one value) |
| Mod wheel | CLOUD |
| Pitch wheel | INTENSITY: up, more of everything and a thunder at the top; down, less |
| Pads, top row | OPEN FIFTH, LOW PAD, FIFTHS, CLUSTER · the echo's TIME: 1/16, 1/8, 3/16, 1/4 |
| Pads, bottom row | PLAY, FREEZE, LET GO / BACK, START OVER · THUNDER (harder is nearer), NEW SEED, TAP TEMPO, SAVE |
| KNOB BANK | Lit: the knobs are the FM-1's. Knobs 1–4 are K1–K4, 5 is SELECT (MORPH), 6 PRESET (the drone), 7 ALGO (TEMPO), 8 the volume |
| FX, SCALE, CHORD, ARP held | The FM-1's FX, ENV, LFO and ARP pages: knobs 1–4 are that page's four |
| PARA | EDIT: start over |
| PATCH | HOME: the drone lets go; again, it returns |
| FADER BANK | SAVE |
| SEQ, PLAY, REC | New seed, play / pause, freeze |
| < and > | Volume down and up |

The sound comes out of the keyboard's audio output, its low end whole (there is no speaker to protect), and over USB (the keyboard is a USB audio device, "TOMBA
MKE-P37"). Bluetooth is off in this build: GLOBE and BT do nothing. The pads stay dark.

## How it was tested

On an EROK MKE-P37 (flash chip EB6014), 2026-12-10: installed over DUELL through the chip's update mode, after a
backup of the whole flash; then updated by itself over USB-MIDI (`fm1_install.py --port Felucca`). A key sent over
MIDI starts the drone, heard on the keyboard's USB audio, and the keys send their notes. Not tested yet: the install
from M-VAVE's V015 (the same update entry DUELL's MKE-P37 package installs through) and the way back to V015.

1.3.2, 2026-12-11: the pulse heard on the keyboard's audio output (1.3.1 cut everything under 200 Hz there, as for
the FM-1's speaker, so the pulse was all but silent); the tempo recorded over USB at power-on (66.5 BPM measured, 66.6
set) and after 40 clicks of knob 4 sent over MIDI (106.9 measured, 106.6 set).

## Licence

This build includes felucca-bsp's `boards/smk37` (the keyboard's input driver and screen wiring, GPL-3.0, from
DUELL, OberVave and genkigenki's SMK-37 port of Felucca), so the MKE-P37 package is GPL-3.0 as a whole. Its
complete source is this repository at the release's tag, with `base` (pour-over/fm1-base, branch smk37) and
`base/bsp` (pour-over/felucca-bsp, branch smk37). TOMBA-1's own files stay MPL-2.0.
