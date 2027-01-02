#include "render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "assets.h"
#include "emerald360_shaders.h"
#include "matrix.h"
#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"

enum {
	WIDTH = 1280,
	HEIGHT = 720,
	BUFFERS = 2,
	BEGIN_TIMEOUT_MS = 5000,
	SHADOW_SIZE = 1024,
	// Frames the CPU may be ahead of the GPU by; what it rewrites each frame it has this many of.
	FRAMES = 3,
	VERTEX_RING_BYTES = 64 * 1024,
	RECORD_DWORDS = 192 * 1024,
	PICTURE_SIZE = 256,
	MAPS_SEEN = 12,
	FLAT_VERTEX_BYTES = 24,
};

static const float PI = 3.14159265f;
static const float PERSON_SCALE = 0.84f;
// Past this far from the eye a chunk's rough version does; the hero stands at 13.6.
static const float ROUGH_DISTANCE = 18.5f;
// The GBA's picture fills the screen's height.
static const float GBA_SCALE = (float)HEIGHT / GBA_HEIGHT;

typedef enum {
	KIND_GROUND,
	KIND_LIT,
	KIND_LEAF,
	KIND_FLOWER,
	KIND_WATER,
	KIND_GLOW,
	KINDS,
} Kind;

typedef struct {
	const Map *map;
	float x, z;  // where it lies from the map the hero is on
} Seen;

// Where a person is in their walk, kept from frame to frame.
typedef struct {
	bool known;
	uint8_t graphic;
	float x, z, yaw, phase, weight;
} Walk;

typedef struct {
	XsdkShader shader;
	const XsdkBuiltShader *built;
} Program;

static struct {
	RenderOptions options;
	Program world, people, flat_vertex;
	Program pixel[KINDS];
	Program cast, cast_leaf, behind, flat, billboard;
	XsdkDepthStencilState depth_on, depth_off, depth_behind;
	XsdkBlendState opaque, over, no_colour;
	XsdkRasterState plain, shadow_bias, behind_bias;
	XsdkSamplerState smooth, smooth_clamped, point_clamped, point_border;
	XsdkTexture shadow, colour, pictures[FRAMES], billboards[FRAMES][BILLBOARDS];
	XsdkCommandBuffer record[FRAMES];
	volatile uint32_t *ring[FRAMES];
	uint32_t ring_used;
	volatile uint32_t *clocks;
	uint32_t fences[FRAMES];
	uint32_t frame;

	Seen seen[MAPS_SEEN];
	uint32_t seen_count;
	Walk walks[ACTORS];
	uint32_t last_number;
	uint16_t last_map;
	float offset;  // the camera's lean toward the map's middle
	bool classic;
	float time;
	Matrix clip, sun;
	Vec eye, target, light;
	Frustum view, sun_view;
	const Actor *hero;
	bool indoor;
	RenderStats stats;
} r;

static uint32_t now_us(void)
{
	return (uint32_t)(__builtin_ppc_get_timebase() * 8 / 399);
}

static bool load(Program *p, const XsdkBuiltShader *built)
{
	p->built = built;
	return NT_SUCCESS(xsdk_shader_load(&p->shader, built->container, built->container_bytes));
}

// pack360 writes each vertex's shorts and bytes in the console's order, first one first, which the GPU takes as the
// last of each word: the components name them back.
#define PAIRS { XSDK_COMPONENT_Y, XSDK_COMPONENT_X, XSDK_COMPONENT_W, XSDK_COMPONENT_Z }
#define PAIR { XSDK_COMPONENT_Y, XSDK_COMPONENT_X, XSDK_COMPONENT_OWN, XSDK_COMPONENT_OWN }
#define BYTES { XSDK_COMPONENT_W, XSDK_COMPONENT_Z, XSDK_COMPONENT_Y, XSDK_COMPONENT_X }

