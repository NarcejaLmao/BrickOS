#include "SDL.h"
#include "SDL_image.h"
#include <stdio.h>

int mock_out_w = 720, mock_out_h = 720;
Uint32 mock_ticks;

#define LWM 240
static int LW_ = 0, LH_ = 0, intscale = 0, clip_on;
static SDL_Rect clip;
static Uint8 *fb;           /* logical canvas, RGB */
static Uint8 dr, dg, db, da;

int SDL_Init(Uint32 f) { (void)f; return 0; }
void SDL_Quit(void) {}
const char *SDL_GetError(void) { return "mock"; }
SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 f) { (void)t;(void)x;(void)y;(void)w;(void)h;(void)f; return calloc(1, sizeof(SDL_Window)); }
void SDL_DestroyWindow(SDL_Window *w) { free(w); }
int SDL_SetHint(const char *n, const char *v) { (void)n;(void)v; return 1; }
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, int i, Uint32 f) { (void)w;(void)i;(void)f; return calloc(1, sizeof(SDL_Renderer)); }
void SDL_DestroyRenderer(SDL_Renderer *r) { free(r); }
int SDL_GetRendererInfo(SDL_Renderer *r, SDL_RendererInfo *i) { (void)r; i->flags = SDL_RENDERER_PRESENTVSYNC; return 0; }
int SDL_GetRendererOutputSize(SDL_Renderer *r, int *w, int *h) { (void)r; *w = mock_out_w; *h = mock_out_h; return 0; }
int SDL_ShowCursor(int t) { return t; }
int SDL_RenderSetLogicalSize(SDL_Renderer *r, int w, int h) { (void)r; LW_ = w; LH_ = h; free(fb); fb = calloc(w * h, 3); return 0; }
int SDL_RenderSetIntegerScale(SDL_Renderer *r, int e) { (void)r; intscale = e; return 0; }
int SDL_SetRenderDrawBlendMode(SDL_Renderer *r, int m) { (void)r;(void)m; return 0; }

