/*
 * brickos-ui - the BrickOS launcher.
 *
 * Built on the Xenon launcher engine (MIT, (c) 2026 GallaOS): everything is drawn on a fixed 240x240
 * logical canvas by SDL's software renderer and integer-upscaled with nearest-neighbour filtering
 * (3x on a 720x720 panel), so every logical pixel is a crisp block. Font is built in (brickos-pixel.h),
 * gamepad is read straight from evdev, output goes to /dev/fb0 when it can (SDL window otherwise).
 *
 * Screens:
 *   MENU   the main menu: eight blocks (Games, Collection, History, ...). Only Games leads anywhere yet.
 *   HOME   (under Games) a row of blocks, one per system that has games, plus "All Games".
 *   LIST   the games of that system with cover art. A starts a game, B goes back.
 *   STUB   "coming soon" page for the menu entries that have nothing behind them yet.
 *
 * Starting a game writes three lines (system dir, ROM path, core override or empty) to LAUNCH_FILE and
 * exits; whatever supervises the launcher reads that file, runs the game and starts the launcher again.
 */
#define _GNU_SOURCE
#include <SDL.h>
#include <SDL_image.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "brickos-pixel.h"

/* ---------------------------------------------------------------- integration
 * Everything the launcher shares with the rest of the OS. All of it can be overridden with -D at build time. */
#ifndef ROMS_ROOT
#define ROMS_ROOT    "/mnt/ROMS"
#endif
#define ROMS_TOP     ROMS_ROOT "/roms"                  /* <system dir>/<game>, any depth */
#define ART_DIR      ROMS_ROOT "/artwork"               /* artwork/<same path as the ROM>.png|jpg, e.g. artwork/gb/Tetris.gb.png */
#define BRICK_DIR    ROMS_ROOT "/brickos"
#define COVER_DIR    BRICK_DIR "/covers"                /* flat fallback: covers/<ROM name without extension>.png|jpg */
#ifndef LAUNCH_DIR
#define LAUNCH_DIR   "/run/brickos"
#endif
#define LAUNCH_FILE  LAUNCH_DIR "/launch"
#ifndef CORES_CONF
#define CORES_CONF   BRICK_DIR "/config/cores.conf"     /* dir|name|tag|core.so|ext ext ... one system per line */
#endif
#define INPUTMAP_FILE BRICK_DIR "/inputmap"             /* optional "name=evdev code" lines, see input_map_load() */

/* The logical canvas. */
#define LW 240
#define LH 240
#define PL 512

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int read_file(const char *path, char *buf, size_t n)
{
	FILE *f = fopen(path, "r");
	size_t r;
	if (!f) return -1;
	r = fread(buf, 1, n - 1, f);
	buf[r] = 0;
	fclose(f);
	return 0;
}

/* ------------------------------------------------------------------ systems */

/* dir|name|tag|core.so|ext ext ...   One line per system; the first match for a game's folder name or
 * extension decides which system it belongs to. Without a cores.conf the list below is used. */
#define MAXSYS 32
#define CONF_BUF 8192

typedef struct { char dir[32], name[48], tag[12], core[64], ext[96]; } System;
static System systems[MAXSYS];
static int nsys;

static const char *const DEFAULT_CORES =
	"ngpc|Neo Geo Pocket Color|NGPC|mednafen_ngp_libretro.so|.ngc .ngpc .npc .zip\n"
	"ngp|Neo Geo Pocket|NGP|mednafen_ngp_libretro.so|.ngp .zip\n"
	"gbc|Game Boy Color|GBC|gambatte_libretro.so|.gbc .zip\n"
	"gb|Game Boy|GB|gambatte_libretro.so|.gb .zip\n"
	"gba|Game Boy Advance|GBA|mgba_libretro.so|.gba .zip\n"
	"md|Mega Drive / Genesis|MD|genesis_plus_gx_libretro.so|.md .gen .smd .bin .zip\n"
	"sms|Master System|SMS|genesis_plus_gx_libretro.so|.sms .zip\n"
	"gg|Game Gear|GG|genesis_plus_gx_libretro.so|.gg .zip\n"
	"sg|SG-1000|SG|genesis_plus_gx_libretro.so|.sg .zip\n"
	"segacd|Sega CD|SCD|genesis_plus_gx_libretro.so|.cue .chd .iso .zip\n"
	"wsc|WonderSwan Color|WSC|mednafen_wswan_libretro.so|.wsc .zip\n"
	"ws|WonderSwan|WS|mednafen_wswan_libretro.so|.ws .pc2 .zip\n"
	"nes|Nintendo NES / Famicom|NES|fceumm_libretro.so|.nes .unf .unif .zip\n"
	"fds|Famicom Disk System|FDS|fceumm_libretro.so|.fds .qd .zip\n"
	"snes|Super Nintendo|SNES|snes9x_libretro.so|.sfc .smc .swc .fig .zip\n"
	"pce|PC Engine / TurboGrafx-16|PCE|mednafen_pce_fast_libretro.so|.pce .sgx .zip\n"
	"pcecd|PC Engine CD|PCECD|mednafen_pce_fast_libretro.so|.cue .chd .zip\n"
	"atari2600|Atari 2600|A2600|stella2014_libretro.so|.a26 .bin .zip\n"
	"psx|PlayStation|PSX|pcsx_rearmed_libretro.so|.cue .chd .pbp .iso .m3u .zip\n";

static void parse_cores(const char *text)
{
	char buf[CONF_BUF];
	snprintf(buf, sizeof(buf), "%s", text);
	for (char *line = strtok(buf, "\n"); line && nsys < MAXSYS; line = strtok(NULL, "\n")) {
		char *f[5] = { 0 };
		int n = 0;
		line[strcspn(line, "\r")] = 0;                 /* CRLF files: a stray \r would stick to the last extension */
		while (*line == ' ' || *line == '\t') line++;
		if (!*line || *line == '#') continue;
		for (char *p = line; n < 5; ) {
			f[n++] = p;
			p = strchr(p, '|');
			if (!p) break;
			*p++ = 0;
		}
		if (n < 5) continue;
		System *y = &systems[nsys++];
		snprintf(y->dir, sizeof(y->dir), "%s", f[0]);
		snprintf(y->name, sizeof(y->name), "%s", f[1]);
		snprintf(y->tag, sizeof(y->tag), "%s", f[2]);
		snprintf(y->core, sizeof(y->core), "%s", f[3]);
		snprintf(y->ext, sizeof(y->ext), "%s", f[4]);
	}
}

static void load_cores(void)
{
	char buf[CONF_BUF];
	nsys = 0;
	if (!read_file(CORES_CONF, buf, sizeof(buf))) parse_cores(buf);
	if (!nsys) parse_cores(DEFAULT_CORES);
}

/* ------------------------------------------------------------------ games */

typedef struct {
	char *path, *title, *stem;
	int sys;
} Game;

static Game *games;
static int ngames, capgames;

static void free_games(void)
{
	for (int i = 0; i < ngames; i++) { free(games[i].path); free(games[i].title); free(games[i].stem); }
	free(games);
	games = NULL; ngames = capgames = 0;
}

/* "Super_Mario (USA) [!].gb" -> "Super Mario": drop (...) and [...] tags, squeeze blanks */
static void clean_title(const char *stem, char *out, size_t n)
{
	size_t j = 0;
	int depth = 0;
	for (const char *p = stem; *p && j + 1 < n; p++) {
		if (*p == '(' || *p == '[') { depth++; continue; }
		if (*p == ')' || *p == ']') { if (depth) depth--; continue; }
		if (depth) continue;
		char c = (*p == '_' || *p == '\t') ? ' ' : *p;
		if (c == ' ' && (j == 0 || out[j - 1] == ' ')) continue;
		out[j++] = c;
	}
	out[j] = 0;
	while (j > 0 && out[j - 1] == ' ') out[--j] = 0;
	if (!j) snprintf(out, n, "%s", stem);
}

static int has_rom_ext(const System *y, const char *name)
{
	const char *dot = strrchr(name, '.');
	size_t dl;
	if (!dot) return 0;
	dl = strlen(dot);
	for (const char *t = y->ext; *t; ) {               /* walk the space-separated list in place */
		size_t l;
		while (*t == ' ') t++;
		l = strcspn(t, " ");
		if (l == dl && !strncasecmp(dot, t, l)) return 1;
		t += l;
	}
	return 0;
}

static int any_rom_ext(const char *name)
{
	for (int y = 0; y < nsys; y++)
		if (has_rom_ext(&systems[y], name)) return 1;
	return 0;
}

/* a folder called after a system (gba, GBA, ...) wins, the deepest one first; else the file extension.
 * -1 when nothing fits (a .zip loose in roms/, say): such files are not shown. */
static int detect_sys(const char *path)
{
	const char *rel = path + strlen(ROMS_TOP), *base = strrchr(path, '/'), *dot = strrchr(path, '.');
	int found = -1;
	char comp[64];
	for (const char *p = rel; *p; ) {
		while (*p == '/') p++;
		const char *e = strchr(p, '/');
		if (!e) break;                                  /* the last component is the file itself */
		size_t l = (size_t)(e - p);
		if (l && l < sizeof(comp)) {
			memcpy(comp, p, l); comp[l] = 0;
			for (int y = 0; y < nsys; y++)
				if (!strcasecmp(comp, systems[y].dir) || !strcasecmp(comp, systems[y].tag)) found = y;
		}
		p = e + 1;
	}
	if (found >= 0) return found;
	if (dot && base && dot > base && strcasecmp(dot, ".zip"))   /* .zip fits every system, so it proves nothing */
		for (int y = 0; y < nsys; y++)
			if (has_rom_ext(&systems[y], base)) return y;
	return -1;
}

static void add_game(const char *path, const char *name, int sys)
{
	char stem[256], title[256];
	if (ngames == capgames) {
		int ncap = capgames ? capgames * 2 : 64;
		Game *ng = realloc(games, ncap * sizeof(Game));
		if (!ng) return;                               /* out of memory: keep what we have */
		games = ng; capgames = ncap;
	}
	Game *g = &games[ngames];
	snprintf(stem, sizeof(stem), "%s", name);
	char *dot = strrchr(stem, '.');
	if (dot) *dot = 0;
	clean_title(stem, title, sizeof(title));
	g->path = strdup(path);
	g->stem = strdup(stem);
	g->title = strdup(title);
	g->sys = sys;
	if (!g->path || !g->stem || !g->title) { free(g->path); free(g->stem); free(g->title); return; }
	ngames++;
}

