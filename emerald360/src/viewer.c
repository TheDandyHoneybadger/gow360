#include "viewer.h"

#include <math.h>
#include <string.h>

#include "assets.h"
#include "xsdk/kernel.h"

// Places worth a look: Littleroot, Route 101, Oldale, Petalburg, Rustboro, Slateport, Mauville, Fortree, a
// house, and a roof to stand behind.
static const struct {
	uint16_t map;
	float x, z;
} places[] = { { 0x0900, 10.0f, 10.0f }, { 0x1000, 10.0f, 10.0f }, { 0x0A00, 10.0f, 10.0f }, { 0x0000, 15.0f, 15.0f },
	{ 0x0300, 20.0f, 30.0f }, { 0x0100, 20.0f, 30.0f }, { 0x0200, 20.0f, 10.0f }, { 0x0400, 20.0f, 10.0f },
	{ 0x0001, 5.0f, 5.0f }, { 0x0900, 5.0f, 11.0f } };

static uint32_t place;

void viewer_start(uint32_t at)
{
	place = at % (sizeof places / sizeof *places);
}

const Scene *viewer_scene(const bool modelled[GRAPHICS], float stick_x, float stick_y, uint32_t pressed)
{
	static Scene scene;
	static uint32_t person;
	static float x, z;
	static uint8_t facing = 1;
	if (!scene.number)
		x = places[place].x, z = places[place].z, scene.map = places[place].map;
	if (pressed & INPUT_GAMEPAD_A) {
		place = (place + 1) % (sizeof places / sizeof *places);
		x = places[place].x, z = places[place].z, scene.map = places[place].map;
	}
	if (pressed & INPUT_GAMEPAD_X)
		do
			person = (person + 1) % GRAPHICS;
		while (!modelled[person]);
	x += stick_x * 0.075f;
	z -= stick_y * 0.075f;
	if (fabsf(stick_x) > 0.2f || fabsf(stick_y) > 0.2f)
		facing = fabsf(stick_x) > fabsf(stick_y) ? (stick_x < 0 ? 3 : 4) : stick_y > 0 ? 2 : 1;
	scene.number++;
	// Past the map's edge, on to its neighbour, as the cartridge does.
	const Map *const here = assets_map(scene.map, 1);
	if (here && (x < -0.5f || z < -0.5f || x >= (float)here->width - 0.5f || z >= (float)here->height - 0.5f)) {
		for (uint32_t i = 0; i < here->link_count; i++) {
			const Link *const link = &here->links[i];
			const Map *const map = assets_map(link->id, 1);
			if (map && x >= link->x - 0.5f && z >= link->z - 0.5f && x < link->x - 0.5f + (float)map->width
				&& z < link->z - 0.5f + (float)map->height) {
				x -= link->x, z -= link->z;
				scene.map = (uint16_t)link->id;
				break;
			}
		}
	}
	scene.field = true;
	scene.screen_empty = true;
	for (uint32_t i = 0; i < 3; i++)
		scene.tint[i] = 1, scene.add[i] = 0;
	scene.actor_count = 1;
	scene.actors[0] = (Actor){ .graphic = (uint8_t)person, .facing = facing, .billboard = NO_BILLBOARD, .hero = true, .x = x, .z = z };
	return &scene;
}
