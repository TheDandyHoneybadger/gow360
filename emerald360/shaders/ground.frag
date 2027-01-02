#version 450
// Soil, paths and grass: stepped sunlight, and shade that keeps the ground's own hue.
#include "common.glsl"

void main()
{
	vec3 c = pigment();
	vec2 q = vec2(v_world.x * 9.0 + v_world.z * 5.0, v_world.z * 13.0 - v_world.x * 4.0);
	q = fract(q * 0.15915) * 2.0 - 1.0;
	c *= 0.97 + 0.06 * abs(q.x) * abs(q.y) + 0.02 * q.x;
	float seen = mix(0.91, min(0.91, sunlight()), 0.93);
	float lit = 0.83 * smoothstep(0.381, 0.606, seen) + 0.17 * seen;
	vec3 cool = c * vec3(0.41, 0.45, 0.51) + c * c * vec3(0.05, 0.04, 0.02);
	vec3 gold = c * vec3(1.113, 1.031, 0.778) + vec3(0.04, 0.03, 0.012);
	o_color = finish(mix(cool, gold, lit));
}
