#ifndef E360_EMERALD_H
#define E360_EMERALD_H

#include "scene.h"

// The console's view of the GBA's memory: byte pointers, little-endian as the GBA has it.
typedef struct {
	const uint8_t *ewram;    // 0x02000000, 256 KB
	const uint8_t *iwram;    // 0x03000000, 32 KB
	const uint8_t *palette;  // 0x05000000, 1 KB
	const uint8_t *vram;     // 0x06000000, 96 KB
	uint16_t bg0_control, bg0_x, bg0_y, display_control;
} GbaMemory;

// Whether the cartridge is walking about on a map.
bool emerald_in_field(const GbaMemory *m);
// Fills all of scene but number, field and, outside the field, screen. modelled says which graphics have a 3D model.
void emerald_read(const GbaMemory *m, const bool modelled[GRAPHICS], Scene *scene);

#endif