static bool load_programs(void)
{
	static const XsdkVertexElement world[] = {
		{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_SHORT4, .offset_bytes = 0, .components = PAIRS },
		{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_SHORT2, .offset_bytes = 8, .components = PAIR },
		{ .usage = XSDK_USAGE_TEXCOORD,
			.usage_index = 1,
			.format = XSDK_VERTEX_UBYTE4,
			.offset_bytes = 12,
			.components = BYTES },
		{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_UBYTE4N, .offset_bytes = 16, .components = BYTES },
	};
	static const XsdkVertexElement people[] = {
		{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_SHORT2, .stream = 0, .offset_bytes = 0, .components = PAIR },
		{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_UBYTE4N, .stream = 0, .offset_bytes = 4, .components = BYTES },
		{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_SHORT4, .stream = 1, .offset_bytes = 0, .components = PAIRS },
		{ .usage = XSDK_USAGE_TEXCOORD,
			.usage_index = 1,
			.format = XSDK_VERTEX_UBYTE4,
			.stream = 1,
			.offset_bytes = 8,
			.components = BYTES },
		{ .usage = XSDK_USAGE_TEXCOORD,
			.usage_index = 2,
			.format = XSDK_VERTEX_SHORT4,
			.stream = 2,
			.offset_bytes = 0,
			.components = PAIRS },
		{ .usage = XSDK_USAGE_TEXCOORD,
			.usage_index = 3,
			.format = XSDK_VERTEX_UBYTE4,
			.stream = 2,
			.offset_bytes = 8,
			.components = BYTES },
	};
	static const XsdkVertexElement flat[] = {
		{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 0 },
		{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 16 },
	};
	return load(&r.world, &world_vert) && load(&r.people, &people_vert) && load(&r.flat_vertex, &flat_vert)
		&& load(&r.pixel[KIND_GROUND], &ground_frag) && load(&r.pixel[KIND_LIT], &lit_frag)
		&& load(&r.pixel[KIND_LEAF], &leaf_frag) && load(&r.pixel[KIND_FLOWER], &leaf_frag)
		&& load(&r.pixel[KIND_WATER], &water_frag) && load(&r.pixel[KIND_GLOW], &glow_frag) && load(&r.cast, &cast_frag)
		&& load(&r.cast_leaf, &castleaf_frag) && load(&r.behind, &behind_frag)
		&& load(&r.flat, &flat_frag) && load(&r.billboard, &billboard_frag)
		&& NT_SUCCESS(
			xsdk_shader_set_vertex_layout(&r.world.shader, world, 4, (const uint32_t[]){ VERTEX_BYTES }))
		&& NT_SUCCESS(xsdk_shader_set_vertex_layout(
			&r.people.shader, people, 6, (const uint32_t[]){ FIXED_BYTES, MOVING_BYTES, MOVING_BYTES }))
		&& NT_SUCCESS(xsdk_shader_set_vertex_layout(
			&r.flat_vertex.shader, flat, 2, (const uint32_t[]){ FLAT_VERTEX_BYTES }));
}

static void make_states(void)
{
	const XsdkDepthStencil on = { .depth_test = true, .depth_write = true, .depth_compare = XSDK_COMPARE_LESS_EQUAL };
	const XsdkDepthStencil off = { .depth_compare = XSDK_COMPARE_ALWAYS };
	xsdk_gpu_depth_stencil_state(&r.depth_on, &on);
	xsdk_gpu_depth_stencil_state(&r.depth_off, &off);
	// Once a pixel, however many of the hero's triangles cross it.
	const XsdkDepthStencil behind = { .depth_test = true,
		.depth_compare = XSDK_COMPARE_GREATER,
		.stencil_test = true,
		.stencil_compare = XSDK_COMPARE_EQUAL,
		.stencil_pass = XSDK_STENCIL_INCREMENT_CLAMP,
		.stencil_read_mask = 0xFF,
		.stencil_write_mask = 0xFF };
	xsdk_gpu_depth_stencil_state(&r.depth_behind, &behind);
	XsdkBlend blend = { .color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ZERO,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ZERO,
		.write_mask = XSDK_WRITE_ALL };
	xsdk_gpu_blend_state(&r.opaque, &blend);
	blend.write_mask = 0;
	xsdk_gpu_blend_state(&r.no_colour, &blend);
	blend.write_mask = XSDK_WRITE_ALL;
	blend.color_source = blend.alpha_source = XSDK_BLEND_SRC_ALPHA;
	blend.color_dest = blend.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
	xsdk_gpu_blend_state(&r.over, &blend);
	const XsdkRaster plain = { .cull = XSDK_CULL_NONE };
	const XsdkRaster bias = { .cull = XSDK_CULL_NONE, .depth_bias = 0.0002f, .depth_bias_slope = 1.5f };
	// Half a tile nearer, so grass at their feet doesn't count as in front.
	const XsdkRaster nearer = { .cull = XSDK_CULL_NONE, .depth_bias = -0.0035f };
	xsdk_gpu_raster_state(&r.behind_bias, &nearer);
	xsdk_gpu_raster_state(&r.plain, &plain);
	xsdk_gpu_raster_state(&r.shadow_bias, &bias);
	XsdkSampler sampler = { .mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.address_u = XSDK_ADDRESS_WRAP,
		.address_v = XSDK_ADDRESS_WRAP,
		.max_anisotropy = 2 };
	xsdk_texture_sampler_state(&r.smooth, &sampler);
	sampler.mip_filter = XSDK_FILTER_POINT;
	sampler.max_anisotropy = 0;
	sampler.address_u = sampler.address_v = XSDK_ADDRESS_CLAMP;
	xsdk_texture_sampler_state(&r.smooth_clamped, &sampler);
	sampler.mag_filter = sampler.min_filter = XSDK_FILTER_POINT;
	xsdk_texture_sampler_state(&r.point_clamped, &sampler);
	// Past the shadow map's edge all is lit.
	sampler.address_u = sampler.address_v = XSDK_ADDRESS_BORDER;
	sampler.border = XSDK_BORDER_WHITE;
	xsdk_texture_sampler_state(&r.point_border, &sampler);
}

