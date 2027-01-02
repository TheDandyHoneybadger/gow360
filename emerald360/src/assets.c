#include "assets.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"

enum {
	MAPS = 24,
	PEOPLE = 40,
	// Of the console's 512 MB, what scenery may hold before the least used goes.
	BUDGET_BYTES = 190 * 1024 * 1024,
	// The GPU may still be reading what the last frames drew.
	IDLE_FRAMES = 8,
	STAGING_BYTES = 256 * 1024,
	LOADER_HARDWARE_THREAD = 4,
	STACK_BYTES = 128 * 1024,
	MAP_HEADER_WORDS = 20,
	PERSON_HEADER_WORDS = 11,
};

static const uint32_t MAP_MAGIC = 0x45334D31;      // 'E3M1'
static const uint32_t PERSON_MAGIC = 0x45335031;   // 'E3P1'
static const uint32_t TEXTURE_MAGIC = 0x45335431;  // 'E3T1'

typedef struct {
	bool person;
	void *slot;
} Request;

static Map maps[MAPS];
static Person people[PEOPLE];
static uint8_t absent[0x10000 / 8];
static bool modelled[GRAPHICS];
static XsdkTexture textures[TEXTURES];
static uint8_t *staging;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static Request queue[MAPS + PEOPLE];
static uint32_t queued;
static volatile uint32_t total_bytes;

// Reads bytes of the file into GPU memory, which takes only the SDK's memcpy.
static bool read_gpu(FILE *f, volatile uint32_t *to, uint32_t bytes)
{
	for (uint32_t done = 0; done < bytes;) {
		const uint32_t n = bytes - done < STAGING_BYTES ? bytes - done : STAGING_BYTES;
		if (fread(staging, 1, n, f) != n)
			return false;
		memcpy((uint8_t *)to + done, staging, n);
		done += n;
	}
	return true;
}

static bool load_texture(FILE *f, XsdkTexture *texture)
{
	uint32_t head[5];
	if (fread(head, 1, sizeof head, f) != sizeof head || head[0] != TEXTURE_MAGIC)
		return false;
	const uint32_t format = head[1] ? XSDK_FORMAT_DXT5 : XSDK_FORMAT_DXT1, block = head[1] ? 16 : 8;
	if (!NT_SUCCESS(xsdk_texture_create(texture, format, head[2], head[3], head[4], true)))
		return false;
	for (uint32_t level = 0; level < head[4]; level++) {
		uint32_t bytes;
		if (fread(&bytes, 1, 4, f) != 4)
			return false;
		void *const data = malloc(bytes);
		const bool ok = data && fread(data, 1, bytes, f) == bytes;
		if (ok)
			xsdk_texture_upload(texture, level, data, (head[2] >> level) / 4 * block);
		free(data);
		if (!ok)
			return false;
	}
	return true;
}

static bool load_map(Map *map)
{
	char path[32];
	snprintf(path, sizeof path, "maps/%04x.e3m", (unsigned)map->id);
	FILE *const f = fopen(path, "rb");
	if (!f)
		return false;
	uint32_t h[MAP_HEADER_WORDS];
	bool ok = fread(h, 1, sizeof h, f) == sizeof h && h[0] == MAP_MAGIC && h[1] == map->id;
	const uint32_t vertices = h[18], indices = h[19];
	if (ok) {
		map->width = h[2], map->height = h[3], map->indoor = h[4] != 0;
		map->chunk_count = h[5], map->link_count = h[6], map->mesh_count = h[7];
		map->relief_count = h[8], map->relief_rate = h[9], map->building_count = h[10];
		map->vertex_bytes = h[11];
		map->index_offset = indices - vertices;
		map->bytes = (map->index_offset + h[12] + 3) & ~3u;
		map->tables = malloc(vertices);
		map->turns = malloc((map->chunk_count + 1) * sizeof *map->turns);
		map->memory = xsdk_gpu_alloc(map->bytes ? map->bytes : 4);
		ok = map->tables && map->turns && map->memory;
		if (!ok)
			xsdk_log_write("assets: no memory for %s, %u bytes", path, (unsigned)map->bytes);
	}
	ok = ok && !fseek(f, 0, SEEK_SET) && fread(map->tables, 1, vertices, f) == vertices
		&& read_gpu(f, map->memory, map->index_offset + h[12]);
	fclose(f);
	if (!ok)
		return false;
	const uint8_t *const file = map->tables;
	map->chunks = (const Chunk *)(file + h[13]);
	map->links = (const Link *)(file + h[14]);
	map->meshes = (const Mesh *)(file + h[15]);
	map->relief_tiles = (const uint32_t *)(file + h[16]);
	map->relief = file + h[16] + map->relief_count * 4;
	map->buildings = (const float *)(file + h[17]);
	for (uint32_t i = 0; i < map->chunk_count; i++) {
		map->turns[i][0] = cosf(map->chunks[i].yaw);
		map->turns[i][1] = sinf(map->chunks[i].yaw);
	}
	map->address = xsdk_gpu_address(map->memory);
	return true;
}

