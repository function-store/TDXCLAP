# The demo's own parameters. Most are read where they are used; these need something done.

def onValueChange(par, prev):
	if par.name in ('Release', 'Lforate', 'Lfodepth', 'Grains', 'Grainsize'):
		try:
			parent().op('Sound').ext.SoundExt.SetParameters()
		except RuntimeError:  # nothing is loaded yet: onLoad() does it then
			pass
	return


def onPulse(par):
	if par.name == 'Openswarm':
		parent().op('Sound/clap').par.Displaygui.pulse()
	elif par.name == 'Clear':
		parent().op('Sound/clap').panic()
		particle = parent().op('Particles/particle')
		particle.par.initializepulse.pulse()
		particle.par.startpulse.pulse()
	return