bool render_open(const RenderOptions *options)
{
	memset(&r, 0, sizeof r);
	r.options = *options;
	if (!load_programs()) {
		xsdk_log_write("render: a shader didn't load");
		return false;
	}
	make_states();
	bool ok = NT_SUCCESS(xsdk_texture_create(&r.shadow, XSDK_FORMAT_D24S8, SHADOW_SIZE, SHADOW_SIZE, 1, true))
		&& NT_SUCCESS(xsdk_texture_create(&r.colour, XSDK_FORMAT_A8R8G8B8, WIDTH, HEIGHT, 1, true));
	for (uint32_t i = 0; ok && i < FRAMES; i++) {
		ok = NT_SUCCESS(xsdk_texture_create(&r.pictures[i], XSDK_FORMAT_A8R8G8B8, PICTURE_SIZE, PICTURE_SIZE, 1, true))
			&& NT_SUCCESS(xsdk_gpu_command_buffer_create(&r.record[i], RECORD_DWORDS));
		for (uint32_t b = 0; ok && b < BILLBOARDS; b++)
			ok = NT_SUCCESS(xsdk_texture_create(
				&r.billboards[i][b], XSDK_FORMAT_A8R8G8B8, BILLBOARD_SIZE, BILLBOARD_SIZE, 1, true));
		r.ring[i] = xsdk_gpu_alloc(VERTEX_RING_BYTES);
		ok = ok && r.ring[i];
	}
	r.clocks = xsdk_gpu_alloc(FRAMES * 32);
	if (!ok || !r.clocks || !NT_SUCCESS(xsdk_text_open())) {
		xsdk_log_write("render: out of GPU memory");
		return false;
	}
	for (uint32_t i = 0; i < FRAMES * 8; i++)
		r.clocks[i] = 0;
	uint32_t width, height;
	const NTSTATUS status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, 1, &width, &height);
	if (!NT_SUCCESS(status) || width != WIDTH || height != HEIGHT) {
		xsdk_log_write("render: xsdk_present_open: 0x%08X, %ux%u", (unsigned)status, (unsigned)width, (unsigned)height);
		return false;
	}
	return true;
}

// ---- what each draw sets ----

static void use(const Program *vertex, const Program *pixel)
{
	xsdk_gpu_set_shaders(&vertex->shader, &pixel->shader);
	xsdk_built_shader_set_literals(vertex->built);
	xsdk_built_shader_set_literals(pixel->built);
}

static Kind kind_of(const Chunk *c)
{
	switch (c->material) {
	case 1:
	case 6:
	case 7:
	case 10:
	case 47:
	case 48: return KIND_GROUND;
	case 2:
	case 45: return KIND_LEAF;
	case 5: return c->tex ? KIND_FLOWER : KIND_LIT;
	case 43:
	case 49: return KIND_WATER;
	default: return KIND_LIT;
	}
}

static void set_matrices(const Matrix *clip)
{
	float m[32];
	memcpy(m, clip->m, 64);
	memcpy(m + 16, r.sun.m, 64);
	xsdk_gpu_set_vertex_constants(WORLD_VERT_PUSH, m, 8);
}

static void set_light(float textured, float person, float open)
{
	const float c[16] = { r.eye.x, r.eye.y, r.eye.z, r.indoor, r.hero ? r.hero->x : 0, 0, r.hero ? r.hero->z : 0, r.time,
		r.light.x, r.light.y, r.light.z, 1.0f / SHADOW_SIZE, textured, person, open, r.indoor ? 0.0f : 1.0f };
	xsdk_gpu_set_pixel_constants(LIT_FRAG_PUSH, c, 4);
}

