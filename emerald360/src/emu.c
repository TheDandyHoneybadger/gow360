#include "emu.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mgba/core/blip_buf.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>
#include <mgba/internal/gba/gba.h>
#include <mgba/internal/gba/io.h>
#include <mgba-util/vfs.h>

#include "emerald.h"
#include "xsdk/audio.h"
#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"

enum {
	// Two to a core: the drawing has 0, so the emulator takes the next core for itself.
	EMU_HARDWARE_THREAD = 2,
	AUDIO_HARDWARE_THREAD = 5,
	SAVE_HARDWARE_THREAD = 3,
	STACK_BYTES = 256 * 1024,
	RING_FRAMES = 8192,  // stereo samples, a power of two
	// The sound kept ready: three GBA frames, about 50 ms.
	AHEAD_FRAMES = 2400,
	SAVE_BYTES_MOST = 0x20000 + 64,
};

typedef struct {
	struct mCore *core;
	bool emerald;
	const bool *modelled;
	color_t video[GBA_HEIGHT * GBA_WIDTH];
	GbaMemory memory;

	pthread_mutex_t lock;  // scenes' places and the keys
	Scene *front, *ready, *back;
	bool fresh, any;
	uint32_t keys;
	bool fast, classic;
	uint32_t frames;
	uint64_t busy_us;

	// One writer, the emulator, and one reader, the sound.
	int16_t ring[RING_FRAMES][2];
	volatile uint32_t written, read;

	struct VFile *save_file;
	char save_path[256];
	uint8_t *save_copy;
	uint32_t save_bytes;
	bool save_waiting, save_writing;
	pthread_mutex_t save_lock;
} Emu;

static Emu emu;

static void quiet_log(struct mLogger *logger, int category, enum mLogLevel level, const char *format, va_list args)
{
	(void)logger;
	if (!(level & (mLOG_FATAL | mLOG_ERROR)))
		return;
	char line[256];
	vsnprintf(line, sizeof line, format, args);
	xsdk_log_write("mgba %s: %s", mLogCategoryName(category), line);
}

static struct mLogger logger = { .log = quiet_log };

static uint64_t now_us(void)
{
	return __builtin_ppc_get_timebase() * 8 / 399;  // 49.875 a microsecond
}

// ---- the save ----

// Writes the whole file beside the old one, then puts it in its place, so a power cut leaves one or the other whole.
static void write_save(const uint8_t *data, uint32_t bytes)
{
	char temporary[272], old[272];
	snprintf(temporary, sizeof temporary, "%s.novo", emu.save_path);
	snprintf(old, sizeof old, "%s.antigo", emu.save_path);
	FILE *const f = fopen(temporary, "wb");
	const bool written = f && fwrite(data, 1, bytes, f) == bytes;
	if (!f || fclose(f) || !written) {
		xsdk_log_write("save: writing %s failed", temporary);
		return;
	}
	remove(old);
	rename(emu.save_path, old);
	if (rename(temporary, emu.save_path))
		xsdk_log_write("save: renaming %s failed", temporary);
	else
		xsdk_log_write("save: %u bytes written", (unsigned)bytes);
}

static uint32_t save_thread(void *context)
{
	(void)context;
	uint8_t *const mine = malloc(SAVE_BYTES_MOST);
	for (;;) {
		xsdk_thread_sleep(20);
		pthread_mutex_lock(&emu.save_lock);
		const bool waiting = emu.save_waiting && mine;
		const uint32_t bytes = emu.save_bytes;
		if (waiting) {
			memcpy(mine, emu.save_copy, bytes);
			emu.save_waiting = false;
			emu.save_writing = true;
		}
		pthread_mutex_unlock(&emu.save_lock);
		if (!waiting)
			continue;
		write_save(mine, bytes);
		pthread_mutex_lock(&emu.save_lock);
		emu.save_writing = false;
		pthread_mutex_unlock(&emu.save_lock);
	}
	return 0;
}

