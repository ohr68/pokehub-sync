#include "games.h"

#include <stdlib.h>
#include <string.h>

#define TITLE_HIGH 0x00040000

// The games' title ids (all start with 00040000), as the console lists them.
static const PokemonGame POKEMON_GAMES[] = {
	{ 0x00055D00, "Pokémon X", "game-pokemon-x", true, 0x65600 },
	{ 0x00055E00, "Pokémon Y", "game-pokemon-y", true, 0x65600 },
	{ 0x0011C400, "Pokémon Omega Ruby", "game-pokemon-omega-ruby", false, 0x76000 },
	{ 0x0011C500, "Pokémon Alpha Sapphire", "game-pokemon-alpha-sapphire", false, 0x76000 },
	{ 0x00164800, "Pokémon Sun", "game-pokemon-sun", true, 0x6BE00 },
	{ 0x00175E00, "Pokémon Moon", "game-pokemon-moon", true, 0x6BE00 },
	{ 0x001B5000, "Pokémon Ultra Sun", "game-pokemon-ultra-sun", true, 0x6CC00 },
	{ 0x001B5100, "Pokémon Ultra Moon", "game-pokemon-ultra-moon", true, 0x6CC00 },
};

static const PokemonGame* findPokemonGame(u64 titleId) {
	if ((u32)(titleId >> 32) != TITLE_HIGH) return NULL;

	for (size_t i = 0; i < sizeof(POKEMON_GAMES) / sizeof(POKEMON_GAMES[0]); i++) {
		if (POKEMON_GAMES[i].titleLow == (u32)titleId) return &POKEMON_GAMES[i];
	}
	return NULL;
}

// ---- Icons ---------------------------------------------------------------------------------

// A title's banner file (SMDH): titles in 16 languages, settings, then a 24×24 and a 48×48 icon.
// The large icon is RGB565, already in the GPU's 8×8 tiles.
#define SMDH_SIZE 0x36C0
#define SMDH_LARGE_ICON 0x24C0
#define ICON_SIZE 48
#define TEXTURE_SIZE 64

// The 48×48 icon sits in a 64×64 texture: (left, top, right, bottom), with the texture's rows
// counted from the bottom.
static const Tex3DS_SubTexture ICON_AREA = {
	ICON_SIZE, ICON_SIZE,
	0.0f, ICON_SIZE / (float)TEXTURE_SIZE,
	ICON_SIZE / (float)TEXTURE_SIZE, 0.0f,
};

static bool loadIcon(FoundGame* found) {
	// The title's content (its ExeFS) holds the banner in a file named "icon".
	u32 archivePath[4] = { found->game->titleLow, TITLE_HIGH, found->media, 0 };
	static const u32 iconPath[5] = { 0, 0, 2, 0x6E6F6369 /* "icon" */, 0 };
	Handle file;

	Result result = FSUSER_OpenFileDirectly(&file, ARCHIVE_SAVEDATA_AND_CONTENT,
		(FS_Path){ PATH_BINARY, sizeof(archivePath), archivePath },
		(FS_Path){ PATH_BINARY, sizeof(iconPath), iconPath },
		FS_OPEN_READ, 0);
	if (R_FAILED(result)) return false;

	u8* smdh = malloc(SMDH_SIZE);
	u32 read = 0;
	bool ok = smdh && R_SUCCEEDED(FSFILE_Read(file, &read, 0, smdh, SMDH_SIZE)) && read == SMDH_SIZE &&
		memcmp(smdh, "SMDH", 4) == 0;
	FSFILE_Close(file);

	C3D_Tex* texture = ok ? malloc(sizeof(C3D_Tex)) : NULL;
	if (texture && C3D_TexInit(texture, TEXTURE_SIZE, TEXTURE_SIZE, GPU_RGB565)) {
		memset(texture->data, 0, texture->size);
		// Each row of tiles (8 pixels high) is 48 pixels wide in the banner and 64 in the
		// texture; the icon goes in the texture's top rows, which come last in memory.
		const u16* from = (const u16*)(smdh + SMDH_LARGE_ICON);
		u16* to = (u16*)texture->data + (TEXTURE_SIZE - ICON_SIZE) * TEXTURE_SIZE;
		for (int row = 0; row < ICON_SIZE; row += 8) {
			memcpy(to, from, ICON_SIZE * 8 * sizeof(u16));
			from += ICON_SIZE * 8;
			to += TEXTURE_SIZE * 8;
		}
		C3D_TexFlush(texture);
		found->icon = (C2D_Image){ texture, &ICON_AREA };
	} else {
		free(texture);
		ok = false;
	}

	free(smdh);
	return ok;
}

// ---- Listing -------------------------------------------------------------------------------

// The Pokémon games on one medium (the cartridge slot or the SD card).
static int listGames(FS_MediaType media, FoundGame* found, int count) {
	u32 titleCount = 0;
	if (R_FAILED(AM_GetTitleCount(media, &titleCount)) || titleCount == 0) return count;

	u64* titles = malloc(titleCount * sizeof(u64));
	if (!titles) return count;

	u32 read = 0;
	if (R_SUCCEEDED(AM_GetTitleList(&read, media, titleCount, titles))) {
		for (u32 i = 0; i < read && count < MAX_GAMES; i++) {
			const PokemonGame* game = findPokemonGame(titles[i]);
			if (!game) continue;

			found[count] = (FoundGame){ .game = game, .media = media };
			found[count].hasIcon = loadIcon(&found[count]);
			count++;
		}
	}

	free(titles);
	return count;
}

int findGames(FoundGame* found) {
	int count = listGames(MEDIATYPE_GAME_CARD, found, 0);
	return listGames(MEDIATYPE_SD, found, count);
}

void freeGames(FoundGame* found, int count) {
	for (int i = 0; i < count; i++) {
		if (!found[i].hasIcon) continue;
		C3D_TexDelete(found[i].icon.tex);
		free(found[i].icon.tex);
		found[i].hasIcon = false;
	}
}

// ---- Saves ---------------------------------------------------------------------------------

u32 readSave(const FoundGame* found, u8** out, Result* error) {
	u32 path[3] = { found->media, found->game->titleLow, TITLE_HIGH };
	FS_Archive archive;
	Handle file;
	u64 size = 0;
	u32 read = 0;

	*out = NULL;
	*error = FSUSER_OpenArchive(&archive, ARCHIVE_USER_SAVEDATA, (FS_Path){ PATH_BINARY, sizeof(path), path });
	if (R_FAILED(*error)) return 0;

	*error = FSUSER_OpenFile(&file, archive, fsMakePath(PATH_ASCII, "/main"), FS_OPEN_READ, 0);
	if (R_SUCCEEDED(*error)) {
		*error = FSFILE_GetSize(file, &size);

		if (R_SUCCEEDED(*error) && size > 0 && size <= 0x100000) {
			*out = malloc((size_t)size);
			if (*out) *error = FSFILE_Read(file, &read, 0, *out, (u32)size);
		}
		FSFILE_Close(file);
	}

	FSUSER_CloseArchive(archive);

	if (R_FAILED(*error) || read != size) {
		free(*out);
		*out = NULL;
		return 0;
	}
	return read;
}
