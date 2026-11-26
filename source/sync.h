// Talking to PokeHub: sign-in by code (the OAuth device flow, through PokeHub's API) and save
// uploads. Nothing here draws: the screens read the progress through syncMessage() and
// syncPendingSignIn(), and draw it in the frame callback.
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

// Draws one frame of the screens and says whether the player cancelled (B). Called while a
// sign-in waits, and before each request so the latest message shows.
typedef bool (*SyncFrame)(void);

// Starts the console's network and reads PokeHub's address (sdmc:/3ds/pokehub-sync/server.txt,
// or the default). False when the network can't start.
bool syncInit(void);
void syncExit(void);

// The address requests go to, such as "http://192.168.0.100:5100/api/".
const char* syncServer(void);

// Sends a game's save to PokeHub as a new backup. When this console has no sign-in for the game,
// it signs in by code first if `allowSignIn`, or returns SYNC_NEEDS_SIGN_IN. `isNew` says whether
// PokeHub didn't have this save yet.
SyncStatus syncSave(const char* clientId, const u8* save, u32 size, bool allowSignIn, SyncFrame onFrame, bool* isNew);

// The latest progress or result, in a sentence.
const char* syncMessage(void);

// The code to approve while a sign-in waits for it, or NULL.
const SyncSignInCode* syncPendingSignIn(void);

// Whether this console keeps a sign-in for the game.
bool syncIsSignedIn(const char* clientId);

// Forgets this console's sign-in for the game.
void syncSignOut(const char* clientId);
