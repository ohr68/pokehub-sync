// Talking to PokeHub: sign-in by code (the OAuth device flow, through PokeHub's API) and save
// uploads. It runs on a worker thread and draws nothing: the drawing thread reads the progress
// through syncCopyMessage() and syncCopySignIn(), and stops a send with syncCancel().
#pragma once

#include <3ds.h>

typedef enum {
	SYNC_OK,
	SYNC_CANCELLED,
	SYNC_FAILED,
	// The game has no sign-in on this console, and asking for a code wasn't allowed.
	SYNC_NEEDS_SIGN_IN,
} SyncStatus;

// The code to approve on another device, while a sign-in waits for it.
typedef struct {
	char userCode[16];
	// The approval page, and the same page with the code filled in.
	char verificationUri[192];
	char verificationUriComplete[224];
} SyncSignInCode;

// Starts the console's network and reads PokeHub's address (sdmc:/3ds/pokehub-sync/server.txt,
// or the default). False when the network can't start.
bool syncInit(void);
void syncExit(void);

// The address requests go to, such as "http://192.168.0.100:5100/api/".
const char* syncServer(void);

// Sends a game's save to PokeHub as a new backup. When this console has no sign-in for the game,
// it signs in by code first if `allowSignIn`, or returns SYNC_NEEDS_SIGN_IN. `isNew` says whether
// PokeHub didn't have this save yet.
SyncStatus syncSave(const char* clientId, const u8* save, u32 size, bool allowSignIn, bool* isNew);

// One thing a send changed, for the result screen.
typedef enum {
	CHANGE_IN,      // a Pokémon came into the PC
	CHANGE_OUT,     // a Pokémon left for the hub
	CHANGE_BAG,     // an item went into the bag
	CHANGE_WAITING, // it couldn't go in, and keeps waiting
} ChangeKind;

typedef struct {
	ChangeKind kind;
	char name[32];
	// Box and slot, quantity, or why it keeps waiting.
	char detail[96];
	bool isShiny;
	// Its picture on the SD card, or empty.
	char spritePath[96];
} SyncChange;

#define MAX_CHANGES 16

// What PokeHub did to a save sent with syncEdit().
typedef struct {
	// Whether PokeHub changed the save; `content` (malloc'd, `size` bytes) is then the save to
	// write into the game. The caller frees it.
	bool changed;
	u8* content;
	u32 size;
	// Pokémon put into the save, and the ones still waiting (no room, or a species the game
	// doesn't have); `settled` came back from an earlier edit that never reached the game.
	int delivered;
	int notDelivered;
	int settled;
	// Where they went, such as "PIKACHU (box 1, slot 1)".
	char deliveredText[160];
	// Taken out to the hub, such as "CATERPIE, BLAZE".
	int withdrawn;
	char withdrawnText[160];
	// Shop items put into the bag, such as "Poké Ball x10".
	int items;
	char itemsText[160];
	// The edit, to report with syncUndoEdit() if the save can't be written.
	char editId[40];
	// Every change, in order: what came in, what left, what went into the bag, what didn't fit.
	SyncChange changes[MAX_CHANGES];
	int changeCount;
} SyncEdit;

// The save PokeHub edited couldn't be written: everything it moved goes back right away.
SyncStatus syncUndoEdit(const char* clientId, const char* editId);

// What PokeHub has waiting for a game, for its panel before sending.
typedef struct {
	bool loaded;
	// Whether a send puts them in (the console writes this game's save).
	bool editable;
	int pokemon;
	int items;
	// "PIKACHU, CATERPIE · Rare Candy x1".
	char text[200];
} SyncWaiting;

// Asks PokeHub what's waiting for the game, if this console is signed in to it (it never asks
// for a code). Quiet: it doesn't report progress.
SyncStatus syncGetWaiting(const char* clientId, SyncWaiting* waiting);

// ---- Shop ----------------------------------------------------------------------------------

typedef enum { OFFER_POKEMON, OFFER_ITEM } OfferKind;

// Something the shop sells, with its picture cached on the SD card.
typedef struct {
	OfferKind kind;
	char id[40];
	// As the game shows it: POKé BALL, SQUIRTLE.
	char name[32];
	int speciesId;
	int level;
	bool isShiny;
	// For an item: how many come in one purchase, and its bag pocket.
	int quantity;
	int price;
	// -1 when there's no limit.
	int stock;
	char spritePath[96];
} ShopOffer;

#define MAX_OFFERS 48

typedef struct {
	long balance;
	// The game the shop was opened from, which gets the items bought.
	char gameId[40];
	ShopOffer offers[MAX_OFFERS];
	int count;
} ShopData;

// The wallet and the shop's offers, signed in as the game; pictures are fetched from PokeHub
// into sdmc:/3ds/pokehub-sync/sprites/ when they aren't there yet.
SyncStatus syncLoadShop(const char* clientId, ShopData* shop);

// Buys an offer; items go to `gameId`. The new balance is in `balance`.
SyncStatus syncBuy(const char* clientId, const ShopOffer* offer, const char* gameId, long* balance);

// Sends a game's save to PokeHub, which backs it up, takes out the PC box Pokémon listed in
// `withdraw` (catch keys separated by commas, or NULL) for the hub, and puts in the Pokémon
// waiting for the game. Signs in like syncSave(). Nothing is written here: the caller writes
// `edit->content`.
SyncStatus syncEdit(const char* clientId, const u8* save, u32 size, bool allowSignIn, const char* withdraw, SyncEdit* edit);

// A Pokémon in a save's PC boxes, as PokeHub read it.
typedef struct {
	// Both from 1, as the game shows them.
	u8 box;
	u8 slot;
	u8 level;
	bool isShiny;
	u16 speciesId;
	char name[16];
	// How PokeHub knows it, such as "gen3-1622bb11-71678e58".
	char catchKey[32];
} BoxPokemon;

// A Pokémon's picture, fetched from PokeHub into sdmc:/3ds/pokehub-sync/sprites/ unless it's
// there already. Its path goes in `path`; false when there's none.
bool syncFetchPokemonSprite(int speciesId, bool isShiny, char* path, size_t size);

#define MAX_BOX_POKEMON 420

// Asks PokeHub what's in the save's PC boxes (PokeHub reads the save; nothing is stored).
SyncStatus syncReadBoxes(const char* clientId, const u8* save, u32 size, bool allowSignIn, BoxPokemon* out, int* count);

// The latest progress or result, in a sentence.
void syncCopyMessage(char* out, size_t size);
void syncSetMessage(const char* text);

// The code to approve while a sign-in waits for it; false when none is.
bool syncCopySignIn(SyncSignInCode* out);

// Stops the send under way at its next step, even mid-request. A new send starts uncancelled
// only after syncResetCancel().
void syncCancel(void);
void syncResetCancel(void);
bool syncCancelled(void);

// Whether this console keeps a sign-in for the game.
bool syncIsSignedIn(const char* clientId);

// Forgets this console's sign-in for the game.
void syncSignOut(const char* clientId);
