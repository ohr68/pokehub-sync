#include "games.h"

#include "agb.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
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
	// Native 3DS ports of the GBA games, with the GBA save as a file on the SD card.
	{ 0x01086500, "Pokémon Twin Embers", "game-twin-embers", true, 0x20000, true, NULL, "sdmc:/3ds/twinembers/twinembers.sav" },
	{ 0x0E3D5200, "Pokémon Emerald 3DS", "game-emerald-3ds", true, 0x20000, true, NULL, "sdmc:/3ds/emerald3ds/emerald3ds.sav" },
	// GBA Virtual Console titles, checked in this order ("ruby" last, after "sapphire").
	{ 0, "Pokémon FireRed", "game-firered", true, 0x20000, true, "firered|fire red|vermelho fogo|rojofuego" },
	{ 0, "Pokémon LeafGreen", "game-leafgreen", true, 0x20000, true, "leafgreen|leaf green|verde folha|verdehoja" },
	{ 0, "Pokémon Emerald", "game-pokemon-emerald", true, 0x20000, true, "emerald|esmeralda" },
	{ 0, "Pokémon Sapphire", "game-pokemon-sapphire", true, 0x20000, true, "sapphire|safira|zafiro" },
	{ 0, "Pokémon Ruby", "game-pokemon-ruby", true, 0x20000, true, "ruby|rubi" },
};

#define GAME_COUNT (sizeof(POKEMON_GAMES) / sizeof(POKEMON_GAMES[0]))

static const PokemonGame* findPokemonGame(u64 titleId) {
	if ((u32)(titleId >> 32) != TITLE_HIGH) return NULL;

	for (size_t i = 0; i < GAME_COUNT; i++) {
		if (POKEMON_GAMES[i].titleLow && POKEMON_GAMES[i].titleLow == (u32)titleId) return &POKEMON_GAMES[i];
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

// The title's banner, in a new buffer; NULL when it can't be read.
static u8* readBanner(FS_MediaType media, u64 titleId) {
	// The title's content (its ExeFS) holds the banner in a file named "icon".
	u32 archivePath[4] = { (u32)titleId, (u32)(titleId >> 32), media, 0 };
	static const u32 iconPath[5] = { 0, 0, 2, 0x6E6F6369 /* "icon" */, 0 };
	Handle file;

	Result result = FSUSER_OpenFileDirectly(&file, ARCHIVE_SAVEDATA_AND_CONTENT,
		(FS_Path){ PATH_BINARY, sizeof(archivePath), archivePath },
		(FS_Path){ PATH_BINARY, sizeof(iconPath), iconPath },
		FS_OPEN_READ, 0);
	if (R_FAILED(result)) return NULL;

	u8* smdh = malloc(SMDH_SIZE);
	u32 read = 0;
	bool ok = smdh && R_SUCCEEDED(FSFILE_Read(file, &read, 0, smdh, SMDH_SIZE)) && read == SMDH_SIZE &&
		memcmp(smdh, "SMDH", 4) == 0;
	FSFILE_Close(file);

	if (!ok) {
		free(smdh);
		return NULL;
	}
	return smdh;
}

static bool makeIcon(FoundGame* found, const u8* smdh) {
	if (!smdh) return false;

	bool ok = true;
	C3D_Tex* texture = malloc(sizeof(C3D_Tex));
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
	return ok;
}

// The banner's names in every language (short and long), lowercase ASCII, one per line;
// other letters become "?".
static void bannerNames(const u8* smdh, char* out, size_t size) {
	size_t used = 0;
	for (int language = 0; language < 16; language++) {
		const u8* entry = smdh + 8 + language * 0x200;
		// The short name (0x80 bytes) and the long one (0x100), in UTF-16.
		for (int part = 0; part < 2; part++) {
			const u8* text = entry + (part ? 0x80 : 0);
			int length = part ? 0x80 : 0x40;
			for (int i = 0; i < length && used + 2 < size; i++) {
				u16 letter = text[i * 2] | text[i * 2 + 1] << 8;
				if (letter == 0) break;
				out[used++] = letter < 0x80 ? (char)tolower(letter) : letter == '\n' ? ' ' : '?';
			}
			if (used + 1 < size) out[used++] = '\n';
		}
	}
	out[used] = 0;
}

// The English short name, for listing a title that wasn't recognised.
static void bannerTitle(const u8* smdh, char* out, size_t size) {
	const u8* text = smdh + 8 + 1 * 0x200;
	size_t used = 0;
	for (int i = 0; i < 0x40 && used + 1 < size; i++) {
		u16 letter = text[i * 2] | text[i * 2 + 1] << 8;
		if (letter == 0) break;
		out[used++] = letter >= 0x20 && letter < 0x80 ? (char)letter : '?';
	}
	out[used] = 0;
}

// The GBA game whose words appear in the banner's names.
static const PokemonGame* findGbaGame(const u8* smdh) {
	static char names[16 * 2 * 0x81];
	bannerNames(smdh, names, sizeof(names));
	if (!strstr(names, "pok")) return NULL;

	for (size_t i = 0; i < GAME_COUNT; i++) {
		if (!POKEMON_GAMES[i].names) continue;

		char words[96];
		snprintf(words, sizeof(words), "%s", POKEMON_GAMES[i].names);
		for (char* word = strtok(words, "|"); word; word = strtok(NULL, "|")) {
			if (strstr(names, word)) return &POKEMON_GAMES[i];
		}
	}
	return NULL;
}

static char unknownGba[192];

const char* unknownGbaTitles(void) {
	return unknownGba;
}

static void noteUnknownGba(const u8* smdh) {
	char title[64];
	bannerTitle(smdh, title, sizeof(title));
	size_t used = strlen(unknownGba);
	snprintf(unknownGba + used, sizeof(unknownGba) - used, "%s%s", used ? ", " : "", title);
}

// Whether a title has a 3DS save of its own; a VC title has none.
static bool hasOwnSave(FS_MediaType media, u64 titleId) {
	u32 path[3] = { media, (u32)titleId, (u32)(titleId >> 32) };
	FS_Archive archive;
	if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_USER_SAVEDATA, (FS_Path){ PATH_BINARY, sizeof(path), path }))) return false;
	FSUSER_CloseArchive(archive);
	return true;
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
			// Applications only (the high half 00040000), not updates, DLC or system titles.
			if ((u32)(titles[i] >> 32) != TITLE_HIGH) continue;

			const PokemonGame* game = findPokemonGame(titles[i]);
			u8* smdh = NULL;
			if (!game && media == MEDIATYPE_SD) {
				// Maybe a GBA game on Virtual Console: recognised by its name, and checked to
				// keep its save the way VC titles do.
				smdh = readBanner(media, titles[i]);
				if (!smdh || hasOwnSave(media, titles[i]) || !agbHasSave(media, titles[i])) {
					free(smdh);
					continue;
				}
				game = findGbaGame(smdh);
				if (!game) {
					noteUnknownGba(smdh);
					free(smdh);
					continue;
				}
			}
			if (!game) continue;

			if (!smdh) smdh = readBanner(media, titles[i]);
			found[count] = (FoundGame){ .game = game, .titleId = titles[i], .media = media };
			found[count].hasIcon = makeIcon(&found[count], smdh);
			free(smdh);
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