/* every folder below roms/ is searched, however deep */
static void scan_dir(const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	int cue = 0;
	if (!d) return;
	while ((e = readdir(d))) {                         /* a folder with a .cue or .gdi: its .bin files are tracks, not games */
		const char *dot = strrchr(e->d_name, '.');
		if (dot && (!strcasecmp(dot, ".cue") || !strcasecmp(dot, ".gdi"))) cue = 1;
	}
	rewinddir(d);
	while ((e = readdir(d))) {
		char path[PATH_MAX];
		struct stat st;
		int isdir, isreg;
		if (e->d_name[0] == '.') continue;
		if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path)) continue;
		if (e->d_type == DT_DIR) { isdir = 1; isreg = 0; }
		else if (e->d_type == DT_REG) { isdir = 0; isreg = 1; }
		else {
			if (stat(path, &st)) continue;
			isdir = S_ISDIR(st.st_mode); isreg = S_ISREG(st.st_mode);
		}
		if (isdir) { if (depth < 12) scan_dir(path, depth + 1); continue; }
		if (!isreg || !any_rom_ext(e->d_name)) continue;
		const char *dot = strrchr(e->d_name, '.');
		if (cue && dot && !strcasecmp(dot, ".bin")) continue;
		int sys = detect_sys(path);
		if (sys >= 0) add_game(path, e->d_name, sys);
	}
	closedir(d);
}

static int cmp_games(const void *a, const void *b)
{
	return strcasecmp(((const Game *)a)->title, ((const Game *)b)->title);
}

/* ------------------------------------------------------------------ home tiles and game list */

/* One block per system that has games; "All Games" (sys == -1) always comes first. */
typedef struct { int sys, count; } Tile;
static Tile tiles[MAXSYS + 1];
static int ntiles;

static int *lst;                                       /* game indices shown by the list screen */
static int nlst;

static void build_tiles(void)
{
	int cnt[MAXSYS] = { 0 };
	for (int i = 0; i < ngames; i++) cnt[games[i].sys]++;
	ntiles = 0;
	tiles[ntiles++] = (Tile){ -1, ngames };
	for (int y = 0; y < nsys; y++)
		if (cnt[y]) tiles[ntiles++] = (Tile){ y, cnt[y] };
}

static void scan_roms(void)
{
	free_games();
	if (!nsys) load_cores();
	scan_dir(ROMS_TOP, 0);
	if (ngames) {
		Game *tight;
		qsort(games, ngames, sizeof(Game), cmp_games);
		tight = realloc(games, ngames * sizeof(Game));   /* give back the doubling slack */
		if (tight) { games = tight; capgames = ngames; }
	}
	build_tiles();
}

static void build_list(int sys)
{
	int *l = realloc(lst, (ngames ? ngames : 1) * sizeof(int));
	if (!l) { nlst = 0; return; }
	lst = l;
	nlst = 0;
	for (int i = 0; i < ngames; i++)
		if (sys < 0 || games[i].sys == sys) lst[nlst++] = i;
}

static const char *tile_name(const Tile *t) { return t->sys < 0 ? "All Games" : systems[t->sys].name; }
static const char *tile_tag(const Tile *t) { return t->sys < 0 ? "?" : systems[t->sys].tag; }

/* ------------------------------------------------------------------ input */

enum { A_NONE, A_LEFT, A_RIGHT, A_UP, A_DOWN, A_OK, A_BACK };
/* Default codes are the RG OS layout of the RG Rotate (A = BTN_EAST 305, B = BTN_SOUTH 304). A complete
 * INPUTMAP_FILE ("up=544" ... "menu=316", one line per name below) replaces them. Arrow keys, Enter and Esc always work. */
enum { M_UP, M_DOWN, M_LEFT, M_RIGHT, M_A, M_B, M_X, M_Y, M_L, M_R, M_L2, M_R2, M_SEL, M_STA, M_MNU, M_COUNT };
static const char *const MAP_KEY[M_COUNT] = { "up", "down", "left", "right", "a", "b", "x", "y", "l", "r", "l2", "r2", "select", "start", "menu" };
static int kmap[M_COUNT] = { 544, 545, 546, 547, 305, 304, 307, 308, 310, 311, 312, 313, 314, 315, 316 };
static int map_ok;

/* A d-pad the kernel reports as a hat (ABS_HAT0X/Y) becomes four virtual key codes above the real ones. */
enum { VK_HAT_LEFT = 764, VK_HAT_RIGHT, VK_HAT_UP, VK_HAT_DOWN };
static int hat_x, hat_y;

static int evfd[16], nevfd;
static Uint32 last_evscan;
static unsigned char held[768];
static int rep_dir, rep_code;
static Uint32 rep_next;

static int test_bit(const unsigned long *arr, int bit)
{
	return (arr[bit / (8 * sizeof(long))] >> (bit % (8 * sizeof(long)))) & 1;
}

/* Rate an event device as a gamepad: real pads score by their button count, gpio-keys boards with arrows + Enter
 * still qualify with a lower score, power/volume-only devices score 0. */
static int pad_score(const unsigned long *keys)
{
	int pad = 0, kbd = 0;
	for (int code = BTN_JOYSTICK; code <= KEY_MAX; code++)
		if (test_bit(keys, code)) pad++;
	if (pad >= 4) return pad;
	static const int arrows[] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT };
	for (unsigned i = 0; i < sizeof(arrows) / sizeof(*arrows); i++) if (test_bit(keys, arrows[i])) kbd++;
	if (kbd >= 4 && (pad || test_bit(keys, KEY_ENTER) || test_bit(keys, KEY_ESC))) return 1 + pad + kbd;
	return 0;
}

static void scan_input(void)
{
	int bestfd = -1, bestscore = 0;
	for (int i = 0; i < nevfd; i++) close(evfd[i]);
	nevfd = 0;
	for (int n = 0; n < 32; n++) {                     /* one pad, not every device: volume keys etc. stay out */
		char p[64];
		unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1];
		snprintf(p, sizeof(p), "/dev/input/event%d", n);
		int fd = open(p, O_RDONLY | O_NONBLOCK);
		if (fd < 0) continue;
		memset(keys, 0, sizeof(keys));
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0) { close(fd); continue; }
		int score = pad_score(keys);
		if (score > bestscore) {
			if (bestfd >= 0) close(bestfd);
			bestfd = fd; bestscore = score;
		} else close(fd);
	}
	if (bestfd >= 0) {
		unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1];
		evfd[nevfd++] = bestfd;
		memset(keys, 0, sizeof(keys));
		if (ioctl(bestfd, EVIOCGKEY(sizeof(keys)), keys) >= 0)      /* what is really down right now */
			for (int c = 1; c < 764; c++) held[c] = test_bit(keys, c) ? 1 : 0;
		if (rep_dir != A_NONE && !held[rep_code]) rep_dir = A_NONE;
	}
}

/* Only a complete map of distinct codes counts; anything else leaves the defaults. */
static void input_map_load(void)
{
	char buf[1024];
	int got[M_COUNT];
	if (read_file(INPUTMAP_FILE, buf, sizeof(buf))) return;
	for (int i = 0; i < M_COUNT; i++) got[i] = -1;
	for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
		char *eq = strchr(line, '='), *end = NULL;
		long value;
		if (!eq) continue;
		*eq = 0;
		errno = 0;
		value = strtol(eq + 1, &end, 10);
		if (errno || end == eq + 1 || value < 1 || value >= (long)sizeof(held)) return;
		for (int k = 0; k < M_COUNT; k++)
			if (!strcmp(line, MAP_KEY[k])) got[k] = (int)value;
	}
	for (int i = 0; i < M_COUNT; i++) {
		if (got[i] < 1) return;
		for (int j = 0; j < i; j++) if (got[j] == got[i]) return;
	}
	memcpy(kmap, got, sizeof(kmap));
	map_ok = 1;
}

static int code_to_action(int code)
{
	if (code == kmap[M_LEFT])  return A_LEFT;
	if (code == kmap[M_RIGHT]) return A_RIGHT;
	if (code == kmap[M_UP])    return A_UP;
	if (code == kmap[M_DOWN])  return A_DOWN;
	if (code == kmap[M_A]) return A_OK;
	if (code == kmap[M_B]) return A_BACK;
	switch (code) {
	case BTN_DPAD_LEFT:  case KEY_LEFT:  case VK_HAT_LEFT:  return A_LEFT;
	case BTN_DPAD_RIGHT: case KEY_RIGHT: case VK_HAT_RIGHT: return A_RIGHT;
	case BTN_DPAD_UP:    case KEY_UP:    case VK_HAT_UP:    return A_UP;
	case BTN_DPAD_DOWN:  case KEY_DOWN:  case VK_HAT_DOWN:  return A_DOWN;
	case KEY_ENTER: case KEY_SPACE: return A_OK;
	case KEY_ESC: case KEY_BACKSPACE: return A_BACK;
	}
	return A_NONE;
}

/* Presses wait here until the main loop takes them, one per frame, so two quick taps in one frame both count. */
#define ACTQ_N 16
static int actq[ACTQ_N], actq_head, actq_len;
static void actq_push(int a) { if (actq_len < ACTQ_N) { actq[(actq_head + actq_len) % ACTQ_N] = a; actq_len++; } }
static int actq_pop(void)
{
	int a;
	if (!actq_len) return A_NONE;
	a = actq[actq_head]; actq_head = (actq_head + 1) % ACTQ_N; actq_len--;
	return a;
}

static void key_event(int code, int value, Uint32 now)
{
	held[code] = value ? 1 : 0;
	if (!value) {
		if (rep_code == code) rep_dir = A_NONE;
		return;
	}
	int a = code_to_action(code);
	if (a != A_NONE) actq_push(a);
	if (a >= A_LEFT && a <= A_DOWN) { rep_dir = a; rep_code = code; rep_next = now + 380; }
}

