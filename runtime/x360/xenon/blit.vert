#version 450
// The PSP screen as one quad: a corner's place in clip space and where it reads the frame.
// Locations follow xost's usages: 0 POSITION, 1 COLOR (here the texture coordinates).
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;

void main()
{
	gl_Position = vec4(a_position, 0.0, 1.0);
	v_uv = a_uv;
}
