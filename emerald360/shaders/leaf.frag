#version 450
// Cutout sheets: branches, hedges and flowers. Canopies open round the line from the eye to the hero.
#include "common.glsl"

void main()
{
	vec4 t = texture(u_paint, v_uv);
	float reach = (pc.eye.z - pc.hero.z) / (pc.eye.y - 1.0);
	vec2 gap = vec2(v_world.x - pc.hero.x, v_world.z - pc.hero.z - (v_world.y - 1.0) * reach);
	vec2 q = fract(vec2(v_world.x + v_world.y * 0.7, v_world.z + v_world.y * 0.4) * 1.7) - 0.5;
	float radius = 1.05 + 1.3 * abs(q.x * q.y) + 0.4 * q.x;
	float open = pc.look.z * step(dot(gap, gap), radius * radius) * step(0.9, v_world.y);
	if (t.a - open < 0.45)
		discard;
	vec3 c = v_color * t.rgb * t.rgb;
	float l = dot(normalize(v_normal), pc.light.xyz);
	float sun = sunlight();
	float lit = smoothstep(-0.35, 0.55, l) * (0.15 + 0.85 * sun);
	vec3 fill = c * vec3(0.52, 0.62, 0.66) + vec3(0.004, 0.008, 0.010);
	vec3 bright = c * vec3(1.42, 1.26, 0.86) + vec3(0.010, 0.012, 0.0);
	o_color = finish(mix(fill, bright, lit));
}
