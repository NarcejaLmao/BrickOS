/* Runs the real main() loop (SDL stand-in, no gamepad): queued button presses open a system, start a game, and the loop
 * must write the launch file, fade out and return 0 by itself. */
#define main brickos_main
#include "../src/brickos-ui.c"
#undef main

int main(void)
{
	char got[PATH_MAX * 2] = "";
	int rc;
	setenv("BRICKOS_UI_VIDEO", "sdl", 1);
	if (system("rm -rf " ROMS_ROOT " " LAUNCH_DIR "; mkdir -p " ROMS_TOP "/gb && echo x > '" ROMS_TOP "/gb/Tetris (World).gb'")) return 1;
	actq_push(A_OK);           /* main menu: Games */
	actq_push(A_RIGHT);        /* All Games -> Game Boy */
	actq_push(A_OK);           /* open its list */
	actq_push(A_OK);           /* play the only game */
	rc = brickos_main();
	read_file(LAUNCH_FILE, got, sizeof(got));
	if (rc || strcmp(got, "gb\n" ROMS_TOP "/gb/Tetris (World).gb\n\n")) { fprintf(stderr, "FAIL: main loop (rc=%d, launch file '%s')\n", rc, got); return 1; }
	fprintf(stderr, "main loop: ok\n");
	return 0;
}
