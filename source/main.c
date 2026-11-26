// PokeHub Sync: sends the saves of the Pokemon games on a 3DS to PokeHub.
//
// Lists the Pokemon games on the console, on the cartridge or installed, reads the chosen game's
// save the way Checkpoint does, and sends it to PokeHub as a backup, signed in by code. It only
// reads: nothing here ever writes a save.

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sync.h"

#define MAX_GAMES 16

typedef struct {
	u32 titleLow;
	const char* name;
	// The game's client in PokeHub: "game-" and the slug it was registered with.
	const char* clientId;
	// Whether PokeHub reads this game's saves yet (X, Y and Gen 7 do; Omega Ruby and Alpha
	// Sapphire wait on their phase).
	bool supported;
	// The size of the game's "main" save file, as a check that the right file was read.
	u32 saveSize;
} PokemonGame;

// The games' title ids (all start with 00040000), as the console lists them.
static const PokemonGame POKEMON_GAMES[] = {
	{ 0x00055D00, "Pokemon X", "game-pokemon-x", true, 0x65600 },
	{ 0x00055E00, "Pokemon Y", "game-pokemon-y", true, 0x65600 },
	{ 0x0011C400, "Pokemon Omega Ruby", "game-pokemon-omega-ruby", false, 0x76000 },
	{ 0x0011C500, "Pokemon Alpha Sapphire", "game-pokemon-alpha-sapphire", false, 0x76000 },
	{ 0x00164800, "Pokemon Sun", "game-pokemon-sun", true, 0x6BE00 },
	{ 0x00175E00, "Pokemon Moon", "game-pokemon-moon", true, 0x6BE00 },
	{ 0x001B5000, "Pokemon Ultra Sun", "game-pokemon-ultra-sun", true, 0x6CC00 },
	{ 0x001B5100, "Pokemon Ultra Moon", "game-pokemon-ultra-moon", true, 0x6CC00 },
};

#define TITLE_HIGH 0x00040000

typedef struct {
	const PokemonGame* game;
	FS_MediaType media;
} FoundGame;

static const PokemonGame* findPokemonGame(u64 titleId) {
	if ((u32)(titleId >> 32) != TITLE_HIGH) return NULL;

	for (size_t i = 0; i < sizeof(POKEMON_GAMES) / sizeof(POKEMON_GAMES[0]); i++) {
		if (POKEMON_GAMES[i].titleLow == (u32)titleId) return &POKEMON_GAMES[i];
	}
	return NULL;
}

// The Pokemon games on one medium (the cartridge slot or the SD card).
static int listGames(FS_MediaType media, FoundGame* found, int count) {
	u32 titleCount = 0;
	if (R_FAILED(AM_GetTitleCount(media, &titleCount)) || titleCount == 0) return count;

	u64* titles = malloc(titleCount * sizeof(u64));
	if (!titles) return count;

	u32 read = 0;
	if (R_SUCCEEDED(AM_GetTitleList(&read, media, titleCount, titles))) {
		for (u32 i = 0; i < read && count < MAX_GAMES; i++) {
			const PokemonGame* game = findPokemonGame(titles[i]);
			if (game) found[count++] = (FoundGame){ game, media };
		}
	}

	free(titles);
	return count;
}

// Reads the game's "main" save file into a new buffer. Returns its size, or 0 on failure
// (with the reason in `error`).
static u32 readSave(const FoundGame* found, u8** out, Result* error) {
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

static void drawList(const FoundGame* games, int count, int selected) {
	consoleClear();
	printf("\x1b[1;1HPokeHub Sync\n\n");

	if (count == 0) {
		printf("No Pokemon 3DS game found\n(cartridge or installed).\n");
	}

	for (int i = 0; i < count; i++) {
		printf("%s %-24s %s%s\n",
			i == selected ? ">" : " ",
			games[i].game->name,
			games[i].media == MEDIATYPE_GAME_CARD ? "[cart]" : "[SD]",
			games[i].game->supported ? "" : " (soon)");
	}

	printf("\n\x1b[26;1HUp/Down: choose   A: send to PokeHub\nX: sign this game out\nSTART: exit");
}

int main(void) {
	gfxInitDefault();
	// Each screen keeps its own console. (consoleGetDefault() is libctru's blank template,
	// with no screen behind it: printing to it crashes.)
	PrintConsole top, bottom;
	consoleInit(GFX_TOP, &top);
	consoleInit(GFX_BOTTOM, &bottom);
	consoleSelect(&bottom);
	printf("Starting...\n");

	FoundGame games[MAX_GAMES];
	int count = 0;
	bool servicesReady = R_SUCCEEDED(amInit()) && R_SUCCEEDED(fsInit());

	if (servicesReady) {
		count = listGames(MEDIATYPE_GAME_CARD, games, count);
		count = listGames(MEDIATYPE_SD, games, count);
		printf("Found %d Pokemon game(s).\n", count);
	} else {
		printf("Could not open the console's\ntitle list. Run this from the\nHomebrew Launcher with CFW.\n");
	}

	bool networkReady = servicesReady && syncInit();
	if (servicesReady) {
		printf(networkReady ? "PokeHub: %s\n" : "Could not start the network.\n", syncServer());
	}

	int selected = 0;
	consoleSelect(&top);
	drawList(games, count, selected);

	while (aptMainLoop()) {
		hidScanInput();
		u32 down = hidKeysDown();

		if (down & KEY_START) break;

		if (count > 0 && (down & (KEY_DOWN | KEY_UP))) {
			selected = (selected + (down & KEY_DOWN ? 1 : count - 1)) % count;
			drawList(games, count, selected);
		}

		if (count > 0 && (down & KEY_X)) {
			const FoundGame* found = &games[selected];
			syncSignOut(found->game->clientId);
			consoleSelect(&bottom);
			consoleClear();
			printf("%s\n\nSigned out. The next send asks\nfor a new code.\n", found->game->name);
			consoleSelect(&top);
		}

		if (count > 0 && (down & KEY_A)) {
			const FoundGame* found = &games[selected];
			consoleSelect(&bottom);
			consoleClear();
			printf("%s\n\n", found->game->name);

			if (!found->game->supported) {
				printf("PokeHub doesn't read this\ngame's saves yet.\n");
			} else if (!networkReady) {
				printf("The network isn't on.\n");
			} else {
				u8* save = NULL;
				Result error = 0;
				u32 size = readSave(found, &save, &error);

				if (size == 0) {
					printf("Could not read the save\n(error 0x%08lX).\n", error);
				} else if (size != found->game->saveSize) {
					printf("The save has %lu bytes, not the\nexpected %lu: not sent.\n", size, found->game->saveSize);
				} else if (syncSave(found->game->clientId, save, size) == SYNC_CANCELLED) {
					consoleClear();
					printf("%s\n\nCancelled.\n", found->game->name);
				}
				free(save);
			}
			consoleSelect(&top);
		}

		gfxFlushBuffers();
		gfxSwapBuffers();
		gspWaitForVBlank();
	}

	if (networkReady) syncExit();
	if (servicesReady) {
		fsExit();
		amExit();
	}
	gfxExit();
	return 0;
}
