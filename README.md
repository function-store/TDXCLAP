# TDXCLAP

**[CLAP](https://cleveraudio.org/)** (CLever Audio Plug-in) is a format for audio plugins, that is synths and effects, as VST3 and Audio Unit are. Bitwig and u-he started it in 2022. It is open, under the MIT license, so anyone may make plugins and hosts for it without fees or an agreement. A plugin is a `.clap` file, and a program that loads one is a **host**, such as Bitwig Studio or REAPER. What sets it apart is how closely a host can work with each single note.

**TDXCLAP** makes [TouchDesigner](https://derivative.ca/) such a host. It is a custom CHOP that loads a `.clap`, gives its audio out as channels, and takes notes and modulation from channels or from Python. A small instrument and a demo show what that is good for.

[![Particles bouncing off coloured pads. The bright ones each have a voice of their own](docs/demo.jpg)](https://youtu.be/OHksH_I2h_Q)

[Watch the demo with sound](https://youtu.be/OHksH_I2h_Q) (10 seconds, on YouTube)

A prototype, for TouchDesigner 2025 on Windows (built against 2025.33070, Python 3.11).

| Page | What is in it |
| --- | --- |
| [docs/why-clap.md](docs/why-clap.md) | what CLAP would bring to TouchDesigner, on one page |
| [docs/interface.md](docs/interface.md) | the operator's parameters, inputs, Python methods and callbacks, and the COMP |
| [docs/swarm.md](docs/swarm.md) | Swarm, the example instrument: its parameters and the events it sends |
| [docs/design.md](docs/design.md) | how a host should work, how this one is built and what testing it showed |

## Why CLAP

- **A voice for every particle.** Each note has an id, and its own pitch, pan, level and modulation.
- **The end of a sound is known.** The plugin says when a note has gone silent, so a visual can live as long as its sound.
- **Modulation leaves the knob alone.** TouchDesigner pushes a parameter, and the preset stays as it was.

MIDI has the first for about 15 notes (MPE), and the other two not at all. [More, with what we measured and what is still to be shown](docs/why-clap.md).

## Download

Get the newest zip from the [releases](https://github.com/function-store/TDXCLAP/releases), unpack the whole of it and open `SwarmDemo.toe`. TouchDesigner asks about a new plugin, `ClapCHOP.dll`: choose Allow.

The `.toe` does not work by itself. It needs the `Plugins` folder beside it, which holds the operator (`ClapCHOP.dll`) and the instrument (`Swarm.clap`), and the other folders from the zip. There is nothing to install: TouchDesigner loads the operator from that folder.

**In a project of your own:** copy `ClapCHOP.dll` into a `Plugins` folder beside the `.toe`, and open the project again. TouchDesigner asks before it loads a new plugin. The DLL cannot be replaced while a TouchDesigner that has loaded it is open.

## Build

Only to change it. It needs Visual Studio 2022 with its C++ tools, CMake, and an installed TouchDesigner 2025, whose C++ headers it uses. Set `-D TD_DIR=...` if that is not 2025.33070 in its usual place.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target demo
```

This builds the operator and Swarm, and copies both into `demo/Plugins`.

## The demo

Open `SwarmDemo.toe` from the download, or `demo/SwarmDemo.toe` after building. It plays at once, through the default audio device. TouchDesigner asks whether to allow the plugin the first time.

Particles fall on pads, one pad for each key. Some of them play: the first pad such a particle hits gives it a note and its light, and from then on the particle steers that note: across is its pan, its height above the place it hit its pitch, its speed its brightness. When Swarm says the note has ended, the particle goes. The others bounce in silence.

| Try | What you see and hear |
| --- | --- |
| **Per Voice** off | All the particles steer the same knobs, by their average. This is what is lost without a voice for each |
| **Notes** at 1 | Every particle plays, about 33 notes a second. It is as restless as it sounds |
| **Open Swarm** | The same voices from the instrument's side: where each is on the sliders, while the knobs stay put |
| **Filter LFO Depth** | The picture feeds back into itself, and streams outwards and draws in with Swarm's own LFO |
| **Grains** at 0 | The gold sparks are voices Swarm plays by itself, each where it sounds: pan across, pitch up |

A line joins two particles whose voices have just come into tune.

Inside `SwarmDemo` are three parts, wired together:

| Part | What it does |
| --- | --- |
| **Particles** | The pads and the particle loop, in POPs. Lets a particle go when its note has ended |
| **Sound** | **Where CLAP is.** `ClapPlugin` is [the COMP](#the-comp), with Swarm loaded into it, and the demo's Release, LFO and Grains parameters are bound to its own. Attributes named after Swarm's parameters go through a POP to CHOP into Voices. With Per Voice off, their average goes into Modulation instead. Out come the LFO, the pairs of voices in tune, and the grains |
| **Visuals** | Glow, trails, the lines, and the picture with its feedback loop. Gets channels and points, and knows nothing of CLAP |

**Where there is Python:** none of it steers the voices. The grains are the one stream that goes through a script every frame. Otherwise it runs when a note ends, two voices come into tune, or a parameter is changed, in the demo or in Swarm's window.

**Where there is GLSL:** three POPs, for the bounce, the light on the pads and the lines. Each has to look through all the particles or pads, which a Math Mix cannot do in a few entries.

## Use

There are two ways, and both can be in one project:

| Use | When |
| --- | --- |
| **CLAP Host**, the CHOP | It is complete by itself: audio, notes, modulation, transport and callbacks |
| **ClapPlugin**, a COMP around it | You also want the plugin's parameters as custom parameters, and its settings saved with the project |

### The CHOP

`HostExample.toe`, beside the demo, is the smallest use of it: four notes in a table, a beat that plays one after the other, and an LFO on Brightness, all without a script. A few lines of Python list what Swarm tells: the notes that ended, and two voices in tune, which is an event of its own.

Put down a **CLAP Host** CHOP, set **File** to the `.clap`, and wire it to an Audio Device Out CHOP at the same sample rate. It cooks only when something asks for its output. **Display Plugin GUI** opens the plugin's own window; the plugin runs without it too.

**From channels**, without a script:

| Input | What goes in |
| --- | --- |
| Audio | for the plugin to work on |
| Voices | one sample for each voice: `Id`, `Gate`, `Key`, `Velocity`, and channels named after parameters, such as `Pan`, for that voice alone |
| Modulation | channels named after parameters, for all voices. The knobs stay where they are |

So particles go through a POP to CHOP into Voices, and each has a voice of its own.

**From Python:**

```python
c = op('claphost1')
n = c.noteOn(60, velocity=0.8)       # gives the note's id
c.noteExpression(n, 'tuning', 7.0)
c.paramMod('Pan', -0.5, noteId=n)    # for this note alone, and the knob stays where it is
c.paramMod('Brightness', 0.2)        # for all of them; 0 takes it away
c.noteOff(n, delay=0.25)             # seconds from the start of the next cook's audio
c.panic()                            # ends every note at once
```

**What the plugin tells** comes to the Callbacks DAT, all of it optional:

```python
def onLoad(op, restored):
	return  # before the first sound: the place for setParam() and loadState()


def onNoteEnd(op, noteId, key, channel, seconds, voice):
	return  # the note is silent, its release included. voice: the Id from the Voices input


def onNoteOut(op, on, noteId, key, velocity, channel, seconds):
	return  # the plugin plays a note itself, such as an arpeggiator's


def onCustomEvent(op, space, type, data, seconds):
	return  # something of the plugin's own
```

**Events of the plugin's own** go the other way too, with `sendEvent(space, type, data)`.

**Tempo:** the plugin follows TouchDesigner's timeline, with its tempo and signature, or runs by itself with **Custom Playhead**.

A value the plugin shows as a read-only parameter, such as an LFO, is a channel of the Info CHOP, for example `param_filter_lfo`.

**A project does not bring the plugin's state back by itself.** TouchDesigner saves it but does not hand it back on opening. The COMP takes care of that. With the CHOP alone, [keep it in a COMP's storage](docs/interface.md#state).

### The COMP

Drag `component/ClapPlugin.tox` into the network and set **File**. The plugin's parameters appear as custom parameters, on pages named after its groups. They can be driven, exported and bound like any other, and they follow the knobs in the plugin's window. The inputs are those of the CHOP, and so are the methods: `op('ClapPlugin').Clap.noteOn(60)`.

The rest is in **[docs/interface.md](docs/interface.md)**.

## Resources

**CLAP**

- [cleveraudio.org](https://cleveraudio.org/), the project's site
- [free-audio/clap](https://github.com/free-audio/clap), the standard. The headers are its documentation, and are in `third_party/clap` too. Start with [events.h](https://github.com/free-audio/clap/blob/main/include/clap/events.h) for notes, expressions and modulation, [ext/params.h](https://github.com/free-audio/clap/blob/main/include/clap/ext/params.h) for parameters, and [ext/event-registry.h](https://github.com/free-audio/clap/blob/main/include/clap/ext/event-registry.h) for events of a plugin's own
- [clap-helpers](https://github.com/free-audio/clap-helpers), C++ helpers for writing plugins and hosts
- [clap-host](https://github.com/free-audio/clap-host), the reference host
- [clap-validator](https://github.com/free-audio/clap-validator), which tests plugins. Swarm has not been through it yet

**TouchDesigner**

- [Custom Operators](https://docs.derivative.ca/Custom_Operators) and [Write a CPlusPlus CHOP](https://docs.derivative.ca/Write_a_CPlusPlus_CHOP)
- [Audio VST CHOP](https://docs.derivative.ca/Audio_VST_CHOP), how TouchDesigner hosts plugins today
- Derivative's C++ samples, in `Samples/CPlusPlus` of an installed TouchDesigner

## Files

| File | What it is |
| --- | --- |
| `src/ClapHost` | the host. Knows nothing of TouchDesigner |
| `src/Inputs` | turns the Voices and Modulation tables into notes and modulation. Knows nothing of TouchDesigner either |
| `src/Playhead` | where the music is: follows the timeline to the sample, or runs by itself |
| `src/PluginWindow` | the window a plugin's interface sits in |
| `src/ClapCHOP.cpp` | the operator and its Python methods |
| `component/ClapPlugin.tox` | the COMP. Its scripts are beside it, and inside it too |
| `example/Swarm.cpp` | the example instrument, in one file, built as `Swarm.clap` |
| `demo/HostExample.toe` | the CHOP by itself, in a small network |
| `demo/SwarmDemo.toe` | the demo. Its scripts and shaders are in the folders beside it, which it reads when they change |
| `test/HostCheck.cpp` | checks the host on Swarm without TouchDesigner: `ClapHostCheck.exe`. Its window opens and closes by itself, and is pictured in `window.bmp` |
| `third_party/clap` | CLAP's headers (1.2.10, MIT), from [free-audio/clap](https://github.com/free-audio/clap) |

## License

[MIT](LICENSE), and so are CLAP's headers ([their license](third_party/clap/LICENSE)). The build also uses Derivative's C++ headers from an installed TouchDesigner. They are not in this repository, and by their own terms are only for use with TouchDesigner, by those who hold a license for it.