static bool load_person(Person *p)
{
	char path[32];
	snprintf(path, sizeof path, "people/%u.e3p", (unsigned)p->graphic);
	FILE *const f = fopen(path, "rb");
	if (!f)
		return false;
	uint32_t h[PERSON_HEADER_WORDS];
	bool ok = fread(h, 1, sizeof h, f) == sizeof h && h[0] == PERSON_MAGIC && h[2] <= 8 && h[3] <= PERSON_TEXTURES;
	if (ok) {
		p->part_count = h[2], p->texture_count = h[3];
		memcpy(&p->top, &h[4], 4);
		p->moving_offset = h[9] - h[8], p->index_offset = h[10] - h[8];
		p->bytes = (p->index_offset + h[7] + 3) & ~3u;
		ok = fread(p->parts, sizeof(PersonPart), p->part_count, f) == p->part_count;
	}
	for (uint32_t i = 0; ok && i < p->texture_count; i++) {
		uint32_t t[2];
		ok = fread(t, 1, sizeof t, f) == sizeof t;
		p->texture_ids[i] = t[0];
		p->textured[i] = ok && t[1] && load_texture(f, &p->textures[i]);
		if (ok && t[1] && !p->textured[i])
			ok = false;
	}
	if (ok) {
		p->memory = xsdk_gpu_alloc(p->bytes);
		ok = p->memory && !fseek(f, (long)h[8], SEEK_SET) && read_gpu(f, p->memory, p->index_offset + h[7]);
	}
	fclose(f);
	if (ok)
		p->address = xsdk_gpu_address(p->memory);
	return ok;
}

static void free_map(Map *map)
{
	free(map->tables);
	free(map->turns);
	if (map->memory)
		xsdk_gpu_free(map->memory);
	memset(map, 0, sizeof *map);
}

static void free_person(Person *p)
{
	for (uint32_t i = 0; i < PERSON_TEXTURES; i++)
		if (p->textured[i])
			xsdk_texture_free(&p->textures[i]);
	if (p->memory)
		xsdk_gpu_free(p->memory);
	memset(p, 0, sizeof *p);
}

static uint32_t loader(void *context)
{
	(void)context;
	for (;;) {
		pthread_mutex_lock(&lock);
		while (!queued)
			pthread_cond_wait(&wake, &lock);
		const Request request = queue[0];
		memmove(queue, queue + 1, --queued * sizeof *queue);
		pthread_mutex_unlock(&lock);
		if (request.person) {
			Person *const p = request.slot;
			const bool ok = load_person(p);
			__sync_synchronize();
			if (ok)
				__sync_fetch_and_add(&total_bytes, p->bytes);
			else
				xsdk_log_write("assets: person %u failed", (unsigned)p->graphic);
			p->state = ok ? ASSET_READY : ASSET_ABSENT;
		} else {
			Map *const map = request.slot;
			const bool ok = load_map(map);
			__sync_synchronize();
			if (ok)
				__sync_fetch_and_add(&total_bytes, map->bytes);
			else
				xsdk_log_write("assets: map %04x failed", (unsigned)map->id);
			map->state = ok ? ASSET_READY : ASSET_ABSENT;
		}
	}
	return 0;
}

static void request(bool person, void *slot, bool first)
{
	pthread_mutex_lock(&lock);
	const Request r = { person, slot };
	if (first) {
		memmove(queue + 1, queue, queued * sizeof *queue);
		queue[0] = r;
	} else {
		queue[queued] = r;
	}
	queued++;
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
}

static bool exists(const char *path)
{
	struct stat s;
	return !stat(path, &s);
}

bool assets_open(void)
{
	staging = malloc(STAGING_BYTES);
	if (!staging)
		return false;
	uint32_t found = 0;
	for (uint32_t i = 0; i < GRAPHICS; i++) {
		char path[32];
		snprintf(path, sizeof path, "people/%u.e3p", (unsigned)i);
		modelled[i] = exists(path);
		found += modelled[i];
	}
	static const uint32_t white[16] = { [0 ... 15] = 0xFFFFFFFF };
	if (!NT_SUCCESS(xsdk_texture_create(&textures[0], XSDK_FORMAT_A8R8G8B8, 4, 4, 1, true)))
		return false;
	xsdk_texture_upload(&textures[0], 0, white, 16);
	xsdk_gpu_invalidate(textures[0].address, textures[0].size_bytes);
	for (uint32_t i = 1; i < TEXTURES; i++) {
		char path[32];
		snprintf(path, sizeof path, "tex/t%u.e3t", (unsigned)i);
		FILE *const f = fopen(path, "rb");
		if (!f || !load_texture(f, &textures[i])) {
			xsdk_log_write("assets: %s missing or bad", path);
			textures[i] = textures[0];
		}
		if (f)
			fclose(f);
		xsdk_gpu_invalidate(textures[i].address, textures[i].size_bytes);
	}
	xsdk_log_write("assets: %u people", (unsigned)found);
	HANDLE thread;
	return found && NT_SUCCESS(xsdk_thread_create_on(&thread, STACK_BYTES, loader, NULL, LOADER_HARDWARE_THREAD));
}

