# Callbacks of the CLAP Host CHOP inside. Each goes on to the Callbacks DAT of the COMP.

def onLoad(op, restored):
	parent().ext.ClapPluginExt.Loaded(restored)
	parent().ext.ClapPluginExt.Tell('onLoad', op, restored)
	return


def onNoteEnd(op, noteId, key, channel, seconds, voice):
	parent().ext.ClapPluginExt.Tell('onNoteEnd', op, noteId, key, channel, seconds, voice)
	return


def onNoteOut(op, on, noteId, key, velocity, channel, seconds):
	parent().ext.ClapPluginExt.Tell('onNoteOut', op, on, noteId, key, velocity, channel, seconds)
	return


def onCustomEvent(op, space, type, data, seconds):
	parent().ext.ClapPluginExt.Tell('onCustomEvent', op, space, type, data, seconds)
	return


def onParamValue(op, paramId, name, value, seconds):
	parent().ext.ClapPluginExt.Moved(paramId, value)
	parent().ext.ClapPluginExt.Tell('onParamValue', op, paramId, name, value, seconds)
	return


def onParamsChanged(op):
	parent().ext.ClapPluginExt.later('BuildPages')
	parent().ext.ClapPluginExt.Tell('onParamsChanged', op)
	return
