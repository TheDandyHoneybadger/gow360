#version 450
// GE vertices for the Xenos renderer (rt_gpu_xsdk.inc): already transformed, lit and clipped by
// the CPU (rt_gesoft.c), in PSP pixels of the render target. x, y pixels, z 0..65535, w the clip
// w (1 in through mode). As on the PSP, texture coordinates interpolate with perspective and
// colours and fog linearly in screen space: Xenos interpolates everything with perspective, so a
// linear value v goes out as v * w beside w itself, and the pixel shader divides the two.
// Locations follow xost's usages: 0 POSITION, 1 COLOR, 2 TEXCOORD0, 3 TEXCOORD1.
layout(location = 0) in vec4 a_pos;   // x, y, z, w
layout(location = 1) in vec4 a_c0;    // primary colour 0..1
layout(location = 2) in vec4 a_stqf;  // s, t, q, fog
layout(location = 3) in vec4 a_c1;    // secondary (specular) colour 0..1
layout(location = 0) out vec3 v_stq;
layout(location = 1) out vec4 v_c0w;
layout(location = 2) out vec4 v_c1w;  // rgb: c1 * w, a: fog * w
layout(location = 3) out vec2 v_zw;   // x: depth 0..1 * w, y: w
layout(push_constant) uniform Push {
	vec4 screen;  // x: 2 / width, y: 2 / height, z, w: the draw's offset in the target, pixels
} pc;

void main()
{
	float w = a_pos.w;
	float x = (a_pos.x + pc.screen.z) * pc.screen.x - 1.0;
	float y = 1.0 - (a_pos.y + pc.screen.w) * pc.screen.y;
	float z = a_pos.z / 65535.0;
	gl_Position = vec4(x * w, y * w, z * w, w);
	v_stq = a_stqf.xyz;
	v_c0w = a_c0 * w;
	v_c1w = vec4(a_c1.rgb * w, a_stqf.w * w);
	v_zw = vec2(z * w, w);
}