void emu_flush(void)
{
	if (!emu.core)
		return;
	// The emulator hands a save over once the game has stopped writing it, a quarter of a second at most.
	xsdk_thread_sleep(400);
	for (uint32_t i = 0; i < 250; i++) {
		pthread_mutex_lock(&emu.save_lock);
		const bool busy = emu.save_waiting || emu.save_writing;
		pthread_mutex_unlock(&emu.save_lock);
		if (!busy)
			return;
		xsdk_thread_sleep(20);
	}
}

// mGBA syncs its save file some frames after the last write to the cartridge's flash; that's when it's whole.
static void watch_save(void)
{
	static bool was_dirty;
	const struct GBA *const gba = emu.core->board;
	const bool dirty = gba->memory.savedata.dirty != 0;
	if (was_dirty && !dirty) {
		struct VFile *const vf = emu.save_file;
		ssize_t bytes = vf->size(vf);
		bytes = bytes > SAVE_BYTES_MOST ? SAVE_BYTES_MOST : bytes;
		pthread_mutex_lock(&emu.save_lock);
		vf->seek(vf, 0, SEEK_SET);
		bytes = vf->read(vf, emu.save_copy, (size_t)bytes);
		if (bytes > 0) {
			emu.save_bytes = (uint32_t)bytes;
			emu.save_waiting = true;
		}
		pthread_mutex_unlock(&emu.save_lock);
	}
	was_dirty = dirty;
}

// ---- the sound ----

static uint32_t audio_thread(void *context)
{
	(void)context;
	if (!NT_SUCCESS(xsdk_audio_open(0))) {
		xsdk_log_write("audio: xsdk_audio_open failed");
		return 1;
	}
	float last[2] = { 0, 0 };
	for (;;) {
		float *frame;
		const NTSTATUS status = xsdk_audio_next_frame(1000, &frame);
		if (status == STATUS_IO_TIMEOUT)
			continue;
		if (!NT_SUCCESS(status))
			return 1;
		const uint32_t read = emu.read, have = emu.written - read;
		__sync_synchronize();
		const uint32_t n = have < XSDK_AUDIO_FRAME_SAMPLES ? have : XSDK_AUDIO_FRAME_SAMPLES;
		for (uint32_t i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
			for (uint32_t c = 0; c < 2; c++) {
				// Short of sound, what was playing dies away instead of clicking.
				last[c] = i < n ? (float)emu.ring[(read + i) % RING_FRAMES][c] * (1.0f / 32768.0f) : last[c] * 0.98f;
				frame[c * XSDK_AUDIO_FRAME_SAMPLES + i] = last[c];
			}
		}
		memset(frame + 2 * XSDK_AUDIO_FRAME_SAMPLES, 0, 4 * XSDK_AUDIO_FRAME_SAMPLES * sizeof *frame);
		__sync_synchronize();
		emu.read = read + n;
		xsdk_audio_queue_frame();
	}
}

static void take_sound(bool drop)
{
	blip_t *const left = emu.core->getAudioChannel(emu.core, 0), *const right = emu.core->getAudioChannel(emu.core, 1);
	int16_t samples[2048][2];
	for (;;) {
		int n = blip_samples_avail(left);
		if (n <= 0)
			return;
		n = n > 2048 ? 2048 : n;
		blip_read_samples(left, &samples[0][0], n, 1);
		blip_read_samples(right, &samples[0][1], n, 1);
		const uint32_t written = emu.written;
		if (drop || written - emu.read + (uint32_t)n > RING_FRAMES)
			continue;
		for (int i = 0; i < n; i++) {
			emu.ring[(written + (uint32_t)i) % RING_FRAMES][0] = samples[i][0];
			emu.ring[(written + (uint32_t)i) % RING_FRAMES][1] = samples[i][1];
		}
		__sync_synchronize();
		emu.written = written + (uint32_t)n;
	}
}

// ---- the emulator ----