static void hat_event(int is_y, int value, Uint32 now)
{
	int nv = value < 0 ? -1 : value > 0 ? 1 : 0, *cur = is_y ? &hat_y : &hat_x;
	int neg = is_y ? VK_HAT_UP : VK_HAT_LEFT, pos = is_y ? VK_HAT_DOWN : VK_HAT_RIGHT;
	if (nv == *cur) return;
	if (*cur < 0) key_event(neg, 0, now);
	if (*cur > 0) key_event(pos, 0, now);
	*cur = nv;
	if (nv < 0) key_event(neg, 1, now);
	if (nv > 0) key_event(pos, 1, now);
}

/* A release can get lost when the kernel queue overflows (SYN_DROPPED), which would leave the d-pad auto-repeating.
 * So compare held[] with the device's real key state and let go of anything it says is up. */
static void sync_keys(Uint32 now)
{
	for (int i = 0; i < nevfd; i++) {
		unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1];
		struct input_absinfo ai;
		memset(keys, 0, sizeof(keys));
		if (ioctl(evfd[i], EVIOCGKEY(sizeof(keys)), keys) >= 0)
			for (int c = 1; c < 764; c++)
				if (held[c] && !test_bit(keys, c)) key_event(c, 0, now);
		if (hat_x && ioctl(evfd[i], EVIOCGABS(ABS_HAT0X), &ai) >= 0 && ai.value == 0) hat_event(0, 0, now);
		if (hat_y && ioctl(evfd[i], EVIOCGABS(ABS_HAT0Y), &ai) >= 0 && ai.value == 0) hat_event(1, 0, now);
	}
	if (rep_dir != A_NONE && !held[rep_code]) rep_dir = A_NONE;
}

/* one action per call; d-pad directions auto-repeat */
static int poll_input(Uint32 now)
{
	static Uint32 last_sync;
	int dropped = 0, act;
	struct input_event ev;
	if (!nevfd && now - last_evscan > 2000) {          /* keep looking, so a pad that shows up late is still picked up */
		last_evscan = now;
		scan_input();
	}
	for (int i = 0; i < nevfd; i++) {
		ssize_t r;
		while ((r = read(evfd[i], &ev, sizeof(ev))) == (ssize_t)sizeof(ev)) {
			if (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y)) { hat_event(ev.code == ABS_HAT0Y, ev.value, now); continue; }
			if (ev.type == EV_SYN && ev.code == SYN_DROPPED) { dropped = 1; continue; }
			if (ev.type != EV_KEY || ev.code >= 764 || ev.value == 2) continue;
			key_event(ev.code, ev.value, now);
		}
		if (r < 0 && errno == ENODEV) { close(evfd[i]); evfd[i] = evfd[--nevfd]; i--; }
	}
	if (dropped || now - last_sync >= 150) { last_sync = now; sync_keys(now); }
	act = actq_pop();
	if (act == A_NONE && rep_dir != A_NONE && now >= rep_next) { act = rep_dir; rep_next = now + 75; }
	return act;
}

/* ------------------------------------------------------------------ drawing basics */

static SDL_Window *win;
static SDL_Renderer *ren;
static int OW, OH, UI_SCALE = 1;       /* real output size, integer scale of the logical canvas */
static int have_vsync;

/* The whole UI is drawn by SDL's *software* renderer into a 240x240 surface (canvas): ~58k pixels per frame, trivial for
 * the CPU, and it keeps Mesa/GL out of the menu. The finished canvas is integer-upscaled straight into /dev/fb0; if fbdev
 * is unusable it is shown through one SDL texture instead. */
static SDL_Surface *canvas;
static int fb_fd = -1, fb_stride, fb_xoff, fb_yoff;
static Uint8 *fb_map;
static size_t fb_len;
static Uint32 *fb_row;                 /* one upscaled scanline, built then memcpy'd */
static Uint32 *fb_prev;                /* last canvas pushed to the framebuffer, to skip rows that did not change */
static int fb_dirty = 1;               /* set to force the next present to rewrite every row */
static SDL_Renderer *pres_ren;         /* fallback only */
static SDL_Texture *pres_tex;          /* fallback only */
static SDL_Texture *tex_font, *tex_bg, *tex_icon[2][ICON_COUNT];   /* [0] dull (on a brick block), [1] lit (on the gold block) */

typedef struct { Uint8 r, g, b; } Col;

/* Palette: warm near-black, brick oranges, coin gold, one off-white. */
static const Col K_BLACK  = { 16, 7, 4 },    K_SHADE  = { 26, 10, 5 },    K_WHITE = { 255, 246, 232 };
static const Col K_DIM    = { 226, 190, 156 }, K_WARN  = { 236, 70, 50 };
static const Col K_GOLD   = { 252, 192, 56 },  K_GOLDL = { 255, 230, 140 }, K_GOLDD = { 176, 112, 8 };
static const Col K_INK    = { 92, 38, 4 };     /* text on gold */
static const Col K_BRICK  = { 212, 92, 28 },   K_BRICKM = { 146, 52, 16 },  K_BRICKD = { 66, 24, 10 };
static const Col K_PANEL  = { 36, 14, 8 };

static void rect_a(int x, int y, int w, int h, Col c, int a)
{
	SDL_Rect r = { x, y, w, h };
	if (w <= 0 || h <= 0) return;
	SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, (Uint8)a);
	SDL_RenderFillRect(ren, &r);
}

static void rect(int x, int y, int w, int h, Col c) { rect_a(x, y, w, h, c, 255); }

/* bordered box with notched (pixel-rounded) corners */
static void pbox(int x, int y, int w, int h, Col fill, Col border)
{
	rect(x + 1, y, w - 2, h, border);
	rect(x, y + 1, w, h - 2, border);
	rect(x + 1, y + 1, w - 2, h - 2, fill);
}

/* hard, un-blurred drop shadow */
static void pshadow(int x, int y, int w, int h, int a) { rect_a(x + 2, y + 2, w, h, K_BLACK, a); }

/* ---- text: built-in 5x7 bitmap font, monospaced, integer scaled ---- */

enum { T_L = 0, T_C = 1, T_R = 2, T_BOLD = 4, T_FLAT = 8 };

#define FONT_COLS 16
#define FONT_CW 8
#define FONT_CH 10

static void bake_font(void)
{
	int rows = (PXF_NGLYPH + FONT_COLS - 1) / FONT_COLS;
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, FONT_COLS * FONT_CW, rows * FONT_CH, 32, SDL_PIXELFORMAT_RGBA32);
	if (!s) return;
	memset(s->pixels, 0, (size_t)s->pitch * s->h);
	for (int g = 0; g < PXF_NGLYPH; g++)
		for (int y = 0; y < PXF_H; y++)
			for (int x = 0; x < PXF_W; x++)
				if (px_font[g][y] & (0x10 >> x)) {
					Uint8 *p = (Uint8 *)s->pixels + ((g / FONT_COLS) * FONT_CH + y) * s->pitch + ((g % FONT_COLS) * FONT_CW + x) * 4;
					p[0] = p[1] = p[2] = p[3] = 255;
				}
	tex_font = SDL_CreateTextureFromSurface(ren, s);
	SDL_FreeSurface(s);
	if (tex_font) SDL_SetTextureBlendMode(tex_font, SDL_BLENDMODE_BLEND);
}

/* Xenon's 16x16 icons (2 bits per pixel: 0 clear, 1 fill, 2 shade, 3 outline), in two colourways */
static void bake_icons(void)
{
	const Col tone[2][4] = {
		{ { 0, 0, 0 }, { 226, 190, 156 }, { 160, 112, 84 }, { 40, 14, 8 } },
		{ { 0, 0, 0 }, { 255, 246, 232 }, { 255, 230, 140 }, { 92, 38, 4 } },
	};
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < ICON_COUNT; i++) {
			SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 16, 16, 32, SDL_PIXELFORMAT_RGBA32);
			if (!s) continue;
			memset(s->pixels, 0, (size_t)s->pitch * s->h);
			for (int y = 0; y < 16; y++)
				for (int x = 0; x < 16; x++) {
					int v = (px_icon[i][y] >> (30 - 2 * x)) & 3;
					Uint8 *p = (Uint8 *)s->pixels + y * s->pitch + x * 4;
					if (!v) continue;
					p[0] = tone[k][v].r; p[1] = tone[k][v].g; p[2] = tone[k][v].b; p[3] = 255;
				}
			tex_icon[k][i] = SDL_CreateTextureFromSurface(ren, s);
			SDL_FreeSurface(s);
		}
}

static void draw_icon(int id, int x, int y, int sc, int lit)
{
	SDL_Rect d = { x, y, 16 * sc, 16 * sc };
	if (tex_icon[lit][id]) SDL_RenderCopy(ren, tex_icon[lit][id], NULL, &d);
}

static int utf8_next(const char **pp)
{
	const unsigned char *p = (const unsigned char *)*pp;
	int c = *p, n, cp;
	if (c < 0x80) { *pp += 1; return c; }
	if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; }
	else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; }
	else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; }
	else { *pp += 1; return '?'; }
	for (int i = 1; i <= n; i++) {
		if ((p[i] & 0xC0) != 0x80) { *pp += i; return '?'; }
		cp = (cp << 6) | (p[i] & 0x3F);
	}
	*pp += n + 1;
	return cp;
}

/* font index for a code point; accented Latin-1 letters fold to plain ones */
static int glyph_of(int cp)
{
	static const char fold[] =
		"AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs"
		"aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
	if (cp >= 0xC0 && cp <= 0xFF) cp = fold[cp - 0xC0];
	if (cp >= 32 && cp < 127) return cp - 32;
	if (cp == 0x2605) return GLYPH_STAR;
	return '?' - 32;
}

static int text_len(const char *s)
{
	int n = 0;
	while (*s) { utf8_next(&s); n++; }
	return n;
}

static int text_w(const char *s, int sc, int fl)
{
	int n = text_len(s);
	if (!n) return 0;
	return n * (PXF_ADV + ((fl & T_BOLD) ? 1 : 0)) * sc - sc;   /* bold smears each glyph 1px right, so 1px more spacing */
}

static void draw_glyph(int g, int x, int y, int sc, Col c, int a)
{
	SDL_Rect src = { (g % FONT_COLS) * FONT_CW, (g / FONT_COLS) * FONT_CH, PXF_W, PXF_H };
	SDL_Rect dst = { x, y, PXF_W * sc, PXF_H * sc };
	if (!tex_font) return;
	SDL_SetTextureColorMod(tex_font, c.r, c.g, c.b);
	SDL_SetTextureAlphaMod(tex_font, (Uint8)a);
	SDL_RenderCopy(ren, tex_font, &src, &dst);
}

