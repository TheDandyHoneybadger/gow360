#version 450
// Scenery: a chunk's vertices turned, scaled and put in the world.
layout(location = 0) in vec4 a_position;  // 1/768 tile, and the ground a blade stands on
layout(location = 1) in vec4 a_color;     // the square root of the pigment, and the tree flag
layout(location = 2) in vec2 a_uv;        // 1/1024
layout(location = 3) in vec4 a_normal;    // biased by 128, and how much the wind moves it
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_color;
layout(location = 2) out vec3 v_normal;
layout(location = 3) out vec3 v_world;
layout(location = 4) out vec3 v_sun;
layout(push_constant) uniform Push {
	mat4 clip;
	mat4 sun;
	vec4 place;  // x, y, z, scale
	vec4 turn;   // cos, sin, how far the wind bends, 1 to part blades round the hero
	vec4 wind;   // two phases, and the hero's x and z
} pc;

void main()
{
	vec3 p = a_position.xyz * (pc.place.w / 768.0);
	p = vec3(pc.turn.x * p.x + pc.turn.y * p.z, p.y, pc.turn.x * p.z - pc.turn.y * p.x) + pc.place.xyz;
	vec3 n = a_normal.xyz - 128.0;
	n = vec3(pc.turn.x * n.x + pc.turn.y * n.z, n.y, pc.turn.x * n.z - pc.turn.y * n.x);
	float a = fract((p.x * 0.55 + p.z * 0.31 + pc.wind.x) * 0.15915) * 6.28318 - 3.14159;
	float bend = pc.turn.z * a_normal.w * (1.0 / 255.0);
	p.x += sin(a) * bend;
	p.z += cos(a) * bend * 0.6;
	vec2 away = p.xz - pc.wind.zw;
	float near = pc.turn.w * max(0.0, 0.3 - dot(away, away)) * a_normal.w * (1.0 / 255.0);
	p.xz += away * near * 1.6;
	v_world = p;
	v_normal = normalize(n + vec3(0.0, 0.01, 0.0));
	vec3 c = a_color.rgb * 1.59375;
	v_color = c * c;
	v_uv = a_uv * (1.0 / 1024.0);
	v_sun = (pc.sun * vec4(p, 1.0)).xyz;
	gl_Position = pc.clip * vec4(p, 1.0);
}