// Draws every chunk of this kind the view sees, from every map about.
static void draw_chunks(Kind kind, const Frustum *view, bool shadow)
{
	const float sway = kind == KIND_LEAF ? 0.035f : kind == KIND_FLOWER ? 0.02f : kind == KIND_GROUND ? 0.03f : 0.0f;
	for (uint32_t s = 0; s < r.seen_count; s++) {
		const Map *const map = r.seen[s].map;
		const float ox = r.seen[s].x, oz = r.seen[s].z;
		uint32_t tex = ~0u, material = ~0u;
		bool skip = false;
		for (uint32_t i = 0; i < map->chunk_count; i++) {
			const Chunk *const c = &map->chunks[i];
			if (c->material != material || c->tex != tex) {
				// The chunks are sorted by both, so this changes a handful of times a map.
				material = c->material;
				tex = c->tex;
				skip = kind_of(c) != kind;
				if (!skip) {
					if (!shadow) {
						xsdk_gpu_set_texture(LIT_FRAG_SAMPLER_0_1, assets_texture(tex), &r.smooth);
						set_light(tex ? 1.0f : 0.0f, 0.0f, kind == KIND_LEAF ? 1.0f : 0.0f);
					} else if (kind == KIND_LEAF || kind == KIND_FLOWER) {
						xsdk_gpu_set_texture(CASTLEAF_FRAG_SAMPLER_0_0, assets_texture(tex), &r.smooth);
					}
				}
			}
			if (skip)
				continue;
			const float x = c->cx + ox, z = c->cz + oz;
			if (!sees(view, x, c->cy, z, c->radius))
				continue;
			if (shadow) {
				// Down the light to the lowest ground about: what falls off the screen needn't be cast.
				const float reach = -(c->cy + 3.0f) / r.light.y;
				if (!sees_shadow(&r.view, x, c->cy, z, c->radius,
						(Vec){ r.light.x * reach, r.light.y * reach, r.light.z * reach }))
					continue;
			}
			const Mesh *const mesh = &map->meshes[c->mesh];
			const float ex = x - r.eye.x, ey = c->cy - r.eye.y, ez = z - r.eye.z;
			const float away = ROUGH_DISTANCE + c->radius;
			const Lod *const lod = &mesh->lod[shadow || ex * ex + ey * ey + ez * ez > away * away];
			if (!lod->indices)
				continue;
			const float place[12] = { c->x + ox, c->y, c->z + oz, c->scale, map->turns[i][0], map->turns[i][1], sway,
				kind == KIND_GROUND && material == 6 ? 1.0f : 0.0f, r.time * 1.3f, 0.0f, r.hero ? r.hero->x : 0.0f,
				r.hero ? r.hero->z : 0.0f };
			xsdk_gpu_set_vertex_constants(WORLD_VERT_PUSH + 8, place, 3);
			xsdk_gpu_set_vertices(0, map->address + lod->vertex, lod->vertices * VERTEX_BYTES);
			xsdk_gpu_draw_indexed(
				XSDK_PRIMITIVE_TRIANGLE_LIST, map->address + map->index_offset + lod->index, lod->indices, false);
			r.stats.draws++;
			*(shadow ? &r.stats.shadow_triangles : &r.stats.triangles) += lod->indices / 3;
		}
	}
}

static float turned_to(uint8_t facing)
{
	return facing == 2 ? PI : facing == 3 ? -PI / 2 : facing == 4 ? PI / 2 : 0.0f;
}

// Moves everyone's walk on by what they moved since the last frame.
static void walk(const Scene *scene)
{
	const uint32_t steps = scene->number - r.last_number;
	const bool moved_map = scene->map != r.last_map;
	r.last_number = scene->number;
	r.last_map = scene->map;
	if (!steps)
		return;
	const float frames = steps > 8 ? 8.0f : (float)steps;
	bool present[ACTORS] = { false };
	for (uint32_t i = 0; i < scene->actor_count; i++) {
		const Actor *const a = &scene->actors[i];
		Walk *const w = &r.walks[a->slot];
		present[a->slot] = true;
		const float yaw = turned_to(a->facing);
		if (!w->known || w->graphic != a->graphic) {
			*w = (Walk){ .known = true, .graphic = a->graphic, .x = a->x, .z = a->z, .yaw = yaw };
			continue;
		}
		const float dx = a->x - w->x, dz = a->z - w->z;
		float far = sqrtf(dx * dx + dz * dz);
		if (moved_map || far > 1.5f)
			far = 0.0f;  // another map's coordinates, or a warp: no step
		w->x = a->x;
		w->z = a->z;
		w->phase = fmodf(w->phase + far * 4.38f / PERSON_SCALE, 2 * PI);
		const float to = far > 0.001f ? 1.0f : 0.0f;
		w->weight += (to - w->weight) * (1.0f - powf(0.64f, frames));
		float turn = fmodf(yaw - w->yaw + 3 * PI, 2 * PI) - PI;
		w->yaw += turn * (1.0f - powf(0.52f, frames));
	}
	for (uint32_t i = 0; i < ACTORS; i++)
		if (!present[i])
			r.walks[i].known = false;
}