static void run(const char *s, int sc, Col c, int x, int y, int bold, int a)
{
	while (*s) {
		int g = glyph_of(utf8_next(&s));
		draw_glyph(g, x, y, sc, c, a);
		if (bold && !PXF_NOSMEAR(g)) draw_glyph(g, x + sc, y, sc, c, a);
		x += (PXF_ADV + (bold ? 1 : 0)) * sc;
	}
}

static int align_x(const char *s, int sc, int x, int fl)
{
	int w = text_w(s, sc, fl);
	return fl & T_R ? x - w : fl & T_C ? x - w / 2 : x;
}

/* y is the top of the capital letters. Drawn with a 1-logical-pixel hard shadow. */
static void text(const char *s, int sc, Col c, int x, int y, int fl, int a)
{
	if (!s || !*s) return;
	x = align_x(s, sc, x, fl);
	if (!(fl & T_FLAT)) run(s, sc, K_SHADE, x + sc, y + sc, fl & T_BOLD, a * 7 / 10);
	run(s, sc, c, x, y, fl & T_BOLD, a);
}

/* dark lettering with a pale lower edge, for text stamped on gold */
static void text_ink(const char *s, int sc, int x, int y, int fl)
{
	if (!s || !*s) return;
	x = align_x(s, sc, x, fl);
	run(s, sc, K_GOLDL, x + sc, y + sc, fl & T_BOLD, 200);
	run(s, sc, K_INK, x, y, fl & T_BOLD, 255);
}

/* copy s into out, cut with "..." so that it fits maxw logical pixels */
static void fit_text(const char *s, int sc, int maxw, char *out, size_t n)
{
	snprintf(out, n, "%s", s);
	if (text_w(out, sc, 0) <= maxw) return;
	int keep = (maxw + sc) / (PXF_ADV * sc) - 3;
	const char *p = s;
	if (keep < 1) keep = 1;
	for (int i = 0; i < keep && *p; i++) utf8_next(&p);
	snprintf(out, n, "%.*s...", (int)(p - s), s);
}

/* word-wrap s into at most maxlines lines of maxchars; the last one gets "..." */
static int wrap_text(const char *s, int maxchars, int maxlines, char out[][64])
{
	int nl = 0;
	while (*s == ' ') s++;
	while (*s && nl < maxlines) {
		int len = (int)strlen(s), cut;
		if (len <= maxchars) { snprintf(out[nl++], 64, "%s", s); break; }
		cut = maxchars;
		for (int i = maxchars; i > 0; i--)
			if (s[i] == ' ') { cut = i; break; }
		if (nl == maxlines - 1) { snprintf(out[nl++], 64, "%.*s...", maxchars - 3, s); break; }
		snprintf(out[nl++], 64, "%.*s", cut, s);
		s += cut;
		while (*s == ' ') s++;
	}
	return nl;
}

/* ------------------------------------------------------------------ the brick wall */

#define BRK_W 16                       /* a brick is 16x8 logical pixels, mortar included: 48x24 real pixels at 3x */
#define BRK_H 8

static unsigned hash2(unsigned a, unsigned b)
{
	unsigned h = a * 374761393u + b * 668265263u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}

static Col mix(int r, int g, int b) { return (Col){ (Uint8)clampi(r, 0, 255), (Uint8)clampi(g, 0, 255), (Uint8)clampi(b, 0, 255) }; }

/* one pixel of an unlit wall: running bond (every other course shifted half a brick), a pale top/left edge and a dark
 * bottom/right edge on every brick, each brick a touch warmer or cooler than its neighbours, a little grain. */
static Col brick_px(int x, int y)
{
	int row = y / BRK_H, ry = y % BRK_H;
	int bx = x + ((row & 1) ? BRK_W / 2 : 0), col = bx / BRK_W, rx = bx % BRK_W;
	int v = (int)(hash2((unsigned)row, (unsigned)col) % 5) - 2;       /* -2..2 */
	if (ry == BRK_H - 1 || rx == BRK_W - 1) return mix(30, 11, 6);                                 /* mortar */
	if (ry == 0 || rx == 0) return mix(238 + v * 3, 142 + v * 4, 62 + v * 2);
	if (ry == BRK_H - 2 || rx == BRK_W - 2) return mix(140 + v * 4, 52 + v * 2, 14);
	int grain = hash2((unsigned)x * 7 + 13, (unsigned)y * 11 + 5) % 31 == 0 ? -20 : 0;
	return mix(198 + v * 5 + grain, 82 + v * 3 + grain / 2, 24 + v * 2);
}

/* The wall is baked once and dimmed towards the corners with ordered dithering, so it stays pixel art and the
 * foreground panels have a calm place to sit. */
static void bake_bg(void)
{
	static const int bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
	static const float level[4] = { .26f, .40f, .55f, .70f };
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, LW, LH, 32, SDL_PIXELFORMAT_RGBA32);
	if (!s) return;
	for (int y = 0; y < LH; y++)
		for (int x = 0; x < LW; x++) {
			float dx = (x - 119.5f) / 120.f, dy = (y - 112.f) / 120.f;
			float f = 1.f - clampf(sqrtf(dx * dx * .8f + dy * dy) * .95f - .12f, 0.f, 1.f);   /* 1 in the middle .. 0 in the corners */
			float v = f * 3.f;
			int lv = (int)v;
			if (lv < 3 && (v - lv) * 16.f > bayer[y & 3][x & 3] + .5f) lv++;
			Col c = brick_px(x, y);
			Uint8 *p = (Uint8 *)s->pixels + y * s->pitch + x * 4;
			p[0] = (Uint8)(c.r * level[lv]); p[1] = (Uint8)(c.g * level[lv]); p[2] = (Uint8)(c.b * level[lv]); p[3] = 255;
		}
	tex_bg = SDL_CreateTextureFromSurface(ren, s);
	SDL_FreeSurface(s);
}

/* the wall, with a faint diagonal glint that sweeps across it every few seconds */
static void draw_background(float t)
{
	if (tex_bg) SDL_RenderCopy(ren, tex_bg, NULL, NULL);
	float ph = fmodf(t, 8.f) / 8.f;
	if (ph < .4f) {
		float pos = -30.f + ph / .4f * (LW + LH * .55f + 60.f);
		for (int y = 0; y < LH; y++) {
			int x = (int)(pos - y * .55f);
			rect_a(x, y, 9, 1, K_GOLDL, 9);
			rect_a(x + 9, y, 4, 1, K_GOLDL, 18);
		}
	}
}

/* ------------------------------------------------------------------ chrome: header, footer */

#define MARGIN 8

static int batt_pct = -1, batt_chg;
static Uint32 batt_next;

static void update_battery(Uint32 now)
{
	DIR *d;
	struct dirent *e;
	if (now < batt_next) return;
	batt_next = now + 5000;
	batt_pct = -1; batt_chg = 0;
	if (!(d = opendir("/sys/class/power_supply"))) return;
	while ((e = readdir(d))) {
		char p[PATH_MAX], v[64];
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", e->d_name);
		if (read_file(p, v, sizeof(v)) || strncmp(v, "Battery", 7)) continue;
		snprintf(p, sizeof(p), "/sys/class/power_supply/%s/capacity", e->d_name);
		if (!read_file(p, v, sizeof(v))) batt_pct = atoi(v);
		snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", e->d_name);
		if (!read_file(p, v, sizeof(v))) batt_chg = !strncmp(v, "Charging", 8);
		break;
	}
	closedir(d);
}

/* 15x7 battery, right edge at xr */
static void draw_battery(int xr, int y)
{
	char s[16];
	int bw = 15, bh = 7, bx = xr - bw - 1;
	if (batt_pct < 0) return;
	Col fill = batt_pct <= 15 && !batt_chg ? K_WARN : K_WHITE;
	rect(bx, y, bw, 1, K_WHITE);
	rect(bx, y + bh - 1, bw, 1, K_WHITE);
	rect(bx, y, 1, bh, K_WHITE);
	rect(bx + bw - 1, y, 1, bh, K_WHITE);
	rect(bx + bw, y + 2, 1, 3, K_WHITE);
	rect(bx + 2, y + 2, clampi((bw - 4) * batt_pct / 100, 1, bw - 4), bh - 4, fill);
	if (batt_chg) { rect(bx + 6, y + 1, 1, 2, K_GOLD); rect(bx + 5, y + 3, 3, 1, K_GOLD); rect(bx + 7, y + 4, 1, 2, K_GOLD); }
	snprintf(s, sizeof(s), "%d%%", batt_pct);
	text(s, 1, K_WHITE, bx - 4, y, T_R, 255);
}

/* title == NULL: the BrickOS wordmark */
static void draw_header(const char *title)
{
	char tm[32], *t = tm;
	time_t now = time(NULL);
	struct tm lt;
	localtime_r(&now, &lt);
	strftime(tm, sizeof(tm), "%l:%M %p", &lt);
	while (*t == ' ') t++;
	rect_a(0, 0, LW, 19, K_BLACK, 190);
	rect(0, 19, LW, 1, K_GOLDD);
	rect_a(0, 20, LW, 1, K_BLACK, 150);
	text(t, 1, K_WHITE, MARGIN, 6, T_L, 255);
	if (title) {
		text(title, 1, K_WHITE, LW / 2, 6, T_C, 255);
	} else {
		int x = LW / 2 - text_w("BRICKOS", 2, T_BOLD) / 2;
		text("BRICK", 2, K_WHITE, x, 3, T_L | T_BOLD, 255);
		text("OS", 2, K_GOLD, x + 5 * (PXF_ADV + 1) * 2, 3, T_L | T_BOLD, 255);
	}
	draw_battery(LW - MARGIN, 6);
}

typedef struct { const char *glyph, *label; } Hint;

#define FOOT_Y (LH - MARGIN - 11)

static void button_cap(int x, int y, const char *g)
{
	rect(x + 1, y, 9, 11, K_WHITE);
	rect(x, y + 1, 11, 9, K_WHITE);
	rect(x + 1, y + 9, 9, 2, K_DIM);          /* bottom lip */
	text(g, 1, K_BRICKM, x + 3, y + 2, T_FLAT, 255);
}

