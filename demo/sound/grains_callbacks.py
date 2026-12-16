# Swarm's own voices, one sample for each, unpacked from the bytes of its event. Cooks when there are new ones.
import numpy as np

ROW = np.dtype([('Id', '<i4'), ('Pitch', '<f4'), ('Pan', '<f4'), ('Level', '<f4'), ('Age', '<f4')])


def onCook(scriptOp):
	rows = np.frombuffer(scriptOp.parent().ext.SoundExt.Grains.val, ROW)
	if not len(rows):
		rows = np.zeros(1, ROW)  # a CHOP has one sample at least: a silent one
	scriptOp.clear()
	scriptOp.numSamples = len(rows)
	for name in ROW.names:
		scriptOp.appendChan(name).copyNumpyArray(rows[name].astype(np.float32))
	return
