// emerald360: Pokemon Emerald on the Xbox 360 with the field in 3D. The cartridge runs in mGBA (emu.c); emerald.c reads
// where everyone is out of its memory, and render.c draws that world from superdream's art, with the text on top.
// Battles, the bag and every other screen are the GBA's own picture.

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "assets.h"
#include "emu.h"
#include "render.h"
#include "viewer.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"

enum {
	STICK_DEAD_ZONE = 9000,
	TRIGGER_DEAD_ZONE = 60,
	REPORT_FRAMES = 300,
};

// The cartridge beside the title: emerald.gba, or whatever .gba there is.
static bool find_rom(char *path, size_t size)
{
	FILE *const f = fopen("emerald.gba", "rb");
	if (f) {
		fclose(f);
		snprintf(path, size, "emerald.gba");
		return true;
	}
	DIR *const folder = opendir("game:/");
	if (!folder)
		return false;
	bool found = false;
	for (const struct dirent *e; !found && (e = readdir(folder));) {
		const size_t n = strlen(e->d_name);
		if (n > 4 && !strcasecmp(e->d_name + n - 4, ".gba") && n < size)
			found = snprintf(path, size, "%s", e->d_name) > 0;
	}
	closedir(folder);
	return found;
}

// opcoes.txt: a name=value a line.
static void read_options(RenderOptions *options)
{
	FILE *const f = fopen("opcoes.txt", "r");
	if (!f)
		return;
	char line[128];
	while (fgets(line, sizeof line, f)) {
		unsigned value;
		if (sscanf(line, "suavizacao=%u", &value) == 1)
			options->samples = value >= 2 ? 2 : 1;
		else if (sscanf(line, "sombras=%u", &value) == 1)
			options->shadows = value != 0;
		else if (sscanf(line, "lugar=%u", &value) == 1)
			viewer_start(value);
	}
	fclose(f);
}

static uint32_t gba_keys(const INPUT_STATE *input)
{
	static const struct {
		uint16_t button;
		uint16_t key;
	} map[] = { { INPUT_GAMEPAD_A, KEY_A }, { INPUT_GAMEPAD_B, KEY_B }, { INPUT_GAMEPAD_X, KEY_B },
		{ INPUT_GAMEPAD_START, KEY_START }, { INPUT_GAMEPAD_BACK, KEY_SELECT }, { INPUT_GAMEPAD_LEFT_SHOULDER, KEY_L },
		{ INPUT_GAMEPAD_RIGHT_SHOULDER, KEY_R }, { INPUT_GAMEPAD_DPAD_UP, KEY_UP }, { INPUT_GAMEPAD_DPAD_DOWN, KEY_DOWN },
		{ INPUT_GAMEPAD_DPAD_LEFT, KEY_LEFT }, { INPUT_GAMEPAD_DPAD_RIGHT, KEY_RIGHT } };
	uint32_t keys = 0;
	for (uint32_t i = 0; i < sizeof map / sizeof *map; i++)
		if (input->gamepad.buttons & map[i].button)
			keys |= map[i].key;
	const int32_t x = input->gamepad.thumb_lx, y = input->gamepad.thumb_ly;
	const int32_t ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
	// The stick's stronger way only: the cartridge walks four ways.
	if (ax > STICK_DEAD_ZONE && ax >= ay)
		keys |= x < 0 ? KEY_LEFT : KEY_RIGHT;
	else if (ay > STICK_DEAD_ZONE)
		keys |= y < 0 ? KEY_DOWN : KEY_UP;
	return keys;
}

