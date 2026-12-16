# The demo's two buttons. Its other parameters are read where they are used.

def onPulse(par):
	if par.name == 'Openswarm':
		parent().op('Sound/ClapPlugin').par.Displaygui.pulse()
	elif par.name == 'Clear':
		parent().op('Sound/ClapPlugin').Clap.panic()
		particle = parent().op('Particles/particle')
		particle.par.initializepulse.pulse()
		particle.par.startpulse.pulse()
	return
