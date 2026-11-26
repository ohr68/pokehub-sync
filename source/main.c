// PokeHub Sync: sends the saves of the Pokémon games on a 3DS to PokeHub.
//
// Lists the Pokémon games on the console, on the cartridge or installed, reads the chosen game's
// save the way Checkpoint does, and sends it to PokeHub as a backup, signed in by code. It only
// reads: nothing here ever writes a save.

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "games.h"
#include "sync.h"
#include "ui.h"

static UiState state;
static char result[320];

static void refreshSignIns(void) {
	for (int i = 0; i < state.count; i++) {
		state.signedIn[i] = syncIsSignedIn(state.games[i].game->clientId);
	}
}

// Drawn while a send is under way: its progress, or the code to approve. B cancels.
static bool onSyncFrame(void) {
	hidScanInput();
	state.message = syncMessage();
	state.signIn = syncPendingSignIn();
	uiDraw(&state);
	return (hidKeysDown() & KEY_B) != 0;
}

static void finish(Panel panel, const char* format, ...) {
	va_list args;
	va_start(args, format);
	vsnprintf(result, sizeof(result), format, args);
	va_end(args);

	state.panel = panel;
	state.message = result;
	state.signIn = NULL;
}

static void sendSelected(void) {
	const FoundGame* found = &state.games[state.selected];
	if (!found->game->supported || !state.networkReady) return;

	state.panel = PANEL_BUSY;
	state.message = "Reading the save...";
	state.signIn = NULL;
	uiDraw(&state);

	u8* save = NULL;
	Result error = 0;
	u32 size = readSave(found, &save, &error);

	if (size == 0) {
		finish(PANEL_FAILED, "Could not read the save (error 0x%08lX).", error);
	} else if (size != found->game->saveSize) {
		finish(PANEL_FAILED, "The save has %lu bytes, not the expected %lu: not sent.", size, found->game->saveSize);
	} else {
		bool isNew = false;
		SyncStatus status = syncSave(found->game->clientId, save, size, onSyncFrame, &isNew);
		finish(status == SYNC_OK ? PANEL_DONE : status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED, "%s", syncMessage());
	}

	free(save);
	refreshSignIns();
}

static void signOutSelected(void) {
	const FoundGame* found = &state.games[state.selected];
	if (!state.signedIn[state.selected]) return;

	syncSignOut(found->game->clientId);
	refreshSignIns();
	finish(PANEL_DONE, "Signed out. The next send asks for a new code.");
}

// The D-pad moves through the cards: left and right within a row, up and down between rows.
static void move(u32 down) {
	int next = state.selected;
	if (down & KEY_RIGHT) next++;
	if (down & KEY_LEFT) next--;
	if (down & KEY_DOWN) next += CARD_COLUMNS;
	if (down & KEY_UP) next -= CARD_COLUMNS;

	if (next >= 0 && next < state.count && next != state.selected) {
		state.selected = next;
		state.panel = PANEL_IDLE;
		state.message = NULL;
	}
}

int main(void) {
	gfxInitDefault();
	bool drawing = uiInit();
	bool servicesReady = R_SUCCEEDED(amInit()) && R_SUCCEEDED(fsInit());

	static FoundGame games[MAX_GAMES];
	state.games = games;
	state.count = servicesReady ? findGames(games) : 0;
	state.networkReady = servicesReady && syncInit();
	state.server = syncServer();
	refreshSignIns();

	if (!servicesReady) {
		finish(PANEL_FAILED, "Could not open the console's title list. Run this from the Homebrew Launcher, with custom firmware.");
	}

	while (drawing && aptMainLoop()) {
		hidScanInput();
		u32 down = hidKeysDown();

		if (down & KEY_START) break;

		if (state.count > 0) {
			move(down);

			UiButton touched = BUTTON_NONE;
			if (down & KEY_TOUCH) {
				touchPosition touch;
				hidTouchRead(&touch);
				touched = uiButtonAt(&state, touch);
			}

			if ((down & KEY_A) || touched == BUTTON_SEND) sendSelected();
			if ((down & KEY_X) || touched == BUTTON_SIGN_OUT) signOutSelected();
		}

		uiDraw(&state);
	}

	if (state.networkReady) syncExit();
	freeGames(games, state.count);
	if (servicesReady) {
		fsExit();
		amExit();
	}
	if (drawing) uiExit();
	gfxExit();
	return 0;
}