static void show_layers(bool on)
{
	static int shown = 1;
	if (shown == on)
		return;
	shown = on;
	const struct mCoreChannelInfo *layers;
	const size_t n = emu.core->listVideoLayers(emu.core, &layers);
	for (size_t i = 0; i < n; i++)
		emu.core->enableVideoLayer(emu.core, layers[i].id, on);
}

static uint32_t emu_thread(void *context)
{
	(void)context;
	struct mCore *const core = emu.core;
	const struct GBA *const gba = core->board;
	bool was_field = false;
	for (uint32_t frame = 1;; frame++) {
		pthread_mutex_lock(&emu.lock);
		const uint32_t keys = emu.keys;
		const bool fast = emu.fast, classic = emu.classic;
		pthread_mutex_unlock(&emu.lock);
		while (!fast && emu.written - emu.read > AHEAD_FRAMES)
			xsdk_thread_sleep(1);

		const uint64_t began = now_us();
		core->setKeys(core, keys);
		// The 3D world needs none of the GBA's drawing, which is a good part of its work.
		show_layers(!was_field || classic);
		core->runFrame(core);
		take_sound(fast);
		watch_save();

		GbaMemory *const m = &emu.memory;
		m->display_control = gba->memory.io[REG_DISPCNT >> 1];
		m->bg0_control = gba->memory.io[REG_BG0CNT >> 1];
		m->bg0_x = gba->memory.io[REG_BG0HOFS >> 1];
		m->bg0_y = gba->memory.io[REG_BG0VOFS >> 1];
		Scene *const scene = emu.back;
		scene->number = frame;
		const bool field = emu.emerald && emerald_in_field(m);
		scene->field = field && !classic;
		if (scene->field) {
			emerald_read(m, emu.modelled, scene);
		} else {
			for (uint32_t i = 0; i < GBA_WIDTH * GBA_HEIGHT; i++) {
				const uint32_t c = emu.video[i];  // 0x00BBGGRR
				scene->screen[i] = 0xFF000000 | (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);
			}
			scene->screen_empty = false;
		}
		// The first frame after the field was drawn without layers: keep the last one up a frame longer.
		const bool blank = was_field && !scene->field;
		was_field = scene->field;

		pthread_mutex_lock(&emu.lock);
		if (!blank) {
			Scene *const swap = emu.ready;
			emu.ready = emu.back;
			emu.back = swap;
			emu.fresh = emu.any = true;
		}
		emu.frames++;
		emu.busy_us += now_us() - began;
		pthread_mutex_unlock(&emu.lock);
	}
	return 0;
}

static struct VFile *load_save(const char *path)
{
	FILE *const f = fopen(path, "rb");
	if (!f)
		return VFileMemChunk(NULL, 0);
	static uint8_t data[SAVE_BYTES_MOST];
	const size_t n = fread(data, 1, sizeof data, f);
	fclose(f);
	xsdk_log_write("save: %s, %u bytes", path, (unsigned)n);
	return VFileMemChunk(data, n);
}

