# Callbacks of the CLAP Host CHOP.

def onNoteEnd(op, noteId, key, channel, seconds):
	op.parent().ext.SwarmDemoExt.NoteEnded(noteId)
	return
