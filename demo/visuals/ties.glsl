// A line between two particles whose voices have come into tune. Each point is one end, and looks for its particle.
// Input 0: two points for each event (Id, Time, Strength), as lines. Input 1: the particles (PartId, P, Color).
// uNow: the time now. uFade: seconds until a line is gone.

int particleOf(uint end)
{
	for (uint i = 0; i < TDInputNumPoints(1); ++i)
		if (float(TDIn_PartId(1, i)) == TDIn_Id(0, end))
			return int(i);

	return -1;
}

void main()
{
	const uint id = TDIndex();
	if (id >= TDNumElements())
		return;

	const float fade = clamp(1.0 - (uNow - TDIn_Time(0, id)) / uFade, 0.0, 1.0);
	int self = -1, other = -1;

	if (fade > 0.0)
	{
		self = particleOf(id);
		other = particleOf(id ^ 1u);
	}

	const bool drawn = self >= 0 && other >= 0; // not once one of the two is gone
	P[id] = drawn ? TDIn_P(1, uint(self)) : vec3(0.0);
	Color[id] = vec4(drawn ? TDIn_Color(1, uint(self)).rgb * fade * fade * (0.5 + TDIn_Strength(0, id)) : vec3(0.0), 1.0);
}
