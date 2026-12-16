# Why CLAP in TouchDesigner

[CLAP](https://cleveraudio.org/) (CLever Audio Plug-in) is a format for audio plugins, as VST3 is. Bitwig and u-he started it in 2022, and it is open, under the MIT license. As far as we know, TouchDesigner hosts no CLAP plugins: build 2025.33070 loads plugins through the Audio VST CHOP only.

**In short:** CLAP lets every visual element have a sound of its own, steer it every frame, and know when it is over. MIDI allows the first two for about 15 notes at most, and the third not at all.

![Particles bouncing off coloured pads. The bright ones each have a voice of their own](demo.jpg)

In this demo every lit particle plays a voice of one plugin. Where the particle is sets the voice's pan, its height the pitch, its speed the brightness. When the voice has faded, the particle goes. The particles go into the operator as channels, one sample for each, and no script steers them.

The rest is what the instrument tells of itself. The gold sparks are voices it plays on its own. A line joins two particles whose voices have come into tune. The picture streams in and out with an LFO inside the plugin.

## What it adds

The Audio VST CHOP already has audio, the plugin's window, its parameters, its state, tempo and an aux input. Its notes go in and out as MIDI. This is what CLAP adds to that, the strongest first.

| What | With MIDI notes | With CLAP | Here |
| --- | --- | --- | --- |
| **A voice for each particle** | Controls belong to a channel. MPE has about 15 notes that can be told apart | Every note has an id, and its own pitch, pan, level and modulation, also when notes share a key | Works |
| **The end of a sound** | A note-off says when the release starts, and nothing says when it is over | The plugin says when a note has gone silent, so a visual can live as long as its sound | Works |
| **Modulation that leaves the knob alone** | Automation moves the knob, and the preset with it | TouchDesigner pushes a parameter away from its setting. Take the push away and the sound is back | Works, from a channel or from Python |
| **Events of the plugin's own** | Only what fits in MIDI | The plugin says what happens inside it, in a form of its own: two voices coming into tune, or a table of every voice it plays by itself, with whatever qualities they have | Works, as a callback. Needs plugins that send them |
| **Pages and presets** | Program changes, by number | Parameter pages laid out by the plugin's maker, and a list of presets to search | Pages by the plugin's groups, in a COMP. No presets |

**To be fair to VST3**, going by [Steinberg's headers](https://github.com/steinbergmedia/vst3_pluginterfaces/tree/master/vst):

- **It can do part of this.** Notes have ids and expressions of their own, and a plugin can offer kinds of expression beyond the usual ones. There are read-only parameters too, so the LFO in the demo is no reason for CLAP.
- **It has no event for the end of a voice.** There is a note-off, and nothing after it.
- **It has no modulation of a parameter for one note.** An expression can be tied to a parameter, but the plugin has to provide each one.

Those last two are the case for CLAP, and the demo is built on them.

## What it is good for

- **Particles and instances** that each sound like what they do, rather than all triggering one sample.
- **Generative and interactive pieces**, where visuals and sound start and end together without timers tuned by hand.
- **Live sets**, where audio analysis or tracking bends a sound and the preset is still there afterwards.

## What we measured

In TouchDesigner 2025.33070 on one Windows machine, with the prototype in this repository and [Swarm](swarm.md), its example instrument. The demo was measured with its audio device off.

| Case | Result |
| --- | --- |
| About 240 voices in the demo, each steered every frame through the Voices input, and 120 grains of the instrument's own | 60 fps, no late frame in 8 seconds. The operator takes 3.2 ms a frame, the sound and the callbacks included |
| About 65 voices in the demo, and 60 grains | 1 ms a frame. Unpacking the grains takes 0.04 ms more |
| From the end of a note to its particle leaving | 1 or 2 frames |
| A hundred voices, 300 calls from Python a frame | under 1 ms a frame in Python |
| The plugin's window open, with a hundred voices | 16.6 ms a frame on average |
| Opening that window together with the audio device | one hitch of about 0.8 s, then steady |
| A hundred notes let go together, with a release of 0.25 s | each reported its end, 14 frames later |

So it can be done in a custom operator today. [design.md](design.md) has the details, and [interface.md](interface.md) what the operator offers.

## What is not shown yet

- **A plugin by someone else.** Swarm is ours and was written for this. Surge XT is free and open source and should take all of this in; we have not tried it.
- **The same scene through the Audio VST CHOP**, side by side. In the demo, turning Per Voice off stands in for it.
- **macOS.** This is for Windows only.
- **A heavy project.** The operator makes its audio when it cooks, so a slow frame can be heard.

## What we would ask of Derivative

1. **CLAP hosting in TouchDesigner**, as an operator of its own or a mode of the Audio VST CHOP. Notes with ids, the end of a note as a callback, and modulation from channels matter most. A proposal is in [design.md](design.md#how-touchdesigner-should-host-clap).
2. **Note ids in the Audio VST CHOP.** Its notes go in and out as MIDI, which has no room for a note's id or its expressions. This would help without CLAP too.
3. **Two things in the C++ API**, useful to any custom operator. Both were seen in 2025.33070:
   - `loadData()` gets nothing back, although `saveData()` has written its bytes into the project.
   - `mainWindowHandle` stays 0 in an operator that opens with its project.
4. **Two faults in the Audio VST CHOP**: it does not load a VST3 that comes as a folder, and a reload keeps running the old DLL.
