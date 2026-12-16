# The latest pairs of voices that came into tune, two samples for each: the two particles. Cooks when there is a new one.

def onCook(scriptOp):
	sound = scriptOp.parent().ext.SoundExt
	sound.Tuned.val
	scriptOp.clear()
	scriptOp.numSamples = sound.inTune.shape[1]
	for name, values in zip(('Id', 'Time', 'Strength', 'Interval'), sound.inTune):
		scriptOp.appendChan(name).copyNumpyArray(values)
	return
