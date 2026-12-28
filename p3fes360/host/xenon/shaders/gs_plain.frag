#version 450
// gs.frag without a texture; the same numbers in the same registers.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec4 v_stq_fog;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push
{
	vec4 uv;
	vec4 uv_edge;
	vec4 color;
	vec4 alpha;
	vec4 fog;
	vec4 test;
	vec4 finish;
} pc;

void main()
{
	float alpha = v_color.a * 1.9921875;
	if ((alpha - pc.test.x) * (pc.test.y - alpha) * pc.test.z < 0.0)
		discard;
	vec3 color = (v_color.rgb - pc.fog.rgb) * v_stq_fog.w + pc.fog.rgb;
	o_color = clamp(vec4(color * (alpha * pc.finish.x + pc.finish.y), alpha * pc.finish.z + pc.finish.w), 0.0, 1.0);
}
