#version 450
// A textured pixel of the GS, by the numbers in host/gpu/device.h's Constants; host/gpu/model.cpp has the same in C++.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec4 v_stq_fog;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(push_constant) uniform Push
{
	vec4 uv;       // scale, offset
	vec4 uv_edge;  // lowest, highest
	vec4 color;    // modulate, highlight; a texel's alpha: scale, offset
	vec4 alpha;    // both, texel, vertex
	vec4 fog;
	vec4 test;     // low, high, sign
	vec4 finish;   // the colour's factor: times alpha, plus; the alpha's: times, plus
} pc;

void main()
{
	const float TO_128THS = 1.9921875;
	// Each variable is stored once: beside a discard, xost follows a second store back to itself.
	vec4 texel = texture(u_texture, clamp(v_stq_fog.xy / v_stq_fog.z * pc.uv.xy + pc.uv.zw, pc.uv_edge.xy, pc.uv_edge.zw));
	float texel_alpha = texel.a * pc.color.z + pc.color.w;
	float vertex_alpha = v_color.a * TO_128THS;
	vec3 tint = (v_color.rgb * TO_128THS - 1.0) * pc.color.x + 1.0;
	vec3 color = clamp(texel.rgb * tint + vertex_alpha * 0.50196078 * pc.color.y, 0.0, 1.0);
	float alpha = min(texel_alpha * vertex_alpha * pc.alpha.x + texel_alpha * pc.alpha.y + vertex_alpha * pc.alpha.z, TO_128THS);
	if ((alpha - pc.test.x) * (pc.test.y - alpha) * pc.test.z < 0.0)
		discard;
	vec3 fogged = (color - pc.fog.rgb) * v_stq_fog.w + pc.fog.rgb;
	o_color = clamp(vec4(fogged * (alpha * pc.finish.x + pc.finish.y), alpha * pc.finish.z + pc.finish.w), 0.0, 1.0);
}
