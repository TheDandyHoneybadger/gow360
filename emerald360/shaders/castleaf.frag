#version 450
// Into the shadow map, through a cutout sheet.
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_paint;
void main()
{
	float a = texture(u_paint, v_uv).a;
	if (a < 0.45)
		discard;
	o_color = vec4(a);
}
