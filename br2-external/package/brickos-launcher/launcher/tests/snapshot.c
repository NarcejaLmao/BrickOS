/* Renders every launcher screen to PPM using the SDL stand-in in mock/, and checks scanning, navigation and the launch handoff.
 *   ./run.sh <outdir>
 * The launcher source is #included so the harness can poke its state directly. */
#define main brickos_main
#include "../src/brickos-ui.c"
#undef main
#include <sys/stat.h>

static const char *OUT;
static int fails;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", m); fails++; } } while (0)

static void settle(int frames)
{
	for (int i = 0; i < frames; i++) {
		mock_ticks += 50;
		SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
		SDL_RenderClear(ren);
		draw_frame(0.05f, mock_ticks / 1000.f, mock_ticks, 0.f);
	}
}

static void snap(const char *name, int frames)
{
	char p[512];
	settle(frames);
	snprintf(p, sizeof(p), "%s/%s.ppm", OUT, name);
	mock_dump(p);
}

static void touch(const char *path, const char *data)
{
	FILE *f = fopen(path, "w");
	if (f) { fputs(data, f); fclose(f); }
}

static void make_cover_at(const char *p)
{
	FILE *f = fopen(p, "wb");
	fprintf(f, "P6\n160 144\n255\n");              /* test pattern, not a real PNG (the mock reads PPM) */
	for (int y = 0; y < 144; y++)
		for (int x = 0; x < 160; x++) {
			unsigned char c[3] = { (unsigned char)(x * 255 / 160), (unsigned char)(y * 255 / 144), (unsigned char)(((x / 16 + y / 16) & 1) * 200) };
			fwrite(c, 1, 3, f);
		}
	fclose(f);
}

/* move the cursor on the home screen exactly like the main loop would, and let the block settle */
static void home_to(int i)
{
	scr = S_HOME; hsel = i; hpos = (float)i; sel_since = mock_ticks;
}

