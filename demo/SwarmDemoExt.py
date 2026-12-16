"""Ties particles to voices: the first time a particle hits a pad it gets a note of its own, the note follows the
particle for as long as it sounds, and when the plugin says the note has ended, the particle goes.

The particles live on the GPU (see the POPs in this COMP). Every frame their attributes are read back, and what the
sound makes of them goes out again through two Script CHOPs: `slots`, one sample per particle id, and `pads`."""
import colorsys
import math
from dataclasses import dataclass

import numpy as np

WAITING = 0.16  # how bright a particle is before it has hit anything


@dataclass
class Voice:
	slot: int        # the particle's PartId
	began: float
	height: float    # where it hit


class SwarmDemoExt:
	def __init__(self, ownerComp):
		self.ownerComp = ownerComp
		self.host = ownerComp.op('clap')
		self.Voices = tdu.Dependency(0)  # how many sound
		self.Frame = tdu.Dependency(0)   # the two Script CHOPs follow it
		self.voices = {}                 # note id -> Voice
		self.noteOf = {}                 # PartId -> note id
		size = int(ownerComp.op('particle').par.maxparticles)
		self.glow = np.zeros(size, dtype=np.float32)
		self.dead = np.zeros(size, dtype=np.float32)
		self.flash = {}                  # pad -> when it was last hit, and how hard

		self.ready = False               # is the instrument loaded, and as the parameters say?

	def onInitTD(self):
		self.Clear()

	# ---------------------------------------------------------------- what the parameters do
	@property
	def Keys(self):
		return [int(k) for k in self.ownerComp.par.Keys.eval().split()]

	def SetRelease(self):
		if self.ready:
			self.host.setParam('Release', self.ownerComp.par.Release.eval())

	def getReady(self):
		"""The instrument loads in its first cook, some frames after the project has opened."""
		try:
			self.host.panic()
		except RuntimeError:  # not yet, or its file is not there: the operator says so itself
			return
		self.ready = True
		self.SetRelease()

	def SetPervoice(self):
		"""Between the two ways, whatever one of them left on the sound is taken off again."""
		for name in ('Pan', 'Pitch', 'Brightness'):
			self.host.paramMod(name, 0.0)
			for note in self.voices:
				self.host.paramMod(name, 0.0, noteId=note)

	def Clear(self):
		"""Start over, with no particles and no sound."""
		if self.ready:
			self.host.panic()
		self.voices.clear()
		self.noteOf.clear()
		self.flash.clear()
		self.glow[:] = 0.0
		self.dead[:] = 0.0
		self.Voices.val = 0
		particles = self.ownerComp.op('particle')
		particles.par.initializepulse.pulse()
		particles.par.startpulse.pulse()

	# ---------------------------------------------------------------- every frame
	def Tick(self):
		read = self.ownerComp.op('read')
		if not self.ready:
			self.getReady()
		elif read.numSamples and read.chan('PartId') is not None:
			self.follow({c.name: c.numpyArray() for c in read.chans()})
		self.Voices.val = len(self.voices)
		self.Frame.val = absTime.frame

	def follow(self, now):
		par, host, time = self.ownerComp.par, self.host, absTime.seconds
		hold, perVoice, bend, width = par.Hold.eval(), par.Pervoice.eval(), par.Bend.eval(), par.Width.eval()
		release = next(p['value'] for p in host.params() if p['name'] == 'Release')
		keys = self.Keys
		slots = now['PartId'].astype(int)
		waiting = now['Hit'] < 0.5
		self.glow[slots[waiting]] = WAITING
		self.dead[slots[waiting]] = 0.0  # this id belongs to a new particle

		for i in np.flatnonzero(~waiting):
			slot, height = int(slots[i]), float(now['P_1'][i])
			if self.dead[slot]:
				continue  # its sound is over: it is on its way out

			note = self.noteOf.get(slot)
			if note is None:
				pad, impact = int(now['Pad'][i]), float(now['Impact'][i])
				note = host.noteOn(keys[pad % len(keys)], velocity=min(1.0, 0.1 + impact / 12.0))
				host.noteOff(note, delay=hold)
				self.voices[note] = Voice(slot, time, height)
				self.noteOf[slot] = note
				self.flash[pad] = (time, min(1.0, impact / 8.0))

			# Where it is, for this note alone. Without Per Voice for all of them, as one MIDI channel would have it
			voice = self.voices[note]
			speed = math.sqrt(sum(float(now[f'PartVel_{c}'][i]) ** 2 for c in range(3)))
			to = {'noteId': note} if perVoice else {}
			host.paramMod('Pan', max(-1.0, min(1.0, float(now['P_0'][i]) / width)), **to)
			host.paramMod('Pitch', max(-12.0, min(12.0, bend * (height - voice.height))), **to)
			host.paramMod('Brightness', min(0.45, speed * 0.09) - 0.2, **to)

			# As loud as it is, in decibels: dark when its sound is over
			self.glow[slot] = 1.0 - min(1.0, max(0.0, time - voice.began - hold) / release) * 0.97

	def NoteEnded(self, noteId):
		"""From the CLAP Host's callbacks: this is when a particle goes."""
		voice = self.voices.pop(noteId, None)
		if voice is not None:
			self.noteOf.pop(voice.slot, None)
			self.glow[voice.slot] = 0.0
			self.dead[voice.slot] = 1.0

	# ---------------------------------------------------------------- what the Script CHOPs hand to the GPU
	def WriteSlots(self, chop):
		chop.clear()
		chop.numSamples = len(self.glow)
		chop.appendChan('Glow').copyNumpyArray(self.glow)
		chop.appendChan('Dead').copyNumpyArray(self.dead)

	def WritePads(self, chop):
		"""One pad for each key, low to high from the left, swaying a little."""
		par, time, count = self.ownerComp.par, absTime.seconds, len(self.Keys)
		rows = []
		for i in range(count):
			across = 2.0 * i / max(1, count - 1) - 1.0
			when, strength = self.flash.get(i, (-100.0, 0.0))
			red, green, blue = colorsys.hsv_to_rgb((0.56 + 0.52 * i / count) % 1.0, 0.72, 1.0)
			rows.append((across * par.Width.eval() * 0.8, 0.9 * math.sin(i * 2.4) - 0.6 + 0.18 * math.sin(time * 0.5 + i * 1.7), 0.0,
			             par.Padsize.eval(), red, green, blue, 1.0, strength * math.exp(-5.0 * (time - when))))
		chop.clear()
		chop.numSamples = count
		for name, values in zip(('P_0', 'P_1', 'P_2', 'Radius', 'Color_0', 'Color_1', 'Color_2', 'Color_3', 'Flash'), zip(*rows)):
			chop.appendChan(name).copyNumpyArray(np.array(values, dtype=np.float32))
