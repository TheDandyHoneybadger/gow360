// The uniforms and light every surface shares.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_color;
layout(location = 2) in vec3 v_normal;
layout(location = 3) in vec3 v_world;
layout(location = 4) in vec3 v_sun;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_depth;
layout(set = 0, binding = 1) uniform sampler2D u_paint;
layout(push_constant) uniform Push {
	vec4 eye;    // and 1 when a building's inside
	vec4 hero;   // x, y, z, and time
	vec4 light;  // toward the sun, and a texel of the shadow map
	vec4 look;   // 1 for a texture, 1 for a person, 1 to open canopies, and the far air's share
} pc;

// 1 in the sun. Four taps on a grid turned a little, so the edge is soft at the texel's size.
float sunlight()
{
	vec2 st = v_sun.xy * vec2(0.5, -0.5) + 0.5;
	float z = v_sun.z - 0.0009;
	float t = pc.light.w;
	vec4 d = vec4(texture(u_depth, st + vec2(-0.35, -0.85) * t).r, texture(u_depth, st + vec2(0.85, -0.35) * t).r,
		texture(u_depth, st + vec2(0.35, 0.85) * t).r, texture(u_depth, st + vec2(-0.85, 0.35) * t).r);
	return dot(step(vec4(z), d), vec4(0.25));
}

vec3 pigment()
{
	vec3 t = texture(u_paint, v_uv).rgb;
	return v_color * mix(vec3(1.0), t * t, pc.look.x);
}

// Far land fades into the air, bright light rolls off, and the square root is what the screen wants.
vec4 finish(vec3 c)
{
	// Not distance(): xsdk's compiler sums all four lanes of a vec2's, what the last two hold among them.
	vec2 off = v_world.xz - pc.hero.xz;
	float away = sqrt(dot(off, off));
	c = mix(c, vec3(0.40, 0.66, 0.95), pc.look.w * clamp((away - 24.0) * 0.011, 0.0, 0.5));
	vec3 over = max(c - 0.68, 0.0);
	c = min(c, 0.68) + 0.32 * over / (over + 0.32);
	return vec4(sqrt(c), 1.0);
}
