#version 450
// Into the shadow map: only depth counts.
layout(location = 0) out vec4 o_color;
void main()
{
	o_color = vec4(1.0);
}
