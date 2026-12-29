#version 450
// gs_open.frag for what most of a scene is (Constants::usual): the texel times the vertex's colour, neither highlight nor
// edges to keep to. The same numbers in the same registers.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec4 v_stq_fog;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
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
	const float TO_128THS = 1.9921875;
	vec4 texel = texture(u_texture, v_stq_fog.xy / v_stq_fog.z * pc.uv.xy + pc.uv.zw);
	vec4 lit = v_color * TO_128THS;
	vec3 color = clamp(texel.rgb * lit.rgb, 0.0, 1.0);
	float alpha = min((texel.a * pc.color.z + pc.color.w) * lit.a * pc.alpha.x + lit.a * pc.alpha.z, TO_128THS);
	vec3 fogged = (color - pc.fog.rgb) * v_stq_fog.w + pc.fog.rgb;
	o_color = clamp(vec4(fogged * (alpha * pc.finish.x + pc.finish.y), alpha * pc.finish.z + pc.finish.w), 0.0, 1.0);
}
