"""The little Python the sound needs. Notes and modulation go into the CLAP Host through its inputs, with none."""
import numpy as np


class SoundExt:
	def __init__(self, ownerComp):
		self.ownerComp = ownerComp
		self.clap = ownerComp.op('clap')
		self.ended = np.zeros(1024, dtype=np.float32)  # one for each particle id: how many of its notes have ended
		self.Changed = tdu.Dependency(0)               # the Script CHOP `ended` follows it

	def SetRelease(self):
		"""Moves the instrument's own Release, knob and all."""
		self.clap.setParam('Release', parent.Demo.par.Release.eval())

	def NoteEnded(self, voice):
		self.ended[voice] += 1
		self.Changed.val += 1
