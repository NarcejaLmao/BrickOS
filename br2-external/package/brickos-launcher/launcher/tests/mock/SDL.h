/* Minimal software stand-in for the slice of SDL2 Xenon uses, so the
 * launcher can be compiled and screenshotted on a PC without SDL installed.
 * Not a general SDL replacement. */
#ifndef MOCK_SDL_H
#define MOCK_SDL_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t Uint8; typedef uint32_t Uint32;
typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct { Uint8 r, g, b, a; } SDL_Color;
typedef struct { Uint32 format; } SDL_PixelFormat;
typedef struct SDL_Surface { int w, h, pitch; void *pixels; SDL_PixelFormat *format; SDL_PixelFormat fmt_store; } SDL_Surface;
typedef struct SDL_Texture { int w, h; Uint8 *rgba; Uint8 cr, cg, cb, ca; } SDL_Texture;
typedef struct SDL_Window { int dummy; } SDL_Window;
typedef struct SDL_Renderer { int dummy; } SDL_Renderer;
typedef struct { Uint32 flags; } SDL_RendererInfo;
typedef struct { Uint8 major, minor, patch; } SDL_version;
typedef struct { Uint32 type; } SDL_Event;

#define SDL_INIT_VIDEO 1
#define SDL_INIT_TIMER 2
#define SDL_INIT_EVENTS 4
#define SDL_WINDOW_FULLSCREEN_DESKTOP 1
#define SDL_WINDOW_OPENGL 2
#define SDL_RENDERER_SOFTWARE 1
#define SDL_RENDERER_ACCELERATED 2
#define SDL_RENDERER_PRESENTVSYNC 4
#define SDL_HINT_RENDER_SCALE_QUALITY "SDL_RENDER_SCALE_QUALITY"
#define SDL_DISABLE 0
#define SDL_TRUE 1
#define SDL_BLENDMODE_BLEND 1
#define SDL_PIXELFORMAT_RGBA32 1
#define SDL_PIXELFORMAT_ARGB8888 2
#define SDL_PIXELFORMAT_ABGR8888 3
#define SDL_TEXTUREACCESS_STREAMING 1
#define SDL_QUIT 0x100

/* test controls */
extern int mock_out_w, mock_out_h;
extern Uint32 mock_ticks;
void mock_dump(const char *path);
void mock_copy_to_surface(SDL_Surface *s);   /* rendered frame -> 32-bit surface (for testing the framebuffer path) */

int SDL_Init(Uint32 f); void SDL_Quit(void); const char *SDL_GetError(void);
SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 f);
void SDL_DestroyWindow(SDL_Window *w);
int SDL_SetHint(const char *n, const char *v);
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, int i, Uint32 f);
void SDL_DestroyRenderer(SDL_Renderer *r);
int SDL_GetRendererInfo(SDL_Renderer *r, SDL_RendererInfo *i);
int SDL_GetRendererOutputSize(SDL_Renderer *r, int *w, int *h);
int SDL_ShowCursor(int t);
int SDL_RenderSetLogicalSize(SDL_Renderer *r, int w, int h);
int SDL_RenderSetIntegerScale(SDL_Renderer *r, int e);
int SDL_SetRenderDrawBlendMode(SDL_Renderer *r, int m);
SDL_Surface *SDL_CreateRGBSurfaceWithFormat(Uint32 fl, int w, int h, int d, Uint32 fmt);
SDL_Surface *SDL_ConvertSurfaceFormat(SDL_Surface *s, Uint32 fmt, Uint32 fl);
void SDL_FreeSurface(SDL_Surface *s);
int SDL_LockSurface(SDL_Surface *s); void SDL_UnlockSurface(SDL_Surface *s);
int SDL_FillRect(SDL_Surface *s, const SDL_Rect *r, Uint32 c);
Uint32 SDL_MapRGB(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b);
int SDL_SetSurfaceBlendMode(SDL_Surface *s, int m);
int SDL_BlitSurface(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, SDL_Rect *dr);
int SDL_SoftStretch(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, const SDL_Rect *dr);
int SDL_SoftStretchLinear(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, const SDL_Rect *dr);
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *r, SDL_Surface *s);
SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 fmt, int access, int w, int h);
SDL_Renderer *SDL_CreateSoftwareRenderer(SDL_Surface *s);
int SDL_UpdateTexture(SDL_Texture *t, const SDL_Rect *r, const void *pixels, int pitch);
void SDL_DestroyTexture(SDL_Texture *t);
int SDL_SetTextureBlendMode(SDL_Texture *t, int m);
int SDL_SetTextureColorMod(SDL_Texture *t, Uint8 r, Uint8 g, Uint8 b);
int SDL_SetTextureAlphaMod(SDL_Texture *t, Uint8 a);
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *s, const SDL_Rect *d);
int SDL_SetRenderDrawColor(SDL_Renderer *r, Uint8 R, Uint8 G, Uint8 B, Uint8 A);
int SDL_RenderFillRect(SDL_Renderer *r, const SDL_Rect *rc);
int SDL_RenderSetClipRect(SDL_Renderer *r, const SDL_Rect *rc);
int SDL_RenderClear(SDL_Renderer *r);
void SDL_RenderPresent(SDL_Renderer *r);
Uint32 SDL_GetTicks(void); void SDL_Delay(Uint32 ms);
int SDL_PollEvent(SDL_Event *e);
void SDL_GetVersion(SDL_version *v);
#endif