static void draw_footer(const Hint *h, int n)
{
	int x = MARGIN;
	rect_a(0, FOOT_Y - 6, LW, LH - FOOT_Y + 6, K_BLACK, 170);
	rect(0, FOOT_Y - 6, LW, 1, K_GOLDD);
	for (int i = 0; i < n; i++) {
		button_cap(x, FOOT_Y, h[i].glyph);
		x += 15;
		text(h[i].label, 1, K_WHITE, x, FOOT_Y + 2, T_L, 255);
		x += text_w(h[i].label, 1, 0) + 10;
	}
}

/* ------------------------------------------------------------------ home screen */

enum { S_MENU, S_HOME, S_LIST, S_STUB };
static int scr = S_MENU, msel, hsel, lsel, cur_tile;
static float hpos, lscroll, mzoom[8];
static Uint32 sel_since;                 /* when the selection last changed (drives the block bump, coin and title marquee) */

#define TILE   56
#define TSTEP  64                        /* distance between block centres */
#define TILE_Y 58
#define BAR_H  24

/* A 3-D block. on: the lit gold block the cursor is on; else a dull brick block. */
static void block(int x, int y, int s, int on)
{
	Col face = on ? K_GOLD : K_BRICKM, hi = on ? K_GOLDL : K_BRICK, lo = on ? K_GOLDD : K_BRICKD, riv = on ? K_GOLDD : K_BLACK;
	pshadow(x, y, s, s, on ? 150 : 100);
	pbox(x, y, s, s, face, K_BLACK);
	rect(x + 2, y + 1, s - 4, 1, hi);                     /* lit top and left edges, shaded bottom and right */
	rect(x + 1, y + 2, 1, s - 4, hi);
	rect(x + 2, y + s - 2, s - 4, 1, lo);
	rect(x + s - 2, y + 2, 1, s - 4, lo);
	rect(x + 4, y + 4, 2, 2, riv);                         /* four rivets */
	rect(x + s - 6, y + 4, 2, 2, riv);
	rect(x + 4, y + s - 6, 2, 2, riv);
	rect(x + s - 6, y + s - 6, 2, 2, riv);
}

/* the biggest lettering that fits the block: bold or plain at scale 3, 2, then 1, else cut at scale 1 */
static void block_label(const char *s, int x, int y, int s_, int on, int maxsc)
{
	int avail = s_ - 8, sc = maxsc, fl = T_BOLD;
	char fit[16];
	for (; sc > 1; sc--) {
		if (text_w(s, sc, T_BOLD) <= avail) break;
		if (text_w(s, sc, 0) <= avail) { fl = 0; break; }
	}
	if (sc == 1 && text_w(s, 1, T_BOLD) > avail) { fit_text(s, 1, avail, fit, sizeof(fit)); s = fit; }
	int ty = y + (s_ - PXF_CAP * sc) / 2;
	if (on) text_ink(s, sc, x + s_ / 2, ty, T_C | fl);
	else text(s, sc, K_DIM, x + s_ / 2, ty, T_C | fl, 255);
}

/* a coin that pops out of the block the cursor just landed on, spinning as it rises and fading at the top */
static void draw_coin(int cx, int ytop, int el)
{
	const int dur = 600, H = 11;
	if (el < 0 || el >= dur) return;
	float p = (float)el / dur;
	int y = ytop - 8 - (int)(p * 22.f);
	int a = p < .7f ? 255 : (int)((1.f - p) / .3f * 255.f);
	int w = clampi((int)(fabsf(cosf(p * 6.2832f * 2.f)) * 9.f + .5f), 1, 9);
	for (int r = 0; r < H; r++) {
		float k = (r - (H - 1) / 2.f) / (H / 2.f);
		int hw = (int)(sqrtf(fmaxf(0.f, 1.f - k * k)) * w * .5f + .5f);
		if (hw < 1) hw = 1;
		rect_a(cx - hw, y + r, hw * 2, 1, K_GOLD, a);
		if (hw >= 3 && r > 2 && r < H - 3) rect_a(cx - hw + 1, y + r, 1, 1, K_GOLDL, a);      /* shine on the left edge */
		if (hw >= 3 && r > 2 && r < H - 3) rect_a(cx - 1, y + r, 2, 1, K_GOLDD, a * 2 / 3);   /* the slot in the middle */
		rect_a(cx - hw, y + r, 1, 1, K_GOLDD, a);
		rect_a(cx + hw - 1, y + r, 1, 1, K_GOLDD, a);
	}
}

/* ------------------------------------------------------------------ main menu */

#define NMENU 8
static const char *const MENU_LABEL[NMENU] = {
	"Games", "Collection", "History", "Applications", "Information", "Configuration", "Reboot", "Shutdown"
};
static const char *const MENU_DESC[NMENU] = {
	"Browse your games", "Your favourite games", "Recently played", "Tools and extras",
	"About this device", "Settings and options", "Restart the device", "Power off the device"
};
static const int MENU_ICON[NMENU] = {
	ICON_EXPLORE, ICON_STAR, ICON_HISTORY, ICON_APPS, ICON_INFO, ICON_GEAR, ICON_REBOOT, ICON_POWER
};

#define MT      50                       /* menu block size */
#define MGAP    8
#define MCOLS   4
#define MGRID_X ((LW - (MCOLS * MT + (MCOLS - 1) * MGAP)) / 2)
#define MGRID_Y 36
#define MROWGAP 12

static void draw_menu(float dt, Uint32 now)
{
	int bob = (now / 380) & 1;
	for (int pass = 0; pass < 2; pass++)                    /* the other blocks first, the lit one on top */
		for (int i = 0; i < NMENU; i++) {
			int on = i == msel;
			if (on != pass) continue;
			mzoom[i] += ((on ? 1.f : 0.f) - mzoom[i]) * (1.f - expf(-dt * 16.f));
			int lift = (int)(mzoom[i] * 3.f + .5f);
			int x = MGRID_X + (i % MCOLS) * (MT + MGAP);
			int y = MGRID_Y + (i / MCOLS) * (MT + MROWGAP) - lift;
			block(x, y, MT, on);
			draw_icon(MENU_ICON[i], x + 9, y + 9 - (on ? bob : 0), 2, on);
		}
	int bx = MGRID_X, bw = MCOLS * MT + (MCOLS - 1) * MGAP, by = MGRID_Y + 2 * MT + MROWGAP + 14;
	pshadow(bx, by, bw, BAR_H, 120);
	pbox(bx, by, bw, BAR_H, K_BRICKM, K_GOLD);
	rect(bx + 2, by + 1, bw - 4, 1, K_BRICK);
	text(MENU_LABEL[msel], 2, K_WHITE, bx + bw / 2, by + 5, T_C | T_BOLD, 255);
	draw_glyph(GLYPH_LEFT, bx + 6 - bob, by + 8, 1, K_GOLDL, 255);
	draw_glyph(GLYPH_RIGHT, bx + bw - 11 + bob, by + 8, 1, K_GOLDL, 255);
	text(MENU_DESC[msel], 1, K_DIM, LW / 2, by + BAR_H + 10, T_C, 255);
}

/* what the menu entries without a screen yet show */
static void draw_stub(void)
{
	int bw = 200, bh = 96, bx = (LW - bw) / 2, by = 62;
	pshadow(bx, by, bw, bh, 130);
	pbox(bx, by, bw, bh, K_PANEL, K_GOLD);
	rect(bx + 3, by + 3, bw - 6, 1, K_GOLDD);
	block(LW / 2 - 18, by + 12, 36, 1);
	draw_icon(MENU_ICON[msel], LW / 2 - 16, by + 14, 2, 1);
	text("Nothing here yet", 1, K_WHITE, LW / 2, by + 60, T_C, 255);
	text("Coming soon", 1, K_DIM, LW / 2, by + 74, T_C, 255);
}

static void draw_empty(void)
{
	int bw = 220, bh = 74, bx = (LW - bw) / 2, by = 76;
	pshadow(bx, by, bw, bh, 130);
	pbox(bx, by, bw, bh, K_PANEL, K_GOLD);
	rect(bx + 3, by + 3, bw - 6, 1, K_GOLDD);
	text("NO GAMES FOUND", 2, K_GOLD, LW / 2, by + 13, T_C | T_BOLD, 255);
	text("Copy your ROMs into", 1, K_DIM, LW / 2, by + 38, T_C, 255);
	text("roms/<system> on the card", 1, K_DIM, LW / 2, by + 50, T_C, 255);
}

static void draw_home(float dt, Uint32 now)
{
	if (!ngames) { draw_empty(); return; }
	int el = (int)(now - sel_since);
	hpos += (hsel - hpos) * (1.f - expf(-dt * 14.f));
	for (int pass = 0; pass < 2; pass++)                    /* the other blocks first, the lit one on top */
		for (int i = 0; i < ntiles; i++) {
			int on = i == hsel;
			if (on != pass) continue;
			float d = i - hpos;
			int cx = LW / 2 + (int)floorf(d * TSTEP + .5f);
			if (cx + TILE / 2 < 0 || cx - TILE / 2 > LW) continue;
			int lift = (int)(clampf(1.f - fabsf(d), 0.f, 1.f) * 4.f + .5f);
			if (on && el < 200) lift += (int)(sinf((float)el / 200.f * 3.1416f) * 5.f + .5f);   /* the block is "hit" */
			int x = cx - TILE / 2, y = TILE_Y - lift;
			block(x, y, TILE, on);
			if (tiles[i].sys < 0) block_label("?", x, y, TILE, on, 4);
			else block_label(tile_tag(&tiles[i]), x, y, TILE, on, 3);
			if (on) draw_coin(cx, y, el);
		}

	int bx = MARGIN, bw = LW - 2 * MARGIN, by = TILE_Y + TILE + 14;
	const Tile *t = &tiles[hsel];
	char line[64], fit[64];
	int bob = (now / 380) & 1;
	pshadow(bx, by, bw, BAR_H, 120);
	pbox(bx, by, bw, BAR_H, K_BRICKM, K_GOLD);
	rect(bx + 2, by + 1, bw - 4, 1, K_BRICK);
	int sc = text_w(tile_name(t), 2, T_BOLD) <= bw - 32 ? 2 : 1;
	fit_text(tile_name(t), sc, bw - 32, fit, sizeof(fit));
	text(fit, sc, K_WHITE, bx + bw / 2, by + (BAR_H - PXF_CAP * sc) / 2, T_C | (sc == 2 ? T_BOLD : 0), 255);
	if (ntiles > 1) {
		draw_glyph(GLYPH_LEFT, bx + 6 - bob, by + 8, 1, K_GOLDL, 255);
		draw_glyph(GLYPH_RIGHT, bx + bw - 11 + bob, by + 8, 1, K_GOLDL, 255);
	}
	snprintf(line, sizeof(line), "%d game%s", t->count, t->count == 1 ? "" : "s");
	text(line, 1, K_DIM, LW / 2, by + BAR_H + 10, T_C, 255);

	if (ntiles > 1) {                                        /* page dots: one little brick per block */
		int step = clampi(200 / ntiles, 4, 9), sz = step - 2 > 5 ? 5 : step - 2;
		int x0 = LW / 2 - (ntiles * step - 2) / 2, y = by + BAR_H + 30;
		for (int i = 0; i < ntiles; i++) {
			rect(x0 + i * step, y, sz, sz - 1 > 1 ? sz - 1 : sz, i == hsel ? K_GOLD : K_BRICKM);
			if (i == hsel) rect(x0 + i * step, y, sz, 1, K_GOLDL);
		}
	}
}

