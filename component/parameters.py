# The COMP's parameters: the plugin's go to the plugin, and pulses to the operator.

def onValueChange(par, prev):
	parent().ext.ClapPluginExt.Push(par)
	return


def onPulse(par):
	if par.name in ('Reload', 'Displaygui', 'Restart'):
		parent().op('clap').par[par.name].pulse()
	return
