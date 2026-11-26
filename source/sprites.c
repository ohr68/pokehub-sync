#include "sprites.h"

#include <png.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIDE 128

// The GPU keeps textures in 8×8 tiles, with the pixels of each tile in Z order.
static u32 tiledOffset(u32 x, u32 y, u32 width) {
	u32 tile = ((y >> 3) * (width >> 3) + (x >> 3)) << 6;
	u32 inTile = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
	return tile + inTile;
}

static u32 textureSide(u32 side) {
	u32 texture = 8;
	while (texture < side) texture <<= 1;
	return texture;
}

bool spriteLoad(Sprite* sprite, const char* path) {
	memset(sprite, 0, sizeof(*sprite));

	png_image png;
	memset(&png, 0, sizeof(png));
	png.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_file(&png, path)) return false;

	png.format = PNG_FORMAT_RGBA;
	if (png.width == 0 || png.height == 0 || png.width > MAX_SIDE || png.height > MAX_SIDE) {
		png_image_free(&png);
		return false;
	}

	u8* pixels = malloc(PNG_IMAGE_SIZE(png));
	if (!pixels || !png_image_finish_read(&png, NULL, pixels, 0, NULL)) {
		free(pixels);
		png_image_free(&png);
		return false;
	}

	u32 width = textureSide(png.width), height = textureSide(png.height);
	if (!C3D_TexInit(&sprite->texture, width, height, GPU_RGBA8)) {
		free(pixels);
		return false;
	}
	memset(sprite->texture.data, 0, sprite->texture.size);

	// RGBA from the PNG; the GPU's RGBA8 reads each pixel as one word, 0xRRGGBBAA.
	u32* data = sprite->texture.data;
	for (u32 y = 0; y < png.height; y++) {
		for (u32 x = 0; x < png.width; x++) {
			const u8* p = pixels + (y * png.width + x) * 4;
			data[tiledOffset(x, y, width)] = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
		}
	}
	free(pixels);
	C3D_TexFlush(&sprite->texture);
	C3D_TexSetFilter(&sprite->texture, GPU_NEAREST, GPU_NEAREST);

	// The picture sits in the texture's top-left corner, rows counted from the top.
	sprite->area = (Tex3DS_SubTexture){
		png.width, png.height,
		0.0f, 1.0f,
		png.width / (float)width, 1.0f - png.height / (float)height,
	};
	sprite->image = (C2D_Image){ &sprite->texture, &sprite->area };
	sprite->loaded = true;
	return true;
}

void spriteFree(Sprite* sprite) {
	if (sprite->loaded) C3D_TexDelete(&sprite->texture);
	sprite->loaded = false;
}
