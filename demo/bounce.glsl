// One step of the particle loop: bounce off the pads, and die when told to.
// Input 0: the particles, with Dead from the sound. Input 1: the pads (P, Radius, Color).
// uBounce: the part of the speed that is kept. uFloor: particles that met no pad end below this height.

void main()
{
	const uint id = TDIndex();
	if (id >= TDNumElements())
		return;

	vec3 p = TDIn_P(0, id);
	vec3 v = TDIn_PartVel(0, id);
	float hit = TDIn_Hit(0, id), pad = TDIn_Pad(0, id), impact = TDIn_Impact(0, id);
	vec4 colour = TDIn_Color(0, id);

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

		if (hit < 0.5) // the first pad is the one it sounds for
		{
			pad = float(i);
			impact = speed;
			colour = TDIn_Color(1, i);
		}

		hit += 1.0;
	}

	P[id] = p;
	PartVel[id] = v;
	Hit[id] = hit;
	Pad[id] = pad;
	Impact[id] = impact;
	Color[id] = colour;

	// One that sounds lives until its sound is over, wherever it is
	const bool silent = hit > 0.5 && TDIn_Dead(0, id) > 0.5;
	const bool missed = hit < 0.5 && p.y < uFloor;
	PartDeath[id] = silent || missed ? 1u : 0u;
}
