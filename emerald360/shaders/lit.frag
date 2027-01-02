#version 450
// Houses, rocks, furniture and people.
#include "common.glsl"

void main()
{
	vec3 c = pigment();
	vec3 n = normalize(v_normal);
	float l = dot(n, pc.light.xyz);
	float sun = sunlight();
	float lit = smoothstep(0.04, 0.16, l * sun);
	float top = smoothstep(0.56, 0.99, l);
	float rim = smoothstep(0.64, 0.81, 1.0 - abs(dot(n, normalize(pc.eye.xyz - v_world))));
	vec3 fill = c * (vec3(0.50, 0.55, 0.68) + 0.10 * n.y) + vec3(0.006, 0.008, 0.016);
	// Skin in shade stays warm.
	float skin = pc.look.y * clamp((c.r - c.b * 1.15) * 2.2, 0.0, 1.0) * clamp(c.g * 5.0 - 0.6, 0.0, 1.0);
	fill = mix(fill, c * vec3(0.78, 0.60, 0.54) + vec3(0.010, 0.008, 0.012), skin);
	vec3 bright = c * mix(vec3(1.17, 0.95, 0.75), vec3(1.56, 1.28, 0.98), top);
	c = mix(fill, bright, lit) + rim * lit * vec3(0.25, 0.145, 0.074);
	o_color = finish(c);
}