typedef enum {
	PEOPLE_LIT,
	PEOPLE_SHADOW,
	PEOPLE_BEHIND,  // the hero alone, where something hides them
} PeoplePass;

static void draw_people(const Scene *scene, const Frustum *view, PeoplePass pass)
{
	const bool shadow = pass == PEOPLE_SHADOW;
	const Program *const pixel = pass == PEOPLE_LIT ? &r.pixel[KIND_LIT] : shadow ? &r.cast : &r.behind;
	bool set = false;
	for (uint32_t i = 0; i < scene->actor_count; i++) {
		const Actor *const a = &scene->actors[i];
		if (a->billboard != NO_BILLBOARD || (pass == PEOPLE_BEHIND && !a->hero))
			continue;
		const Person *const p = assets_person(a->graphic, r.frame);
		const Walk *const w = &r.walks[a->slot];
		if (!p || !w->known)
			continue;
		const float ground = map_height(r.seen[0].map, a->x, a->z) + a->lift;
		if (!sees(view, a->x, ground + 0.8f, a->z, 1.6f))
			continue;
		if (!set)
			use(&r.people, pixel);
		set = true;
		// Standing and walking blend by weight; in full stride, one pose of the walk into the next.
		const float at = w->phase / (2 * PI) * 12.0f;
		const uint32_t step = (uint32_t)at % 12;
		uint32_t from = 0, to = 1 + step;
		float share = w->weight;
		if (w->weight > 0.97f)
			from = 1 + step, to = 1 + (step + 1) % 12, share = at - floorf(at);
		const float place[12] = { a->x, ground, a->z, PERSON_SCALE, cosf(w->yaw), sinf(w->yaw), share, 0, 0, 0, 0, 0 };
		xsdk_gpu_set_vertex_constants(PEOPLE_VERT_PUSH + 8, place, 3);
		for (uint32_t k = 0; k < p->part_count; k++) {
			const PersonPart *const part = &p->parts[k];
			const uint32_t pose_bytes = part->vertices * MOVING_BYTES;
			const uint32_t moving = p->address + p->moving_offset + part->moving;
			if (pass == PEOPLE_LIT) {
				const XsdkTexture *texture = NULL;
				for (uint32_t t = 0; part->tex && t < p->texture_count; t++)
					if (p->texture_ids[t] == part->tex && p->textured[t])
						texture = &p->textures[t];
				xsdk_gpu_set_texture(LIT_FRAG_SAMPLER_0_1, texture ? texture : assets_texture(0), &r.smooth);
				set_light(texture ? 1.0f : 0.0f, 1.0f, 0.0f);
			}
			xsdk_gpu_set_vertices(0, p->address + part->fixed, part->vertices * FIXED_BYTES);
			xsdk_gpu_set_vertices(1, moving + (from < part->poses ? from : 0) * pose_bytes, pose_bytes);
			xsdk_gpu_set_vertices(2, moving + (to < part->poses ? to : 0) * pose_bytes, pose_bytes);
			xsdk_gpu_draw_indexed(
				XSDK_PRIMITIVE_TRIANGLE_LIST, p->address + p->index_offset + part->index, part->indices, false);
			r.stats.draws++;
			*(shadow ? &r.stats.shadow_triangles : &r.stats.triangles) += part->indices / 3;
		}
	}
}

// Four corners, in clip space with UVs, from this frame's ring.
static void draw_quad(const float corners[4][6])
{
	const uint32_t slot = r.frame % FRAMES, bytes = 4 * FLAT_VERTEX_BYTES;
	if (r.ring_used + bytes > VERTEX_RING_BYTES)
		return;
	volatile uint32_t *const to = r.ring[slot] + r.ring_used / 4;
	for (uint32_t i = 0; i < bytes / 4; i++) {
		uint32_t word;
		memcpy(&word, &corners[0][0] + i, 4);
		to[i] = word;
	}
	const uint32_t address = xsdk_gpu_address(r.ring[slot]) + r.ring_used;
	r.ring_used += bytes;
	xsdk_gpu_set_vertices(0, address, bytes);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
	r.stats.draws++;
}

