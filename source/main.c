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

#include "agb.h"
#include "games.h"
#include "status.h"
#include "sync.h"
#include "ui.h"

static UiState state;
static char result[512];

// The send under way, on a worker thread so the screens keep drawing. The worker only reads the
// game list and writes `job`; the drawing thread reads `job.current` while it runs, and the rest
// once it's joined.
typedef enum { JOB_NONE, JOB_SEND, JOB_SEND_ALL, JOB_BOXES, JOB_WITHDRAW, JOB_SHOP, JOB_BUY } JobKind;

static struct {
	JobKind kind;
	Thread thread;
	volatile bool running;
	// The game being sent.
	volatile int current;
	Panel outcome;
} job;

// The box screen: the save's PC box Pokémon as PokeHub read them, the ones picked, and their
// catch keys sent to move them to the hub.
static BoxPokemon boxPokemon[MAX_BOX_POKEMON];
static bool picked[MAX_BOX_POKEMON];
static int boxCount;
static char withdrawKeys[MAX_BOX_POKEMON * 24];

// The shop, opened from the selected game, and its offers' pictures. The worker fills `shop`
// (and the balance after a purchase); the pictures are decoded on the drawing thread.
static ShopData shop;
static Sprite sprites[MAX_OFFERS];
static long boughtBalance;

// What the screens show while it runs, copied from the worker each frame.
static char liveMessage[256];
static SyncSignInCode liveSignIn;

