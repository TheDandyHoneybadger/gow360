#version 450
// A person: two poses of the walk, one fading into the other.
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_normal;
layout(location = 4) in vec4 a_position2;
layout(location = 5) in vec4 a_normal2;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_color;
layout(location = 2) out vec3 v_normal;
layout(location = 3) out vec3 v_world;
layout(location = 4) out vec3 v_sun;
layout(push_constant) uniform Push {
	mat4 clip;
	mat4 sun;
	vec4 place;
	vec4 turn;  // cos, sin, and the second pose's share
	vec4 wind;
} pc;

void main()
{
	vec3 p = mix(a_position.xyz, a_position2.xyz, pc.turn.z) * (pc.place.w / 768.0);
	p = vec3(pc.turn.x * p.x + pc.turn.y * p.z, p.y, pc.turn.x * p.z - pc.turn.y * p.x) + pc.place.xyz;
	vec3 n = mix(a_normal.xyz, a_normal2.xyz, pc.turn.z) - 128.0;
	n = vec3(pc.turn.x * n.x + pc.turn.y * n.z, n.y, pc.turn.x * n.z - pc.turn.y * n.x);
	v_world = p;
	v_normal = normalize(n + vec3(0.0, 0.01, 0.0));
	vec3 c = a_color.rgb * 1.59375;
	v_color = c * c;
	v_uv = a_uv * (1.0 / 1024.0);
	v_sun = (pc.sun * vec4(p, 1.0)).xyz;
	gl_Position = pc.clip * vec4(p, 1.0);
}
