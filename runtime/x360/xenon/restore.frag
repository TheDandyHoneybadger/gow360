#version 450
// A target parked in GPU memory back into eDRAM: its colour, and its depth from the depth-stencil resolve (a D24S8
// texture reads its depth in red, 0 to 1). rt_gpu_xsdk.inc, xg_make_resident.
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_color;
layout(set = 0, binding = 1) uniform sampler2D u_depth;

void main()
{
	o_color = texture(u_color, v_uv);
	gl_FragDepth = texture(u_depth, v_uv).r;
}