// A save kept as a file on the SD card.
static u32 readSdSave(const char* path, u32 expected, u8** out, Result* error) {
	*out = NULL;
	*error = 0;
	FILE* file = fopen(path, "rb");
	if (!file) return 0;

	fseek(file, 0, SEEK_END);
	long size = ftell(file);
	fseek(file, 0, SEEK_SET);
	// Read a little past the expected size, so a wrong file shows up as the wrong size.
	if (size > 0 && size <= (long)expected * 2) {
		*out = malloc((size_t)size);
		if (*out && fread(*out, 1, (size_t)size, file) != (size_t)size) {
			free(*out);
			*out = NULL;
		}
	}
	fclose(file);
	return *out ? (u32)size : 0;
}

// ---- Writing ports' saves -------------------------------------------------------------------

#define BACKUP_DIR "sdmc:/3ds/pokehub-sync/backups"

static bool writeFile(const char* path, const u8* data, u32 size) {
	FILE* file = fopen(path, "wb");
	if (!file) return false;
	bool ok = fwrite(data, 1, size, file) == size;
	ok = fflush(file) == 0 && ok;
	return fclose(file) == 0 && ok;
}

// Whether the file holds exactly these bytes.
static bool fileMatches(const char* path, const u8* data, u32 size) {
	u8* read = NULL;
	Result error;
	u32 length = readSdSave(path, size, &read, &error);
	bool same = length == size && memcmp(read, data, size) == 0;
	free(read);
	return same;
}

SaveWrite writeSave(const FoundGame* found, const u8* current, const u8* edited, u32 size, char* backupPath, size_t backupSize) {
	const char* path = found->game->sdSavePath;
	if (!path) return WRITE_UNSUPPORTED;

	// The game's save as it is now, kept on the SD card, named by when it was replaced.
	char folder[128];
	snprintf(folder, sizeof(folder), BACKUP_DIR "/%s", found->game->clientId);
	mkdir(BACKUP_DIR, 0777);
	mkdir(folder, 0777);

	time_t now = time(NULL);
	struct tm when = *localtime(&now);
	snprintf(backupPath, backupSize, "%s/%04d%02d%02d-%02d%02d%02d.sav", folder,
		when.tm_year + 1900, when.tm_mon + 1, when.tm_mday, when.tm_hour, when.tm_min, when.tm_sec);
	if (!writeFile(backupPath, current, size) || !fileMatches(backupPath, current, size)) return WRITE_NO_BACKUP;

	// The new save goes next to the old one first; only a complete, checked copy replaces it.
	char next[160], old[160];
	snprintf(next, sizeof(next), "%s.new", path);
	snprintf(old, sizeof(old), "%s.old", path);
	if (!writeFile(next, edited, size) || !fileMatches(next, edited, size)) {
		remove(next);
		return WRITE_FAILED;
	}

	// FAT can't rename over a file: the old one steps aside, then comes back if anything fails.
	remove(old);
	if (rename(path, old) != 0) {
		remove(next);
		return WRITE_FAILED;
	}
	if (rename(next, path) != 0 || !fileMatches(path, edited, size)) {
		remove(path);
		rename(old, path);
		remove(next);
		return fileMatches(path, current, size) ? WRITE_FAILED : WRITE_RESTORE_FAILED;
	}

	remove(old);
	return WRITE_OK;
}

u32 readSave(const FoundGame* found, u8** out, Result* error) {
	if (found->game->sdSavePath) return readSdSave(found->game->sdSavePath, found->game->saveSize, out, error);
	if (found->game->gba) return agbReadSave(found->media, found->titleId, out, error);

	u32 path[3] = { found->media, (u32)found->titleId, (u32)(found->titleId >> 32) };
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

