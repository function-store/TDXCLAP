# TDXCLAP

A CLAP host for TouchDesigner, as a custom CHOP, with a small instrument that shows what it is for. A prototype. It loads a `.clap`, gives its audio out as channels, and takes notes, parameters and modulation from Python.

For TouchDesigner 2025 (built against 2025.33070, Python 3.11), on Windows. It has no custom events, transport or parameter page yet.

| | |
| --- | --- |
| [docs/why-clap.md](docs/why-clap.md) | what CLAP would bring to TouchDesigner, on one page |
| [docs/interface.md](docs/interface.md) | the operator's parameters, Python methods and callbacks |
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

**A project does not bring the plugin's state back by itself.** TouchDesigner saves it but does not hand it back on opening, so use `saveState()` and `loadState()` as above.

`c.panic()` ends every note at once.

When a note has stopped sounding, its release included, the **Callbacks DAT** is told:

```python
def onNoteEnd(op, noteId, key, channel, seconds):
	return
```

Every parameter, method, callback and Info CHOP channel, and how long a note's id is good, is in **[docs/interface.md](docs/interface.md)**.

## Swarm, the example

`Swarm.clap` is an instrument in one C++ file that needs nothing but CLAP's headers. It is there to show what CLAP has and MIDI has not:

- **A voice for every particle.** Up to 256 notes, each with its own Pitch, Pan, Brightness and Level through `paramMod(..., noteId=n)`, also when they share a key.
- **Modulation that leaves the knob alone.** Its window marks where every voice is on a slider, while the slider stays put.
- **The end of a voice.** `onNoteEnd` comes when the release is over, so a particle can live as long as its sound.

```python
n = c.noteOn(60, velocity=0.3)                    # a particle is born
c.paramMod('Pan', x, noteId=n)                    # every frame, from where it is
c.paramMod('Pitch', speed * 12, noteId=n)
c.noteOff(n)                                      # it starts to fade; onNoteEnd says when to remove it
```

## The demo

![Particles bouncing off coloured pads, each with a voice of its own](docs/demo.png)

```powershell
cmake --build build --config Release --target demo
```

copies the operator and Swarm into `demo/Plugins`. Then open `demo/SwarmDemo.toe`; it plays at once, through the default audio device. TouchDesigner asks whether to allow the plugin the first time, and again after each new build of it.

Particles fall on pads, one pad for each key. The first pad a particle hits gives it a note. From then on the particle steers that note: across is its pan, its height above the place it hit its pitch, its speed its brightness. When Swarm says the note has ended, the particle goes. Turn **Per Voice** off to hear what is lost when they all steer the same knobs, as on one MIDI channel. **Open Swarm** shows the same voices from the instrument's side.

The particles are POPs: a Particle POP with its feedback loop, gravity from a Force Radial POP, and a Lookup Channel POP that brings the end of a note back to its particle. Only the bounce is a GLSL POP, since as a Math Mix it would need dozens of entries.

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
| `src/PluginWindow` | the window a plugin's interface sits in |
| `src/ClapCHOP.cpp` | the operator and its Python methods |
| `example/Swarm.cpp` | the example instrument, built as `Swarm.clap` |
| `demo/SwarmDemo.toe` | the demo. Its scripts and its shader are the files beside it, which it reads when they change |
| `test/HostCheck.cpp` | checks the host on Swarm without TouchDesigner: `ClapHostCheck.exe`. Its window opens and closes by itself, and is pictured in `window.bmp` |
| `test/make_probe.py`, `test/probe.py` | makes `build/probe/ClapProbe.toe`, which tests the operator when opened, saves `ClapProbeSaved.toe` and quits. Open that one next to test reopening. Each writes a `.json` and a `.wav` beside itself |
| `third_party/clap` | CLAP's headers (1.2.10, MIT), from [free-audio/clap](https://github.com/free-audio/clap) |

## License

[MIT](LICENSE), and so are CLAP's headers ([their license](third_party/clap/LICENSE)). The build also uses Derivative's C++ headers from an installed TouchDesigner. They are not in this repository, and by their own terms are only for use with TouchDesigner, by those who hold a license for it.
