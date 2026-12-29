#version 450
// gs.frag where no pixel can fail the alpha test: without a discard the GPU may turn pixels away by their depth before
// it shades them. The same numbers in the same registers.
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
	vec4 texel = texture(u_texture, clamp(v_stq_fog.xy / v_stq_fog.z * pc.uv.xy + pc.uv.zw, pc.uv_edge.xy, pc.uv_edge.zw));
	float texel_alpha = texel.a * pc.color.z + pc.color.w;
	float vertex_alpha = v_color.a * TO_128THS;
	vec3 tint = (v_color.rgb * TO_128THS - 1.0) * pc.color.x + 1.0;
	vec3 color = clamp(texel.rgb * tint + vertex_alpha * 0.50196078 * pc.color.y, 0.0, 1.0);
	float alpha = min(texel_alpha * vertex_alpha * pc.alpha.x + texel_alpha * pc.alpha.y + vertex_alpha * pc.alpha.z, TO_128THS);
	vec3 fogged = (color - pc.fog.rgb) * v_stq_fog.w + pc.fog.rgb;
	o_color = clamp(vec4(fogged * (alpha * pc.finish.x + pc.finish.y), alpha * pc.finish.z + pc.finish.w), 0.0, 1.0);
}
