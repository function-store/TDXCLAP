# TDXCLAP

A CLAP host for TouchDesigner, as a custom CHOP, with a small instrument that shows what it is for. A prototype. It loads a `.clap`, gives its audio out as channels, and takes notes and modulation from channels or from Python.

For TouchDesigner 2025 (built against 2025.33070, Python 3.11), on Windows. It has no transport or parameter page yet.

| | |
| --- | --- |
| [docs/why-clap.md](docs/why-clap.md) | what CLAP would bring to TouchDesigner, on one page |
| [docs/interface.md](docs/interface.md) | the operator's parameters, inputs, Python methods and callbacks |
| [docs/design.md](docs/design.md) | how a host should work, how this one is built and what testing it showed |

## Why CLAP

- **A voice for every particle.** Each note has an id, and its own pitch, pan, level and modulation.
- **The end of a sound is known.** The plugin says when a note has gone silent, so a visual can live as long as its sound.
- **Modulation leaves the knob alone.** TouchDesigner pushes a parameter, and the preset stays as it was.

MIDI has the first for about 15 notes (MPE), and the other two not at all. [More, with what we measured and what is still to be shown](docs/why-clap.md).

## Build

It needs Visual Studio 2022 and an installed TouchDesigner 2025, whose C++ headers it uses. Set `-D TD_DIR=...` if it is not 2025.33070 in its usual place.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Copy `build/Release/ClapCHOP.dll` into a `Plugins` folder beside the `.toe`. TouchDesigner asks before it loads a new build. The DLL cannot be replaced while a TouchDesigner that has loaded it is open.

## Use

Put down a **CLAP Host** CHOP, set **File** to the `.clap`, and wire it to an Audio Device Out CHOP at the same sample rate. It cooks only when something asks for its output. **Display Plugin GUI** opens the plugin's own window; the plugin runs without it too.

**From channels**, without a script:

| Input | |
| --- | --- |
| Audio | for the plugin to work on |
| Voices | one sample for each voice: `Id`, `Gate`, `Key`, `Velocity`, and channels named after parameters, such as `Pan`, for that voice alone |
| Modulation | channels named after parameters, for all voices. The knobs stay where they are |

So particles go through a POP to CHOP into Voices, and each has a voice of its own.

**From Python:**

```python
c = op('claphost1')
n = c.noteOn(60, velocity=0.8)           # gives the note's id
c.noteExpression(n, 'tuning', 7.0)
c.paramMod('Pan', -0.5, noteId=n)        # for this note alone, and the knob stays where it is
c.paramMod('Brightness', 0.2)            # for all of them; 0 takes it away
c.noteOff(n, delay=0.25)                 # seconds from the start of the next cook's audio
c.params()                               # id, name, module, min, max, default, value of each

me.parent().store('clap', c.saveState()) # keeps everything the plugin is
c.loadState(me.parent().fetch('clap'))
```

**A project does not bring the plugin's state back by itself.** TouchDesigner saves it but does not hand it back on opening, so keep it with `saveState()`, and give it back with `loadState()` in the `onLoad` callback.

`c.panic()` ends every note at once.

When a note has stopped sounding, its release included, the **Callbacks DAT** is told:

```python
def onNoteEnd(op, noteId, key, channel, seconds, voice):
	return  # voice: the Id from the Voices input
```

And when the plugin has something of its own to say, `onCustomEvent(op, space, type, data, seconds)` is. A value it shows as a read-only parameter, such as an LFO, is a channel of the Info CHOP: `param_filter_lfo`.

Every parameter, input, method, callback and Info CHOP channel, and how long a note's id is good, is in **[docs/interface.md](docs/interface.md)**.

## Swarm, the example

`Swarm.clap` is an instrument in one C++ file that needs nothing but CLAP's headers. It is there to show what CLAP has and MIDI has not:

- **A voice for every particle.** Up to 256 notes, each with its own Pitch, Pan, Brightness and Level through the Voices input or `paramMod(..., noteId=n)`, also when they share a key.
- **Modulation that leaves the knob alone.** Its window marks where every voice is on a slider, while the slider stays put.
- **The end of a voice.** `onNoteEnd` comes when the release is over, so a particle can live as long as its sound.
- **A look inside.** An LFO moves the low-pass filter of every voice, and the read-only parameter **Filter LFO** says how far, in octaves. It is off until **Filter LFO Depth** is turned up.
- **Events of its own.** When two voices bend into a unison, a fifth or an octave and stay for a moment, Swarm says so. And it has voices nobody asked it for, short grains that scatter from each note, and tells where every one of them is. They are off until **Grains** is turned up.

```python
n = c.noteOn(60, velocity=0.3)                    # a particle is born
c.paramMod('Pan', x, noteId=n)                    # every frame, from where it is
c.paramMod('Pitch', speed * 12, noteId=n)
c.noteOff(n)                                      # it starts to fade; onNoteEnd says when to remove it
```

Both events are in the space `com.function-store.tdxclap.swarm`.

**Type 0, two voices in tune:**

```python
lower, higher, interval, strength = struct.unpack('<iiff', data)
```

`lower` and `higher` are the notes' ids, and `voiceOf()` gives the particle of each. `interval` is 0, 7 or 12 semitones. `strength` is the level of the quieter one, 0 to 1. In tune means within 10 cents for 60 ms. A pair is told once, and again only after it was 30 cents apart. Notes that start in tune, and voices that are hardly heard, do not count.

