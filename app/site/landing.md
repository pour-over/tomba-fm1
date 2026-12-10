# TOMBA-1

TOMBA-1 turns the M-VAVE FM-1 into a deep drone that evolves. Press a key and the drone starts in that key. Press
another and it moves there slowly, the shared notes staying while the rest cross over one at a time. EVOLVE keeps
every part drifting, SPEED sets how fast, and a long bright room and a ping-pong echo sit around it. A soft pulse
and a glitchy hi-hat of digital ticks can join it, and a storm can roll in, its thunder setting the ticks off. TAPE puts
all of it on a worn tape. It can play through Bluetooth headphones or a Bluetooth speaker, and from a 37-key keyboard
such as M-VAVE's SMK-37 Pro, its faders, encoders, pads and wheels each with a job.

![TOMBA-1 playing a drone in A: the key in big dots in a stone doorway, a flame for each note of the drone](manual/img/screen-drone.png "TOMBA-1 on the FM-1's screen")

This is version {{VERSION}}. You install it at your own risk, and the installer can put M-VAVE's own firmware back.

- [Try it in the browser](emu/). Play it right here, with sound. It runs the same code as the FM-1.
- [Install](install/) it from Chrome or Edge, with the FM-1 connected by USB.
- The [Manual](manual/) explains the controls and the screen.
- On EROK's MKE-P37 keyboard it runs in place of the keyboard's own firmware: [install it there](mke/) from Chrome or
  Edge, and read the [MKE-P37 guide](https://github.com/pour-over/tomba-fm1/blob/main/docs/MKE-P37.md).
- [Download {{PKG}}](firmware/{{PKG}}) to use the command-line installer: `python3 tools/fm1_install.py {{PKG}}`.
- The [Source](https://github.com/pour-over/tomba-fm1) is under MPL-2.0 (the MKE-P37 package as a whole: GPL-3.0). It's built on fm1-base and felucca-bsp,
  which come from Felucca by Leo Kuroshita, Hügelton Instruments.

M-VAVE, FM-1, SMK-37, EROK and MKE-P37 are trademarks of their owners. TOMBA-1 is not affiliated with M-VAVE.