static void refresh(void) {
	for (int i = 0; i < state.count; i++) {
		state.signedIn[i] = syncIsSignedIn(state.games[i].game->clientId);
		state.status[i] = statusOf(state.games[i].game->clientId);
	}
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

// ---- On the worker thread ------------------------------------------------------------------

// A game whose save the console can write: PokeHub puts the waiting Pokémon in and the edited
// save replaces the game's, after a backup. Leaves the outcome in `result`.
static SyncStatus editGame(const FoundGame* found, const u8* save, u32 size, bool allowSignIn, const char* withdraw) {
	const char* clientId = found->game->clientId;
	SyncEdit edit;
	SyncStatus status = syncEdit(clientId, save, size, allowSignIn, withdraw, &edit);

	if (status != SYNC_OK) {
		syncCopyMessage(result, sizeof(result));
		return status;
	}

	if (!edit.changed) {
		snprintf(result, sizeof(result), "Sent. Nothing was waiting for this game.%s",
			edit.notDelivered ? " Some Pokémon can't go in: see them in PokeHub." : "");
		statusRecord(clientId, SENT_NEW);
		return SYNC_OK;
	}

	// Past this point PokeHub has recorded the change; not writing it is undone right away.
	if (syncCancelled()) {
		free(edit.content);
		if (edit.editId[0]) syncUndoEdit(clientId, edit.editId);
		snprintf(result, sizeof(result), "Cancelled. The save wasn't changed.");
		return SYNC_CANCELLED;
	}

	syncSetMessage("Writing the save...");
	char backup[160];
	SaveWrite written = writeSave(found, save, edit.content, edit.size, backup, sizeof(backup));
	free(edit.content);

	switch (written) {
		case WRITE_OK: {
			size_t used = snprintf(result, sizeof(result), "Done.");
			if (edit.withdrawn) used += snprintf(result + used, sizeof(result) - used, " To the hub: %s.", edit.withdrawnText);
			if (edit.delivered) used += snprintf(result + used, sizeof(result) - used, " Into the PC: %s.", edit.deliveredText);
			if (edit.items) used += snprintf(result + used, sizeof(result) - used, " Into the bag: %s.", edit.itemsText);
			snprintf(result + used, sizeof(result) - used, " The old save is backed up on the SD card.");
			statusRecord(clientId, SENT_NEW);
			return SYNC_OK;
		}
		case WRITE_NO_BACKUP:
			snprintf(result, sizeof(result), "Couldn't back up the save on the SD card, so it wasn't changed. PokeHub sorts it out on the next send.");
			break;
		case WRITE_RESTORE_FAILED:
			snprintf(result, sizeof(result), "Writing failed and the old save couldn't be put back. Copy %s over the game's save before playing.", backup + strlen("sdmc:"));
			break;
		default:
			snprintf(result, sizeof(result), "Couldn't write the save; the game still has its old one. PokeHub sorts it out on the next send.");
			break;
	}
	// The game kept its old save: PokeHub puts back what it moved right away (the next send
	// would too, except for shop items).
	if (written != WRITE_RESTORE_FAILED && edit.editId[0]) syncUndoEdit(clientId, edit.editId);
	statusRecord(clientId, SENT_FAILED);
	return SYNC_FAILED;
}

// Reads one game's save and sends it, recording how it went; `withdraw` lists catch keys to
// move to the hub (a port only), or is NULL. Leaves the outcome in `result`.
static SyncStatus sendGame(int index, bool allowSignIn, const char* withdraw) {
	const FoundGame* found = &state.games[index];
	const char* clientId = found->game->clientId;
	job.current = index;
	syncSetMessage("Reading the save...");

	u8* save = NULL;
	Result error = 0;
	u32 size = readSave(found, &save, &error);
	SyncStatus status = SYNC_FAILED;

	if (size == 0 && found->game->gba && error == 0) {
		snprintf(result, sizeof(result), "No save found: play the game, save once, then come back.");
	} else if (size == 0) {
		snprintf(result, sizeof(result), "Could not read the save (error 0x%08lX).", error);
	} else if (size != found->game->saveSize) {
		snprintf(result, sizeof(result), "The save has %lu bytes, not the expected %lu: not sent.", size, found->game->saveSize);
	} else if (found->game->sdSavePath) {
		status = editGame(found, save, size, allowSignIn, withdraw);
	} else {
		bool isNew = false;
		status = syncSave(clientId, save, size, allowSignIn, &isNew);
		syncCopyMessage(result, sizeof(result));
		if (status == SYNC_OK) statusRecord(clientId, isNew ? SENT_NEW : SENT_SAME);
	}
	if (status == SYNC_FAILED) statusRecord(clientId, SENT_FAILED);

	free(save);
	return status;
}

static void appendName(char* list, size_t size, const PokemonGame* game) {
	size_t used = strlen(list);
	snprintf(list + used, size - used, "%s%s", used ? ", " : "", game->name + strlen("Pokémon "));
}

// Every supported game this console is signed in to, one after another. Games without a sign-in
// are listed rather than asking for several codes in a row.
static Panel sendAll(void) {
	int sent = 0, failed = 0, tried = 0;
	char needSignIn[160] = "";

	for (int i = 0; i < state.count && !syncCancelled(); i++) {
		const PokemonGame* game = state.games[i].game;
		if (!game->supported) continue;

		if (!state.signedIn[i]) {
			appendName(needSignIn, sizeof(needSignIn), game);
			continue;
		}

		tried++;
		SyncStatus status = sendGame(i, false, NULL);
		if (status == SYNC_OK) sent++;
		else if (status == SYNC_NEEDS_SIGN_IN) appendName(needSignIn, sizeof(needSignIn), game);
		else if (status == SYNC_FAILED) failed++;
	}

	if (syncCancelled()) {
		snprintf(result, sizeof(result), "Cancelled after %d of %d.", sent, tried);
		return PANEL_IDLE;
	}
	snprintf(result, sizeof(result), "Sent %d of %d.%s%s%s%s",
		sent, tried,
		failed > 0 ? " Some failed: see their cards." : "",
		needSignIn[0] ? " Needs a sign-in: " : "", needSignIn, needSignIn[0] ? "." : "");
	return failed > 0 ? PANEL_FAILED : PANEL_DONE;
}

// Asks PokeHub what's in the game's PC boxes, for the box screen.
static Panel readBoxes(int index) {
	const FoundGame* found = &state.games[index];
	syncSetMessage("Reading the save...");
	boxCount = 0;

	u8* save = NULL;
	Result error = 0;
	u32 size = readSave(found, &save, &error);
	if (size != found->game->saveSize) {
		free(save);
		snprintf(result, sizeof(result), "Could not read the save.");
		return PANEL_FAILED;
	}

	SyncStatus status = syncReadBoxes(found->game->clientId, save, size, true, boxPokemon, &boxCount);
	free(save);
	syncCopyMessage(result, sizeof(result));
	if (status != SYNC_OK) return status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED;
	return boxCount > 0 ? PANEL_BOXES : PANEL_DONE;
}

static Panel openShop(int index) {
	SyncStatus status = syncLoadShop(state.games[index].game->clientId, &shop);
	syncCopyMessage(result, sizeof(result));
	return status == SYNC_OK ? PANEL_SHOP : status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED;
}

static Panel buyOffer(int index) {
	SyncStatus status = syncBuy(state.games[index].game->clientId, &shop.offers[state.offer], shop.gameId, &boughtBalance);
	syncCopyMessage(result, sizeof(result));
	return status == SYNC_OK ? PANEL_SHOP : PANEL_FAILED;
}

static void runJob(void* argument) {
	(void)argument;
	SyncStatus status;

	switch (job.kind) {
		case JOB_SHOP:
			job.outcome = openShop(job.current);
			break;
		case JOB_BUY:
			job.outcome = buyOffer(job.current);
			break;
		case JOB_SEND:
		case JOB_WITHDRAW:
			status = sendGame(job.current, true, job.kind == JOB_WITHDRAW ? withdrawKeys : NULL);
			job.outcome = status == SYNC_OK ? PANEL_DONE : status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED;
			break;
		case JOB_BOXES:
			job.outcome = readBoxes(job.current);
			break;
		default:
			job.outcome = sendAll();
			break;
	}

	job.running = false;
}

// ---- On the drawing thread -----------------------------------------------------------------

static void startJob(JobKind kind) {
	if (job.kind != JOB_NONE || !state.networkReady) return;

	syncResetCancel();
	syncSetMessage("Starting...");
	job.kind = kind;
	job.current = state.selected;
	job.running = true;

	// Just below this thread's priority, so drawing comes first.
	s32 priority = 0x30;
	svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
	job.thread = threadCreate(runJob, NULL, 0x20000, priority + 1, -1, false);
	if (!job.thread) {
		job.kind = JOB_NONE;
		job.running = false;
		finish(PANEL_FAILED, "Could not start sending (no memory for the worker).");
	}
}

// While a job runs: follow it on the screens. Once it ends: show its result.
static void followJob(void) {
	if (job.kind == JOB_NONE) return;

	if (job.running) {
		state.panel = PANEL_BUSY;
		state.selected = job.current;
		syncCopyMessage(liveMessage, sizeof(liveMessage));
		state.message = liveMessage;
		state.signIn = syncCopySignIn(&liveSignIn) ? &liveSignIn : NULL;
		return;
	}

	threadJoin(job.thread, U64_MAX);
	threadFree(job.thread);
	JobKind finished = job.kind;
	job.kind = JOB_NONE;
	refresh();
	finish(job.outcome, "%s", result);

	if (finished == JOB_SHOP && job.outcome == PANEL_SHOP) {
		state.shop = &shop;
		state.sprites = sprites;
		state.offer = 0;
		state.takesItems = state.games[state.selected].game->sdSavePath != NULL;
		state.message = NULL;
	} else if (finished == JOB_BUY) {
		if (job.outcome == PANEL_SHOP) {
			shop.balance = boughtBalance;
			if (shop.offers[state.offer].stock > 0) shop.offers[state.offer].stock--;
		} else {
			// A refused purchase is shown in the shop, which stays open.
			state.panel = PANEL_SHOP;
		}
	} else if (finished == JOB_SHOP) {
		state.shop = NULL;
	}

	if (job.outcome == PANEL_BOXES) {
		// Opens on the first box with a Pokémon, nothing picked.
		memset(picked, 0, sizeof(picked));
		state.boxPokemon = boxPokemon;
		state.picked = picked;
		state.boxCount = boxCount;
		state.pickedCount = 0;
		state.box = boxPokemon[0].box - 1;
		state.cursor = 0;
		for (int i = 0; i < boxCount; i++) {
			if (boxPokemon[i].box - 1 < state.box) state.box = boxPokemon[i].box - 1;
		}
	}
}

static void closeShop(void) {
	for (int i = 0; i < MAX_OFFERS; i++) spriteFree(&sprites[i]);
	state.shop = NULL;
	state.panel = PANEL_IDLE;
	state.message = NULL;
}

// Decodes one offer's picture per frame, so the shop opens at once and fills in.
static void loadNextSprite(void) {
	for (int i = 0; i < shop.count; i++) {
		if (sprites[i].loaded || !shop.offers[i].spritePath[0]) continue;
		if (!spriteLoad(&sprites[i], shop.offers[i].spritePath)) shop.offers[i].spritePath[0] = '\0';
		return;
	}
}

// In the shop: the D-pad chooses, A buys (after a question), B goes back.
static void useShop(u32 down, UiButton touched) {
	if (state.panel == PANEL_SHOP_CONFIRM) {
		if ((down & KEY_A) || touched == BUTTON_BUY) {
			startJob(JOB_BUY);
		} else if ((down & KEY_B) || touched == BUTTON_BACK) {
			state.panel = PANEL_SHOP;
		}
		return;
	}

	int next = state.offer;
	if (down & KEY_RIGHT) next++;
	if (down & KEY_LEFT) next--;
	if (down & KEY_DOWN) next += SHOP_COLUMNS;
	if (down & KEY_UP) next -= SHOP_COLUMNS;
	if (next >= 0 && next < shop.count && next != state.offer) {
		state.offer = next;
		state.message = NULL;
	}

	if (((down & KEY_A) || touched == BUTTON_BUY) && shop.count > 0 && !uiShopRefusal(&state)) {
		state.panel = PANEL_SHOP_CONFIRM;
	} else if ((down & KEY_B) || touched == BUTTON_BACK) {
		closeShop();
	}
}

// On the box screen: the D-pad moves the cursor, L and R change box, A picks or unpicks, X
// moves the picked Pokémon to the hub, B goes back.
static void pickBoxes(u32 down, UiButton touched) {
	if (down & KEY_RIGHT && state.cursor % BOX_COLUMNS < BOX_COLUMNS - 1) state.cursor++;
	if (down & KEY_LEFT && state.cursor % BOX_COLUMNS > 0) state.cursor--;
	if (down & KEY_DOWN && state.cursor + BOX_COLUMNS < BOX_SLOTS) state.cursor += BOX_COLUMNS;
	if (down & KEY_UP && state.cursor >= BOX_COLUMNS) state.cursor -= BOX_COLUMNS;
	if (down & KEY_R) state.box = (state.box + 1) % BOX_COUNT;
	if (down & KEY_L) state.box = (state.box + BOX_COUNT - 1) % BOX_COUNT;

	if (down & KEY_A) {
		int i = uiBoxPokemonAt(&state, state.cursor);
		if (i >= 0) {
			picked[i] = !picked[i];
			state.pickedCount += picked[i] ? 1 : -1;
		}
	}

	if (((down & KEY_X) || touched == BUTTON_MOVE) && state.pickedCount > 0) {
		size_t used = 0;
		withdrawKeys[0] = '\0';
		for (int i = 0; i < boxCount; i++) {
			if (picked[i]) used += snprintf(withdrawKeys + used, sizeof(withdrawKeys) - used, "%s%s", used ? "," : "", boxPokemon[i].catchKey);
		}
		startJob(JOB_WITHDRAW);
	} else if ((down & KEY_B) || touched == BUTTON_BACK) {
		state.panel = PANEL_IDLE;
		state.message = NULL;
	}
}

static void stopJob(void) {
	if (job.kind == JOB_NONE) return;

	syncCancel();
	threadJoin(job.thread, U64_MAX);
	threadFree(job.thread);
	job.kind = JOB_NONE;
}

static void sendSelected(void) {
	if (state.games[state.selected].game->supported) startJob(JOB_SEND);
}

static void shopSelected(void) {
	if (state.games[state.selected].game->supported) startJob(JOB_SHOP);
}

static void toHubSelected(void) {
	if (state.games[state.selected].game->sdSavePath) startJob(JOB_BOXES);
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
	// For GBA Virtual Console saves; without it, those games just aren't listed.
	bool agbReady = servicesReady && agbInit();

	static FoundGame games[MAX_GAMES];
	state.games = games;
	state.count = servicesReady ? findGames(games) : 0;
	state.networkReady = servicesReady && syncInit();
	state.server = syncServer();
	statusLoad();
	refresh();

	if (!servicesReady) {
		finish(PANEL_FAILED, "Could not open the console's title list. Run this from the Homebrew Launcher, with custom firmware.");
	} else if (!agbReady) {
		finish(PANEL_IDLE, "Could not open the file system's PxiFS0 session: GBA Virtual Console saves can't be read.");
	} else if (unknownGbaTitles()[0]) {
		finish(PANEL_IDLE, "GBA games not recognised as Pokémon: %s.", unknownGbaTitles());
	}

	while (drawing && aptMainLoop()) {
		hidScanInput();
		u32 down = hidKeysDown();

		if (down & KEY_START) break;

		state.tick++;
		if (job.kind != JOB_NONE) {
			// While sending, only B (cancel) and START (exit) do anything.
			if (down & KEY_B) syncCancel();
			followJob();
		} else if (state.count > 0) {
			UiButton touched = BUTTON_NONE;
			if (down & KEY_TOUCH) {
				touchPosition touch;
				hidTouchRead(&touch);
				touched = uiButtonAt(&state, touch);
			}

			if (state.panel == PANEL_BOXES) {
				pickBoxes(down, touched);
				uiDraw(&state);
				continue;
			}

			if (state.shop && (state.panel == PANEL_SHOP || state.panel == PANEL_SHOP_CONFIRM ||
					state.panel == PANEL_DONE || state.panel == PANEL_FAILED)) {
				if (state.panel != PANEL_SHOP_CONFIRM) state.panel = PANEL_SHOP;
				loadNextSprite();
				useShop(down, touched);
				uiDraw(&state);
				continue;
			}

			move(down);
			if (down & KEY_SELECT) shopSelected();
			if ((down & KEY_R) || touched == BUTTON_TO_HUB) toHubSelected();
			if ((down & KEY_A) || touched == BUTTON_SEND) sendSelected();
			if ((down & KEY_Y) || touched == BUTTON_SEND_ALL) startJob(JOB_SEND_ALL);
			if ((down & KEY_X) || touched == BUTTON_SIGN_OUT) signOutSelected();
		}

		uiDraw(&state);
	}

	stopJob();
	for (int i = 0; i < MAX_OFFERS; i++) spriteFree(&sprites[i]);
	statusFree();
	if (state.networkReady) syncExit();
	freeGames(games, state.count);
	if (agbReady) agbExit();
	if (servicesReady) {
		fsExit();
		amExit();
	}
	if (drawing) uiExit();
	gfxExit();
	return 0;
}