bool emu_start(const char *rom_path, const char *save_path, const bool modelled[GRAPHICS])
{
	mLogSetDefaultLogger(&logger);
	emu.modelled = modelled;
	struct VFile *rom = NULL;
	FILE *const f = fopen(rom_path, "rb");
	if (f) {
		fseek(f, 0, SEEK_END);
		const long bytes = ftell(f);
		rewind(f);
		void *const data = bytes > 0 && bytes <= 0x2000000 ? malloc((size_t)bytes) : NULL;
		if (data && fread(data, 1, (size_t)bytes, f) == (size_t)bytes)
			rom = VFileFromMemory(data, (size_t)bytes);
		fclose(f);
	}
	if (!rom) {
		xsdk_log_write("emu: can't read %s", rom_path);
		return false;
	}
	struct mCore *const core = mCoreFindVF(rom);
	if (!core || !core->init(core)) {
		xsdk_log_write("emu: %s isn't a GBA cartridge", rom_path);
		return false;
	}
	mCoreInitConfig(core, NULL);
	struct mCoreOptions options = { .useBios = false, .volume = 0x100, .rewindEnable = false };
	mCoreConfigLoadDefaults(&core->config, &options);
	mCoreLoadConfig(core);
	core->setVideoBuffer(core, emu.video, GBA_WIDTH);
	core->setAudioBufferSize(core, 1024);
	if (!core->loadROM(core, rom)) {
		xsdk_log_write("emu: mGBA refused %s", rom_path);
		return false;
	}
	char title[17] = "", code[9] = "";
	core->getGameTitle(core, title);
	core->getGameCode(core, code);
	xsdk_log_write("emu: %s, %s", title, code);
	emu.emerald = !strcmp(code, "AGB-BPEE");
	snprintf(emu.save_path, sizeof emu.save_path, "%s", save_path);
	emu.save_file = load_save(save_path);
	core->loadSave(core, emu.save_file);
	core->reset(core);
	const double clock = core->frequency(core);
	blip_set_rates(core->getAudioChannel(core, 0), clock, XSDK_AUDIO_RATE_HZ);
	blip_set_rates(core->getAudioChannel(core, 1), clock, XSDK_AUDIO_RATE_HZ);
	size_t bytes;
	emu.memory.ewram = core->getMemoryBlock(core, REGION_WORKING_RAM, &bytes);
	emu.memory.iwram = core->getMemoryBlock(core, REGION_WORKING_IRAM, &bytes);
	emu.memory.palette = core->getMemoryBlock(core, REGION_PALETTE_RAM, &bytes);
	emu.memory.vram = core->getMemoryBlock(core, REGION_VRAM, &bytes);
	emu.front = calloc(1, sizeof(Scene));
	emu.ready = calloc(1, sizeof(Scene));
	emu.back = calloc(1, sizeof(Scene));
	emu.save_copy = malloc(SAVE_BYTES_MOST);
	if (!emu.memory.ewram || !emu.memory.iwram || !emu.memory.palette || !emu.memory.vram || !emu.front || !emu.ready
		|| !emu.back || !emu.save_copy) {
		xsdk_log_write("emu: out of memory");
		return false;
	}
	pthread_mutex_init(&emu.lock, NULL);
	pthread_mutex_init(&emu.save_lock, NULL);
	emu.core = core;
	HANDLE thread;
	if (!NT_SUCCESS(xsdk_thread_create_on(&thread, STACK_BYTES, save_thread, NULL, SAVE_HARDWARE_THREAD))
		|| !NT_SUCCESS(xsdk_thread_create_on(&thread, STACK_BYTES, audio_thread, NULL, AUDIO_HARDWARE_THREAD))
		|| !NT_SUCCESS(xsdk_thread_create_on(&thread, STACK_BYTES, emu_thread, NULL, EMU_HARDWARE_THREAD))) {
		xsdk_log_write("emu: can't start a thread");
		return false;
	}
	return true;
}

bool emu_is_emerald(void)
{
	return emu.emerald;
}

void emu_keys(uint32_t keys, bool fast)
{
	pthread_mutex_lock(&emu.lock);
	emu.keys = keys;
	emu.fast = fast;
	pthread_mutex_unlock(&emu.lock);
}

void emu_classic(bool on)
{
	pthread_mutex_lock(&emu.lock);
	emu.classic = on;
	pthread_mutex_unlock(&emu.lock);
}

const Scene *emu_scene(void)
{
	pthread_mutex_lock(&emu.lock);
	if (emu.fresh) {
		Scene *const swap = emu.front;
		emu.front = emu.ready;
		emu.ready = swap;
		emu.fresh = false;
	}
	const Scene *const scene = emu.any ? emu.front : NULL;
	pthread_mutex_unlock(&emu.lock);
	return scene;
}

void emu_speed(uint32_t *frames, uint32_t *average_us)
{
	pthread_mutex_lock(&emu.lock);
	*frames = emu.frames;
	*average_us = emu.frames ? (uint32_t)(emu.busy_us / emu.frames) : 0;
	emu.frames = 0;
	emu.busy_us = 0;
	pthread_mutex_unlock(&emu.lock);
}
