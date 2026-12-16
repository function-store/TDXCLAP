# The CLAP Host CHOP: interface

Everything the operator takes and gives, as it works now (version 0.3). What a host inside TouchDesigner could offer beyond this is in [design.md](design.md), and why it would be worth having in [why-clap.md](why-clap.md).

- [Parameters](#parameters)
- [Output and inputs](#output-and-inputs)
- [Python methods](#python-methods)
- [Callbacks](#callbacks)
- [Rules](#rules)
- [Info CHOP](#info-chop)
- [The ClapPlugin COMP](#the-clapplugin-comp)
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

### Playhead

What the plugin is told about tempo and place, for those that keep to a beat.

| Label | Name | Default | What it does |
| --- | --- | --- | --- |
| Custom Playhead | `Customplayhead` | Off | Off: the plugin follows TouchDesigner's timeline where the operator is, with its tempo, signature and Play. On: it runs by itself, with the values below |
| Play | `Play` | On | Off: the playhead stands still |
| Tempo (bpm) | `Tempo` | 120 | Quarter notes per minute, 1 to 999 |
| Signature | `Signature1`, `Signature2` | 4, 4 | 3 and 4 are 3/4 |
| Restart | `Restart` | pulse | Back to the start of the first bar |

- Frame 1 of the timeline is the start of the first bar. When the timeline loops or is moved, so does the playhead.
- In between it runs evenly, to the sample. A new tempo leaves the music where it is, as in a Beat CHOP.
- The timeline's loop points are not passed on.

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

Parameters go by name, and the first of that name is taken. The `id` from `params()` does too, and is always one parameter. One the plugin does not have is a `KeyError`. `paramMod` raises `ValueError` where the plugin does not allow it.

`params()` gives for each:

| Key | What it is |
| --- | --- |
| `id`, `name`, `module` | CLAP's id, the name, and the group it belongs to |
| `min`, `max`, `default` | its range and where it starts |
| `value` | where it is. Modulation is not in it |
| `modulatable` | can `paramMod` move it? |
| `perNote` | can `paramMod` move it for one note? |
| `readOnly` | is it only shown by the plugin? `setParam` then raises `ValueError` |
| `hidden` | does the plugin want it left out of lists? |
| `stepped` | does it have whole numbers only? |
| `labels` | the names of its choices, from `min` up, where it is a list. Otherwise `None` |

### Events of the plugin's own

| Method | Gives | Notes |
| --- | --- | --- |
| `sendEvent(space, type, data=b'', delay=0.0)` | `None` | `space` is the name of the kind of events, `type` the event's number in it, 0 to 65535, and `data` the `bytes` it holds after CLAP's header. All three are for the plugin's maker to say |

It is the other way of [`onCustomEvent`](#oncustomevent), for what neither notes nor parameters can say, such as a table in one piece. The plugin has to have asked the host for the space (`clap.event-registry`), otherwise it is a `KeyError`. Whether the plugin does anything with the event, it does not say.

```python
import numpy as np

# Swarm plays these grains: pitch, pan, level, seconds
rows = np.array([[60, -0.5, 1, 0.3], [67, 0.5, 0.8, 0.3]], '<f4')
op('claphost1').sendEvent('com.function-store.tdxclap.swarm', 2, rows.tobytes())
```

### State

| Method | Gives | Notes |
| --- | --- | --- |
| `pluginInfo()` | a `dict`: `id`, `name`, `version` | The plugin that is loaded. The `id` is the same in every version of it |
| `saveState()` | `bytes` | Everything the plugin keeps. `RuntimeError` if it keeps nothing |
| `loadState(state)` | `True`, or `False` if the plugin would not take it | Gives the plugin back what `saveState()` kept |

A project does not bring the state back by itself ([why](design.md#what-the-prototype-showed-2026-12-16)). The [ClapPlugin COMP](#the-clapplugin-comp) keeps it. With the CHOP alone, use a COMP's storage:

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


def onNoteOut(op, on, noteId, key, velocity, channel, seconds):
	return


def onCustomEvent(op, space, type, data, seconds):
	return


def onParamValue(op, paramId, name, value, seconds):
	return


def onParamsChanged(op):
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

### onNoteOut

**When:** the plugin plays a note itself, as an arpeggiator or a sequencer does. Each comes twice, when it goes on and when it goes off.

| Argument | What it is |
| --- | --- |
| `on` | `True` or `False` |
| `noteId` | the plugin's own number for the note, or `None`. It is not one from `noteOn`, and the methods do not take it |
| `key`, `channel` | the note's |
| `velocity` | 0 to 1 |
| `seconds` | where in this cook's audio it happened |

- Every note that goes on goes off once, also when the plugin is reloaded or stopped in between.
- Notes a plugin sends as MIDI come here too. Other MIDI, such as controllers and pitch bend, does not, nor do note expressions.
- It is called after the cook's `onNoteEnd` calls.

To have another plugin play them, a cook later:

```python
playing = {}


def onNoteOut(op, on, noteId, key, velocity, channel, seconds):
	other = op.parent().op('claphost2')
	if on:
		playing[noteId, key, channel] = other.noteOn(key, velocity, channel, delay=seconds)
	elif (noteId, key, channel) in playing:
		other.noteOff(playing.pop((noteId, key, channel)), delay=seconds)
```

### onCustomEvent

**When:** the plugin has sent an event of its own, of a kind CLAP does not have. It is for things that happen, and for tables, such as one row for each voice. A single value that is always moving is better as a read-only parameter, which comes out as a [channel](#read-only-parameters).

| Argument | What it is |
| --- | --- |
| `space` | the name of the kind of events, such as `'com.example.plugin'`. The plugin asks the host for it (`clap.event-registry`) |
| `type` | the event's number in that space |
| `data` | `bytes`: what the event holds after CLAP's header. Its layout is for the plugin's maker to say |
| `seconds` | where in this cook's audio it happened |

It is called after the cook's `onNoteEnd` and `onNoteOut` calls. [`sendEvent`](#events-of-the-plugins-own) is the other way. Swarm sends two: when two voices come into tune, and a table of all the voices it plays by itself. [swarm.md](swarm.md#its-events) has their layout.

Where a plugin sends one in every block, keep only `data` in the callback and unpack it where it is used, such as in a Script CHOP. At 60 fps and 48 kHz a cook has two blocks, and only the last matters then.

### onParamValue

**When:** the plugin has moved a parameter by itself, such as a knob turned in its window. At most once a cook for each, with the last value. Not for `setParam`, and not for read-only parameters.

### onParamsChanged

**When:** any parameter may have another value, or the plugin has other parameters than before: after `loadState`, or a preset chosen in the plugin's window. `params()` has them all.

Both come after the cook's other callbacks.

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
| `notes_out`, `params_out` | notes and parameter changes the plugin has sent. |
| `state_restored` | 1 if the plugin took its state back when it last loaded |
| `playing`, `tempo`, `beats` | what the plugin was told at the start of the last cook. `beats` counts quarter notes |
| `window_open` | 1 while the plugin's window is open |
| `custom_events` | events of its own the plugin has sent since it loaded |
| `state_entries` | for finding the fault in TouchDesigner: what it handed back from the project. -1: it did not ask |
| `window_handle_given` | the same: 1 if TouchDesigner told the operator its window |

### Read-only parameters

What a plugin shows and nobody may set, such as a meter or an LFO, comes after these channels, one for each: `param_` and its name in lower case, with `_` for everything that is not a letter or a digit. Swarm's **Filter LFO** is `param_filter_lfo`. The value is in the parameter's own range, as it is at the end of the cook, so there is one for each frame.

## The ClapPlugin COMP

`component/ClapPlugin.tox` has a CLAP Host CHOP inside, and adds what a CHOP cannot do: an operator in C++ has no way to add parameters after it has loaded.

**Inputs** are those of the CHOP. **Outputs:** the sound, and the plugin's read-only parameters as channels.

**Parameters:** the CHOP's own, on **CLAP** and **Playhead**, and then one for each of the plugin's, on a page for each of its groups.

- A parameter's name is the plugin's in lower case with a capital first: **Filter LFO Rate** is `Filterlforate`. It stays the same from one session to the next. Where two would be the same, or it is one of the COMP's own, a number follows.
- A list is a menu, an on and off a toggle, whole numbers an Int and everything else a Float, with the plugin's range and default.
- They follow the plugin's window, a preset and `loadState`. One driven by an expression or an export stays with that, and the plugin follows it.
- They set the knob. Modulation, which leaves it alone, goes through the inputs or `paramMod`, and does not show here.
- `Clap.setParam` moves the plugin only. Set the COMP's parameter instead.
- Another plugin has other parameters, and those of the last one go.

**State:** kept in the COMP when the project is saved, and given back when it opens. Saving the COMP as a `.tox` keeps the parameters as they are, and the rest of the state as it was when the project was last saved.

**Python:** `op('ClapPlugin').Clap` is the CHOP inside, with [all its methods](#python-methods).

**Callbacks DAT:** a DAT of your own, with any of the [callbacks](#callbacks). `op` is the CHOP inside.

## Not there yet

- a menu of the plugins in a file