/* ------------------------------------------------------------------ covers */

#define COVER      80                       /* cover art is pre-scaled to fit 80x80 */
#define PANEL_X    148
#define PANEL_W    (COVER + 8)

/* Cover candidates, first hit wins: artwork/<same path as the ROM>.<png|jpg|jpeg>, then covers/<ROM name>.<png|jpg|jpeg>. */
static int cover_path(const char *gpath, const char *gstem, int n, char *out, size_t sz)
{
	static const char *exts[] = { "png", "jpg", "jpeg" };
	const int ne = 3;
	if (n < ne) {
		size_t tl = strlen(ROMS_TOP);
		if (strncmp(gpath, ROMS_TOP "/", tl + 1)) return 0;     /* not under roms/: only the flat folder applies */
		snprintf(out, sz, ART_DIR "%s.%s", gpath + tl, exts[n]);
		return 1;
	}
	if (n < 2 * ne) {
		snprintf(out, sz, COVER_DIR "/%s.%s", gstem, exts[n - ne]);
		return 1;
	}
	return -1;
}

/* Area-average (box filter) resize to tw x th. SDL_SoftStretchLinear only blends a 2x2 neighbourhood, so shrinking a large
 * cover to 80x80 skips most source pixels and comes out noisy. This weights every source pixel by how much of it lands in
 * each destination pixel (alpha-weighted, so transparent edges don't bleed dark). Returns a new RGBA32 surface. */
static SDL_Surface *area_resize(SDL_Surface *src, int tw, int th)
{
	int sw = src->w, sh = src->h;
	SDL_Surface *dst = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_RGBA32);
	float *tmp = malloc((size_t)sh * tw * 4 * sizeof(float));   /* horizontal pass, premultiplied RGBA */
	if (!dst || !tmp) { free(tmp); if (dst) SDL_FreeSurface(dst); return NULL; }
	float xr = (float)sw / tw, yr = (float)sh / th;
	for (int y = 0; y < sh; y++) {
		const Uint8 *row = (const Uint8 *)src->pixels + (size_t)y * src->pitch;
		for (int x = 0; x < tw; x++) {
			float a0 = x * xr, a1 = a0 + xr, acc[4] = { 0, 0, 0, 0 };
			int i0 = (int)a0, i1 = (int)ceilf(a1); if (i1 > sw) i1 = sw;
			for (int i = i0; i < i1; i++) {
				float w = fminf(a1, i + 1.f) - fmaxf(a0, (float)i), al = row[i * 4 + 3] / 255.f;
				acc[0] += w * row[i * 4] * al; acc[1] += w * row[i * 4 + 1] * al;
				acc[2] += w * row[i * 4 + 2] * al; acc[3] += w * al;
			}
			float *t = tmp + ((size_t)y * tw + x) * 4;
			for (int k = 0; k < 4; k++) t[k] = acc[k] / xr;
		}
	}
	for (int y = 0; y < th; y++) {
		Uint8 *out = (Uint8 *)dst->pixels + (size_t)y * dst->pitch;
		float b0 = y * yr, b1 = b0 + yr;
		int j0 = (int)b0, j1 = (int)ceilf(b1); if (j1 > sh) j1 = sh;
		for (int x = 0; x < tw; x++) {
			float acc[4] = { 0, 0, 0, 0 };
			for (int j = j0; j < j1; j++) {
				float w = fminf(b1, j + 1.f) - fmaxf(b0, (float)j);
				const float *t = tmp + ((size_t)j * tw + x) * 4;
				for (int k = 0; k < 4; k++) acc[k] += w * t[k];
			}
			for (int k = 0; k < 4; k++) acc[k] /= yr;
			float a = acc[3];
			for (int k = 0; k < 3; k++) out[x * 4 + k] = (Uint8)clampi((int)(a > 0.0001f ? acc[k] / a + 0.5f : 0), 0, 255);
			out[x * 4 + 3] = (Uint8)clampi((int)(a * 255.f + 0.5f), 0, 255);
		}
	}
	free(tmp);
	return dst;
}

/* Decoding a cover (PNG/JPEG off the SD card, then the float area-average shrink) takes tens to hundreds of ms on a
 * handheld CPU. Done in the draw path it would freeze the UI each time the cursor lands on a game with artwork. So the heavy
 * part (cover_decode: file -> small surface, no renderer calls) runs on a worker thread and only the cheap part
 * (cover_commit: surface -> texture) on the main thread. Landing on a game waits a few ms first, so scrolling quickly past
 * many games decodes none of them; a result for a game the cursor already left is dropped. */
typedef struct { SDL_Surface *small; int tw, th; } CoverImg;

static void cover_decode(const char *gpath, const char *gstem, CoverImg *out)
{
	memset(out, 0, sizeof(*out));
	for (int i = 0; !out->small; i++) {
		char p[PATH_MAX + 64];
		int r = cover_path(gpath, gstem, i, p, sizeof(p));
		if (r < 0) break;
		if (!r || access(p, R_OK)) continue;
		SDL_Surface *raw = IMG_Load(p), *src, *dst;
		if (!raw) continue;
		if (raw->format->format == SDL_PIXELFORMAT_RGBA32) src = raw;
		else {
			src = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
			SDL_FreeSurface(raw);
			if (!src) continue;
		}
		float c = fminf(COVER / (float)src->w, COVER / (float)src->h);   /* shrink to the slot once, here */
		int tw = clampi((int)(src->w * c), 1, COVER), th = clampi((int)(src->h * c), 1, COVER);
		if (c < 1.f) dst = area_resize(src, tw, th);
		else {
			dst = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_RGBA32);
			if (dst) SDL_SoftStretch(src, NULL, dst, NULL);
		}
		if (dst) { out->small = dst; out->tw = tw; out->th = th; }
		SDL_FreeSurface(src);
	}
}

static SDL_Texture *cover_tex;
static int cover_w, cover_h;
static char cover_key[PL];

static void cover_commit(CoverImg *img)
{
	if (img->small) {
		cover_tex = SDL_CreateTextureFromSurface(ren, img->small);
		cover_w = img->tw; cover_h = img->th;
		SDL_FreeSurface(img->small);
	}
	memset(img, 0, sizeof(*img));
}

#define COVER_DEBOUNCE_MS 70
static int cover_async = 1;                        /* 0 = decode inline (the snapshot tests want the cover in the same frame) */
static pthread_mutex_t cv_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv_cond = PTHREAD_COND_INITIALIZER;
static pthread_t cv_thr;
static int cv_started, cv_has_req, cv_res_ready;
static char cv_req_path[PL], cv_req_stem[PL];
static unsigned cv_req_gen, cv_res_gen;            /* which request a result belongs to */
static CoverImg cv_res;
static unsigned cv_gen;                            /* main thread: generation of the cover currently wanted */
static int cover_loading, cover_posted;            /* a decode for the highlighted game is pending / handed to the worker */
static Uint32 cover_since;                         /* when the highlighted game last changed (debounce) */
static char cv_want_path[PL], cv_want_stem[PL];

static void *cover_worker(void *arg)
{
	(void)arg;
	for (;;) {
		char path[PL], stem[PL];
		unsigned gen;
		CoverImg img;
		pthread_mutex_lock(&cv_mu);
		while (!cv_has_req) pthread_cond_wait(&cv_cond, &cv_mu);
		snprintf(path, sizeof(path), "%s", cv_req_path);
		snprintf(stem, sizeof(stem), "%s", cv_req_stem);
		gen = cv_req_gen;
		cv_has_req = 0;
		pthread_mutex_unlock(&cv_mu);
		cover_decode(path, stem, &img);
		pthread_mutex_lock(&cv_mu);
		if (cv_res_ready && cv_res.small) SDL_FreeSurface(cv_res.small);   /* an older result nobody collected */
		cv_res = img; cv_res_gen = gen; cv_res_ready = 1;
		pthread_mutex_unlock(&cv_mu);
	}
	return NULL;
}

/* main thread, every frame: collect a finished decode, if it is still the one wanted */
static void cover_poll(void)
{
	CoverImg img = { 0 };
	int take = 0;
	pthread_mutex_lock(&cv_mu);
	if (cv_res_ready) {
		if (cv_res_gen == cv_gen && cover_loading) { img = cv_res; take = 1; }
		else if (cv_res.small) SDL_FreeSurface(cv_res.small);            /* the cursor moved on while it decoded */
		memset(&cv_res, 0, sizeof(cv_res));
		cv_res_ready = 0;
	}
	pthread_mutex_unlock(&cv_mu);
	if (take) { cover_commit(&img); cover_loading = 0; }
}

static int cover_exists(const char *gpath, const char *gstem)
{
	char p[PATH_MAX + 64];
	for (int i = 0; ; i++) {
		int r = cover_path(gpath, gstem, i, p, sizeof(p));
		if (r < 0) return 0;
		if (r && !access(p, R_OK)) return 1;
	}
}

