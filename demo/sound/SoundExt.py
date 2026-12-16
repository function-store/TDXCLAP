"""What Swarm tells, kept for the CHOPs that show it. Notes and modulation go to it without Python."""
import numpy as np

EVENTS = 64  # how many of the latest in-tune events are kept


class SoundExt:
	def __init__(self, ownerComp):
		self.ownerComp = ownerComp
		self.ended = np.zeros(1024, dtype=np.float32)  # one for each particle id: how many of its notes have ended
		self.Changed = tdu.Dependency(0)               # the Script CHOP `ended` follows it
		self.inTune = np.zeros((4, 2 * EVENTS), dtype=np.float32)  # Id, Time, Strength, Interval; two samples for each event
		self.inTune[1] = -1000
		self.Grains = tdu.Dependency(b'')              # Swarm's own voices, as it sent them. The Script CHOP `grains` follows it
		self.Tuned = tdu.Dependency(0)                 # how many there have been. The Script CHOP `in_tune` follows it

	def NoteEnded(self, voice):
		self.ended[voice] += 1
		self.Changed.val += 1

	def InTune(self, lower, higher, interval, strength):
		at = 2 * (self.Tuned.val % EVENTS)
		self.inTune[0, at:at + 2] = lower, higher
		self.inTune[1:, at:at + 2] = [[absTime.seconds], [strength], [interval]]
		self.Tuned.val += 1
