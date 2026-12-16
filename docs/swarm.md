# Swarm, the example instrument

`Swarm.clap` is one C++ file, [example/Swarm.cpp](../example/Swarm.cpp), that needs nothing but CLAP's headers and Windows. It is there to show what CLAP has and MIDI has not, and to be copied from.

- **A voice for every particle.** Up to 256 notes, each with its own Pitch, Pan, Brightness and Level, also when they share a key.
- **Modulation that leaves the knob alone.** Its window marks where every voice is on a slider, while the slider stays put.
- **The end of a voice.** It says when a note has gone silent, its release included.
- **A look inside.** A read-only parameter shows where its LFO is, two voices that come into tune are reported, and so is every grain it plays by itself.
- **Both ways.** It sends each grain as a note, for another instrument to play, and plays tables of grains that the host sends.

Each voice is a saw through a low-pass filter.

## Parameters

| Name | Range | Default | Notes |
| --- | --- | --- | --- |
| `Pitch` | -24 to 24 semitones | 0 | Added to the note's key |
| `Pan` | -1 to 1 | 0 | Left to right |
| `Brightness` | 0 to 1 | 0.45 | The filter, over 7.5 octaves |
| `Level` | 0 to 1 | 0.7 | How loud each voice is |
| `Attack` | 0.001 to 2 s | 0.005 | Until the note is at its full level |
| `Release` | 0.01 to 8 s | 0.4 | Until the note is 60 dB down. Then it has ended |
| `Filter LFO Rate` | 0.05 to 8 Hz | 0.4 | One LFO for every voice |
| `Filter LFO Depth` | 0 to 4 octaves | 0 | How far it moves the filter, each way |
| `Filter LFO Sync` | Off, 4 bars, 2 bars, 1 bar, 1/2, 1/4, 1/8 | Off | How long one turn of the LFO is, in time with the host. Off: as Filter LFO Rate says |
| `Grains` | 0 to 20 a second | 0 | Short grains each voice scatters, on its note or a fifth or octave above, two octaves at most |
| `Grain Size` | 0.02 to 2 s | 0.35 | How long each lasts |
| `Grain Spread` | 0 to 1 | 0.5 | How far grains land from their note's pan, and drift |
| `Filter LFO` | -4 to 4 octaves | none | Read-only: how far the LFO has moved the filter. `param_filter_lfo` in the Info CHOP |

The first four can be modulated, for all voices or for one.

## Its events

Their space is `com.function-store.tdxclap.swarm`. Types 0 and 1 come to [`onCustomEvent`](interface.md#oncustomevent), type 2 goes the other way with [`sendEvent`](interface.md#events-of-the-plugins-own).

### Type 0: two voices in tune

Two voices have bent into a unison, a fifth or an octave, and stayed there for a moment.

```python
lower, higher, interval, strength = struct.unpack('<iiff', data)
```

| Field | What it is |
| --- | --- |
| `lower`, `higher` | the notes' ids. `voiceOf()` gives the `Id` each has in the Voices input |
| `interval` | 0, 7 or 12 semitones |
| `strength` | the level of the quieter one, 0 to 1 |

In tune means within 10 cents for 60 ms. A pair is told once, and again only after it was 30 cents apart. Notes that start in tune, and voices that are hardly heard, do not count.

### Type 1: every grain as it is now

```python
ROW = np.dtype([('Id', '<i4'), ('Pitch', '<f4'), ('Pan', '<f4'), ('Level', '<f4'), ('Age', '<f4')])
rows = np.frombuffer(data, ROW)
```

One row for each grain, 128 at most.

| Column | What it is |
| --- | --- |
| `Id` | the grain's own, not used again |
| `Pitch` | a MIDI key, with its fraction |
| `Pan` | -1 to 1 |
| `Level` | 0 to 1, its fade in and out included |
| `Age` | 0 to 1 of its life |

It comes once for every block of audio, so twice a frame at 60 fps, and once more without rows when the last grain has gone.

### Type 2: play these grains

```python
rows = np.array([[60, -0.5, 1, 0.3], [67, 0.5, 0.8, 0.3]], '<f4')
op('claphost1').sendEvent('com.function-store.tdxclap.swarm', 2, rows.tobytes())
```

One row for each grain: its pitch as a MIDI key with its fraction, its pan from -1 to 1, its level from 0 to 1, and its length in seconds, 0.02 to 2. They start together, at the event's `delay`, and need no note and no **Grains**. Those there is no room for among the 128 are not played. They belong to no note, so `panic()` does not cut them short.

## The notes it sends

Every grain is also a note, to [`onNoteOut`](interface.md#onnoteout): on when it starts, off when it ends. `noteId` is the grain's `Id` in the table, `key` the nearest to its pitch, and `velocity` its level at its loudest.

## For an instrument of your own

**A value that is always moving**, such as an LFO or a level: make it a read-only parameter. It becomes a channel without a script, here and in other hosts that show such parameters.

**Something that happens:** send an event when it does, as with two voices in tune.

**Something for another instrument to play:** send notes, which any host understands, as the grains do.

**Everything that sounds**, with whatever qualities your instrument has: send one event with a table, a row for each voice, as with the grains. In TouchDesigner the callback only keeps the newest, and a Script CHOP unpacks it once a frame into one sample for each, ready for a CHOP to POP. Both are short: [swarm_callbacks.py](../demo/sound/swarm_callbacks.py) and [grains_callbacks.py](../demo/sound/grains_callbacks.py).

The layout of an event is yours, so write it down, as here. A plugin asks the host for the number of its space in `init()`, by name (`clap.event-registry`): look for `findSpace` in Swarm.