static void load_cover(const Game *g)
{
	Uint32 now = SDL_GetTicks();
	if (strcmp(cover_key, g->path)) {                  /* a different game: start over */
		snprintf(cover_key, sizeof(cover_key), "%s", g->path);
		if (cover_tex) { SDL_DestroyTexture(cover_tex); cover_tex = NULL; }
		cv_gen++;
		cover_posted = 0;
		cover_loading = 0;
		snprintf(cv_want_path, sizeof(cv_want_path), "%s", g->path);
		snprintf(cv_want_stem, sizeof(cv_want_stem), "%s", g->stem);
		if (!cover_async) {
			CoverImg img;
			cover_decode(g->path, g->stem, &img);
			cover_commit(&img);
			return;
		}
		if (!cover_exists(g->path, g->stem)) return;   /* no artwork: nothing to wait for, the card shows straight away */
		cover_loading = 1;
		cover_since = now;
	}
	if (!cover_async) return;
	cover_poll();
	if (cover_loading && !cover_posted && now - cover_since >= COVER_DEBOUNCE_MS) {
		if (!cv_started) {
			if (pthread_create(&cv_thr, NULL, cover_worker, NULL)) {   /* no thread: do it here */
				CoverImg img;
				cover_decode(cv_want_path, cv_want_stem, &img);
				cover_commit(&img);
				cover_loading = 0;
				return;
			}
			pthread_detach(cv_thr);
			cv_started = 1;
		}
		pthread_mutex_lock(&cv_mu);
		snprintf(cv_req_path, sizeof(cv_req_path), "%s", cv_want_path);
		snprintf(cv_req_stem, sizeof(cv_req_stem), "%s", cv_want_stem);
		cv_req_gen = cv_gen; cv_has_req = 1;
		pthread_cond_signal(&cv_cond);
		pthread_mutex_unlock(&cv_mu);
		cover_posted = 1;
	}
}

/* ------------------------------------------------------------------ list screen */

#define LIST_TOP 28
#define LIST_X   MARGIN
#define ROW_H    16
#define LIST_VIS 11                          /* 11 rows of 16 = 176 */
#define LIST_RW  132

/* the cover slot of a game with no artwork: a little wall with the game's initials on a block */
static void draw_card(int x, int y, const char *title)
{
	char ini[4];
	int n = 0, start = 1;
	rect(x, y, COVER, COVER, K_BLACK);                   /* the mortar */
	for (int r = 0; r < COVER / BRK_H; r++)
		for (int cx = -(r & 1) * BRK_W / 2; cx < COVER; cx += BRK_W) {
			int x0 = x + cx < x ? x : x + cx, x1 = x + cx + BRK_W - 1;
			if (x1 > x + COVER) x1 = x + COVER;
			if (x1 <= x0) continue;
			rect(x0, y + r * BRK_H, x1 - x0, BRK_H - 1, K_BRICKM);
			rect(x0, y + r * BRK_H, x1 - x0, 1, K_BRICK);
		}
	for (const char *p = title; *p && n < 2; p++) {
		if (isalnum((unsigned char)*p)) { if (start) { ini[n++] = (char)toupper((unsigned char)*p); start = 0; } }
		else start = 1;
	}
	if (!n) ini[n++] = '?';
	ini[n] = 0;
	block(x + (COVER - 48) / 2, y + (COVER - 48) / 2, 48, 1);
	text_ink(ini, 3, x + COVER / 2, y + (COVER - 21) / 2, T_C | T_BOLD);
}

static void draw_preview(const Game *g, int idx)
{
	int px = PANEL_X, py = LIST_TOP + 2;
	char tag[64], line[3][64];
	load_cover(g);
	pshadow(px, py, PANEL_W, PANEL_W, 130);
	pbox(px, py, PANEL_W, PANEL_W, K_PANEL, K_GOLD);
	if (cover_tex) {
		SDL_Rect dst = { px + 4 + (COVER - cover_w) / 2, py + 4 + (COVER - cover_h) / 2, cover_w, cover_h };
		SDL_SetTextureColorMod(cover_tex, 255, 255, 255);
		SDL_RenderCopy(ren, cover_tex, NULL, &dst);
	} else if (cover_loading) {
		rect(px + 4, py + 4, COVER, COVER, K_BRICKD);    /* the cover is being read: an empty slot, not a card that would flash */
	} else {
		draw_card(px + 4, py + 4, g->title);
	}
	int nl = wrap_text(g->title, PANEL_W / PXF_ADV, 3, line);
	int ty = py + PANEL_W + 6;
	for (int i = 0; i < nl; i++, ty += PXF_LINE) text(line[i], 1, K_WHITE, px + PANEL_W / 2, ty, T_C, 255);
	ty += 3;
	snprintf(tag, sizeof(tag), "%s - %d of %d", systems[g->sys].tag, idx + 1, nlst);
	text(tag, 1, K_DIM, px + PANEL_W / 2, ty, T_C, 255);
}

static void draw_list(float dt, Uint32 now)
{
	int pad = 5;
	float target = clampf((float)lsel - (LIST_VIS - 1) / 2.f, 0, fmaxf(0, nlst - LIST_VIS));
	lscroll += (target - lscroll) * (1.f - expf(-dt * 16.f));

	rect_a(LIST_X - 4, LIST_TOP - 2, LIST_RW + 12, (nlst < LIST_VIS ? nlst : LIST_VIS) * ROW_H + 3, K_BLACK, 150);   /* a quiet panel for the rows to sit on */
	SDL_Rect clip = { 0, LIST_TOP, LW, LIST_VIS * ROW_H };
	SDL_RenderSetClipRect(ren, &clip);
	for (int i = 0; i < nlst; i++) {
		int y = LIST_TOP + (int)floorf((i - lscroll) * ROW_H + 0.5f);
		if (y < LIST_TOP - ROW_H || y > LIST_TOP + LIST_VIS * ROW_H) continue;
		const char *label = games[lst[i]].title;
		int on = i == lsel, avail = LIST_RW - 2 * pad;
		if (on) {
			pshadow(LIST_X, y, LIST_RW, ROW_H - 1, 110);
			pbox(LIST_X, y, LIST_RW, ROW_H - 1, K_GOLD, K_GOLDD);
			rect(LIST_X + 2, y + 1, LIST_RW - 4, 1, K_GOLDL);
		} else if (i & 1) {
			rect_a(LIST_X, y, LIST_RW, ROW_H - 1, K_BRICKD, 130);
		}
		int ty = y + (ROW_H - PXF_CAP) / 2, el = (int)(now - sel_since);
		if (on && el >= 700 && text_w(label, 1, 0) > avail) {
			/* marquee: after a short hold, crawl one logical pixel at a time, then loop */
			int over = text_w(label, 1, 0) - avail + 8;
			int off = ((el - 700) / 45) % (over + 20);
			SDL_Rect c2 = { LIST_X + pad, y, avail, ROW_H };
			SDL_RenderSetClipRect(ren, &c2);
			text_ink(label, 1, LIST_X + pad - (off > over ? over : off), ty, T_L);
			SDL_RenderSetClipRect(ren, &clip);
		} else {
			char lab[PL];
			fit_text(label, 1, avail, lab, sizeof(lab));
			if (on) text_ink(lab, 1, LIST_X + pad, ty, T_L);
			else text(lab, 1, K_DIM, LIST_X + pad, ty, T_L, 255);
		}
	}
	SDL_RenderSetClipRect(ren, NULL);

	if (nlst > LIST_VIS) {                                   /* scrollbar */
		int sx = LIST_X + LIST_RW + 3, sh = LIST_VIS * ROW_H - 1;
		int th = clampi(sh * LIST_VIS / nlst, 8, sh);
		int ty = LIST_TOP + (int)((sh - th) * (lscroll / fmaxf(1.f, (float)(nlst - LIST_VIS))));
		rect_a(sx, LIST_TOP, 2, sh, K_BLACK, 140);
		rect(sx, ty, 2, th, K_GOLD);
	}
	draw_preview(&games[lst[lsel]], lsel);
}

/* ------------------------------------------------------------------ frame, navigation, launch */

static void draw_frame(float dt, float t, Uint32 now, float fade)
{
	draw_background(t);
	if (scr == S_MENU) {
		Hint h[] = { { "A", "Select" } };
		draw_header(NULL);
		draw_menu(dt, now);
		draw_footer(h, 1);
	} else if (scr == S_STUB) {
		Hint h[] = { { "B", "Back" } };
		draw_header(MENU_LABEL[msel]);
		draw_stub();
		draw_footer(h, 1);
	} else if (scr == S_HOME) {
		Hint h[] = { { "A", "Open" }, { "B", "Back" } };
		draw_header("Games");
		draw_home(dt, now);
		if (ngames) draw_footer(h, 2);
		else draw_footer(h + 1, 1);                 /* nothing to open: only Back */
	} else {
		Hint h[] = { { "A", "Play" }, { "B", "Back" } };
		const Tile *ct = &tiles[cur_tile];
		draw_header(text_w(tile_name(ct), 1, 0) <= 104 ? tile_name(ct) : tile_tag(ct));   /* between the clock and the battery: the tag when the name is too long */
		draw_list(dt, now);
		draw_footer(h, 2);
	}
	if (fade > 0.f) rect_a(0, 0, LW, LH, K_BLACK, (int)(clampf(fade, 0, 1) * 255));
}

static void open_list(void)
{
	cur_tile = hsel;
	build_list(tiles[cur_tile].sys);
	lsel = 0; lscroll = 0;
	cover_key[0] = 0;
	scr = S_LIST;
}

static void go_home(void)
{
	scr = S_HOME;
	hsel = cur_tile;
}

/* Hands the game to whatever supervises the launcher: system dir, ROM path and core override (empty = the system's own). */
static int launch_game(int gi)
{
	FILE *f;
	mkdir(LAUNCH_DIR, 0755);
	if (!(f = fopen(LAUNCH_FILE, "w"))) return -1;
	fprintf(f, "%s\n%s\n\n", systems[games[gi].sys].dir, games[gi].path);
	return fclose(f) ? -1 : 0;
}

