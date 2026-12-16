# Hosting CLAP in TouchDesigner

What a CLAP host in TouchDesigner should do, how this one is built, what trying it showed, and why it would be worth having in TouchDesigner itself. Its example instrument, Swarm (`example/Swarm.cpp`), is what the tests run on.

As far as we know, TouchDesigner hosts no CLAP plugins. Build 2025.33070 loads plugins through the Audio VST CHOP only.

## How TouchDesigner should host CLAP

Below is what a good host would do, whoever builds it: Derivative, as an Audio CLAP CHOP or a CLAP mode of the Audio VST CHOP, or us, as a custom operator. A custom operator has to do a few of these things differently; the section after this one says which.

### Loading

- Find plugins where CLAP says to look: `%COMMONPROGRAMFILES%\CLAP`, `%LOCALAPPDATA%\Programs\Common\CLAP` and the `CLAP_PATH` variable, plus a **File** parameter. On macOS, `.clap` bundles in `/Library/Audio/Plug-Ins/CLAP` and `~/Library/Audio/Plug-Ins/CLAP`.
- One file can hold several plugins (`clap_plugin_factory`), so add a **Plugin** menu that lists the descriptors by name and id.
- **Reload Plugin** (pulse):
  1. Save the state.
  2. Destroy the instance.
  3. If no other CHOP uses the file, call `deinit()` and unload it.
  4. Load the file again and restore the state.
- **Shadow copy** (toggle): load a copy of the file from a temp folder, so a build can overwrite the original while it is loaded. Without it, a build has to move the loaded file aside.
- Use the `clap.plugin-invalidation` factory (a draft in the CLAP repository) to notice when a file on disk changed.

### Threads

CLAP says which calls belong on the main thread (creating, activating, parameter info, state, GUI) and which on the audio thread (`process`). TouchDesigner should implement `clap.thread-check`, so the plugin can check its assumptions. Calling `process` from TouchDesigner's cook thread is allowed, as long as `thread-check` reports that thread as the audio thread for the duration of the call. Note that `host->request_callback()` has to end up on the main thread.

### Audio and blocks

- Activate with the sample rate and the largest block the CHOP will ask for. Reactivate when either changes.
- For each cook, call `process` for the samples the CHOP has to produce, in pieces no larger than that block, with each event placed at its sample in the right piece.
- Report `clap.latency` as a parameter, and offer to delay the other inputs by it.
- Respect `clap.tail`: keep processing after the input goes quiet, so reverb and delay are not cut off.

### Events in

All three of these feed one event list, sorted by time:

1. **Python**:
   ```python
   c = op('audioclap1')
   nid = c.noteOn(key=60, velocity=0.8, time=absTime.seconds + 0.004)  # returns a note_id
   c.noteExpression(nid, 'pan', -0.5)
   c.noteExpression(nid, 'tuning', 7.0)
   c.noteExpression(nid, 'volume', 0.6)
   c.paramMod('position', 0.2, noteId=nid)
   c.noteOff(nid, time=...)
   ```
   `time` lets the host put the event on the right sample. Without it, the event goes at the start of the next block.
2. **A notes DAT input**, one row per event: `time`, `type` (on, off, choke, expression, mod), `note_id`, `key`, `channel`, `velocity`, `param`, `value`. Good for sequences built in a table.
3. **A modulation CHOP input**: each channel named after a parameter id is sent as `CLAP_EVENT_PARAM_MOD` whenever it changes, at the sample where it changed. It is modulation, so the plugin's knob stays where it was.

**Events at the same time.** A note-on and the expressions that shape it arrive with the same timestamp, in an order the host chooses. TouchDesigner should send the note-on first and its expressions right after, at the same time, every time. The documentation should say so, because a plugin that sets a voice up when its note starts depends on it.

### Events out

- A **callbacks DAT** with one function per kind:
  ```python
  def onNoteEnd(clapOp, noteId, key, channel, time): ...
  def onParamValue(clapOp, paramId, value, time): ...  # the plugin's own UI moved a knob
  def onCustomEvent(clapOp, space, type, data, time): ...
  ```
- An optional **events DAT output** with the same rows, for those who prefer a table.
- **`clap.event-registry`**: the host answers `query("com.example.voices")` with a space id. Events in that space go to `onCustomEvent` as raw bytes plus a struct layout the plugin can describe, or simply as bytes for Python to unpack.

### Parameters

- One custom parameter per CLAP parameter, on pages taken from `clap.remote-controls` where the plugin has them, otherwise from each parameter's module path.
- Set from TouchDesigner: `CLAP_EVENT_PARAM_VALUE`. Changed by the plugin: the TouchDesigner parameter follows.
- Read-only parameters (`CLAP_PARAM_IS_READONLY`) come out as channels on a second CHOP output.

### State, GUI, notes

- Save `clap.state` into the `.toe`, with `clap.state-context` set to project. Restore it on load and on Reload Plugin.
- **Display Plugin GUI** opens `clap.gui` in a floating window, as now.
- Show `clap.note-name` names in the notes DAT and on the Python side.
- Send `clap.log` messages to the textport, and errors to the operator's error flag.

