# Tone recorder: the board's tones checked on the controller host

## Summary

- **What it does.** `tonewatch` records the board's eight tones from the
  AVB audio device the controller host makes of the board. It checks
  them as they stream, so an hour of 8-channel 96 kHz audio (about 11 GB)
  never has to be stored. Every second it logs each channel's frequency
  and level. It flags phase jumps, level changes and dropouts, with their
  times. `hour_run.sh` runs it for a set time, and every minute it also
  logs the host's gPTP port facing the board, the board's own figures,
  and optionally a linuxptp peer.
- **Why.** A clean result from the board's own counters says nothing about
  what a listener hears. This checks the audio at the far end, on the
  host's own audio clock.
- **Results** from the first hour are in
  [docs/MAC_GPTP_TEST.md](../../docs/MAC_GPTP_TEST.md).
- **Needs** only the host's developer command line tools (`swiftc`). No
  install, no root. The host's audio system asked for no recording
  permission when the tool was run from a terminal.

## Build

    swiftc -O -o tools/tone_recorder/tonewatch tools/tone_recorder/tonewatch.swift

## Run

The board runs `examples/apps/tones_entity`. Its AAF output carries tones at
1000, 1001 ... 1007 Hz, -20 dBFS. The host has connected that output to
itself, for example by acquiring the entity in its network device browser.

    tools/tone_recorder/tonewatch "AVB Audio IO" 3600 /tmp/tones

The device is found by the start of its name. The first tone and the step
between tones can follow as two more arguments (defaults 1000 and 1).

A whole run, with the gPTP side, one reading a minute:

    PORT=en17 CONSOLE=/dev/cu.usbmodem1203 PEER_SSH=user@pi \
        tools/tone_recorder/hour_run.sh 60 /tmp/hour

`serial_cmd.py` is the console helper it uses:
`serial_cmd.py <device> <seconds> <command>...`.

## What it logs and flags

In the out directory:

- `seconds.txt`: one line a second. For each channel: frequency (Hz, by
  the phase step of a quadrature demodulator at the nominal tone over
  10 ms blocks), level (dBFS), and the second's count of phase glitches,
  level glitches and dropouts.
- `glitches.txt`, each with its time in seconds from the start:
  - a **phase glitch**: a block-to-block phase step more than 0.02 rad from
    the running mean, which is a third of a sample at 1 kHz and 96 kHz;
  - a **level glitch**: a block more than 1 dB from the running level;
  - a **dropout**: a block below -60 dBFS;
  - a **recorder gap**: a jump in the tap's sample times. That is the
    recorder's fault, not the stream's;
  - a **recorder restart**: the host changed its default devices, the
    engine followed them, and the tool selected the board's device again.
- `rates.txt`, each minute: the device's nominal and actual sample rate as
  the host's audio system reports them, and its samples counted against
  the host's own clock. Against nominal, that shows which clock the
  host's audio device follows.
- `start.wav`, `middle.wav`, `end.wav`: 10 s each.

`hour_run.sh` adds `minutes.txt` (the host's port from `ioreg`, the count
of Pdelay exchanges its gPTP log aborted, the board's `eth` and `entity`
figures, the peer's `pmc` port state, and the recorder's progress). It also
keeps `avbdiagnose` snapshots at the start, the middle and the end.
