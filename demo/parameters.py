def onValueChange(par, prev):
	demo = parent().ext.SwarmDemoExt
	if par.name == 'Release':
		demo.SetRelease()
	elif par.name == 'Pervoice':
		demo.SetPervoice()
	elif par.name == 'Keys':
		demo.Clear()
	return


def onPulse(par):
	if par.name == 'Openswarm':
		parent().op('clap').par.Displaygui.pulse()
	elif par.name == 'Clear':
		parent().ext.SwarmDemoExt.Clear()
	return
