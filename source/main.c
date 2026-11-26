// PokeHub Sync: sends the saves of the Pokémon games on a 3DS to PokeHub.
//
// Lists the Pokémon games on the console, on the cartridge or installed, reads the chosen game's
// save the way Checkpoint does, and sends it to PokeHub as a backup, signed in by code. It only
// reads: nothing here ever writes a save.

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "games.h"
#include "status.h"
#include "sync.h"
#include "ui.h"

static UiState state;
static char result[320];
// Set when B is pressed during a send, so Send all stops before the next game.
static bool cancelRequested;

static void refresh(void) {
	for (int i = 0; i < state.count; i++) {
		state.signedIn[i] = syncIsSignedIn(state.games[i].game->clientId);
		state.status[i] = statusOf(state.games[i].game->clientId);
	}
}

// Drawn while a send is under way: its progress, or the code to approve. B cancels.
static bool onSyncFrame(void) {
	hidScanInput();
	if (hidKeysDown() & KEY_B) cancelRequested = true;
	state.message = syncMessage();
	state.signIn = syncPendingSignIn();
	uiDraw(&state);
	return cancelRequested;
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

// Reads one game's save and sends it, recording how it went. Leaves the outcome in `result`.
static SyncStatus sendGame(int index, bool allowSignIn) {
	const FoundGame* found = &state.games[index];
	const char* clientId = found->game->clientId;

	state.panel = PANEL_BUSY;
	state.message = "Reading the save...";
	state.signIn = NULL;
	uiDraw(&state);

	u8* save = NULL;
	Result error = 0;
	u32 size = readSave(found, &save, &error);
	SyncStatus status = SYNC_FAILED;

	if (size == 0) {
		snprintf(result, sizeof(result), "Could not read the save (error 0x%08lX).", error);
	} else if (size != found->game->saveSize) {
		snprintf(result, sizeof(result), "The save has %lu bytes, not the expected %lu: not sent.", size, found->game->saveSize);
	} else {
		bool isNew = false;
		status = syncSave(clientId, save, size, allowSignIn, onSyncFrame, &isNew);
		snprintf(result, sizeof(result), "%s", syncMessage());
		if (status == SYNC_OK) statusRecord(clientId, isNew ? SENT_NEW : SENT_SAME);
	}
	if (status == SYNC_FAILED) statusRecord(clientId, SENT_FAILED);

	free(save);
	refresh();
	return status;
}

static void sendSelected(void) {
	const FoundGame* found = &state.games[state.selected];
	if (!found->game->supported || !state.networkReady) return;

	cancelRequested = false;
	SyncStatus status = sendGame(state.selected, true);
	finish(status == SYNC_OK ? PANEL_DONE : status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED, "%s", result);
}

// Every supported game this console is signed in to, one after another. Games without a sign-in
// are listed rather than asking for several codes in a row.
static void sendAll(void) {
	if (!state.networkReady) return;

	int sent = 0, failed = 0, tried = 0;
	char needSignIn[160] = "";
	cancelRequested = false;

	for (int i = 0; i < state.count && !cancelRequested; i++) {
		const PokemonGame* game = state.games[i].game;
		if (!game->supported) continue;

		if (!state.signedIn[i]) {
			snprintf(needSignIn + strlen(needSignIn), sizeof(needSignIn) - strlen(needSignIn), "%s%s",
				needSignIn[0] ? ", " : "", game->name + strlen("Pokémon "));
			continue;
		}

		state.selected = i;
		tried++;
		SyncStatus status = sendGame(i, false);
		if (status == SYNC_OK) sent++;
		else if (status == SYNC_NEEDS_SIGN_IN) {
			snprintf(needSignIn + strlen(needSignIn), sizeof(needSignIn) - strlen(needSignIn), "%s%s",
				needSignIn[0] ? ", " : "", game->name + strlen("Pokémon "));
		} else if (status == SYNC_FAILED) failed++;
	}

	if (cancelRequested) {
		finish(PANEL_IDLE, "Cancelled after %d of %d.", sent, tried);
		return;
	}
	finish(failed > 0 ? PANEL_FAILED : PANEL_DONE, "Sent %d of %d.%s%s%s%s",
		sent, tried,
		failed > 0 ? " Some failed: see their cards." : "",
		needSignIn[0] ? " Needs a sign-in: " : "", needSignIn, needSignIn[0] ? "." : "");
}

static void signOutSelected(void) {
	const FoundGame* found = &state.games[state.selected];
	if (!state.signedIn[state.selected]) return;

	syncSignOut(found->game->clientId);
	refresh();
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
	statusLoad();
	refresh();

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
			if ((down & KEY_Y) || touched == BUTTON_SEND_ALL) sendAll();
			if ((down & KEY_X) || touched == BUTTON_SIGN_OUT) signOutSelected();
		}

		uiDraw(&state);
	}

	statusFree();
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
