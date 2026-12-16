# One sample per pad: where it is, its size and colour, and how long ago it was hit.

def onCook(scriptOp):
	demo = scriptOp.parent().ext.SwarmDemoExt
	demo.Frame.val
	demo.WritePads(scriptOp)
	return
