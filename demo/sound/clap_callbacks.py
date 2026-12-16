# Callbacks of the CLAP Host CHOP.
import struct


def onLoad(op, restored):
	parent().ext.SoundExt.SetParameters()
	return


def onNoteEnd(op, noteId, key, channel, seconds, voice):
	# voice is the particle's id, from the channel Id
	if voice is not None:
		parent().ext.SoundExt.NoteEnded(voice)
	return


def onCustomEvent(op, space, type, data, seconds):
	if space != 'com.function-store.tdxclap.swarm':
		return
	sound = parent().ext.SoundExt
	if type == 0:  # two voices have come into tune. interval: 0 a unison, 7 a fifth, 12 an octave
		lower, higher, interval, strength = struct.unpack('<iiff', data)
		voices = op.voiceOf(lower), op.voiceOf(higher)
		if None not in voices:
			sound.InTune(*voices, interval, strength)
	elif type == 1:  # all of Swarm's own voices as they are now, once a block: only the latest matters
		sound.Grains.val = data
	return
