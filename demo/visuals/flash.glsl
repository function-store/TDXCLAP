// How brightly each pad is lit by the particles that just hit it.
// Input 0: the pads. Input 1: the particles (Hit, Since, Impact, Pad).

void main()
{
	const uint id = TDIndex();
	if (id >= TDNumElements())
		return;

	float flash = 0.0;

	for (uint i = 0; i < TDInputNumPoints(1); ++i)
		if (TDIn_Hit(1, i) > 0.5 && uint(TDIn_Pad(1, i) + 0.5) == id)
			flash = max(flash, min(1.0, TDIn_Impact(1, i) / 8.0) * exp(-5.0 * TDIn_Since(1, i)));

	Flash[id] = flash;
}