int main(int argc, char **argv)
{
	cover_async = 0;   /* tests draw one frame per screen: decode covers inline instead of on the worker thread */
	static const char *names[] = {
		"Sonic Pocket Adventure (World).ngc", "Pac-Man (World).ngc", "Metal Slug 1st Mission (USA, Europe).ngc",
		"Card Fighters' Clash - SNK Version (USA).ngc",
		"SNK vs. Capcom - Card Fighters' Clash 2 Expand Edition (USA).ngc",
		"Pok\xC3\xA9mon Puzzle.ngp", "King of Fighters R-2 (World).ngc", "Dark Arms - Beast Buster 1999.ngp",
		"Faselei!.ngc", "Puyo Pop.ngc", "Neo Turf Masters.ngp", "Samurai Shodown! 2.ngc",
		"Fatal Fury - First Contact.ngc", "Bust-A-Move Pocket.ngc", "Melon-chan no Seichou Nikki.ngc",
		"Tetris (World).gb", "Super Mario Land (World).gb", "Pokemon - Crystal Version (USA).gbc",
	};
	char cmd[PATH_MAX + 64], p[PATH_MAX];
	if (argc < 2) { fprintf(stderr, "usage: snapshot <outdir>\n"); return 1; }
	OUT = argv[1];
	mkdir(OUT, 0755);
	snprintf(cmd, sizeof(cmd), "rm -rf " ROMS_ROOT "; mkdir -p " ROMS_ROOT "/roms/ngp " ROMS_ROOT "/roms/ngpc " ROMS_ROOT "/roms/gb " ROMS_ROOT "/roms/gbc "
	         ROMS_ROOT "/roms/gba " ROMS_ROOT "/roms/md " ROMS_ROOT "/roms/atari2600 " ROMS_ROOT "/roms/snes/deep/er " ROMS_ROOT "/brickos/covers " ROMS_ROOT "/artwork/gb");
	if (system(cmd)) return 1;
	for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
		snprintf(p, sizeof(p), ROMS_ROOT "/roms/%s/%s", strstr(names[i], ".ngp") ? "ngp" : strstr(names[i], ".gbc") ? "gbc" : strstr(names[i], ".gb") ? "gb" : "ngpc", names[i]);
		touch(p, "x");
	}
	touch(ROMS_ROOT "/roms/gba/Advance Wars.gba", "x");
	touch(ROMS_ROOT "/roms/md/Sonic The Hedgehog (World).md", "x");         /* long system name: shrinks / shows its tag in the header */
	touch(ROMS_ROOT "/roms/atari2600/Pitfall!.a26", "x");                   /* five-letter tag: A2600 */
	touch(ROMS_ROOT "/roms/snes/deep/er/Super Metroid (USA).sfc", "x");   /* nested folders are searched */
	touch(ROMS_ROOT "/roms/snes/readme.txt", "x");                        /* not a ROM: never listed */
	touch(ROMS_ROOT "/roms/loose.zip", "x");                              /* no folder, no unique extension: not listed */
	touch(ROMS_ROOT "/roms/ngpc/.hidden.ngc", "x");                       /* dotfiles are skipped */
	make_cover_at(ROMS_ROOT "/brickos/covers/Sonic Pocket Adventure (World).png");
	make_cover_at(ROMS_ROOT "/artwork/gb/Super Mario Land (World).gb.png");   /* mirrors roms/gb/Super Mario Land (World).gb, extension kept */

	if (ui_init()) return 1;
	batt_pct = 76; batt_chg = 0; batt_next = 0xffffffffu;

	/* ---- scanning: 18 named files + Advance Wars, Sonic, Pitfall! and the nested Super Metroid; readme.txt, loose.zip and the dotfile are left out */
	CHECK(ngames == 22, "22 games found");
	CHECK(ntiles == 9, "All Games + ngpc, ngp, gbc, gb, gba, md, snes, atari2600");
	CHECK(tiles[0].sys == -1 && tiles[0].count == ngames, "All Games comes first and counts everything");
	for (int i = 1; i < ntiles; i++) CHECK(tiles[i].count > 0, "systems with no games get no block");
	CHECK(!strcmp(tile_tag(&tiles[1]), "NGPC") && tiles[1].count == 12, "NGPC block holds its 12 games");
	{
		int sn = -1;
		for (int i = 0; i < ngames; i++) if (strstr(games[i].path, "Super Metroid")) sn = i;
		CHECK(sn >= 0 && !strcmp(systems[games[sn].sys].dir, "snes") && !strcmp(games[sn].title, "Super Metroid"), "nested folder game: system from its folder, title cleaned");
		for (int i = 1; i < ngames; i++) CHECK(strcasecmp(games[i - 1].title, games[i].title) <= 0, "games are sorted by title");
	}

	/* ---- main menu: each of the eight blocks lit in turn */
	scr = S_MENU;
	for (int i = 0; i < NMENU; i++) {
		char n[32];
		msel = i; sel_since = mock_ticks; settle(14);
		snprintf(n, sizeof(n), "menu%d", i);
		snap(n, 6);
	}
	msel = 7; handle_action(A_RIGHT); CHECK(msel == 0, "Right from Shutdown wraps to Games");
	handle_action(A_LEFT);  CHECK(msel == 7, "Left from Games wraps to Shutdown");
	msel = 1; handle_action(A_DOWN); CHECK(msel == 5, "Down moves one row");
	handle_action(A_UP);    CHECK(msel == 1, "Up moves back");
	msel = 5; handle_action(A_OK); CHECK(scr == S_STUB, "an entry with nothing behind it opens the coming-soon page");
	snap("stub_configuration", 12);
	handle_action(A_BACK);  CHECK(scr == S_MENU && msel == 5, "B on that page returns to the menu");
	msel = 0; handle_action(A_OK); CHECK(scr == S_HOME, "Games opens the systems row");
	handle_action(A_BACK);  CHECK(scr == S_MENU && msel == 0, "B on the systems row returns to the menu");

	/* ---- home screen: every block lit in turn, then mid-"hit" with the coin in the air */
	for (int i = 0; i < ntiles; i++) {
		char n[32];
		home_to(i); settle(12);
		snprintf(n, sizeof(n), "home%d", i);
		snap(n, 10);
	}
	home_to(2); snap("home_bump", 3);                      /* 150 ms after the cursor landed: block up, coin rising */
	home_to(4); snap("home_bump_late", 8);                 /* 400 ms: coin near the top, fading */
	scr = S_HOME; hsel = 3; hpos = 2.4f; sel_since = mock_ticks - 1000; snap("home_sliding", 1);   /* mid-slide between two blocks */

	/* ---- list screens */
	home_to(0); handle_action(A_OK);
	CHECK(scr == S_LIST && nlst == ngames, "A on All Games opens the full list");
	snap("list_all", 12);
	lsel = 3; sel_since = mock_ticks; snap("list_long_marquee_start", 3);
	lsel = 4; sel_since = mock_ticks - 3000; snap("list_long_marquee_mid", 1);
	lsel = 8; lscroll = 0; sel_since = mock_ticks; snap("list_scrolled", 20);
	lsel = nlst - 1; snap("list_end", 25);
	go_home();
	CHECK(scr == S_HOME && hsel == 0, "B returns to the home screen");
	for (int i = 1; i < ntiles; i++) {
		char n[32];
		home_to(i); handle_action(A_OK);
		snprintf(n, sizeof(n), "list_%s", systems[tiles[i].sys].dir);
		CHECK(nlst == tiles[i].count, "a system's list holds exactly its games");
		snap(n, 14);
		go_home();
	}

	/* ---- navigation */
	home_to(0);
	handle_action(A_LEFT);  CHECK(hsel == ntiles - 1, "Left from the first block wraps to the last");
	handle_action(A_RIGHT); CHECK(hsel == 0, "Right from the last block wraps to the first");
	handle_action(A_OK);
	handle_action(A_UP);    CHECK(lsel == nlst - 1, "Up from the first game wraps to the last");
	handle_action(A_DOWN);  CHECK(lsel == 0, "Down from the last game wraps to the first");
	handle_action(A_RIGHT); CHECK(lsel == LIST_VIS - 1, "Right pages down");
	handle_action(A_LEFT);  CHECK(lsel == 0, "Left pages up");

	/* ---- launching: the three-line handoff, and the launcher asks to quit */
	remove(LAUNCH_FILE);
	lsel = 5;
	{
		const Game *g = &games[lst[lsel]];
		char want[PATH_MAX * 2], got[PATH_MAX * 2] = "";
		CHECK(handle_action(A_OK) == 1, "A on a game starts it and asks the loop to quit");
		snprintf(want, sizeof(want), "%s\n%s\n\n", systems[g->sys].dir, g->path);
		read_file(LAUNCH_FILE, got, sizeof(got));
		CHECK(!strcmp(got, want), "launch file is: system dir, ROM path, empty core line");
	}

	/* ---- no games at all */
	if (system("rm -rf " ROMS_TOP "/*")) return 1;
	free_games(); scan_roms(); scr = S_HOME; hsel = 0;
	CHECK(ngames == 0 && ntiles == 1, "an empty card leaves only All Games");
	CHECK(handle_action(A_OK) == 0 && scr == S_HOME, "A does nothing when there is nothing to open");
	sel_since = mock_ticks; snap("home_empty", 12);

	fprintf(stderr, "snapshot: %s\n", fails ? "FAILED" : "ok");
	return fails != 0;
}
