# TDXCLAP

A CLAP host for TouchDesigner, as a custom CHOP, with a small instrument that shows what it is for. A prototype. It loads a `.clap`, gives its audio out as channels, and takes notes, parameters and modulation from Python. The design, what testing it showed, and the case for CLAP in TouchDesigner itself are in [docs/design.md](docs/design.md).

For TouchDesigner 2025 (built against 2025.33070, Python 3.11), on Windows. It has no custom events, transport or parameter page yet.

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

When a note has stopped sounding, its release included, the **Callbacks DAT** is told:

```python
def onNoteEnd(op, noteId, key, channel, seconds):
	return
```

An Info CHOP on the operator shows its threads, blocks, level and time per cook.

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

## Files

| | |
| --- | --- |
| `src/ClapHost` | the host. Knows nothing of TouchDesigner |
| `src/PluginWindow` | the window a plugin's interface sits in |
| `src/ClapCHOP.cpp` | the operator and its Python methods |
| `example/Swarm.cpp` | the example instrument, built as `Swarm.clap` |
| `test/HostCheck.cpp` | checks the host on Swarm without TouchDesigner: `ClapHostCheck.exe`. Its window opens and closes by itself, and is pictured in `window.bmp` |
| `test/make_probe.py`, `test/probe.py` | makes `build/probe/ClapProbe.toe`, which tests the operator when opened, saves `ClapProbeSaved.toe` and quits. Open that one next to test reopening. Each writes a `.json` and a `.wav` beside itself |
| `third_party/clap` | CLAP's headers (1.2.10, MIT), from [free-audio/clap](https://github.com/free-audio/clap) |
