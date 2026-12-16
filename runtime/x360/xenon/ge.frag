#version 450
// The GE's pixel pipeline for the Xenos renderer, as runtime/shaders/ge.hlsl does it on the PC:
// texture function, colour doubling, secondary colour, alpha test, fog, a fixed source factor.
// Xenos has no integer bit operations, so the flags come as 0/1 floats.
layout(location = 0) in vec3 v_stq;
layout(location = 1) in vec4 v_c0w;
layout(location = 2) in vec4 v_c1w;
layout(location = 3) in vec2 v_zw;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(push_constant) uniform Push {
	vec4 f0;      // textured, RGBA texture, colour doubling, projective
	vec4 f1;      // clear mode, fog, depth range test, fixed source factor
	vec4 f2;      // opaque texture (565 target), texture function 0..4, alpha test function 0..7, alpha reference 0..255
	vec4 env;     // texture environment colour
	vec4 fogcol;
	vec4 fixa;    // the fixed source factor, when both blend factors are fixed
	vec4 zrange;  // x, y: depth range 0..1
	vec4 texxf;   // texture coordinates scaled (xy) and moved (zw): a texture inside a render target
	vec4 lop;     // x: logic op emulation: 0 none, 1 colour 0, 2 colour 1, 3 colour inverted
} pc;

void main()
{
	float lw = 1.0 / v_zw.y;  // linear in screen space: (v * w interpolated) / (w interpolated)
	vec4 c = v_c0w * lw;
	if (pc.f1.z > 0.5) {
		float z = v_zw.x * lw;
		if (z < pc.zrange.x || z > pc.zrange.y)
			discard;
	}
	if (pc.f1.x > 0.5) {
		o_color = c;
		return;
	}
	if (pc.f0.x > 0.5) {
		vec2 uv = pc.f0.w > 0.5 ? v_stq.xy / v_stq.z : v_stq.xy;
		uv = uv * pc.texxf.xy + pc.texxf.zw;
		vec4 t = texture(u_tex, uv);
		if (pc.f2.x > 0.5)
			t.a = 1.0;
		float k = pc.f0.z > 0.5 ? 2.0 : 1.0;
		bool rgba = pc.f0.y > 0.5;
		float f = pc.f2.y;
		vec3 rgb;
		float a = c.a;
		if (f < 0.5) {         // modulate
			rgb = c.rgb * t.rgb * k;
			if (rgba) a = c.a * t.a;
		} else if (f < 1.5) {  // decal
			rgb = (rgba ? mix(c.rgb, t.rgb, t.a) : t.rgb) * k;
		} else if (f < 2.5) {  // blend
			rgb = mix(c.rgb, pc.env.rgb, t.rgb) * k;
			if (rgba) a = c.a * t.a;
		} else if (f < 3.5) {  // replace
			rgb = t.rgb * k;
			if (rgba) a = t.a;
		} else {               // add
			rgb = (c.rgb + t.rgb) * k;
			if (rgba) a = c.a * t.a;
		}
		c = vec4(rgb, a);
	}
	c.rgb += v_c1w.rgb * lw;
	c = clamp(c, 0.0, 1.0);
	// alpha test on the 8-bit alpha, as the PSP compares it
	float a8 = floor(c.a * 255.0 + 0.5), ref = pc.f2.w, fn = pc.f2.z;
	bool pass = fn > 0.5;                                   // 0 never, 1 always
	if (fn > 1.5 && fn < 2.5) pass = a8 == ref;
	else if (fn > 2.5 && fn < 3.5) pass = a8 != ref;
	else if (fn > 3.5 && fn < 4.5) pass = a8 < ref;
	else if (fn > 4.5 && fn < 5.5) pass = a8 <= ref;
	else if (fn > 5.5 && fn < 6.5) pass = a8 > ref;
	else if (fn > 6.5) pass = a8 >= ref;
	if (!pass)
		discard;
	if (pc.f1.y > 0.5)
		c.rgb = mix(pc.fogcol.rgb, c.rgb, clamp(v_c1w.a * lw, 0.0, 1.0));
	if (pc.f1.w > 0.5)
		c.rgb *= pc.fixa.rgb;
	float lo = pc.lop.x;
	if (lo > 0.5 && lo < 1.5) c.rgb = vec3(0.0);
	else if (lo > 1.5 && lo < 2.5) c.rgb = vec3(1.0);
	else if (lo > 2.5) c.rgb = vec3(1.0) - c.rgb;
	o_color = c;
}
