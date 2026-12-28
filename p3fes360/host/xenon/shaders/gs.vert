#version 450
// A vertex of the GS (host/gpu/device.h, kVertexWords): x and y in the target's pixels, a depth from 0 to 1.
// Locations follow xost's usages: 0 POSITION, 1 COLOR, 2 and up TEXCOORD.
layout(location = 0) in vec4 a_place;  // x, y, z, fog
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec3 a_stq;
layout(location = 0) out vec4 v_color;
layout(location = 1) out vec4 v_stq_fog;
// Pixels to clip space: scaled by xy, then moved by zw.
layout(push_constant) uniform Push { vec4 to_clip; } pc;

void main()
{
	gl_Position = vec4(a_place.xy * pc.to_clip.xy + pc.to_clip.zw, a_place.z, 1.0);
	v_color = a_color;
	v_stq_fog = vec4(a_stq, a_place.w);
}
