// The Pokémon games on the console: which ones PokeHub knows, where they are, their icons, and
// their saves (read only).
#pragma once

#include <3ds.h>
#include <citro2d.h>

#define MAX_GAMES 16

typedef struct {
	// The 3DS game's title id (its low half); 0 for a GBA game, found by its name instead.
	u32 titleLow;
	const char* name;
	// The game's client in PokeHub: "game-" and the slug it was registered with.
	const char* clientId;
	// Whether PokeHub reads this game's saves yet (X, Y and Gen 7 do; Omega Ruby and Alpha
	// Sapphire wait on their phase).
	bool supported;
	// The size of the game's save, as a check that the right file was read.
	u32 saveSize;
	// A GBA game, installed as a Virtual Console title: injected titles get any title id, so
	// it's recognised by words in its banner's name, lowercase, separated by "|".
	bool gba;
	const char* names;
	// A native 3DS port of a GBA game (Twin Embers, Emerald 3DS): it keeps the GBA save as a
	// file on the SD card instead of in a save archive.
	const char* sdSavePath;
} PokemonGame;

typedef struct {
	const PokemonGame* game;
	u64 titleId;
	FS_MediaType media;
	// The game's own icon, from its banner; `hasIcon` is false when it couldn't be read.
	C2D_Image icon;
	bool hasIcon;
} FoundGame;

// The Pokémon games on the cartridge and the SD card, with their icons. Returns how many.
int findGames(FoundGame* found);

void freeGames(FoundGame* found, int count);

// The banner names of GBA Virtual Console titles that weren't recognised as a Pokémon game,
// separated by commas; empty when there were none.
const char* unknownGbaTitles(void);

// Reads the game's save (the "main" file, a port's file on the SD card, or a VC title's current
// slot) into a new buffer.
// Returns its size, or 0 on failure (with the reason in `error`).
u32 readSave(const FoundGame* found, u8** out, Result* error);

typedef enum {
	WRITE_OK,
	// The game keeps its save where PokeHub can't write it yet.
	WRITE_UNSUPPORTED,
	// The current save couldn't be backed up, so nothing was changed.
	WRITE_NO_BACKUP,
	// The new save couldn't be written; the game still has its old one.
	WRITE_FAILED,
	// Writing failed and the old save couldn't be put back: restore it from the backup.
	WRITE_RESTORE_FAILED,
} SaveWrite;

// Replaces the game's save with `edited`, after backing `current` up to
// sdmc:/3ds/pokehub-sync/backups/<client id>/ (its path in `backupPath`). Each file is read back
// and compared before the next step. Only the GBA ports' saves for now.
SaveWrite writeSave(const FoundGame* found, const u8* current, const u8* edited, u32 size, char* backupPath, size_t backupSize);
