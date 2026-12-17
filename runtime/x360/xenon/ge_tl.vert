#version 450
// Hardware transform and lighting for the Xenos renderer (rt_gpu_xsdk.inc, rt_gpu_draw_tl): the PSP's vertex stage as
// rt_gesoft.c does it on the CPU (decode_vertex's skinning, transform_vertex, do_lighting), here per vertex on the GPU.
// The CPU only decodes the PSP's vertex formats (and morphs) into floats; the outputs are ge.vert's, for ge.frag.
// Integer maths of the PSP's lighting (factor = 2c + 1, scale512, >> 10, >> 19) is done in floats.
layout(location = 0) in vec4 a_pos;   // model position, w 1
layout(location = 1) in vec4 a_col;   // vertex colour 0..255 (the material's when the format has none)
layout(location = 2) in vec4 a_uv;    // u, v (as decoded, before scale/offset); w: the bone palette slot
layout(location = 3) in vec4 a_nrm;   // normal (already skinned when c.fc1.w says so: carried from an earlier draw)
layout(location = 4) in vec4 a_w0;    // bone weights 0-3
layout(location = 5) in vec4 a_w1;    // bone weights 4-7

layout(location = 0) out vec3 v_stq;
layout(location = 1) out vec4 v_c0w;
layout(location = 2) out vec4 v_c1w;
layout(location = 3) out vec2 v_zw;

// Bones last: a draw takes up to 6 pieces of a model (the PSP's GE skins with 8 bones a draw, so games cut models
// into many small draws), each piece's bones in its own slot of the palette, each vertex naming its slot.
layout(set = 0, binding = 0, std140) uniform TL {
	vec4 fc0;        // skin, normals reversed, light, fog
	vec4 fc1;        // uvgen (0, 1, 2), projmode, world_to_clip, normal final
	vec4 mx[4];      // clip position = dot(vec4(p, 1), mx[i]): the PSP's projection and viewport, the target's NDC
	vec4 world[3];   // 4x3, columns: world_j = dot(vec4(p, 1), world[j])
	vec4 uvso;       // u scale, v scale, u offset, v offset
	vec4 posfog;     // fog = dot(vec4(p, 1), posfog)
	vec4 tgen[3];    // texture matrix 4x3, columns
	vec4 envl[2];    // uvgen 2: the two lights' directions, normalized
	vec4 lflags;     // ambient, diffuse, specular from the vertex colour (0/1); secondary: 0 none, 1 added, 2 separate
	vec4 mat_amb;    // material colours as factors (2c + 1)
	vec4 mat_dif;
	vec4 mat_spe;
	vec4 base_amb;   // global ambient as factors
	vec4 emis;       // emissive 0..255 (a 0); w: specular exponent
	vec4 lt[28];     // 4 lights, 7 each: flags (on, directional, spot, 0 diffuse 1 specular 2 powered),
	                 // position, attenuation + cutoff, spot direction + exponent, ambient, diffuse, specular factors
	vec4 bone[144];  // 6 slots of 8 bones 4x3, 3 columns each
} c;

float lpow(float v, float e)
{
	float r = v > 0.0 ? pow(v, e) : v;
	return e <= 0.0 ? 1.0 : r;
}

float s512(float f)
{
	return min(512.0, ceil(512.0 * f + 1.0));
}

vec3 m43(vec4 p, vec4 c0, vec4 c1, vec4 c2)
{
	return vec3(dot(p, c0), dot(p, c1), dot(p, c2));
}

vec3 safe_normalize(vec3 v)
{
	float l = length(v);
	vec3 r = l > 0.0 ? v / l : vec3(0.0, 0.0, 1.0);
	return r;
}

