#ifndef E360_ASSETS_H
#define E360_ASSETS_H

#include <stdbool.h>
#include <stdint.h>

#include "scene.h"
#include "xsdk/texture.h"

// pack360's files (FORMATO.md) in memory. They're big-endian, so what follows maps straight onto them.

typedef struct {
	uint32_t vertex, vertices, index, indices;  // byte offsets and counts
} Lod;

typedef struct {
	Lod lod[2];
} Mesh;

typedef struct {
	uint32_t mesh, material, tex, unused;
	float x, y, z, yaw, scale;
	float cx, cy, cz, radius;  // a sphere around it
} Chunk;

typedef struct {
	uint32_t id;
	float x, z;
} Link;

enum {
	ASSET_ABSENT,   // no such file
	ASSET_LOADING,
	ASSET_READY,
};

typedef struct {
	uint32_t id;
	volatile uint32_t state;
	uint32_t used;  // the last frame it was wanted
	bool seen;      // the GPU has dropped what its caches held of this memory
	uint32_t width, height;
	bool indoor;
	uint32_t chunk_count, link_count, mesh_count, relief_count, relief_rate, building_count;
	void *tables;  // the file up to its vertices, holding what the pointers below name
	const Chunk *chunks;
	const Link *links;
	const Mesh *meshes;
	const uint32_t *relief_tiles;
	const uint8_t *relief;
	const float *buildings;  // x, z pairs
	float (*turns)[2];       // each chunk's cos and sin
	volatile uint32_t *memory;
	uint32_t address, vertex_bytes, index_offset, bytes;
} Map;

typedef struct {
	uint32_t tex, poses, vertices, indices, fixed, moving, index;
} PersonPart;

enum { PERSON_TEXTURES = 4 };

typedef struct {
	uint32_t graphic;
	volatile uint32_t state;
	uint32_t used;
	bool seen;
	float top;
	uint32_t part_count;
	PersonPart parts[8];
	uint32_t texture_count;
	uint32_t texture_ids[PERSON_TEXTURES];
	XsdkTexture textures[PERSON_TEXTURES];
	bool textured[PERSON_TEXTURES];
	volatile uint32_t *memory;
	uint32_t address, moving_offset, index_offset, bytes;
} Person;

enum {
	TEXTURES = 11,  // tex/t1 to t10; 0 is plain white
	VERTEX_BYTES = 20,
	FIXED_BYTES = 8,
	MOVING_BYTES = 12,
};

// Looks at which people there are, loads the world's textures and starts the loading thread. The GPU open.
bool assets_open(void);
// The textures of the world, by the number chunks give.
const XsdkTexture *assets_texture(uint32_t tex);
const bool *assets_people(void);
// The map or person, asked for if it isn't in memory; NULL until it's ready or if there's none. frame counts up; what
// wasn't asked for lately makes room. Only the drawing thread calls these.
Map *assets_map(uint32_t id, uint32_t frame);
Person *assets_person(uint32_t graphic, uint32_t frame);
// Whether a map has no file, so there's nothing to wait for.
bool assets_map_absent(uint32_t id);
// Frees what hasn't been used for some frames once memory runs over its budget.
void assets_tidy(uint32_t frame);
uint32_t assets_bytes(void);
// The ground's height at a point of the map.
float map_height(const Map *map, float x, float z);

#endif
