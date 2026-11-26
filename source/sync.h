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
} SyncEdit;

// Sends a game's save to PokeHub, which backs it up and puts in the Pokémon waiting for the
// game. Signs in like syncSave(). Nothing is written here: the caller writes `edit->content`.
SyncStatus syncEdit(const char* clientId, const u8* save, u32 size, bool allowSignIn, SyncEdit* edit);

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
