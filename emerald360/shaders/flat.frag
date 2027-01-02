#version 450
// A picture to the screen: pixels stay sharp however much they're enlarged, then a tint and a fade.
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
layout(push_constant) uniform Push {
	vec4 size;  // the texture's width and height, and how many screen pixels a texel covers
	vec4 tint;
	vec4 fade;  // added
} pc;
void main()
{
	// Within a texel the colour holds; only the last screen pixel before the next one blends.
	vec2 t = v_uv * pc.size.xy;
	vec2 c0 = fract(t) - 0.5;
	float flat_part = 0.5 - 0.5 / pc.size.z;
	t = floor(t) + 0.5 + (c0 - clamp(c0, -flat_part, flat_part)) * pc.size.z;
	vec4 c = texture(u_picture, t / pc.size.xy);
	o_color = vec4(c.rgb * pc.tint.rgb + pc.fade.rgb, c.a * pc.tint.a);
}
