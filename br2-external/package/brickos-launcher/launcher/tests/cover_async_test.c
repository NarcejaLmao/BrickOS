/* Cover loading must not block the draw path: load_cover() returns at once, the worker decodes, cover_poll() collects. */
#define main brickos_main
#include "../src/brickos-ui.c"
#undef main
#include <sys/stat.h>

static int fails;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", m); fails++; } } while (0)

static void write_ppm(const char *path, int w, int h)
{
	FILE *f = fopen(path, "wb");
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (int i = 0; i < w * h; i++) { unsigned char px[3] = { 200, 30, 30 }; fwrite(px, 1, 3, f); }
	fclose(f);
}

int main(void)
{
	char rom[PATH_MAX], art[PATH_MAX];
	Game g = { 0 };
	snprintf(rom, sizeof(rom), ROMS_TOP "/gb/a.gb");
	snprintf(art, sizeof(art), ART_DIR "/gb/a.gb.png");
	if (system("mkdir -p " ART_DIR "/gb")) return 1;
	write_ppm(art, 400, 300);
	g.path = rom; g.stem = "a"; g.title = "A"; g.sys = 0;
	if (ui_init()) return 1;
	CHECK(cover_async == 1, "async is the default");
	load_cover(&g);
	CHECK(!cover_tex && cover_loading, "first call returns at once with the cover still loading");
	for (int i = 0; i < 400 && cover_loading; i++) { mock_ticks += 20; usleep(5000); load_cover(&g); }
	CHECK(!cover_loading && cover_tex, "the worker's cover arrived as a texture");
	CHECK(cover_w == 80 || cover_h == 80, "scaled into the 80x80 slot");
	/* moving on before the decode finishes must drop the stale result */
	Game g2 = g; char rom2[PATH_MAX]; snprintf(rom2, sizeof(rom2), ROMS_TOP "/gb/none.gb"); g2.path = rom2; g2.stem = "none";
	load_cover(&g2);
	CHECK(!cover_tex && !cover_loading, "a game with no artwork shows its card straight away");
	load_cover(&g);
	load_cover(&g2);
	for (int i = 0; i < 100; i++) { mock_ticks += 20; usleep(5000); load_cover(&g2); }
	CHECK(!cover_tex && !cover_loading, "a result for the game the cursor left is dropped");
	fprintf(stderr, "cover async: %s\n", fails ? "FAILED" : "ok");
	return fails;
}
