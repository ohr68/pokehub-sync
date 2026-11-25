// Talking to PokeHub: sign-in by code (the OAuth device flow, through PokeHub's API) and save
// uploads.
#pragma once

#include <3ds.h>

typedef enum {
	SYNC_OK,
	SYNC_CANCELLED,
	SYNC_FAILED,
} SyncStatus;

// Starts the console's network and reads PokeHub's address (sdmc:/3ds/pokehub-sync/server.txt,
// or the default). False when the network can't start.
bool syncInit(void);
void syncExit(void);

// The address requests go to, such as "http://192.168.0.100:5100/api/".
const char* syncServer(void);

// Sends a game's save to PokeHub as a new backup, signing in by code first when this console
// has no sign-in for the game yet. Prints its progress on the selected console.
SyncStatus syncSave(const char* clientId, const u8* save, u32 size);

// Forgets this console's sign-in for the game.
void syncSignOut(const char* clientId);
