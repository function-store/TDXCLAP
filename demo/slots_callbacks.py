# One sample per particle id: Glow, and Dead once its sound is over.

def onCook(scriptOp):
	demo = scriptOp.parent().ext.SwarmDemoExt
	demo.Frame.val
	demo.WriteSlots(scriptOp)
	return
