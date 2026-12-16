# Callbacks of the CLAP Host CHOP.

def onLoad(op, restored):
	parent().ext.SoundExt.SetRelease()
	return


def onNoteEnd(op, noteId, key, channel, seconds, voice):
	# voice is the particle's id, from the channel Id
	if voice is not None:
		parent().ext.SoundExt.NoteEnded(voice)
	return
