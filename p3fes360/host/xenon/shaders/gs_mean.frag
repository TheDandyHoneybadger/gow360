#version 450
// A finer picture on its way to the screen: the mean of four readings around each place (State::mean). The same
// registers as gs.frag's; `test` holds how far apart they are.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec4 v_stq_fog;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(push_constant) uniform Push
{
	vec4 uv;
	vec4 uv_edge;
	vec4 color;
	vec4 alpha;
	vec4 fog;
	vec4 test;
	vec4 finish;
} pc;

void main()
{
	vec2 at = v_stq_fog.xy * pc.uv.xy + pc.uv.zw;
	vec4 sum = texture(u_texture, clamp(at - pc.test.xy, pc.uv_edge.xy, pc.uv_edge.zw));
	sum += texture(u_texture, clamp(at + vec2(pc.test.x, -pc.test.y), pc.uv_edge.xy, pc.uv_edge.zw));
	sum += texture(u_texture, clamp(at + vec2(-pc.test.x, pc.test.y), pc.uv_edge.xy, pc.uv_edge.zw));
	sum += texture(u_texture, clamp(at + pc.test.xy, pc.uv_edge.xy, pc.uv_edge.zw));
	o_color = vec4(clamp((sum.rgb * 0.25 - pc.fog.rgb) * v_stq_fog.w + pc.fog.rgb, 0.0, 1.0), 1.0);
}
