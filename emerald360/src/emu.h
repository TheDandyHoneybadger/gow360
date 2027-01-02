#ifndef E360_EMU_H
#define E360_EMU_H

#include "scene.h"

// The cartridge, run by mGBA on a thread of its own at the speed of the sound, so slow drawing never slows the game.

// Loads the ROM and its save, and starts the threads; false, with the reason in the log, if it can't.
// modelled must outlast them: which graphics have a 3D model.
bool emu_start(const char *rom_path, const char *save_path, const bool modelled[GRAPHICS]);
// Whether the cartridge is one emerald.c can read, so its field can be 3D; any other shows its own picture only.
bool emu_is_emerald(void);
// The GBA keys held, and whether to run as fast as it goes.
void emu_keys(uint32_t keys, bool fast);
// Shows the GBA's own picture on the field too.
void emu_classic(bool on);
// The newest frame; the same one again if there's no newer. NULL before the first. Stays valid until the next call.
const Scene *emu_scene(void);
// Writes a save that's waiting, and returns once it's written.
void emu_flush(void);
// Frames the GBA has run and what one took on average, in microseconds, since the last call.
void emu_speed(uint32_t *frames, uint32_t *average_us);

enum {
	KEY_A = 1 << 0,
	KEY_B = 1 << 1,
	KEY_SELECT = 1 << 2,
	KEY_START = 1 << 3,
	KEY_RIGHT = 1 << 4,
	KEY_LEFT = 1 << 5,
	KEY_UP = 1 << 6,
	KEY_DOWN = 1 << 7,
	KEY_R = 1 << 8,
	KEY_L = 1 << 9,
};

#endif
