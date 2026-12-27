# STROM

An electronic drone synth for the M-VAVE FM-1. Four layers, each a held chord of up to four notes on one of nine
synthetic engines, into dirt, filter, delay and a long reverb. No sequencer, no drums. It is played like MONODRONE;
the code and the sounds are its own.

*Strom* is German for electric current.

![STROM's pictures: black hole, wormhole, prominence, Saturn, warp, galaxy, eclipse, pulsar](preview/pictures.png)

## Install

`strom.fwsc` is the built firmware. With fm1-base's installer and the FM-1 on USB:

    python3 tools/fm1_install.py strom.fwsc

To go back, install any other firmware the same way (hold **OCT-** while switching on if it does not start).

## Start

It is silent when it starts. Press **PLAY** and the scene swells in, or just play a key.

| Control | Does |
| --- | --- |
| **Keys** | Held together they build a chord on the selected layer (four notes at most; a fifth replaces the last). Let go and it goes on. The next fresh key starts a new chord and the voices glide there. Press harder: louder and brighter. |
| **PLAY** | Everything fades in or out, each layer over its SWELL |
| **SEQ** | The selected layer in or out |
| **SELECT** | Layer 1 to 4 |
| **ALGO** | The layer's engine |
| **PRESET** | Scene 1 to 32; while it sounds, one glides into the next over MORPH |
| **K1-K4** | What the bottom of the screen says |
| **OCT- / OCT+** | The keyboard's octave. With **SEL**: the layer's chord. With **GLO**: all chords. |
| **ARP** | FREEZE: the delay and the reverb hold what they have, for as long as you like |
| **REC** | The pulses start again together here. Tap in time to set the tempo. |
| **SAVE** | Saves the scene. **SAVE + white key**: into that slot. **SAVE twice**: rename it. |
| **SEL + white key** | That scene. The white keys are the sixteen the current scene is among; with SEL (or SAVE) still held, the first black key makes them 1-16, the second 17-32. |
| **SEL + knob** | For now only: it springs back when you let go of SEL |
| **SEL + PLAY** | Mutate: every layer nudged at random |
| **GLO + white key 1-4** | That layer in or out |

## Pages

| Button | Pages |
| --- | --- |
| **HOME** | LAYER (the engine's two knobs, CUTOFF, LEVEL), SHAPE (TUNE, GLIDE, SWELL, DRIFT), OUT (PAN, RESO, DRIVE, SPACE) |
| **EDIT** | SHAPE |
| **LFO** | PULSE (RATE, DEPTH, SHAPE, TARGET), TIDE (SPEED, and how far it moves TIMBRE, FILTER, SPACE), SCENE (MORPH, TEMPO) |
| **GLO** | MIX, PAN |
| **ENV** | MACRO, GLOBAL (DETUNE, SUB, STATIC, UNREST). Hold ENV and turn a macro: full or off. **ENV + GLO**: all macros off. |
| **FX** | The keys become effects; again for DIRT, FILTER, DELAY, REVERB. HOME goes back to notes. |

**PULSE** is what makes it electronic: each layer can throb in time, from eight bars to a sixteenth, on its level,
cutoff, pitch or either engine knob. It is a modulation, not a pattern: turn DEPTH to 0 and the layer just holds.

**Macros**: VOLT (overdriven), VOID (endless space), WARP (out of tune and unsteady), SURGE (the layers pump against
each other).

**FX keys** (black keys, left to right): STUTTER, GATE, CRUSH, RING, HIGHPASS, LOWPASS, THROW, WASH, DIVE, RISE,
BLACKOUT. Hold one; tap it twice or hold it two seconds to latch it. The first four white keys bring layers in and out.

## The picture

The upper half of the screen changes with the scene: worlds, a black hole, a wormhole, a solar prominence, Saturn's
rings, warp speed, a galaxy, an eclipse, a pulsar. In each one every layer has a part in its own colour that grows
brighter as it sounds; the mark at the bottom is the selected layer. FREEZE stops the picture too. Which scene has which
is the list at the top of `app/pictures.h`.

## Engines

| | | K1, K2 |
| --- | --- | --- |
| SUPER | three spread saws and a sub | SPREAD, SUB |
| PWM | two pulses, their widths moving | WIDTH, MOTION |
| SYNC | hard sync that sweeps itself | SYNC, SWEEP |
| FM | two operators | RATIO, INDEX |
| RING | a saw against a sine | TUNE, RING |
| FOLD | sines folded over themselves | FOLD, SKEW |
| VOX | a machine's voice | VOWEL, BUZZ |
| DATA | random bits read round and round | LENGTH, MUTATE |
| COIL | a ringing coil struck each cycle | PITCH, ARC |

MIDI: notes build chords as the keys do; CC 1 K1, 7 level, 74 cutoff, 71 resonance, 91 reverb, 93 delay; aftertouch.

## Where it saves

One flash sector, 0xFE000, a short record for each save. KOERPER, COLLEEN, COLLEEN DRONE and BREADBIN keep theirs
elsewhere. When it is full (33 records) it is erased and the saved scenes written again: power lost in that instant
loses them. Scenes saved with STROM's first version (sixteen scenes) are kept.

## Build

`sh build.sh` in WSL makes `build/strom.fwsc` (`--host` the simulator). It uses fm1-base and the JieLi toolchain in
`~/fm1-ebm-build`. Tests: `app/tests/basic.txt` (the simulator's script), `app/tests/stress.c` (the sound alone).

If the header's load goes red and stays there, the chords lose a note each until the next scene is called up.

## Status

Tested in fm1-base's host simulator only. **Not yet tested on a real FM-1**: the CPU load there is an estimate.

## Credits and licence

MPL-2.0 (see `LICENSE`). Built on [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal and
[felucca-bsp](https://github.com/hugelton/felucca-bsp), from Felucca by Leo Kuroshita (Hügelton Instruments). The way it
is played follows [MONODRONE](https://github.com/monoeater/FM-1_Monodrone); no code is taken from it. Fonts: Barlow (SIL
OFL 1.1). Not affiliated with M-VAVE.

The screen reader's word list address in `app/words.tsv` is a placeholder.