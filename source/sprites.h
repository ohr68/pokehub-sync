// Pictures from PNG files on the SD card (the shop's, cached there), as citro2d images.
#pragma once

#include <3ds.h>
#include <citro2d.h>

typedef struct {
	C3D_Tex texture;
	Tex3DS_SubTexture area;
	C2D_Image image;
	bool loaded;
} Sprite;

// Decodes a PNG of at most 128×128 into `sprite`. Call it on the drawing thread.
bool spriteLoad(Sprite* sprite, const char* path);
void spriteFree(Sprite* sprite);