void main()
{
	vec3 pos = a_pos.xyz;
	vec3 nrm = c.fc0.y > 0.5 ? -a_nrm.xyz : a_nrm.xyz;
	if (c.fc0.x > 0.5) {
		// skinning: the weighted sum of the slot's bone matrices, then the position and normal through it
		vec4 s0 = vec4(0.0), s1 = vec4(0.0), s2 = vec4(0.0);
		int base = int(a_uv.w + 0.5) * 24;
		s0 += a_w0.x * c.bone[base + 0];  s1 += a_w0.x * c.bone[base + 1];  s2 += a_w0.x * c.bone[base + 2];
		s0 += a_w0.y * c.bone[base + 3];  s1 += a_w0.y * c.bone[base + 4];  s2 += a_w0.y * c.bone[base + 5];
		s0 += a_w0.z * c.bone[base + 6];  s1 += a_w0.z * c.bone[base + 7];  s2 += a_w0.z * c.bone[base + 8];
		s0 += a_w0.w * c.bone[base + 9];  s1 += a_w0.w * c.bone[base + 10]; s2 += a_w0.w * c.bone[base + 11];
		s0 += a_w1.x * c.bone[base + 12]; s1 += a_w1.x * c.bone[base + 13]; s2 += a_w1.x * c.bone[base + 14];
		s0 += a_w1.y * c.bone[base + 15]; s1 += a_w1.y * c.bone[base + 16]; s2 += a_w1.y * c.bone[base + 17];
		s0 += a_w1.z * c.bone[base + 18]; s1 += a_w1.z * c.bone[base + 19]; s2 += a_w1.z * c.bone[base + 20];
		s0 += a_w1.w * c.bone[base + 21]; s1 += a_w1.w * c.bone[base + 22]; s2 += a_w1.w * c.bone[base + 23];
		pos = m43(vec4(pos, 1.0), s0, s1, s2);
		if (c.fc1.w < 0.5)
			nrm = m43(vec4(nrm, 0.0), s0, s1, s2);
	}
	vec4 p = vec4(pos, 1.0);
	vec3 wp = m43(p, c.world[0], c.world[1], c.world[2]);
	vec4 q = c.fc1.z > 0.5 ? vec4(wp, 1.0) : p;
	vec4 clip = vec4(dot(q, c.mx[0]), dot(q, c.mx[1]), dot(q, c.mx[2]), dot(q, c.mx[3]));
	gl_Position = clip;
	float w = clip.w;
	v_zw = vec2(clip.z, w);

	// texture coordinates
	vec3 wn = safe_normalize(m43(vec4(nrm, 0.0), c.world[0], c.world[1], c.world[2]));
	vec3 stq = vec3(a_uv.x * c.uvso.x + c.uvso.z, a_uv.y * c.uvso.y + c.uvso.w, 1.0);
	float uvgen = c.fc1.x;
	if (uvgen > 0.5 && uvgen < 1.5) {
		float pm = c.fc1.y;
		vec3 src = pos;
		if (pm > 0.5 && pm < 1.5)
			src = vec3(a_uv.xy, 0.0);
		else if (pm > 1.5 && pm < 2.5)
			src = safe_normalize(nrm);
		else if (pm > 2.5)
			src = nrm;
		stq = m43(vec4(src, 1.0), c.tgen[0], c.tgen[1], c.tgen[2]);
	} else if (uvgen > 1.5) {
		stq = vec3((dot(c.envl[0].xyz, wn) + 1.0) * 0.5, (dot(c.envl[1].xyz, wn) + 1.0) * 0.5, 1.0);
	}
	v_stq = stq;

	// colour: lit as do_lighting does, or the vertex's
	vec4 col = a_col;
	vec3 c1 = vec3(0.0);
	if (c.fc0.z > 0.5) {
		vec4 cf = 2.0 * a_col + 1.0;
		vec4 mac = c.lflags.x > 0.5 ? cf : c.mat_amb;
		vec4 mdc = c.lflags.y > 0.5 ? cf : c.mat_dif;
		vec4 msc = c.lflags.z > 0.5 ? cf : c.mat_spe;
		vec4 fin = vec4(c.emis.xyz, 0.0) + mac * c.base_amb / 1024.0;
		vec4 spec = vec4(0.0);
		float sexp = c.emis.w;
		for (int k = 0; k < 4; k++) {
			vec4 fl = c.lt[7 * k];
			if (fl.x > 0.5) {
				vec3 L = c.lt[7 * k + 1].xyz;
				float attspot = 1.0;
				if (fl.y < 0.5) {
					L -= wp;
					float d = length(L);
					L = d > 0.0 ? L / d : vec3(0.0, 0.0, 1.0);
					vec4 at = c.lt[7 * k + 2];
					float att = 1.0 / (at.x + at.y * d + at.z * d * d);
					attspot = att > 0.0 ? min(att, 1.0) : 0.0;
				}
				if (fl.z > 0.5) {
					vec4 sd = c.lt[7 * k + 3];
					float raw = dot(sd.xyz, L);
					attspot *= raw >= c.lt[7 * k + 2].w ? lpow(raw, sd.w) : 0.0;
				}
				fin += c.lt[7 * k + 4] * mac * s512(attspot) / 524288.0;
				float df = dot(L, wn);
				if (fl.w > 1.5)
					df = lpow(df, sexp);
				if (df > 0.0)
					fin += c.lt[7 * k + 5] * mdc * s512(attspot * df) / 524288.0;
				if (fl.w > 0.5 && fl.w < 1.5 && df >= 0.0) {
					vec3 H = safe_normalize(L + vec3(0.0, 0.0, 1.0));
					float sf = lpow(dot(H, wn), sexp);
					if (sf > 0.0)
						spec += c.lt[7 * k + 6] * msc * s512(attspot * sf) / 524288.0;
				}
			}
		}
		float mode = c.lflags.w;
		col = fin + (mode > 0.5 && mode < 1.5 ? vec4(spec.xyz, 0.0) : vec4(0.0));
		if (mode > 1.5)
			c1 = clamp(spec.xyz, 0.0, 255.0) / 255.0;
	}
	col = clamp(col, 0.0, 255.0) / 255.0;
	float fog = c.fc0.w > 0.5 ? dot(p, c.posfog) : 1.0;
	v_c0w = col * w;
	v_c1w = vec4(c1 * w, fog * w);
}