int main(void)
{
	xsdk_log_write("emerald360");
	const NTSTATUS status = xsdk_gpu_open();
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("xsdk_gpu_open: 0x%08X", (unsigned)status);
		return 1;
	}
	RenderOptions options = { .samples = 2, .shadows = true };
	read_options(&options);
	if (!render_open(&options))
		return 1;
	const bool world = assets_open();
	char rom[128];
	const bool found = find_rom(rom, sizeof rom);
	const bool playing = found && emu_start(rom, "emerald.sav", assets_people());
	const char *const problem = playing && !world ? "Faltam os mapas 3D: copie a pasta de saida inteira."
		: playing && emu_is_emerald()             ? NULL
		: playing                                 ? "Este cartucho nao e o Pokemon Emerald americano (BPEE): so a imagem do GBA."
		: found ? "O arquivo .gba nao abriu: confira se e o Pokemon Emerald americano."
		: world ? "Sem o arquivo emerald.gba: passeio pelos mapas 3D. Analogico anda, A muda de lugar, X troca a pessoa."
				: "Faltam os arquivos: rode o emerald360.bat e copie a pasta de saida inteira.";

	bool classic = !world, show_speed = false;
	uint32_t before = 0;
	char text[256] = "", speed[192] = "";
	uint32_t worst_gpu = 0;
	for (uint32_t frame = 1;; frame++) {
		INPUT_STATE input = { 0 };
		if (XamInputGetState(0, 0, &input) != ERROR_SUCCESS)
			memset(&input, 0, sizeof input);
		const uint32_t buttons = input.gamepad.buttons, pressed = buttons & ~before;
		before = buttons;
		const uint32_t leave = INPUT_GAMEPAD_START | INPUT_GAMEPAD_BACK | INPUT_GAMEPAD_LEFT_SHOULDER
			| INPUT_GAMEPAD_RIGHT_SHOULDER;
		if ((buttons & leave) == leave)
			break;
		if (pressed & INPUT_GAMEPAD_LEFT_THUMB)
			show_speed = !show_speed;
		const Scene *scene = NULL;
		if (playing) {
			if (pressed & INPUT_GAMEPAD_Y)
				classic = !classic;
			emu_keys(gba_keys(&input), input.gamepad.right_trigger > TRIGGER_DEAD_ZONE);
			emu_classic(classic || render_wants_classic());
			scene = emu_scene();
		} else if (world) {
			const int32_t x = input.gamepad.thumb_lx, y = input.gamepad.thumb_ly;
			const bool rest = x * x + y * y < STICK_DEAD_ZONE * STICK_DEAD_ZONE;
			scene = viewer_scene(assets_people(), rest ? 0 : x / 32768.0f, rest ? 0 : y / 32768.0f, pressed);
		}
		const RenderStats *const stats = render_stats();
		worst_gpu = stats->gpu_us > worst_gpu ? stats->gpu_us : worst_gpu;
		if (frame == 60 || frame % REPORT_FRAMES == 0) {
			uint32_t frames = 0, average = 0;
			if (playing)
				emu_speed(&frames, &average);
			snprintf(speed, sizeof speed,
				"GPU %u.%u ms (pior %u.%u), CPU %u.%u ms, GBA %u quadros de %u.%u ms, %u desenhos, %uk+%uk triangulos, %u MB",
				(unsigned)stats->gpu_us / 1000, (unsigned)stats->gpu_us / 100 % 10, (unsigned)worst_gpu / 1000,
				(unsigned)worst_gpu / 100 % 10, (unsigned)stats->prepare_us / 1000, (unsigned)stats->prepare_us / 100 % 10,
				(unsigned)frames, (unsigned)average / 1000, (unsigned)average / 100 % 10, (unsigned)stats->draws,
				(unsigned)stats->triangles / 1000, (unsigned)stats->shadow_triangles / 1000,
				(unsigned)(assets_bytes() >> 20));
			xsdk_log_write("%s", speed);
			worst_gpu = 0;
		}
		snprintf(text, sizeof text, "%s%s%s", problem ? problem : "", problem && show_speed ? "\n" : "",
			show_speed ? speed : "");
		if (!render_frame(scene, text))
			break;
	}
	emu_flush();
	render_close();
	xsdk_log_write("emerald360: done");
	return 0;
}
