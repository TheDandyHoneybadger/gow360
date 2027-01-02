// Reads Pokemon Emerald's world (BPEE, revision 0) out of the GBA's memory: where everyone stands, what the text layer
// shows and how far a fade has gone. Addresses are of the English cartridge, as the pokeemerald disassembly names them.

#include "emerald.h"

#include <stdlib.h>
#include <string.h>

enum {
	SAVE_BLOCK_1_POINTER = 0x03005D8C,
	MAIN_CALLBACK_2 = 0x030022C4,
	CB2_OVERWORLD = 0x08085E5D,
	OBJECT_EVENTS = 0x02037350,
	OBJECT_EVENT_BYTES = 36,
	SPRITES = 0x02020630,
	SPRITE_BYTES = 68,
	SPRITE_COUNT = 64,
	PALETTE_UNFADED = 0x02037714,
	PALETTE_FADE = 0x02037FD4,
	VAR_OBJECT_GRAPHICS = 0x139C + 2 * 0x10,  // in save block 1: graphics 240 to 255 are looked up here
	EWRAM_BYTES = 0x40000,
	IWRAM_BYTES = 0x8000,
	HERO_ID = 255,
	// The map's own tiles start past a border of 7 in everyone's coordinates.
	BORDER = 7,
};

static const uint8_t *at(const GbaMemory *m, uint32_t address, uint32_t bytes)
{
	static const uint8_t nothing[0x3000];
	const uint32_t offset = address & 0xFFFFFF;
	if (address >> 24 == 2 && offset + bytes <= EWRAM_BYTES)
		return m->ewram + offset;
	if (address >> 24 == 3 && offset + bytes <= IWRAM_BYTES)
		return m->iwram + offset;
	return nothing;
}

static uint32_t get16(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8;
}

static int32_t get16s(const uint8_t *p)
{
	return (int16_t)get16(p);
}

static uint32_t get32(const uint8_t *p)
{
	return get16(p) | get16(p + 2) << 16;
}

static uint32_t argb(uint32_t bgr555)
{
	const uint32_t r = bgr555 & 31, g = bgr555 >> 5 & 31, b = bgr555 >> 10 & 31;
	return 0xFF000000 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

bool emerald_in_field(const GbaMemory *m)
{
	return get32(at(m, MAIN_CALLBACK_2, 4)) == CB2_OVERWORLD && get32(at(m, SAVE_BLOCK_1_POINTER, 4)) >> 24 == 2;
}

// The text layer, background 0: dialogue, the start menu and the map's name, clear where no text window is.
static void read_text_layer(const GbaMemory *m, Scene *scene)
{
	memset(scene->screen, 0, sizeof scene->screen);
	scene->screen_empty = true;
	if (!(m->display_control & 0x100) || m->bg0_control & 0x80)
		return;
	uint32_t colours[256];
	for (uint32_t i = 0; i < 256; i++)
		colours[i] = argb(get16(m->palette + i * 2));
	const uint8_t *const tiles = m->vram + (m->bg0_control >> 2 & 3) * 0x4000;
	const uint8_t *const map = m->vram + (m->bg0_control >> 8 & 31) * 0x800;
	const uint32_t scroll_x = m->bg0_x & 255, scroll_y = m->bg0_y & 255;
	for (uint32_t row = 0; row <= GBA_HEIGHT / 8; row++) {
		for (uint32_t column = 0; column <= GBA_WIDTH / 8; column++) {
			const uint32_t tx = (column + scroll_x / 8) & 31, ty = (row + scroll_y / 8) & 31;
			const uint32_t entry = get16(map + (ty * 32 + tx) * 2);
			const uint8_t *const tile = tiles + (entry & 0x3FF) * 32;
			if (tile + 32 > m->vram + 0x10000)
				continue;
			static const uint8_t blank[32];
			if (!memcmp(tile, blank, 32))
				continue;
			const uint32_t *const colour = &colours[(entry >> 12) * 16];
			const int32_t left = (int32_t)(column * 8) - (int32_t)(scroll_x & 7);
			const int32_t top = (int32_t)(row * 8) - (int32_t)(scroll_y & 7);
			for (int32_t y = 0; y < 8; y++) {
				if (top + y < 0 || top + y >= GBA_HEIGHT)
					continue;
				const uint8_t *const line = tile + (entry & 0x800 ? 7 - y : y) * 4;
				for (int32_t x = 0; x < 8; x++) {
					const int32_t sx = entry & 0x400 ? 7 - x : x;
					const uint32_t index = line[sx >> 1] >> (sx & 1) * 4 & 15;
					if (!index || left + x < 0 || left + x >= GBA_WIDTH)
						continue;
					scene->screen[(top + y) * GBA_WIDTH + left + x] = colour[index];
					scene->screen_empty = false;
				}
			}
		}
	}
}

// A fade shows as a line between the colours the game means and those the screen has: screen = meant * tint + add.
// That covers fades to black and white, darkness and the weather's tints alike, whichever routine made them.
static void read_fade(const GbaMemory *m, Scene *scene)
{
	enum { FIRST = 0, LAST = 12 * 16 };  // the map's palettes; text and the weather's own come after
	const uint8_t *const meant = at(m, PALETTE_UNFADED, LAST * 2);
	for (uint32_t channel = 0; channel < 3; channel++) {
		const uint32_t shift = channel * 5;
		int32_t n = 0, sum_u = 0, sum_f = 0, sum_uu = 0, sum_uf = 0, sum_ff = 0;
		for (uint32_t i = FIRST; i < LAST; i++) {
			if (i % 16 == 0)
				continue;
			const int32_t u = get16(meant + i * 2) >> shift & 31, f = get16(m->palette + i * 2) >> shift & 31;
			n++, sum_u += u, sum_f += f, sum_uu += u * u, sum_uf += u * f, sum_ff += f * f;
		}
		const float var_u = (float)(n * sum_uu - sum_u * sum_u), var_f = (float)(n * sum_ff - sum_f * sum_f);
		const float cov = (float)(n * sum_uf - sum_u * sum_f);
		float tint = 1.0f, add = 0.0f;
		if (var_u > 0.0f && (var_f == 0.0f || cov * cov > 0.5f * var_u * var_f)) {
			tint = cov / var_u;
			add = ((float)sum_f - tint * (float)sum_u) / (float)n / 31.0f;
			tint = tint < 0.0f ? 0.0f : tint > 1.25f ? 1.25f : tint;
			add = add < -0.25f ? -0.25f : add > 1.0f ? 1.0f : add;
		} else {
			// The palettes hold something else for now; go by the fade's own counter.
			const uint8_t *const fade = at(m, PALETTE_FADE, 8);
			const float y = (float)(get16(fade + 4) >> 6 & 31) / 16.0f;
			const float to = (float)(get16(fade + 6) >> shift & 31) / 31.0f;
			if (y > 0.0f && y <= 1.0f)
				tint = 1.0f - y, add = to * y;
		}
		scene->tint[channel] = tint;
		scene->add[channel] = add;
	}
}

// The sprite's picture from object memory, in the colours the game means, as the fade is the whole picture's.
static bool read_billboard(const GbaMemory *m, const uint8_t *sprite, Billboard *out)
{
	static const uint8_t sizes[3][4][2] = {
		{ { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 } },
		{ { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 } },
		{ { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 } },
	};
	const uint32_t a0 = get16(sprite), a1 = get16(sprite + 2), a2 = get16(sprite + 4);
	if (a0 >> 14 == 3 || a0 & 0x2000)
		return false;
	const uint32_t width = sizes[a0 >> 14][a1 >> 14][0], height = sizes[a0 >> 14][a1 >> 14][1];
	const bool flip = !(a0 & 0x100) && a1 & 0x1000;
	const uint8_t *const palette = at(m, PALETTE_UNFADED + 0x200 + (a2 >> 12) * 32, 32);
	out->width = (uint8_t)width;
	out->height = (uint8_t)height;
	bool any = false;
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			const uint32_t sx = flip ? width - 1 - x : x;
			const uint32_t tile = ((a2 & 0x3FF) + y / 8 * (width / 8) + sx / 8) & 0x3FF;
			const uint32_t index = m->vram[0x10000 + tile * 32 + y % 8 * 4 + sx % 8 / 2] >> (sx & 1) * 4 & 15;
			out->pixels[y * width + x] = index ? argb(get16(palette + index * 2)) : 0;
			any |= index != 0;
		}
	}
	return any;
}