// A rectangle of the screen, in pixels from its top left, showing the texture's top left part.
static void draw_picture(const XsdkTexture *texture, float x, float y, float w, float h, float u, float v)
{
	const float left = x / (WIDTH / 2) - 1, right = (x + w) / (WIDTH / 2) - 1;
	const float top = 1 - y / (HEIGHT / 2), bottom = 1 - (y + h) / (HEIGHT / 2);
	const float corners[4][6] = { { left, top, 0, 1, 0, 0 }, { right, top, 0, 1, u, 0 }, { left, bottom, 0, 1, 0, v },
		{ right, bottom, 0, 1, u, v } };
	xsdk_gpu_set_texture(FLAT_FRAG_SAMPLER_0_0, texture, &r.smooth_clamped);
	draw_quad(corners);
}

static void draw_billboards(const Scene *scene)
{
	bool set = false;
	const uint32_t slot = r.frame % FRAMES;
	for (uint32_t i = 0; i < scene->actor_count; i++) {
		const Actor *const a = &scene->actors[i];
		if (a->billboard == NO_BILLBOARD)
			continue;
		const Billboard *const b = &scene->billboards[a->billboard];
		XsdkTexture *const texture = &r.billboards[slot][a->billboard];
		xsdk_texture_upload_rows(texture, 0, 0, b->height, b->pixels, b->width * 4u);
		xsdk_gpu_invalidate(texture->address, texture->size_bytes);
		const float w = b->width / 16.0f, h = b->height / 16.0f * 1.05f;
		const float ground = map_height(r.seen[0].map, a->x, a->z) + a->lift;
		float corners[4][6];
		for (uint32_t k = 0; k < 4; k++) {
			// Leaning back a little, as the camera looks down on it.
			const float up = k & 2 ? 0.0f : 1.0f;
			const Vec p = { a->x + ((k & 1) - 0.5f) * w, ground + 0.02f + up * h * 0.92f, a->z + 0.35f - up * h * 0.35f };
			transform(&r.clip, p, corners[k]);
			corners[k][4] = k & 1 ? b->width / (float)BILLBOARD_SIZE : 0.0f;
			corners[k][5] = k & 2 ? b->height / (float)BILLBOARD_SIZE : 0.0f;
		}
		if (!set)
			use(&r.flat_vertex, &r.billboard);
		set = true;
		xsdk_gpu_set_texture(BILLBOARD_FRAG_SAMPLER_0_0, texture, &r.point_clamped);
		draw_quad(corners);
	}
}

// ---- the frame ----

static bool have_seen(const Map *map)
{
	for (uint32_t i = 0; i < r.seen_count; i++)
		if (r.seen[i].map == map)
			return true;
	return false;
}

// The hero's map, those beside it and those beside them, as far as the eye reaches.
static bool find_maps(const Scene *scene, float x, float z)
{
	r.seen_count = 0;
	const Map *const here = assets_map(scene->map, r.frame);
	if (!here)
		return false;
	r.seen[r.seen_count++] = (Seen){ here, 0, 0 };
	for (uint32_t i = 0; i < r.seen_count && !here->indoor; i++) {
		const Seen from = r.seen[i];
		for (uint32_t k = 0; k < from.map->link_count; k++) {
			const Link *const link = &from.map->links[k];
			const Map *const map = assets_map(link->id, r.frame);
			if (!map || have_seen(map) || r.seen_count == MAPS_SEEN)
				continue;
			const float ox = from.x + link->x, oz = from.z + link->z;
			if (x < ox - 24 || x > ox + (float)map->width + 24 || z < oz - 14 || z > oz + (float)map->height + 36)
				continue;
			r.seen[r.seen_count++] = (Seen){ map, ox, oz };
		}
	}
	return true;
}

