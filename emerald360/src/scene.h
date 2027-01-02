#ifndef E360_SCENE_H
#define E360_SCENE_H

#include <stdbool.h>
#include <stdint.h>

// What the cartridge's world looks like at one GBA frame, read by emerald.c and drawn by render.c.

enum {
	GBA_WIDTH = 240,
	GBA_HEIGHT = 160,
	ACTORS = 16,     // the cartridge keeps this many people and objects near the hero
	BILLBOARDS = 8,  // those with no 3D model, shown as their sprite
	BILLBOARD_SIZE = 64,
	GRAPHICS = 256,
	NO_BILLBOARD = 0xFF,
};

typedef struct {
	uint8_t slot;       // the cartridge's own, the same from frame to frame
	uint8_t graphic;
	uint8_t facing;     // 1 south, 2 north, 3 west, 4 east
	uint8_t billboard;  // an index into billboards, or NO_BILLBOARD
	bool hero;
	float x, z;         // tiles, in the current map: a whole number is a tile's middle, as in the 3D maps
	float lift;         // tiles off the ground: a jump
} Actor;

typedef struct {
	uint8_t width, height;  // pixels
	uint32_t pixels[BILLBOARD_SIZE * BILLBOARD_SIZE];  // 0xAARRGGBB, width to a row
} Billboard;

typedef struct {
	uint32_t number;  // the GBA's frame
	bool field;       // walking about, so the 3D world shows; else screen is the whole picture
	uint16_t map;     // group | number << 8
	uint32_t actor_count;
	Actor actors[ACTORS];
	uint32_t billboard_count;
	// What a fade has done to the colours: times tint, plus add.
	float tint[3], add[3];
	// The GBA's picture, or in the field its text layer alone, with alpha. 0xAARRGGBB.
	uint32_t screen[GBA_HEIGHT * GBA_WIDTH];
	bool screen_empty;
	Billboard billboards[BILLBOARDS];
} Scene;

#endif
