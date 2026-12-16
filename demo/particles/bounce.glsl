// One step of the particle loop: bounce off the pads, and go when the sound is over.
// Input 0: the particles, with Ended: how many notes have ended for this particle's id. Input 1: the pads (P, Radius, Key, Color).
// uBounce: the part of the speed that is kept. uFloor: particles without a note go below this height. uStep: seconds in a frame.
// uNotes: the part of the particles that play a note. The others bounce in silence.

void main()
{
	const uint id = TDIndex();
	if (id >= TDNumElements())
		return;

	vec3 p = TDIn_P(0, id);
	vec3 v = TDIn_PartVel(0, id);
	float since = TDIn_Since(0, id), hitY = TDIn_HitY(0, id), impact = TDIn_Impact(0, id);
	float pad = TDIn_Pad(0, id), key = TDIn_Key(0, id), before = TDIn_Before(0, id);
	vec4 colour = TDIn_Color(0, id);
	const float ended = TDIn_Ended(0, id);
	bool sounds = TDIn_Hit(0, id) > 0.5;

	if (sounds)
		since += uStep;
	else
		before = ended; // ids are used again: an end from now on is this particle's

	const bool over = sounds && ended != before;

	for (uint i = 0; i < TDInputNumPoints(1); ++i)
	{
		const vec3 away = p - TDIn_P(1, i);
		const float radius = TDIn_Radius(1, i), distance = length(away);

		if (distance >= radius || distance < 1e-5)
			continue;

		const vec3 normal = away / distance;
		const float speed = -dot(v, normal);
		p = TDIn_P(1, i) + normal * radius;

		if (speed <= 0.0)
			continue;

		v += (1.0 + uBounce) * speed * normal;
		v.z *= 0.3; // so that they stay near the pads

		if (pad >= 0.0) // only the first pad it hits counts
			continue;

		pad = float(i);

		if (fract(sin(dot(p.xz, vec2(12.9898, 78.233))) * 43758.5453) < uNotes)
		{
			sounds = true;
			since = 0.0;
			hitY = p.y;
			impact = speed;
			key = TDIn_Key(1, i);
			colour = TDIn_Color(1, i);
		}
		else
			colour.rgb = mix(colour.rgb, TDIn_Color(1, i).rgb, 0.5);
	}

	P[id] = p;
	PartVel[id] = v;
	Hit[id] = sounds ? 1.0 : 0.0;
	Since[id] = since;
	HitY[id] = hitY;
	Impact[id] = impact;
	Pad[id] = pad;
	Key[id] = key;
	Before[id] = before;
	Color[id] = colour;
	PartDeath[id] = over || (!sounds && p.y < uFloor) ? 1u : 0u;
}
