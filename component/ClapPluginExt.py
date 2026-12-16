"""A CLAP plugin as a COMP: its parameters as custom parameters, and its state kept with the project.

The plugin owns the values. A parameter here shows what the plugin has, and moves it when it is changed. One that is
driven by an expression or an export is the other way round: the plugin follows it.
"""

# The COMP's own, which the plugin's parameters keep clear of
OWN_PAGES = ('CLAP', 'Playhead')


class ClapPluginExt:
	def __init__(self, ownerComp):
		self.ownerComp = ownerComp
		self.Clap = ownerComp.op('clap')  # the CLAP Host CHOP, for its methods: op('ClapPlugin').Clap.noteOn(60)
		self.shown = {}                   # parameter name: the value it and the plugin last agreed on
		self.lowest = {}                  # CLAP id: where its range starts, which is a menu's first entry
		if self.loaded:
			self.later('BuildPages')

	@property
	def loaded(self):
		try:
			return bool(self.Clap.pluginInfo())
		except RuntimeError:
			return False

	@property
	def names(self):
		"""Parameter name: the id CLAP knows it by. Kept with the COMP, so that names stay the same from one session to the next."""
		return self.ownerComp.fetch('Names', {}, search=False)

	def later(self, method):
		# Parameters are not made during the operator's own cook, from which the callbacks come
		run('args[0].ext.ClapPluginExt.' + method + '()', self.ownerComp, delayFrames=1, delayRef=op.TDResources)

	# ---------------------------------------------------------------- the pages

	def BuildPages(self):
		"""One custom parameter for each of the plugin's, on pages named after its groups. Those that fit already stay."""
		if not self.loaded:
			return
		comp, old, names = self.ownerComp, self.names, {}
		params = [p for p in self.Clap.params() if not p['readOnly'] and not p['hidden']]
		self.lowest = {p['id']: p['min'] for p in params}
		taken = {p.name for p in comp.customPars if p.name not in old}
		known = {id: name for name, id in old.items()}

		for order, p in enumerate(params):
			base = self.parName(p['name'])
			name = known.get(p['id'], '')
			if name.rstrip('0123456789') != base.rstrip('0123456789') or name in names:
				name, n = base, 2
				while name in taken or name in names:
					name, n = f'{base}{n}', n + 1
			names[name] = p['id']

		for name in old:
			if name not in names and comp.par[name] is not None:
				comp.par[name].destroy()

		pages = {page.name: page for page in comp.customPages}
		for order, (name, p) in enumerate(zip(names, params)):
			title = p['module'].replace('/', ' ') or self.Clap.pluginInfo()['name']
			if title in OWN_PAGES:
				title += ' '
			page = pages.get(title)
			if page is None:
				page = pages[title] = comp.appendCustomPage(title)
			self.makePar(page, name, p, 1000 + order)

		for page in comp.customPages:
			if not page.pars and page.name not in OWN_PAGES:
				page.destroy()
		comp.store('Names', names)
		comp.store('Plugin', self.Clap.pluginInfo()['id'])
		self.Pull()

	@staticmethod
	def parName(name):
		"""Filter LFO Rate: Filterlforate"""
		s = ''.join(c for c in name.lower() if c.isascii() and c.isalnum())
		return s.capitalize() if s[:1].isalpha() else 'P' + s

	def makePar(self, page, name, p, order):
		comp = self.ownerComp
		style = 'Menu' if p['labels'] else 'Float' if not p['stepped'] else 'Toggle' if (p['min'], p['max']) == (0, 1) else 'Int'
		par = comp.par[name]
		if par is not None and (par.style != style or par.page.name != page.name):
			par.destroy()
			par = None
		if par is None:
			par = getattr(page, 'append' + style)(name)[0]

		want = dict(label=p['name'], order=order, help=f"{p['name']}, a parameter of the plugin. Set here or in the plugin's window.")
		if style == 'Menu':
			labels = p['labels']
			tokens = labels if all(labels) and len(set(labels)) == len(labels) else [str(i) for i in range(len(labels))]
			want.update(menuNames=tokens, menuLabels=labels, default=tokens[round(p['default'] - p['min'])])
		else:
			want['default'] = p['default']
			if style != 'Toggle':
				want.update(min=p['min'], max=p['max'], normMin=p['min'], normMax=p['max'], clampMin=True, clampMax=True)

		# Only what is not so yet: after most reloads that is nothing
		for key, value in want.items():
			if getattr(par, key) != value:
				setattr(par, key, value)

	# ---------------------------------------------------------------- values

	def Pull(self):
		"""Every parameter here to what the plugin has."""
		if not self.loaded:
			return
		values = {p['id']: p for p in self.Clap.params()}
		for name, id in self.names.items():
			if id in values and self.ownerComp.par[name] is not None:
				self.show(name, values[id]['value'])

	def show(self, name, value):
		par = self.ownerComp.par[name]
		if par.mode not in (ParMode.CONSTANT, ParMode.BIND):
			self.Push(par, always=True)  # it is driven from here
			return
		if par.isMenu:
			par.menuIndex = round(value - self.lowest.get(self.names[name], 0))
		else:
			par.val = value
		self.shown[name] = self.valueOf(par)

	def valueOf(self, par):
		return self.lowest.get(self.names.get(par.name), 0) + par.menuIndex if par.isMenu else float(par.eval())

	def Push(self, par, always=False):
		"""The plugin's parameter to what is here. Nothing, where the value came from the plugin."""
		id = self.names.get(par.name)
		if id is None or not self.loaded:
			return
		value = self.valueOf(par)
		if always or self.shown.get(par.name) != value:
			self.shown[par.name] = value
			self.Clap.setParam(id, value)

	# ---------------------------------------------------------------- state

	def KeepState(self):
		"""Before the project is saved: everything the plugin keeps, into the COMP."""
		if self.loaded:
			try:
				self.ownerComp.store('State', self.Clap.saveState())
			except RuntimeError:  # it keeps nothing
				self.ownerComp.unstore('State')

	# ---------------------------------------------------------------- from the operator's callbacks

	def Loaded(self, restored):
		comp = self.ownerComp
		self.lowest = {p['id']: p['min'] for p in self.Clap.params()}
		if comp.fetch('Plugin', None, search=False) == self.Clap.pluginInfo()['id']:
			state = comp.fetch('State', None, search=False)
			if state and not restored:
				self.Clap.loadState(state)
			# The parameters may be newer than the state, as in a COMP copied or saved by itself
			for name in self.names:
				if comp.par[name] is not None:
					self.Push(comp.par[name], always=True)
		self.later('BuildPages')

	def Moved(self, id, value):
		for name, known in self.names.items():
			if known == id and self.ownerComp.par[name] is not None:
				self.show(name, value)

	def Tell(self, function, *args):
		"""The same callback in the COMP's own Callbacks DAT, if it has one."""
		dat = self.ownerComp.par.Callbacks.eval()
		f = getattr(dat.module, function, None) if dat else None
		if f is not None:
			f(*args)