## Building it ourselves: a custom CHOP

A CHOP written as a [Custom Operator](https://docs.derivative.ca/Custom_Operators) in C++ can be the CLAP host itself. This section comes from the C++ headers installed with builds 2023.11600 to 2026.20655, CLAP's headers and the source of `clap-juce-extensions` (which makes CLAPs of JUCE plugins), and from a prototype run in 2025.33070.

### What the prototype showed (2026-12-16)

The operator in this repository hosts CLAP plugins in TouchDesigner 2025.33070, with their window or without. These results are Swarm's, except where they say otherwise. CLAP does not need one: the window is an extension, and a plugin makes it only when the host asks.

- **A CHOP cooks on the thread TouchDesigner's window is served on.** So a plugin may be made there, and its window opened.
- **Audio runs without gaps.** 4 seconds of frames gave 192,000 samples at 48 kHz, 800 a frame.
- **A hundred notes on one key, each steered by itself every frame**, kept 60 fps: pitch, pan and brightness for each, 300 calls from Python, took about 0.8 ms a frame. The plugin's own parameters did not move. Outside TouchDesigner, the host and Swarm took 1.3 ms a cook for 200 voices, each with a new pitch every cook.
- **Every note says when it has ended.** `onNoteEnd` came once for each of the hundred, 14 frames after they were let go with a release of 0.25 s. Outside TouchDesigner, a note let go at sample 100 with a release of 0.5 s ended at sample 24,100.
- **Tuning arrives, and events keep their sample.** Outside TouchDesigner, middle C was at 262 Hz and at 392 Hz with a tuning expression of 7 semitones, and a note sent 1000 samples later sounded exactly 1000 samples later.
- **Reload Plugin works**, and the plugin has its state back. The cook that reloads took about 140 ms with a large JUCE plugin, so it is heard. Outside TouchDesigner, the old file was seen to be freed.
- **The plugin's window opens**, owned by TouchDesigner's and drawn at the right size on a screen at 125%. It comes back after Reload Plugin, and closing it, or deleting the operator while it is open, does no harm. Frames stayed at 16.6 ms on average with it open and a hundred voices in it, the longest 18.3 ms.
- **Two hosts play at once**, and one can be deleted while it plays (tried with a JUCE plugin).
- **TouchDesigner does not give saved state back.** `saveData()` is called and its bytes are in the `.toe` and the `.tox`, but `loadData()` gets no entries (`getKeyCount()` is 0). It is the same in 2025.33230 and for a copied operator, and plain text fares no better than bytes. It looks like a TouchDesigner bug; we have not tried it with Derivative's own sample. Keeping the bytes in a COMP's storage works, through `saveState()` and `loadState()`.
- **While a project opens, TouchDesigner shows a window that belongs to another thread.** A host that takes any window of the process for the main one decides it is on the wrong thread. Ours looks only among the windows of the thread it cooks on, and goes on looking until there is one.
- **`mainWindowHandle` stays 0 in an operator that opens with its project**, not only for the first cooks: it was still 0 after 15 seconds. The host has to look the window up itself (`EnumWindows`).

Plugins made with JUCE load too, and one was heard through an audio device.

Not tried: the keyboard in the window, a drag from one monitor to another, a heavy project, effects with audio in, and a plugin by anyone else.

### What the API gives us

| A CLAP host needs | In a custom CHOP |
| --- | --- |
| load, unload and reload a `.clap` | our own code loads the DLL, so Reload Plugin and the shadow copy are ours to write |
| audio in and out | a time-sliced CHOP at the audio rate. `execute()` calls `process` in blocks no larger than the one the plugin was activated with |
| events in | Python methods on the operator (`pythonMethods`), a DAT parameter, a CHOP input |
| events out, custom ones too | a callbacks DAT (`pythonCallbacksDAT`, `callPythonCallback`), with a custom event's data as bytes. An Info DAT for those who prefer a table |
| `clap.event-registry`, `clap.thread-check`, note ids | plain code in the host |
| state in the `.toe` | `saveData()` and `loadData()` should keep any bytes under a key, but nothing comes back (above). A COMP's storage does it |
| the plugin's window | TouchDesigner's window can own ours. Opening it is our job (below) |

**Build against 2025.33070 or newer.** `saveData()` and `loadData()` came with version 10 of the CHOP API. 2025.33070 has them; the 2023 builds we have are at version 9 and do not. The headers in Derivative's samples repository on GitHub were at version 9 too when we read them (2026-11-30), so use the ones in the installed build's `Samples/CPlusPlus`.

### What has to differ from the design above

- **Parameters cannot follow the plugin.** The operator defines its parameters in `setupParameters()`, when it loads, and we found no call that adds or removes any later. So a COMP around the operator builds the custom parameters with Python after each load, from a list the operator gives it, and passes their values on. Or there are none, and the plugin is steered through `paramMod()`, its counterpart for setting a value, and the modulation input.
- **There is one CHOP output.** Read-only parameters become extra channels beside the audio, at the audio's rate, or go to an Info CHOP.
- **The notes DAT is a parameter, not a wired input.** A CHOP takes only CHOPs on its inputs.
- **State goes through Python for now.** A COMP around the operator stores `saveState()` before the project is saved and gives it to `loadState()` when the project opens. Should `loadData()` work one day: it is called before the first cook, so the operator has to keep the bytes until the plugin is loaded, as the prototype does.

### The plugin's window

Plugins made with `clap-juce-extensions` refuse CLAP's floating windows (`guiIsApiSupported` returns false for them). So the operator makes an ordinary window and the plugin puts its interface inside it. On Windows:

1. **Display Plugin GUI** sets a flag, and the next `execute()` opens the window.
2. Create a window owned by TouchDesigner's, so it stays above it and minimizes with it. `mainWindowHandle` can be 0 (above), so look the window up.
3. Call `clap.gui` in this order: `create` (`win32`, not floating), `set_scale` with the window's DPI / 96, `get_size`, make our window that size, `set_parent`, `show`.

TouchDesigner's own message loop serves this window, since it is made on the same thread.

| When | The host |
| --- | --- |
| the plugin calls `request_resize` | resizes the window and returns true. `clap-juce-extensions` already calls it during `set_scale` |
| the user drags the border | asks `adjust_size`, then calls `set_size`. If `can_resize` says no, the window gets no sizing border |
| the user closes the window | `hide`, `destroy`, then destroys the window |
| the plugin is reloaded or the operator deleted | closes the window, destroys the plugin, calls `deinit()`, unloads the `.clap`. The window class goes before the operator's own DLL does |

That last order matters: code still running from an unloaded DLL would likely take TouchDesigner down with it. If red shows at the edge of a JUCE plugin's window, its size and the plugin's do not match: the wrapper paints its background red. A line one pixel wide is only its rounding.

On macOS the order is the same, with an `NSView` and the `cocoa` API.

### Limits

- **Audio follows TouchDesigner's frames.** A block is made when the operator cooks, so a slow frame can be heard as a dropout. Events still land on their sample within the block.
- **The interface shares the cook's thread.** If the plugin's window repaints slowly, that time comes out of the frame.

### Still to find out

1. **Which TouchDesigner licenses load custom operators.** We have not found this stated.
2. **The keyboard.** TouchDesigner's shortcuts may take keys meant for the plugin's text fields.

Derivative's headers may only be used with TouchDesigner, and have to keep their license notice if we share them.

## The case for Derivative

The Audio VST CHOP (2025.33070) already has audio, the plugin's window, its parameters, read-only ones as outputs, its state, tempo and an aux input. Its notes go in and out as MIDI. So what CLAP adds is this, the strongest first:

1. **A voice of its own for every particle.** Notes have ids, and each can have its own pan, pitch and level, and its own modulation of any parameter the plugin allows it for. MPE, the MIDI way, has about 15 notes that can be told apart.
2. **The end of a voice.** The plugin says when a note it was given has stopped sounding, its tail included (`CLAP_EVENT_NOTE_END`). A particle can live as long as its sound.
3. **Modulation that leaves the knob alone.** A channel moves a parameter away from where it is set (`CLAP_EVENT_PARAM_MOD`). The preset stays as it was, and taking the channel away gives the sound back.
4. **Events of the plugin's own.** Structured data, such as every voice with its position and pitch, straight into a DAT or a POP. It takes plugins that send it, so it comes second in a demonstration.
5. **Pages and presets.** `clap.remote-controls` gives parameter pages chosen by the plugin's maker, and preset discovery a list to search.

VST3 has note expressions too, so part of the first could be had without CLAP. The second, the third and modulation for one voice are more CLAP's own.

**The demonstration** is `demo/SwarmDemo.toe`: particles fall on pads, and the first hit gives each a voice. Where it is sets the pan, how high it bounces the pitch, how fast it goes the brightness, and it goes when its note ends. With Per Voice off they all share the same modulation, which stands in for MIDI; the same scene through the Audio VST CHOP itself is still to be made. It kept 60 fps with about 70 voices and with about 240, each steered every frame, and of 328 particles followed, 327 went one frame after their note had ended. The end of the other was not seen, perhaps because it came as the count began. Swarm was made for this: one C++ file, nothing to install, and its window shows the voices moving while the knobs stay put. A plugin by someone else should be in it too, so that it is not a case for an instrument of ours alone: Surge XT is free and open source and should take all of this in, which is still to be checked.

**Worth reporting on their own**, CLAP or not: `loadData()` gets nothing, and `mainWindowHandle` stays 0 (above). And of the Audio VST CHOP: it does not load a VST3 that comes as a folder, and a reload keeps running the old DLL.

## Order of work

1. The prototype: the thread, audio, a note with its tuning, reloading, state kept through storage, the plugin's window. Done (2026-12-16).
2. `paramMod()`, for a whole plugin and for one note, `onNoteEnd` in a callbacks DAT, and Swarm to show them. Done (2026-12-16).
3. The demonstration with Swarm. Done (2026-12-16).
4. The same with a plugin by someone else, and beside the Audio VST CHOP.
5. Custom events, out of Swarm first.
6. A COMP around the operator, with the plugin's parameters, which also keeps its state.
