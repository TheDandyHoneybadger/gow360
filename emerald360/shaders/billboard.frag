#version 450
// A cartridge sprite stood up in the world, for what has no model.
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
void main()
{
	vec4 c = texture(u_picture, v_uv);
	if (c.a < 0.5)
		discard;
	o_color = vec4(c.rgb, 1.0);
}
