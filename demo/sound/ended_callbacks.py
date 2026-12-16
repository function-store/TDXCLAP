# One sample for each particle id: how many of its notes have ended. Cooks when one has.

def onCook(scriptOp):
	sound = scriptOp.parent().ext.SoundExt
	sound.Changed.val
	scriptOp.clear()
	scriptOp.numSamples = len(sound.ended)
	scriptOp.appendChan('Ended').copyNumpyArray(sound.ended)
	return
