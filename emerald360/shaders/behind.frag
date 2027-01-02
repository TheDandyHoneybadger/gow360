#version 450
// The hero where something stands in front: a plain shape of light, so they're never lost behind a roof or a tree.

layout(location = 0) out vec4 o_color;

void main()
{
	o_color = vec4(0.72, 0.90, 1.0, 0.42);
}
