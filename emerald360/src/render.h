#ifndef E360_RENDER_H
#define E360_RENDER_H

#include "scene.h"

typedef struct {
	uint32_t samples;  // 1 or 2 a pixel
	bool shadows;
} RenderOptions;

typedef struct {
	uint32_t draws, triangles, shadow_triangles;
	uint32_t gpu_us;      // the last frame the GPU finished
	uint32_t prepare_us;  // the CPU's part of this one
} RenderStats;

// Opens the display and makes what every frame needs; the GPU open.
bool render_open(const RenderOptions *options);
// Draws scene and queues it to show. text, if any, goes over it. False once the display is lost.
bool render_frame(const Scene *scene, const char *text);
// Whether the map the scene is on has no 3D form, so the GBA's picture has to show.
bool render_wants_classic(void);
const RenderStats *render_stats(void);
void render_close(void);

#endif