/* returns 1 when a game was started (the launcher should fade out and exit) */
static int handle_action(int act)
{
	if (scr == S_MENU) {
		if (act == A_LEFT)  msel = (msel + NMENU - 1) % NMENU;
		else if (act == A_RIGHT) msel = (msel + 1) % NMENU;
		else if (act == A_UP || act == A_DOWN) msel = (msel + MCOLS) % NMENU;
		else if (act == A_OK) scr = msel == 0 ? S_HOME : S_STUB;
		return 0;
	}
	if (scr == S_STUB) {
		if (act == A_OK || act == A_BACK) scr = S_MENU;
		return 0;
	}
	if (scr == S_HOME) {
		if (act == A_BACK) { scr = S_MENU; return 0; }
		if (!ngames) return 0;
		if (act == A_LEFT || act == A_UP)    hsel = (hsel + ntiles - 1) % ntiles;
		else if (act == A_RIGHT || act == A_DOWN) hsel = (hsel + 1) % ntiles;
		else if (act == A_OK) open_list();
		return 0;
	}
	if (act == A_UP && nlst) lsel = lsel > 0 ? lsel - 1 : nlst - 1;
	else if (act == A_DOWN && nlst) lsel = lsel + 1 < nlst ? lsel + 1 : 0;
	else if (act == A_LEFT && nlst) lsel = lsel - (LIST_VIS - 1) > 0 ? lsel - (LIST_VIS - 1) : 0;
	else if (act == A_RIGHT && nlst) lsel = lsel + (LIST_VIS - 1) < nlst - 1 ? lsel + (LIST_VIS - 1) : nlst - 1;
	else if (act == A_BACK) go_home();
	else if (act == A_OK && nlst) return launch_game(lst[lsel]) == 0;
	return 0;
}

/* ------------------------------------------------------------------ video out */

static Uint32 fb_open(void)
{
	struct fb_fix_screeninfo fix;
	struct fb_var_screeninfo var;
	Uint32 fmt;
	const char *force = getenv("BRICKOS_UI_VIDEO");

	if (force && !strcmp(force, "sdl")) return 0;
	for (int i = 0; i < 10 && fb_fd < 0; i++) {
		fb_fd = open("/dev/fb0", O_RDWR);
		if (fb_fd < 0) usleep(100000);
	}
	if (fb_fd < 0) return 0;
	if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &fix) || ioctl(fb_fd, FBIOGET_VSCREENINFO, &var)) goto fail;
	if (var.bits_per_pixel != 32) goto fail;
	if (var.red.offset == 16 && var.blue.offset == 0) fmt = SDL_PIXELFORMAT_ARGB8888;
	else if (var.red.offset == 0 && var.blue.offset == 16) fmt = SDL_PIXELFORMAT_ABGR8888;
	else goto fail;

	fb_len = fix.smem_len;
	fb_map = mmap(NULL, fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
	if (fb_map == MAP_FAILED) { fb_map = NULL; goto fail; }

	OW = (int)var.xres; OH = (int)var.yres;
	fb_stride = (int)fix.line_length;
	UI_SCALE = clampi((OW < OH ? OW : OH) / LW, 1, 16);
	fb_xoff = (OW - LW * UI_SCALE) / 2;
	fb_yoff = (OH - LH * UI_SCALE) / 2;
	if (fb_xoff < 0) fb_xoff = 0;
	if (fb_yoff < 0) fb_yoff = 0;
	fb_row = malloc((size_t)LW * UI_SCALE * 4);
	fb_prev = malloc((size_t)LW * LH * 4);
	if (!fb_row || !fb_prev) { free(fb_row); free(fb_prev); fb_row = fb_prev = NULL; goto fail; }
	fb_dirty = 1;

	var.yoffset = 0;
	ioctl(fb_fd, FBIOPAN_DISPLAY, &var);
	memset(fb_map, 0, fb_len);              /* black borders, once */
	return fmt;
fail:
	if (fb_map) { munmap(fb_map, fb_len); fb_map = NULL; }
	close(fb_fd); fb_fd = -1;
	return 0;
}

/* Nearest-neighbour integer upscale of the canvas into the framebuffer. The framebuffer is slow, uncached memory, so only
 * canvas rows that differ from the previous frame are upscaled and written; the picture on screen is exactly the same. */
static void present_fb(void)
{
	const int S = UI_SCALE;
	SDL_LockSurface(canvas);
	for (int y = 0; y < LH; y++) {
		const Uint32 *src = (const Uint32 *)((const Uint8 *)canvas->pixels + y * canvas->pitch);
		Uint32 *prev = fb_prev + (size_t)y * LW;
		Uint32 *d = fb_row;
		if (!fb_dirty && !memcmp(prev, src, (size_t)LW * 4)) continue;
		memcpy(prev, src, (size_t)LW * 4);
		for (int x = 0; x < LW; x++) {
			Uint32 px = src[x];
			for (int k = 0; k < S; k++) *d++ = px;
		}
		for (int k = 0; k < S; k++) {
			int dy = fb_yoff + y * S + k;
			if (dy >= OH) break;
			memcpy(fb_map + (size_t)dy * fb_stride + (size_t)fb_xoff * 4, fb_row, (size_t)LW * S * 4);
		}
	}
	SDL_UnlockSurface(canvas);
	fb_dirty = 0;
}

#ifndef CANVAS_SYNC
#define CANVAS_SYNC() ((void)0)                /* the test stand-in has to copy its frame into canvas first */
#endif

static void present(void)
{
	if (fb_map) { present_fb(); return; }
	SDL_UpdateTexture(pres_tex, NULL, canvas->pixels, canvas->pitch);
	SDL_RenderClear(pres_ren);
	SDL_RenderCopy(pres_ren, pres_tex, NULL, NULL);
	SDL_RenderPresent(pres_ren);
}

static int ui_init(void)
{
	SDL_RendererInfo ri;
	Uint32 fmt = fb_open();

	if (fmt) {
		/* no video subsystem at all: we only need timers + the (unused) event queue */
		if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_EVENTS) < 0) { fprintf(stderr, "brickos-ui: SDL_Init: %s\n", SDL_GetError()); return -1; }
	} else {
		if (SDL_Init(SDL_INIT_VIDEO) < 0) { fprintf(stderr, "brickos-ui: SDL_Init: %s\n", SDL_GetError()); return -1; }
		fmt = SDL_PIXELFORMAT_ARGB8888;
	}
	IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");       /* nearest-neighbour: hard pixels */

	if (!fb_map) {
		/* fallback: GL only ever sees one 240x240 texture and one quad */
		win = SDL_CreateWindow("BrickOS", 0, 0, 0, 0, SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_OPENGL);
		if (!win) { fprintf(stderr, "brickos-ui: window: %s\n", SDL_GetError()); return -1; }
		pres_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
		if (!pres_ren) pres_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
		if (!pres_ren) { fprintf(stderr, "brickos-ui: renderer: %s\n", SDL_GetError()); return -1; }
		if (!SDL_GetRendererInfo(pres_ren, &ri)) have_vsync = !!(ri.flags & SDL_RENDERER_PRESENTVSYNC);
		SDL_GetRendererOutputSize(pres_ren, &OW, &OH);
		SDL_ShowCursor(SDL_DISABLE);
		SDL_RenderSetLogicalSize(pres_ren, LW, LH);          /* whole-number scale only; anything else is centred with black borders */
		UI_SCALE = clampi((OW < OH ? OW : OH) / LW, 1, 16);
		SDL_RenderSetIntegerScale(pres_ren, (OW < OH ? OW : OH) >= LW);
		pres_tex = SDL_CreateTexture(pres_ren, fmt, SDL_TEXTUREACCESS_STREAMING, LW, LH);
		if (!pres_tex) { fprintf(stderr, "brickos-ui: texture: %s\n", SDL_GetError()); return -1; }
	}

	canvas = SDL_CreateRGBSurfaceWithFormat(0, LW, LH, 32, fmt);
	if (!canvas) { fprintf(stderr, "brickos-ui: canvas: %s\n", SDL_GetError()); return -1; }
	ren = SDL_CreateSoftwareRenderer(canvas);
	if (!ren) { fprintf(stderr, "brickos-ui: renderer: %s\n", SDL_GetError()); return -1; }
	SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

	bake_font();
	bake_icons();
	bake_bg();
	if (!tex_font) { fprintf(stderr, "brickos-ui: font atlas failed\n"); return -1; }

	scan_input();
	scan_roms();
	update_battery(0);
	return 0;
}

int main(void)
{
	if (ui_init()) return 1;
	input_map_load();

	Uint32 prev = SDL_GetTicks();
	float t = 0, fade = 1.f;
	int quit = 0, last_sel = -1, last_scr = -1;
	for (;;) {
		SDL_Event e;
		while (SDL_PollEvent(&e))
			if (e.type == SDL_QUIT) goto out;

		Uint32 now = SDL_GetTicks();
		float dt = clampf((now - prev) / 1000.f, 0.001f, 0.1f);
		prev = now; t += dt;
		update_battery(now);

		if (!quit && handle_action(poll_input(now))) quit = 1;

		int cur = scr == S_MENU ? msel : scr == S_HOME ? hsel : scr == S_LIST ? lsel : 0;
		if (cur != last_sel || scr != last_scr) { last_sel = cur; last_scr = scr; sel_since = now; }

		if (fade > 0.f && !quit) fade = fmaxf(0.f, fade - dt * 3.f);
		if (quit) {
			fade += dt * 4.f;
			if (fade >= 1.f) break;
		}

		SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
		SDL_RenderClear(ren);
		draw_frame(dt, t, now, fade);
		present();
		/* cap at ~60fps; only the SDL fallback with real vsync paces itself */
		if (!have_vsync) {
			Uint32 spent = SDL_GetTicks() - now;
			if (spent < 16) SDL_Delay(16 - spent);
		}
	}
out:
	free_games(); free(lst);
	SDL_DestroyRenderer(ren);
	if (pres_tex) SDL_DestroyTexture(pres_tex);
	if (pres_ren) SDL_DestroyRenderer(pres_ren);
	if (win) SDL_DestroyWindow(win);
	if (canvas) SDL_FreeSurface(canvas);
	if (fb_map) munmap(fb_map, fb_len);
	if (fb_fd >= 0) close(fb_fd);
	free(fb_row); free(fb_prev);
	IMG_Quit();
	SDL_Quit();
	return 0;
}
