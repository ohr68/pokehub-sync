// The Pokémon games on the console: which ones PokeHub knows, where they are, their icons, and
// their saves (read only).
#pragma once

#include <3ds.h>
#include <citro2d.h>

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

typedef struct {
	const PokemonGame* game;
	FS_MediaType media;
	// The game's own icon, from its banner; `hasIcon` is false when it couldn't be read.
	C2D_Image icon;
	bool hasIcon;
} FoundGame;

// The Pokémon games on the cartridge and the SD card, with their icons. Returns how many.
int findGames(FoundGame* found);

void freeGames(FoundGame* found, int count);

// Reads the game's "main" save file into a new buffer. Returns its size, or 0 on failure (with
// the reason in `error`).
u32 readSave(const FoundGame* found, u8** out, Result* error);
