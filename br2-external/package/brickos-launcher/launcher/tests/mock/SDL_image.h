#ifndef MOCK_SDL_IMAGE_H
#define MOCK_SDL_IMAGE_H
#include "SDL.h"
#define IMG_INIT_PNG 1
#define IMG_INIT_JPG 2
int IMG_Init(int f); void IMG_Quit(void);
SDL_Surface *IMG_Load(const char *p);
const SDL_version *IMG_Linked_Version(void);
#endif