static void place_camera(float x, float z)
{
	const Map *const here = r.seen[0].map;
	const float aspect = (float)WIDTH / HEIGHT, scale = sqrtf(0.97f);
	float lean = ((float)here->width / 2 - x) * 0.11f;
	lean = lean < -0.78f ? -0.78f : lean > 0.78f ? 0.78f : lean;
	r.offset += (lean - r.offset) * 0.08f;
	const float tilt = r.indoor ? 0.946f : 0.80f, away = (r.indoor ? 11.9f : 13.6f) * scale;
	r.target = (Vec){ x + r.offset, 0.96f, z - 0.64f };
	r.eye = (Vec){ r.target.x, r.target.y + away * sinf(tilt), r.target.z + away * cosf(tilt) };
	const Matrix view = look_at(r.eye, r.target, (Vec){ 0, 1, 0 });
	const Matrix lens = perspective(1.0f / (0.38f * scale), aspect, 1.0f, 120.0f);
	r.clip = multiply(&lens, &view);
	r.view = frustum(&r.clip);

	// The sun's view covers what the camera sees near by, and moves in whole texels so shadows' edges hold still.
	const float half = r.indoor ? 11.0f : 17.0f, texel = 2 * half / SHADOW_SIZE;
	r.light = normal((Vec){ 1.62f, 1.0f, 0.43f });
	const Vec up = { 0, 1, 0 }, right = normal(cross(up, r.light)), top = cross(r.light, right);
	Vec center = { x, 0, z - (r.indoor ? 1.0f : 4.0f) };
	const float across = dot(center, right), along = dot(center, top);
	const float fix_x = floorf(across / texel) * texel - across, fix_y = floorf(along / texel) * texel - along;
	center.x += right.x * fix_x + top.x * fix_y;
	center.y += right.y * fix_x + top.y * fix_y;
	center.z += right.z * fix_x + top.z * fix_y;
	const Vec lamp = { center.x + r.light.x * 40, center.y + r.light.y * 40, center.z + r.light.z * 40 };
	const Matrix from = look_at(lamp, center, up), box = orthographic(half, 8.0f, 72.0f);
	r.sun = multiply(&box, &from);
	r.sun_view = frustum(&r.sun);
}

static void draw_shadows(const Scene *scene)
{
	xsdk_gpu_set_target(SHADOW_SIZE, SHADOW_SIZE);
	xsdk_gpu_set_depth_stencil(&r.depth_on);
	xsdk_gpu_set_blend(&r.no_colour);
	xsdk_gpu_set_raster(&r.shadow_bias);
	if (r.options.shadows) {
		use(&r.world, &r.cast);
		set_matrices(&r.sun);
		draw_chunks(KIND_LIT, &r.sun_view, true);
		use(&r.world, &r.cast_leaf);
		set_matrices(&r.sun);
		draw_chunks(KIND_LEAF, &r.sun_view, true);
		use(&r.people, &r.cast);
		set_matrices(&r.sun);
		draw_people(scene, &r.sun_view, PEOPLE_SHADOW);
	}
	xsdk_gpu_resolve_depth_texture(&r.shadow);
}

static void draw_world(const Scene *scene)
{
	const uint32_t slot = r.frame % FRAMES;
	XsdkTiling tiling = { .width = WIDTH, .height = HEIGHT, .samples = r.options.samples, .count = 1, .depth = true };
	tiling.targets[0].format = XSDK_TARGET_8_8_8_8;
	if (!NT_SUCCESS(xsdk_gpu_begin_tiles(&tiling, &r.record[slot]))) {
		xsdk_log_write("render: can't tile the frame");
		return;
	}
	xsdk_gpu_set_depth_stencil(&r.depth_on);
	xsdk_gpu_set_blend(&r.opaque);
	xsdk_gpu_set_raster(&r.plain);
	xsdk_gpu_set_texture(LIT_FRAG_SAMPLER_0_0, &r.shadow, &r.point_border);
	static const Kind order[] = { KIND_LIT, KIND_GROUND, KIND_WATER, KIND_FLOWER, KIND_LEAF };
	for (uint32_t i = 0; i < sizeof order / sizeof *order; i++) {
		use(&r.world, &r.pixel[order[i]]);
		set_matrices(&r.clip);
		draw_chunks(order[i], &r.view, false);
	}
	xsdk_gpu_set_depth_stencil(&r.depth_behind);
	xsdk_gpu_set_blend(&r.over);
	xsdk_gpu_set_raster(&r.behind_bias);
	draw_people(scene, &r.view, PEOPLE_BEHIND);
	xsdk_gpu_set_depth_stencil(&r.depth_on);
	xsdk_gpu_set_blend(&r.opaque);
	xsdk_gpu_set_raster(&r.plain);
	draw_people(scene, &r.view, PEOPLE_LIT);
	draw_billboards(scene);
	XsdkTileResolve resolve = { .target = 0, .texture = &r.colour };
	static const float air[4] = { 0.632f, 0.812f, 0.975f, 1.0f }, dark[4] = { 0.02f, 0.02f, 0.03f, 1.0f };
	memcpy(resolve.clear_rgba, r.indoor ? dark : air, sizeof resolve.clear_rgba);
	const NTSTATUS status = xsdk_gpu_end_tiles(&resolve, 1);
	if (!NT_SUCCESS(status))
		xsdk_log_write("render: xsdk_gpu_end_tiles: 0x%08X", (unsigned)status);
}