**Type 1, all the grains as they are now:**

```python
ROW = np.dtype([('Id', '<i4'), ('Pitch', '<f4'), ('Pan', '<f4'), ('Level', '<f4'), ('Age', '<f4')])
rows = np.frombuffer(data, ROW)
```

One row for each grain, 128 at most. `Id` is a grain's own and is not used again, `Pitch` is a MIDI key with its fraction, `Pan` is -1 to 1, `Level` and `Age` are 0 to 1. It comes once for every block of audio, so about twice a frame, and once more with no rows when the last grain has gone.

**For a plugin of your own**, that is the pattern: one event with a table of everything that sounds, a row for each, with whatever columns the instrument has. The callback keeps the latest, and a Script CHOP unpacks it once a frame into one sample for each, ready for a CHOP to POP. `demo/sound` has all of it, in about 20 lines.

## The demo

![Particles bouncing off coloured pads, each with a voice of its own](docs/demo.jpg)

```powershell
cmake --build build --config Release --target demo
```

copies the operator and Swarm into `demo/Plugins`. Then open `demo/SwarmDemo.toe`; it plays at once, through the default audio device. TouchDesigner asks whether to allow the plugin the first time, and again after each new build of it.

Particles fall on pads, one pad for each key. The first pad a particle hits gives it a note. From then on the particle steers that note: across is its pan, its height above the place it hit its pitch, its speed its brightness. When Swarm says the note has ended, the particle goes. Turn **Per Voice** off to hear what is lost when they all steer the same knobs, as on one MIDI channel. **Open Swarm** shows the same voices from the instrument's side.

The picture feeds back into itself, and Swarm's filter LFO drives that: it streams outwards as the filter opens and draws in as it closes. A line joins two particles whose voices have just come into tune. The gold sparks are the grains Swarm plays by itself, each where it sounds: pan across, pitch up.

Inside `SwarmDemo` are three parts, wired together:

| | |
| --- | --- |
| **Particles** | The pads and the particle loop, in POPs. Takes in how many notes have ended for each particle, and lets a particle go when its note has |
| **Sound** | **Where CLAP is.** Attributes named after Swarm's parameters go through a POP to CHOP into Voices. With Per Voice off, their average goes into Modulation instead. Out come the LFO, as a channel, the pairs of voices in tune, and the grains |
| **Visuals** | Glow, trails, the light on the pads, the lines, and the picture with its feedback loop. Gets channels and points, and knows nothing of CLAP |

No script runs every frame to steer the voices. The grains are the one stream that goes through Python: a callback that keeps the latest bytes, and a Script CHOP that unpacks them. Otherwise it is there for when the plugin loads, when a note ends, when two voices come into tune, and for the parameters that are Swarm's own, Clear and Open Swarm. Three steps are GLSL POPs: the bounce, the light on the pads and the lines. Each has to look through all the particles or pads, which a Math Mix cannot do in a few entries.

## Resources

**CLAP**

- [cleveraudio.org](https://cleveraudio.org/), the project's site
- [free-audio/clap](https://github.com/free-audio/clap), the standard. The headers are its documentation, and are in `third_party/clap` too. Start with [events.h](https://github.com/free-audio/clap/blob/main/include/clap/events.h) for notes, expressions and modulation, and [ext/params.h](https://github.com/free-audio/clap/blob/main/include/clap/ext/params.h) for parameters
- [clap-helpers](https://github.com/free-audio/clap-helpers), C++ helpers for writing plugins and hosts
- [clap-host](https://github.com/free-audio/clap-host), the reference host
- [clap-validator](https://github.com/free-audio/clap-validator), which tests plugins. Swarm has not been through it yet

**TouchDesigner**

- [Custom Operators](https://docs.derivative.ca/Custom_Operators) and [Write a CPlusPlus CHOP](https://docs.derivative.ca/Write_a_CPlusPlus_CHOP)
- [Audio VST CHOP](https://docs.derivative.ca/Audio_VST_CHOP), how TouchDesigner hosts plugins today
- Derivative's C++ samples, in `Samples/CPlusPlus` of an installed TouchDesigner

## Files

| | |
| --- | --- |
| `src/ClapHost` | the host. Knows nothing of TouchDesigner |
| `src/Inputs` | turns the Voices and Modulation tables into notes and modulation. Knows nothing of TouchDesigner either |
| `src/PluginWindow` | the window a plugin's interface sits in |
| `src/ClapCHOP.cpp` | the operator and its Python methods |
| `example/Swarm.cpp` | the example instrument, built as `Swarm.clap` |
| `demo/SwarmDemo.toe` | the demo. Its scripts and shaders are in the folders beside it, which it reads when they change |
| `test/HostCheck.cpp` | checks the host on Swarm without TouchDesigner: `ClapHostCheck.exe`. Its window opens and closes by itself, and is pictured in `window.bmp` |
| `third_party/clap` | CLAP's headers (1.2.10, MIT), from [free-audio/clap](https://github.com/free-audio/clap) |

## License

[MIT](LICENSE), and so are CLAP's headers ([their license](third_party/clap/LICENSE)). The build also uses Derivative's C++ headers from an installed TouchDesigner. They are not in this repository, and by their own terms are only for use with TouchDesigner, by those who hold a license for it.
