# TouchDesigner does not hand the plugin's state back when a project opens, so the COMP keeps it.

def onProjectPreSave():
	parent().ext.ClapPluginExt.KeepState()
	return
