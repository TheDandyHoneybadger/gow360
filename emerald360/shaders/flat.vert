#version 450
// A rectangle already in clip space.
layout(location = 0) in vec4 a_position;
layout(location = 2) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
void main()
{
	gl_Position = a_position;
	v_uv = a_uv;
}