static void set_flat(float size, float scale, const float tint[3], const float add[3])
{
	const float c[12] = { size, size, scale, 0, tint[0], tint[1], tint[2], 1, add[0], add[1], add[2], 0 };
	xsdk_gpu_set_pixel_constants(FLAT_FRAG_PUSH, c, 3);
}

bool render_frame(const Scene *scene, const char *text)
{
	uint32_t address;
	const NTSTATUS status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("render: xsdk_present_begin: 0x%08X", (unsigned)status);
		return false;
	}
	const uint32_t began = now_us(), slot = ++r.frame % FRAMES;
	if (r.fences[slot])
		xsdk_gpu_wait(r.fences[slot], 1000);
	volatile uint32_t *const clocks = r.clocks + slot * 8;
	if (clocks[0] | clocks[4])
		r.stats.gpu_us = (uint32_t)((xsdk_gpu_clock_value(clocks + 4) - xsdk_gpu_clock_value(clocks)) * 4 / 1995);
	const uint32_t clock_address = xsdk_gpu_address(r.clocks) + slot * 32;
	xsdk_gpu_write_clock(clock_address, false);
	r.ring_used = 0;
	r.stats.draws = r.stats.triangles = r.stats.shadow_triangles = 0;
	r.time = fmodf(r.time + 1.0f / 60.0f, 6000.0f);

	static const float one[3] = { 1, 1, 1 }, zero[3] = { 0, 0, 0 };
	bool world = false;
	r.hero = NULL;
	r.classic = false;
	if (scene && scene->field) {
		for (uint32_t i = 0; i < scene->actor_count; i++)
			if (scene->actors[i].hero)
				r.hero = &scene->actors[i];
		r.classic = assets_map_absent(scene->map);
		if (r.hero)
			walk(scene);
		if (r.hero && find_maps(scene, r.hero->x, r.hero->z)) {
			r.indoor = r.seen[0].map->indoor;
			place_camera(r.hero->x, r.hero->z);
			draw_shadows(scene);
			draw_world(scene);
			world = true;
		}
	}

	xsdk_gpu_set_target(WIDTH, HEIGHT);
	xsdk_gpu_set_depth_stencil(&r.depth_off);
	xsdk_gpu_set_raster(&r.plain);
	use(&r.flat_vertex, &r.flat);
	if (world) {
		set_flat(WIDTH, 1.0f, scene->tint, scene->add);
		draw_picture(&r.colour, 0, 0, WIDTH, HEIGHT, 1, 1);
	}
	if (scene && !scene->screen_empty) {
		XsdkTexture *const picture = &r.pictures[slot];
		xsdk_texture_upload_rows(picture, 0, 0, GBA_HEIGHT, scene->screen, GBA_WIDTH * 4);
		xsdk_gpu_invalidate(picture->address, picture->size_bytes);
		if (scene->field)
			xsdk_gpu_set_blend(&r.over);
		set_flat(PICTURE_SIZE, GBA_SCALE, one, zero);
		draw_picture(picture, (WIDTH - GBA_WIDTH * GBA_SCALE) / 2, 0, GBA_WIDTH * GBA_SCALE, HEIGHT,
			(float)GBA_WIDTH / PICTURE_SIZE, (float)GBA_HEIGHT / PICTURE_SIZE);
	}
	if (text && *text)
		xsdk_text_draw(40, 32, 1, 0xFFFFFFFF, text);
	xsdk_gpu_resolve(address, WIDTH, HEIGHT, 0xFF000000);
	xsdk_gpu_write_clock(clock_address + 16, true);
	xsdk_present_end();
	r.fences[slot] = xsdk_gpu_fence();
	assets_tidy(r.frame);
	r.stats.prepare_us = now_us() - began;
	return true;
}

bool render_wants_classic(void)
{
	return r.classic;
}

const RenderStats *render_stats(void)
{
	return &r.stats;
}

void render_close(void)
{
	xsdk_present_close();
	xsdk_text_close();
}