static void read_actors(const GbaMemory *m, const bool modelled[GRAPHICS], const uint8_t *save, Scene *scene)
{
	scene->actor_count = scene->billboard_count = 0;
	for (uint32_t slot = 0; slot < ACTORS; slot++) {
		const uint8_t *const e = at(m, OBJECT_EVENTS + slot * OBJECT_EVENT_BYTES, OBJECT_EVENT_BYTES);
		const uint32_t sprite_id = e[4];
		if (!(e[0] & 1) || e[1] & 0x20 || sprite_id >= SPRITE_COUNT)
			continue;
		const uint8_t *const sprite = at(m, SPRITES + sprite_id * SPRITE_BYTES, SPRITE_BYTES);
		if (sprite[62] & 4)
			continue;
		Actor *const a = &scene->actors[scene->actor_count];
		a->slot = (uint8_t)slot;
		a->graphic = e[5] >= 240 ? (uint8_t)get16(save + VAR_OBJECT_GRAPHICS + (e[5] - 240) * 2) : e[5];
		a->facing = e[24] & 15;
		a->hero = e[8] == HERO_ID;
		// A step goes from the tile left to the one claimed already; the sprite's pixels tell how far along it is.
		const int32_t x = get16s(e + 16), z = get16s(e + 18), from_x = get16s(e + 20), from_z = get16s(e + 22);
		const int32_t dx = (x > from_x) - (x < from_x), dz = (z > from_z) - (z < from_z);
		const int32_t px = get16s(sprite + 32) - 8, pz = get16s(sprite + 34) - 16 - (int8_t)sprite[41];
		float along = 0.0f;
		if (dx)
			along = (float)((px * dx) & 15) / 16.0f;
		else if (dz)
			along = (float)((pz * dz) & 15) / 16.0f;
		const bool close = abs(x - from_x) <= 2 && abs(z - from_z) <= 2;
		a->x = (close ? (float)from_x + (float)(x - from_x) * along : (float)x) - BORDER;
		a->z = (close ? (float)from_z + (float)(z - from_z) * along : (float)z) - BORDER;
		const int32_t raised = -get16s(sprite + 38);
		a->lift = raised > 0 && raised < 64 ? (float)raised / 16.0f : 0.0f;
		a->billboard = NO_BILLBOARD;
		if (!modelled[a->graphic]) {
			if (scene->billboard_count == BILLBOARDS
				|| !read_billboard(m, sprite, &scene->billboards[scene->billboard_count]))
				continue;
			a->billboard = (uint8_t)scene->billboard_count++;
		}
		scene->actor_count++;
	}
}

void emerald_read(const GbaMemory *m, const bool modelled[GRAPHICS], Scene *scene)
{
	const uint8_t *const save = at(m, get32(at(m, SAVE_BLOCK_1_POINTER, 4)), 0x3000);
	scene->map = (uint16_t)get16(save + 4);
	read_actors(m, modelled, save, scene);
	read_fade(m, scene);
	read_text_layer(m, scene);
}
