#version 450
// What gives its own light or has none: lamps, screens, skies.
#include "common.glsl"

void main()
{
	o_color = finish(pigment() + 0.0 * texture(u_depth, v_uv).rgb);
}
