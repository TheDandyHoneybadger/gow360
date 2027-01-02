#ifndef E360_VIEWER_H
#define E360_VIEWER_H

#include "scene.h"

// Without a cartridge: a walk about the 3D maps with the stick, to see that they and the console get along.
// buttons are XInput's, pressed those that just went down; the stick from -1 to 1.
// Starts at the first place, or another of them.
void viewer_start(uint32_t place);
const Scene *viewer_scene(const bool modelled[GRAPHICS], float stick_x, float stick_y, uint32_t pressed);

#endif
