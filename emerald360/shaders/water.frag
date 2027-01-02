#version 450
// Water: two trains of ripples bend the sky's colour, with the sun's glitter.
#include "common.glsl"

void main()
{
	// The pond's bed shows through a blue of its own.
	vec3 c = mix(pigment(), vec3(0.05, 0.27, 0.40), 0.62);
	vec4 a = vec4(v_world.x * 2.1 + v_world.z * 1.3, v_world.x * -1.2 + v_world.z * 2.7, v_world.x * 5.3 - v_world.z * 3.1,
		v_world.x * 3.7 + v_world.z * 6.1);
	a += pc.hero.w * vec4(0.9, 1.1, 1.7, -1.4);
	a = abs(fract(a * 0.15915) * 2.0 - 1.0);
	a = a * a * (3.0 - 2.0 * a) * 2.0 - 1.0;
	vec3 n = normalize(vec3(0.05 * a.x + 0.035 * a.z, 1.0, 0.05 * a.y + 0.035 * a.w));
	vec3 v = normalize(pc.eye.xyz - v_world);
	float facing = max(0.0, dot(n, v));
	float fresnel = 0.05 + 0.65 * (1.0 - facing) * (1.0 - facing);
	vec3 h = normalize(v + pc.light.xyz);
	float glint = max(0.0, dot(n, h));
	glint *= glint, glint *= glint, glint *= glint, glint *= glint, glint *= glint, glint *= glint;
	float sun = sunlight();
	c *= mix(vec3(0.62, 0.74, 0.86), vec3(1.10, 1.06, 0.98), sun) * (1.0 + 0.10 * a.x * a.y);
	c = mix(c, vec3(0.30, 0.60, 0.86), fresnel) + glint * sun * vec3(0.9, 0.85, 0.7);
	o_color = finish(c);
}
