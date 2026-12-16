# The CLAP Host CHOP: interface

Everything the operator takes and gives, as it works now (version 0.1). What a host inside TouchDesigner could offer beyond this is in [design.md](design.md), and why it would be worth having in [why-clap.md](why-clap.md).

- [Parameters](#parameters)
- [Output and inputs](#output-and-inputs)
- [Python methods](#python-methods)
- [Callbacks](#callbacks)
- [Rules](#rules)
- [Info CHOP](#info-chop)
- [Not there yet](#not-there-yet)

The operator's type is `ClaphostCHOP`, its label **CLAP Host**.

## Parameters

| Label | Name | Default | What it does |
| --- | --- | --- | --- |
| File | `File` | none | The `.clap` file to load |
| Plugin | `Plugin` | 0 | Which plugin, where one file holds several. 0 is the first |
| Sample Rate | `Rate` | 48000 | Samples per second the plugin runs at, 8000 at least. Match the Audio Device Out CHOP |
| Shadow Copy | `Shadowcopy` | On | On: loads a copy from the temp folder, so a new build can replace the file while it is in use. Off: loads the file itself |
| Reload Plugin | `Reload` | pulse | Loads the file again and gives the plugin its state back |
| Display Plugin GUI | `Displaygui` | pulse | Opens the plugin's own window, or brings it to the front |
| Callbacks DAT | `callbacks` | none | The DAT with the [callbacks](#callbacks). TouchDesigner adds this one, in lower case |

They take effect when the operator next cooks.

## Output and inputs

**Output:** one channel for each of the plugin's audio outputs, `chan1`, `chan2` and so on, time-sliced at Sample Rate. With no plugin loaded, two silent channels.

All three inputs are optional.

### Input 1: Audio

Audio for the plugin. Channels go to the plugin's inputs in order; those that are missing are silent, those left over are not used. The input has to run at Sample Rate, otherwise it is not heard and the operator shows a warning.

### Input 2: Voices

**One sample for each voice**, such as a POP to CHOP gives for particles. The operator plays and ends the notes itself, so this needs no Python.

| Channel | Without it | What it is |
| --- | --- | --- |
| `Id` | the sample's number | Which voice this is. Has to stay the same while the voice lives. The order of the samples does not matter |
| `Gate` | 1 | Above 0 the note is held. Back at 0 it is let go |
| `Key` | 60 | 0 to 127. Read when the note starts |
| `Velocity` | 1 | 0 to 1. Read when the note starts |
| `Channel` | 0 | 0 to 15. Read when the note starts |
| a parameter's name, such as `Pan` | no modulation | Modulation of that parameter for this voice alone, in the parameter's own units. Also while the voice is fading |

- A voice whose sample is gone is let go.
- Values are read once a cook, and modulation is sent only where it has changed.
- After `panic()` a voice plays again once its gate has been down and up. After a reload, gates that are up play again at once.

### Input 3: Modulation

**One channel for each parameter**, named after it. Its value is added to the parameter for all voices, and the knob stays where it is. With several samples they are spread over the cook's audio, with at most one change every 64 samples.

### Names

Upper and lower case, spaces and punctuation do not matter in a parameter's name: `filtercutoff` finds **Filter Cutoff**. A channel that goes away takes its modulation with it. Where no parameter has that name, or the plugin does not let it be modulated, the operator shows a warning and uses the other channels.

## Python methods

Names in the signatures can be given as keywords, except in `loadState`. Each method raises `RuntimeError` when no plugin is loaded.

**`delay`** is in seconds, from the start of the next cook's audio, and is kept to the sample. Less than 0 counts as 0.

### Notes

| Method | Gives | Notes |
| --- | --- | --- |
| `noteOn(key, velocity=1.0, channel=0, delay=0.0)` | the note's id, an `int` | `key` 0 to 127, `channel` 0 to 15, otherwise `ValueError`. `velocity` 0 to 1, not checked |
| `noteOff(noteId, delay=0.0)` | `True`, or `False` if no such note is held | Starts the release |
| `noteExpression(noteId, expression, value, delay=0.0)` | `True`, or `False` if the note has ended | See below. Another name is a `ValueError` |
| `voiceOf(noteId)` | an `int` or `None` | The note's `Id` in the Voices input. `None` for a note from `noteOn`, or one that has ended |
| `panic()` | `None` | Ends every note at once, without its release. Notes still to come are dropped |

The expressions and their ranges are CLAP's. The operator does not check them, and it is up to the plugin which ones it follows.

| `expression` | Range |
| --- | --- |
| `'volume'` | above 0, to 4. A factor: 1 is as it was, 2 is 6 dB more |
| `'pan'` | 0 left, 0.5 centre, 1 right |
| `'tuning'` | -120 to 120 semitones |
| `'vibrato'`, `'expression'`, `'brightness'`, `'pressure'` | 0 to 1 |

Swarm follows volume, pan and tuning.

### Parameters and modulation

| Method | Gives | Notes |
| --- | --- | --- |
| `params()` | a list, one `dict` for each parameter | See below |
| `setParam(name, value, delay=0.0)` | `None` | Moves the parameter, knob and all. In its own range, not 0 to 1 |
| `paramMod(name, amount, noteId=None, delay=0.0)` | `True`, or `False` if the note has ended | Adds `amount` to the parameter and leaves the parameter where it is. 0 takes it away. With a `noteId` it is for that note alone |

Parameters go by name, and the first of that name is taken. A name the plugin does not have is a `KeyError`. `paramMod` raises `ValueError` where the plugin does not allow it.

`params()` gives for each:

| Key | What it is |
| --- | --- |
| `id`, `name`, `module` | CLAP's id, the name, and the group it belongs to |
| `min`, `max`, `default` | its range and where it starts |
| `value` | where it is. Modulation is not in it |
| `modulatable` | can `paramMod` move it? |
| `perNote` | can `paramMod` move it for one note? |
| `readOnly` | is it only shown by the plugin? `setParam` then raises `ValueError` |

### State

| Method | Gives | Notes |
| --- | --- | --- |
| `saveState()` | `bytes` | Everything the plugin keeps. `RuntimeError` if it keeps nothing |
| `loadState(state)` | `True`, or `False` if the plugin would not take it | Gives the plugin back what `saveState()` kept |

A project does not bring the state back by itself ([why](design.md#what-the-prototype-showed-2026-12-16)). Keep it in a COMP's storage:

```python
# before the project is saved
parent().store('clap', op('claphost1').saveState())


# in the Callbacks DAT
def onLoad(op, restored):
	state = parent().fetch('clap', None)
	if state and not restored:
		op.loadState(state)
```

## Callbacks

Put them in the Callbacks DAT. All are optional.

```python
def onLoad(op, restored):
	return


def onNoteEnd(op, noteId, key, channel, seconds, voice):
	return


def onCustomEvent(op, space, type, data, seconds):
	return
```

What they return is not used. An error in one goes to the textport, and the operator carries on.

### onLoad

**When:** a plugin has loaded, before its first sound. Also after a reload. This is the place for `setParam` and `loadState`.

`restored` is `True` if the plugin was given back the state it had before a reload.

### onNoteEnd

**When:** a note has stopped sounding, its release included. Once for each note.

| Argument | What it is |
| --- | --- |
| `op` | the CLAP Host CHOP |
| `noteId` | the note's id, as `noteOn` gives it |
| `key`, `channel` | the note's |
| `seconds` | where in this cook's audio it ended, from the start of it |
| `voice` | the `Id` from the Voices input, or `None` for a note from `noteOn` |

- It is called at the end of the cook, after the audio has been made.
- It may play new notes. They start with the next cook.
- It is also called for notes cut off by `panic()`, a reload, another file or another sample rate. `seconds` is then 0.
- It depends on the plugin saying when a note ends (`CLAP_EVENT_NOTE_END`). One that never does gives no callback for a note that fades out by itself.

### onCustomEvent

**When:** the plugin has sent an event of its own, of a kind CLAP does not have. It is for things that happen, and for tables, such as one row for each voice. A single value that is always moving is better as a read-only parameter, which comes out as a [channel](#read-only-parameters).

| Argument | What it is |
| --- | --- |
| `space` | the name of the kind of events, such as `'com.example.plugin'`. The plugin asks the host for it (`clap.event-registry`) |
| `type` | the event's number in that space |
| `data` | `bytes`: what the event holds after CLAP's header. Its layout is for the plugin's maker to say |
| `seconds` | where in this cook's audio it happened |

It is called after the cook's `onNoteEnd` calls. Swarm sends two: when two voices come into tune, and a table of all the voices it plays by itself. [swarm.md](swarm.md#its-events) has their layout.

Where a plugin sends one in every block, keep only `data` in the callback and unpack it where it is used, such as in a Script CHOP. At 60 fps and 48 kHz a cook has two blocks, and only the last matters then.

## Rules

**When a plugin is there.** It loads in the operator's first cook, and the operator cooks only when something asks for its output. Until then the methods raise `RuntimeError`. In a project that has just opened this can take some frames, so do what it needs at the start in `onLoad`.

**How long a note id is good.** From `noteOn` until `onNoteEnd`, so through the release as well: `paramMod` and `noteExpression` still reach a note that is fading. After that they give `False`, which is harmless. An id is not used again while the operator exists, also not after a reload.

**Order.** Calls for the same moment reach the plugin in the order they were made. So a `noteExpression` right after its `noteOn`, with the same `delay`, shapes the note from its first sample.

**When a call is heard.** With the next cook. A call made earlier in a frame than the operator cooks is heard in that frame, a later one in the next.

**Modulation stays** until it is changed. For one note, it goes with the note.

**Reload Plugin**, another File, Plugin or Shadow Copy:

- every note ends, and what was still to come is dropped
- modulation is gone
- the state is kept, if it is the same plugin as before
- an open window comes back

**Another Sample Rate** ends every note, but the plugin stays loaded and its parameters stay where they are. Notes still waiting on their `delay` are dropped.

**Many notes.** Up to 1024 notes that were let go are followed. Beyond that the oldest is forgotten without a callback. This is for plugins that never report the end of a note.

## Info CHOP

| Channel | What it says |
| --- | --- |
| `loaded` | 1 with a plugin loaded |
| `on_main_thread` | 1 once the operator has found that it cooks on the thread TouchDesigner's window is served on, which CLAP needs |
| `cooks_before_window` | cooks it waited for that window |
| `blocks`, `samples` | given to the plugin since it loaded. A block is 512 samples at most |
| `slice_samples` | samples in the last cook |
| `peak` | the loudest sample in the last cook |
| `milliseconds` | what the last cook took, without the callbacks |
| `latency` | the plugin's own, in samples. Not made up for |
| `notes_sounding` | notes not ended yet, with those still waiting on their `delay` |
| `note_ends` | note ends the plugin has sent since it loaded |
| `notes_out`, `params_out` | notes and parameter changes the plugin has sent. Only counted so far |
| `state_restored` | 1 if the plugin took its state back when it last loaded |
| `window_open` | 1 while the plugin's window is open |
| `custom_events` | events of its own the plugin has sent since it loaded |
| `state_entries` | for finding the fault in TouchDesigner: what it handed back from the project. -1: it did not ask |
| `window_handle_given` | the same: 1 if TouchDesigner told the operator its window |

### Read-only parameters

What a plugin shows and nobody may set, such as a meter or an LFO, comes after these channels, one for each: `param_` and its name in lower case, with `_` for everything that is not a letter or a digit. Swarm's **Filter LFO** is `param_filter_lfo`. The value is in the parameter's own range, as it is at the end of the cook, so there is one for each frame.

## Not there yet

- the plugin's parameters as TouchDesigner parameters
- a callback when a knob is turned in the plugin's window, or for notes it sends
- custom events to the plugin, and tempo and transport
- a menu of the plugins in a file
- keeping the state in the project by itself