const XsdkTexture *assets_texture(uint32_t tex)
{
	return &textures[tex < TEXTURES ? tex : 0];
}

const bool *assets_people(void)
{
	return modelled;
}

bool assets_map_absent(uint32_t id)
{
	return absent[id / 8 & 0x1FFF] >> (id & 7) & 1;
}

Map *assets_map(uint32_t id, uint32_t frame)
{
	if (assets_map_absent(id))
		return NULL;
	Map *empty = NULL;
	for (uint32_t i = 0; i < MAPS; i++) {
		Map *const map = &maps[i];
		if (!map->used) {
			empty = empty ? empty : map;
		} else if (map->id == id) {
			if (map->state == ASSET_ABSENT) {
				absent[id / 8 & 0x1FFF] |= (uint8_t)(1 << (id & 7));
				free_map(map);
				return NULL;
			}
			map->used = frame;
			if (map->state != ASSET_READY)
				return NULL;
			if (!map->seen)
				xsdk_gpu_invalidate(map->address, map->bytes);
			map->seen = true;
			return map;
		}
	}
	if (empty && total_bytes < BUDGET_BYTES + BUDGET_BYTES / 4) {
		empty->id = id;
		empty->used = frame;
		empty->state = ASSET_LOADING;
		request(false, empty, false);
	}
	return NULL;
}

Person *assets_person(uint32_t graphic, uint32_t frame)
{
	if (graphic >= GRAPHICS || !modelled[graphic])
		return NULL;
	Person *empty = NULL;
	for (uint32_t i = 0; i < PEOPLE; i++) {
		Person *const p = &people[i];
		if (!p->used) {
			empty = empty ? empty : p;
		} else if (p->graphic == graphic) {
			if (p->state == ASSET_ABSENT) {
				modelled[graphic] = false;
				free_person(p);
				return NULL;
			}
			p->used = frame;
			if (p->state != ASSET_READY)
				return NULL;
			if (!p->seen) {
				xsdk_gpu_invalidate(p->address, p->bytes);
				for (uint32_t t = 0; t < p->texture_count; t++)
					if (p->textured[t])
						xsdk_gpu_invalidate(p->textures[t].address, p->textures[t].size_bytes);
			}
			p->seen = true;
			return p;
		}
	}
	if (empty) {
		empty->graphic = graphic;
		empty->used = frame;
		empty->state = ASSET_LOADING;
		request(true, empty, true);  // small, and missed more than a far map
	}
	return NULL;
}

void assets_tidy(uint32_t frame)
{
	uint32_t maps_free = 0, people_free = 0;
	for (uint32_t i = 0; i < MAPS; i++)
		maps_free += !maps[i].used;
	for (uint32_t i = 0; i < PEOPLE; i++)
		people_free += !people[i].used;
	if (total_bytes > BUDGET_BYTES || maps_free < 4) {
		Map *oldest = NULL;
		for (uint32_t i = 0; i < MAPS; i++)
			if (maps[i].used && maps[i].state == ASSET_READY && maps[i].used + IDLE_FRAMES < frame
				&& (!oldest || maps[i].used < oldest->used))
				oldest = &maps[i];
		if (oldest) {
			__sync_fetch_and_sub(&total_bytes, oldest->bytes);
			free_map(oldest);
		}
	}
	if (people_free < 8) {
		Person *oldest = NULL;
		for (uint32_t i = 0; i < PEOPLE; i++)
			if (people[i].used && people[i].state == ASSET_READY && people[i].used + IDLE_FRAMES < frame
				&& (!oldest || people[i].used < oldest->used))
				oldest = &people[i];
		if (oldest) {
			__sync_fetch_and_sub(&total_bytes, oldest->bytes);
			free_person(oldest);
		}
	}
}

uint32_t assets_bytes(void)
{
	return total_bytes;
}

float map_height(const Map *map, float x, float z)
{
	// A tile reaches half a tile to each side of its whole number.
	x += 0.5f, z += 0.5f;
	if (!map->relief_count || x < 0 || z < 0)
		return 0.0f;
	const uint32_t tx = (uint32_t)x, tz = (uint32_t)z, rate = map->relief_rate;
	if (tx >= map->width || tz >= map->height)
		return 0.0f;
	const uint32_t tile = tz * map->width + tx;
	for (uint32_t i = 0; i < map->relief_count; i++) {
		if (map->relief_tiles[i] != tile)
			continue;
		const uint8_t *const h = map->relief + i * (rate + 1) * (rate + 1);
		const float u = (x - (float)tx) * (float)rate, v = (z - (float)tz) * (float)rate;
		uint32_t iu = (uint32_t)u, iv = (uint32_t)v;
		iu = iu >= rate ? rate - 1 : iu;
		iv = iv >= rate ? rate - 1 : iv;
		const float fu = u - (float)iu, fv = v - (float)iv;
		const uint8_t *const a = h + iv * (rate + 1) + iu, *const b = a + rate + 1;
		return ((a[0] * (1 - fu) + a[1] * fu) * (1 - fv) + (b[0] * (1 - fu) + b[1] * fu) * fv) * (1.0f / 255.0f);
	}
	return 0.0f;
}
