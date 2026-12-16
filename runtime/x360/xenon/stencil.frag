#version 450
// Loads one bit of the PSP's stencil (its framebuffer's alpha) into the depth-stencil buffer: drawn over the staging
// texture with the stencil replacing that bit, this keeps the pixels whose alpha has it (rt_gpu_xsdk.inc, xg_load_rect).
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(push_constant) uniform Push {
	vec4 bit;  // x: the bit's value, 1 to 128
} pc;

void main()
{
	float a8 = floor(texture(u_tex, v_uv).a * 255.0 + 0.5);
	if (mod(floor(a8 / pc.bit.x), 2.0) < 0.5)
		discard;
	o_color = vec4(0.0);
}
