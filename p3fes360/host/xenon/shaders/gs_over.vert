#version 450
// gs.vert, which also says where a pixel lies in a copy of what is drawn on.
layout(location = 0) in vec4 a_place;  // x, y, z, fog
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec3 a_stq;
layout(location = 0) out vec4 v_color;
layout(location = 1) out vec4 v_stq_fog;
layout(location = 2) out vec2 v_under;
layout(push_constant) uniform Push { vec4 to_clip; vec4 to_copy; } pc;

void main()
{
	gl_Position = vec4(a_place.xy * pc.to_clip.xy + pc.to_clip.zw, a_place.z, 1.0);
	v_color = a_color;
	v_stq_fog = vec4(a_stq, a_place.w);
	v_under = a_place.xy * pc.to_copy.xy + pc.to_copy.zw;
}