SDL_Surface *SDL_CreateRGBSurfaceWithFormat(Uint32 fl, int w, int h, int d, Uint32 fmt)
{
	(void)fl;(void)d;
	SDL_Surface *s = calloc(1, sizeof(*s));
	s->fmt_store.format = fmt; s->format = &s->fmt_store;
	s->w = w; s->h = h; s->pitch = w * 4; s->pixels = calloc(w * h, 4);
	return s;
}
SDL_Surface *SDL_ConvertSurfaceFormat(SDL_Surface *s, Uint32 fmt, Uint32 fl)
{
	SDL_Surface *d = SDL_CreateRGBSurfaceWithFormat(0, s->w, s->h, 32, fmt);
	(void)fl; memcpy(d->pixels, s->pixels, s->w * s->h * 4); return d;
}
void SDL_FreeSurface(SDL_Surface *s) { if (s) { free(s->pixels); free(s); } }
int SDL_LockSurface(SDL_Surface *s) { (void)s; return 0; }
void SDL_UnlockSurface(SDL_Surface *s) { (void)s; }
int SDL_FillRect(SDL_Surface *s, const SDL_Rect *r, Uint32 c) { (void)r; memset(s->pixels, c, s->w * s->h * 4); return 0; }
Uint32 SDL_MapRGB(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b)
{	/* bytes in memory are R,G,B,A like every other surface in this stand-in */
	(void)f; Uint32 v; Uint8 p[4] = { r, g, b, 255 }; memcpy(&v, p, 4); return v;
}
int SDL_SetSurfaceBlendMode(SDL_Surface *s, int m) { (void)s; (void)m; return 0; }
int SDL_BlitSurface(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, SDL_Rect *dr)
{	/* unscaled copy at dr->x,dr->y, clipped to d; alpha-blended over d */
	int sx = sr ? sr->x : 0, sy = sr ? sr->y : 0, w = sr ? sr->w : s->w, h = sr ? sr->h : s->h;
	int dx = dr ? dr->x : 0, dy = dr ? dr->y : 0;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		int tx = dx + x, ty = dy + y;
		if (tx < 0 || ty < 0 || tx >= d->w || ty >= d->h || sx + x >= s->w || sy + y >= s->h) continue;
		Uint8 *a = (Uint8 *)s->pixels + ((sy + y) * s->w + sx + x) * 4, *b = (Uint8 *)d->pixels + (ty * d->w + tx) * 4;
		for (int k = 0; k < 3; k++) b[k] = (Uint8)((a[k] * a[3] + b[k] * (255 - a[3])) / 255);
		b[3] = 255;
	}
	return 0;
}
int SDL_SoftStretch(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, const SDL_Rect *dr)
{
	(void)sr;(void)dr;
	for (int y = 0; y < d->h; y++) for (int x = 0; x < d->w; x++)
		((Uint32 *)d->pixels)[y * d->w + x] = ((Uint32 *)s->pixels)[(y * s->h / d->h) * s->w + (x * s->w / d->w)];
	return 0;
}
int SDL_SoftStretchLinear(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, const SDL_Rect *dr)
{	/* box filter: good enough for a stand-in */
	(void)sr;(void)dr;
	for (int y = 0; y < d->h; y++) for (int x = 0; x < d->w; x++) {
		int x0 = x * s->w / d->w, x1 = (x + 1) * s->w / d->w, y0 = y * s->h / d->h, y1 = (y + 1) * s->h / d->h, n = 0, a[4] = {0};
		if (x1 <= x0) x1 = x0 + 1; if (y1 <= y0) y1 = y0 + 1;
		for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
			Uint8 *p = (Uint8 *)s->pixels + (yy * s->w + xx) * 4; for (int k = 0; k < 4; k++) a[k] += p[k]; n++; }
		Uint8 *o = (Uint8 *)d->pixels + (y * d->w + x) * 4; for (int k = 0; k < 4; k++) o[k] = a[k] / n;
	}
	return 0;
}
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *r, SDL_Surface *s)
{
	(void)r;
	SDL_Texture *t = calloc(1, sizeof(*t));
	t->w = s->w; t->h = s->h; t->rgba = malloc(s->w * s->h * 4);
	for (int y = 0; y < s->h; y++) memcpy(t->rgba + y * s->w * 4, (Uint8 *)s->pixels + y * s->pitch, s->w * 4);
	t->cr = t->cg = t->cb = t->ca = 255;
	return t;
}
SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 fmt, int access, int w, int h)
{ (void)r; (void)fmt; (void)access; SDL_Texture *t = calloc(1, sizeof(*t)); t->w=w; t->h=h; t->rgba=calloc((size_t)w*h, 4); t->cr=t->cg=t->cb=t->ca=255; return t; }
SDL_Renderer *SDL_CreateSoftwareRenderer(SDL_Surface *s) { (void)s; return calloc(1, sizeof(SDL_Renderer)); }
int SDL_UpdateTexture(SDL_Texture *t, const SDL_Rect *r, const void *pixels, int pitch)
{ (void)r; if (t && pixels) memcpy(t->rgba, pixels, (size_t)pitch*t->h); return 0; }
void SDL_DestroyTexture(SDL_Texture *t) { if (t) { free(t->rgba); free(t); } }
int SDL_SetTextureBlendMode(SDL_Texture *t, int m) { (void)t;(void)m; return 0; }
int SDL_SetTextureColorMod(SDL_Texture *t, Uint8 r, Uint8 g, Uint8 b) { t->cr = r; t->cg = g; t->cb = b; return 0; }
int SDL_SetTextureAlphaMod(SDL_Texture *t, Uint8 a) { t->ca = a; return 0; }

static void blend(int x, int y, int r, int g, int b, int a)
{
	if (x < 0 || y < 0 || x >= LW_ || y >= LH_) return;
	if (clip_on && (x < clip.x || y < clip.y || x >= clip.x + clip.w || y >= clip.y + clip.h)) return;
	Uint8 *p = fb + (y * LW_ + x) * 3;
	p[0] = (r * a + p[0] * (255 - a)) / 255; p[1] = (g * a + p[1] * (255 - a)) / 255; p[2] = (b * a + p[2] * (255 - a)) / 255;
}
int SDL_RenderCopy(SDL_Renderer *rr, SDL_Texture *t, const SDL_Rect *s, const SDL_Rect *d)
{
	(void)rr;
	SDL_Rect sr = s ? *s : (SDL_Rect){ 0, 0, t->w, t->h };
	SDL_Rect dd = d ? *d : (SDL_Rect){ 0, 0, LW_, LH_ };
	for (int y = 0; y < dd.h; y++) for (int x = 0; x < dd.w; x++) {
		int sx = sr.x + x * sr.w / dd.w, sy = sr.y + y * sr.h / dd.h;
		Uint8 *p = t->rgba + (sy * t->w + sx) * 4;
		blend(dd.x + x, dd.y + y, p[0] * t->cr / 255, p[1] * t->cg / 255, p[2] * t->cb / 255, p[3] * t->ca / 255);
	}
	return 0;
}
int SDL_SetRenderDrawColor(SDL_Renderer *r, Uint8 R, Uint8 G, Uint8 B, Uint8 A) { (void)r; dr = R; dg = G; db = B; da = A; return 0; }
int SDL_RenderFillRect(SDL_Renderer *r, const SDL_Rect *rc)
{
	(void)r;
	for (int y = rc->y; y < rc->y + rc->h; y++) for (int x = rc->x; x < rc->x + rc->w; x++) blend(x, y, dr, dg, db, da);
	return 0;
}
int SDL_RenderSetClipRect(SDL_Renderer *r, const SDL_Rect *rc) { (void)r; clip_on = rc != NULL; if (rc) clip = *rc; return 0; }
int SDL_RenderClear(SDL_Renderer *r) { (void)r; for (int i = 0; i < LW_ * LH_; i++) { fb[i*3] = dr; fb[i*3+1] = dg; fb[i*3+2] = db; } return 0; }
void SDL_RenderPresent(SDL_Renderer *r) { (void)r; }
Uint32 SDL_GetTicks(void) { return mock_ticks; }
void SDL_Delay(Uint32 ms) { (void)ms; }
int SDL_PollEvent(SDL_Event *e) { (void)e; return 0; }
void SDL_GetVersion(SDL_version *v) { v->major = 2; v->minor = 30; v->patch = 0; }
int IMG_Init(int f) { return f; }
void IMG_Quit(void) {}
const SDL_version *IMG_Linked_Version(void) { static SDL_version v = { 2, 8, 2 }; return &v; }
SDL_Surface *IMG_Load(const char *path)      /* test covers are PPM (P6) data in a .png-named file */
{
	FILE *f = fopen(path, "rb"); int w, h, m;
	if (!f || fscanf(f, "P6 %d %d %d", &w, &h, &m) != 3) { if (f) fclose(f); return NULL; }
	fgetc(f);
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, 1);
	for (int i = 0; i < w * h; i++) { Uint8 *p = (Uint8 *)s->pixels + i * 4; if (fread(p, 1, 3, f) != 3) break; p[3] = 255; }
	fclose(f);
	return s;
}

/* write the logical canvas scaled by the real integer factor, as a PPM */
void mock_dump(const char *path)
{
	int m = mock_out_w < mock_out_h ? mock_out_w : mock_out_h, k = m / LW_;
	if (k < 1) k = 1;
	FILE *f = fopen(path, "wb");
	int W = LW_ * k, H = LH_ * k;
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) fwrite(fb + ((y / k) * LW_ + x / k) * 3, 1, 3, f);
	fclose(f);
	(void)intscale;
}

void mock_copy_to_surface(SDL_Surface *s)
{
	for (int y = 0; y < LH_ && y < s->h; y++)
		for (int x = 0; x < LW_ && x < s->w; x++) {
			const Uint8 *p = fb + (y * LW_ + x) * 3;
			((Uint32 *)((Uint8 *)s->pixels + y * s->pitch))[x] = p[0] | (p[1] << 8) | (p[2] << 16) | 0xff000000u;
		}
}
