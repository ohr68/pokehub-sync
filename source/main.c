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
typedef enum { JOB_NONE, JOB_SEND, JOB_SEND_ALL, JOB_BOXES, JOB_WITHDRAW, JOB_SHOP, JOB_BUY, JOB_WAITING } JobKind;

static struct {
	JobKind kind;
	Thread thread;
	volatile bool running;
	// The game being sent.
	volatile int current;
	Panel outcome;
	// Runs without a spinner and gives way to anything the player starts (JOB_WAITING).
	bool quiet;
} job;

// Per game: what PokeHub has waiting for it, asked when the game is chosen, and whether it was
// asked since the last change. `fetched` is the worker's answer, copied in once it's done.
static SyncWaiting waiting[MAX_GAMES];
static bool waitingAsked[MAX_GAMES];
static SyncWaiting fetched;
// The frame the selection last changed, so a game is asked about once the D-pad rests.
static u32 selectedAt;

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

// Whether the last edit changed the game's save (something came in or went out).
static bool lastEditWrote;

// The result screen: what the last send changed, and the pictures for its rows.
static SyncChange changes[MAX_CHANGES];
static int changeCount;
static Sprite changeSprites[MAX_CHANGES];
// Whether the last Boxes job got the boxes from PokeHub.
static bool boxesRead;

// The shown box's pictures, by slot, decoded on the drawing thread; `slotSpriteOf` is the box
// Pokémon each one is for (-1 for none yet), and `spritesBox` the box they belong to.
static Sprite slotSprites[BOX_SLOTS];
static int slotSpriteOf[BOX_SLOTS];
static int spritesBox = -1;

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
		// Ones that couldn't go in are still worth a row each.
		memcpy(changes, edit.changes, sizeof(changes));
		changeCount = edit.changeCount;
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
			lastEditWrote = true;
			memcpy(changes, edit.changes, sizeof(changes));
			changeCount = edit.changeCount;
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

// For the Boxes tab: brings in what's waiting for the game first (the same write as Send), so
// the boxes show it, then asks PokeHub what's in them and fetches their pictures.
static Panel readBoxes(int index) {
	const FoundGame* found = &state.games[index];
	boxCount = 0;
	boxesRead = false;
	lastEditWrote = false;

	SyncStatus sent = sendGame(index, true, NULL);
	if (sent == SYNC_CANCELLED) return PANEL_IDLE;
	if (sent != SYNC_OK) return PANEL_FAILED;
	char arrived[sizeof(result)] = "";
	if (lastEditWrote) snprintf(arrived, sizeof(arrived), "%s", result);

	syncSetMessage("Reading the boxes...");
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
	if (status != SYNC_OK) {
		syncCopyMessage(result, sizeof(result));
		return status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED;
	}
	boxesRead = true;

	for (int i = 0; i < boxCount && !syncCancelled(); i++) {
		char path[96];
		syncSetMessage("Fetching pictures...");
		syncFetchPokemonSprite(boxPokemon[i].speciesId, boxPokemon[i].isShiny, path, sizeof(path));
	}

	// What came in stays on screen over the boxes.
	snprintf(result, sizeof(result), "%s", arrived);
	return arrived[0] ? PANEL_DONE : PANEL_IDLE;
}

static Panel openShop(int index) {
	SyncStatus status = syncLoadShop(state.games[index].game->clientId, &shop);
	if (status == SYNC_OK) {
		result[0] = '\0';
		return PANEL_IDLE;
	}
	syncCopyMessage(result, sizeof(result));
	return status == SYNC_CANCELLED ? PANEL_IDLE : PANEL_FAILED;
}

static Panel buyOffer(int index) {
	SyncStatus status = syncBuy(state.games[index].game->clientId, &shop.offers[state.offer], shop.gameId, &boughtBalance);
	syncCopyMessage(result, sizeof(result));
	return status == SYNC_OK ? PANEL_DONE : PANEL_FAILED;
}

static void runJob(void* argument) {
	(void)argument;
	SyncStatus status;

	switch (job.kind) {
		case JOB_WAITING:
			syncGetWaiting(state.games[job.current].game->clientId, &fetched);
			break;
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

static void stopJob(void);

static void startJob(JobKind kind) {
	// A quiet lookup gives way.
	if (job.kind != JOB_NONE && job.quiet && kind != JOB_WAITING) stopJob();
	if (job.kind != JOB_NONE || !state.networkReady) return;

	syncResetCancel();
	job.quiet = kind == JOB_WAITING;
	if (!job.quiet) changeCount = 0;
	if (!job.quiet) syncSetMessage("Starting...");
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
		finish(PANEL_FAILED, "Could not start (no memory for the worker).");
	}
}

static void freeShop(void) {
	for (int i = 0; i < MAX_OFFERS; i++) spriteFree(&sprites[i]);
	state.shop = NULL;
}

static void freeBoxSprites(void) {
	for (int slot = 0; slot < BOX_SLOTS; slot++) {
		spriteFree(&slotSprites[slot]);
		slotSpriteOf[slot] = -1;
	}
	spritesBox = -1;
}

// Decodes one picture of the shown box per frame; changing box lets the old ones go.
static void loadBoxSprites(void) {
	if (state.tab != TAB_BOXES || !state.boxesLoaded) return;
	if (spritesBox != state.box) {
		freeBoxSprites();
		spritesBox = state.box;
	}

	for (int slot = 0; slot < BOX_SLOTS; slot++) {
		int i = uiBoxPokemonAt(&state, slot);
		if (i < 0 || slotSpriteOf[slot] == i) continue;

		char path[96];
		spriteFree(&slotSprites[slot]);
		snprintf(path, sizeof(path), "sdmc:/3ds/pokehub-sync/sprites/pokemon-%d%s.png", boxPokemon[i].speciesId, boxPokemon[i].isShiny ? "-shiny" : "");
		spriteLoad(&slotSprites[slot], path);
		slotSpriteOf[slot] = i;
		return;
	}
}

// The PC boxes as read, opening on the first box with a Pokémon, nothing picked.
static void showBoxes(void) {
	freeBoxSprites();
	state.boxSprites = slotSprites;
	memset(picked, 0, sizeof(picked));
	state.boxPokemon = boxPokemon;
	state.picked = picked;
	state.boxCount = boxCount;
	state.pickedCount = 0;
	state.cursor = 0;
	state.box = boxCount ? BOX_COUNT - 1 : 0;
	for (int i = 0; i < boxCount; i++) {
		if (boxPokemon[i].box - 1 < state.box) state.box = boxPokemon[i].box - 1;
	}
	state.boxesLoaded = true;
}

// The ones just moved to the hub leave the list.
static void dropPicked(void) {
	int kept = 0;
	for (int i = 0; i < boxCount; i++) {
		if (!picked[i]) boxPokemon[kept++] = boxPokemon[i];
	}
	boxCount = kept;
	freeBoxSprites();
	memset(picked, 0, sizeof(picked));
	state.boxCount = boxCount;
	state.pickedCount = 0;
}

// While a job runs: follow it on the screens. Once it ends: show its result.
static void followJob(void) {
	if (job.kind == JOB_NONE) return;

	if (job.quiet) {
		if (job.running) return;
		threadJoin(job.thread, U64_MAX);
		threadFree(job.thread);
		if (fetched.loaded) waiting[job.current] = fetched;
		job.kind = JOB_NONE;
		return;
	}

	if (job.running) {
		state.panel = PANEL_BUSY;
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
	// What's waiting may have changed: asked again when the game is chosen.
	memset(waitingAsked, 0, sizeof(waitingAsked));
	if (finished != JOB_SHOP && finished != JOB_BOXES) memset(waiting, 0, sizeof(waiting));
	finish(job.outcome, "%s", result);
	if (!result[0]) state.message = NULL;

	switch (finished) {
		case JOB_SHOP:
			if (job.outcome == PANEL_IDLE && result[0] == '\0') {
				state.shop = &shop;
				state.sprites = sprites;
				state.offer = 0;
				state.takesItems = state.games[state.selected].game->sdSavePath != NULL;
			}
			break;
		case JOB_BUY:
			if (job.outcome == PANEL_DONE) {
				shop.balance = boughtBalance;
				if (shop.offers[state.offer].stock > 0) shop.offers[state.offer].stock--;
			}
			break;
		case JOB_BOXES:
			if (boxesRead) showBoxes();
			break;
		case JOB_WITHDRAW:
			if (job.outcome == PANEL_DONE) dropPicked();
			break;
		default:
			break;
	}

	// A send or a move that changed something gets the result screen.
	bool opening = finished == JOB_BOXES && !lastEditWrote;
	if (changeCount > 0 && (job.outcome == PANEL_DONE || job.outcome == PANEL_IDLE) && finished != JOB_SEND_ALL && !opening) {
		for (int i = 0; i < MAX_CHANGES; i++) spriteFree(&changeSprites[i]);
		state.changes = changes;
		state.changeSprites = changeSprites;
		state.changeCount = changeCount;
		state.changeScroll = 0;
		state.panel = PANEL_RESULT;
	}
}

// Decodes one row's picture per frame on the result screen.
static void loadChangeSprites(void) {
	if (state.panel != PANEL_RESULT) return;
	for (int i = 0; i < changeCount; i++) {
		if (changeSprites[i].loaded || !changes[i].spritePath[0]) continue;
		if (!spriteLoad(&changeSprites[i], changes[i].spritePath)) changes[i].spritePath[0] = '\0';
		return;
	}
}

// OK (or B) closes the result screen; the D-pad scrolls it.
static void useResult(u32 down, UiHit hit) {
	if ((down & KEY_DOWN) && state.changeScroll + CHANGE_ROWS_SHOWN < state.changeCount) state.changeScroll++;
	if ((down & KEY_UP) && state.changeScroll > 0) state.changeScroll--;

	if ((down & (KEY_A | KEY_B)) || hit.kind == HIT_OK) {
		for (int i = 0; i < MAX_CHANGES; i++) spriteFree(&changeSprites[i]);
		state.panel = PANEL_IDLE;
		state.message = NULL;
	}
}

// Opens a tab for the selected game: Boxes and Shop read what they show from PokeHub.
static void openTab(Tab tab) {
	if (job.kind != JOB_NONE && !job.quiet) return;
	if (state.tab == TAB_SHOP && tab != TAB_SHOP) freeShop();

	state.tab = tab;
	state.panel = PANEL_IDLE;
	state.message = NULL;
	state.boxesLoaded = false;

	if (tab == TAB_BOXES && state.games[state.selected].game->sdSavePath) startJob(JOB_BOXES);
	if (tab == TAB_SHOP && state.games[state.selected].game->supported) startJob(JOB_SHOP);
}

// Asks what's waiting for the chosen game, once the D-pad has rested on it for a moment.
static void askWaiting(void) {
	int i = state.selected;
	if (job.kind != JOB_NONE || state.tab != TAB_GAMES || state.tick - selectedAt < 20) return;
	if (waitingAsked[i] || !state.signedIn[i] || !state.games[i].game->supported) return;

	waitingAsked[i] = true;
	startJob(JOB_WAITING);
}

// A result stays until the next key or touch.
static void clearResult(void) {
	if (state.panel == PANEL_DONE || state.panel == PANEL_FAILED) {
		state.panel = PANEL_IDLE;
		state.message = NULL;
	}
}

// Decodes one offer's picture per frame, so the shop opens at once and fills in.
static void loadNextSprite(void) {
	if (!state.shop) return;
	for (int i = 0; i < shop.count; i++) {
		if (sprites[i].loaded || !shop.offers[i].spritePath[0]) continue;
		if (!spriteLoad(&sprites[i], shop.offers[i].spritePath)) shop.offers[i].spritePath[0] = '\0';
		return;
	}
}

// The D-pad moves through the cards: left and right within a row, up and down between rows.
static void useGames(u32 down, UiHit hit) {
	int next = state.selected;
	if (down & KEY_RIGHT) next++;
	if (down & KEY_LEFT) next--;
	if (down & KEY_DOWN) next += CARD_COLUMNS;
	if (down & KEY_UP) next -= CARD_COLUMNS;
	if (next >= 0 && next < state.count && next != state.selected) {
		state.selected = next;
		state.panel = PANEL_IDLE;
		state.message = NULL;
		selectedAt = state.tick;
	}

	const FoundGame* found = &state.games[state.selected];
	if (((down & KEY_A) || hit.kind == HIT_SEND) && found->game->supported) startJob(JOB_SEND);
	if ((down & KEY_Y) || hit.kind == HIT_SEND_ALL) startJob(JOB_SEND_ALL);
	if (((down & KEY_X) || hit.kind == HIT_SIGN_OUT) && state.signedIn[state.selected]) {
		syncSignOut(found->game->clientId);
		waiting[state.selected] = (SyncWaiting){ 0 };
		refresh();
		finish(PANEL_DONE, "Signed out. The next send asks for a new code.");
	}
}

static void togglePick(void) {
	int i = uiBoxPokemonAt(&state, state.cursor);
	if (i < 0) return;
	picked[i] = !picked[i];
	state.pickedCount += picked[i] ? 1 : -1;
}

// Boxes: the D-pad or a touch moves the cursor (touching a Pokémon also picks it), L and R
// change box, A picks, X moves the picked ones to the hub.
static void useBoxes(u32 down, UiHit hit) {
	if (!state.boxesLoaded) return;

	if (down & KEY_RIGHT && state.cursor % BOX_COLUMNS < BOX_COLUMNS - 1) state.cursor++;
	if (down & KEY_LEFT && state.cursor % BOX_COLUMNS > 0) state.cursor--;
	if (down & KEY_DOWN && state.cursor + BOX_COLUMNS < BOX_SLOTS) state.cursor += BOX_COLUMNS;
	if (down & KEY_UP && state.cursor >= BOX_COLUMNS) state.cursor -= BOX_COLUMNS;
	if ((down & KEY_R) || hit.kind == HIT_BOX_NEXT) state.box = (state.box + 1) % BOX_COUNT;
	if ((down & KEY_L) || hit.kind == HIT_BOX_PREVIOUS) state.box = (state.box + BOX_COUNT - 1) % BOX_COUNT;

	if (hit.kind == HIT_BOX_SLOT) {
		state.cursor = hit.index;
		togglePick();
	} else if (down & KEY_A) {
		togglePick();
	}

	if (((down & KEY_X) || hit.kind == HIT_MOVE) && state.pickedCount > 0) {
		size_t used = 0;
		withdrawKeys[0] = '\0';
		for (int i = 0; i < boxCount; i++) {
			if (picked[i]) used += snprintf(withdrawKeys + used, sizeof(withdrawKeys) - used, "%s%s", used ? "," : "", boxPokemon[i].catchKey);
		}
		startJob(JOB_WITHDRAW);
	}
}

// Shop: the D-pad or a touch chooses (touching the chosen offer again buys it), A buys after a
// question.
static void useShop(u32 down, UiHit hit) {
	if (!state.shop || shop.count == 0) return;

	if (state.panel == PANEL_CONFIRM) {
		if ((down & KEY_A) || hit.kind == HIT_BUY) {
			startJob(JOB_BUY);
		} else if ((down & KEY_B) || hit.kind == HIT_CANCEL) {
			state.panel = PANEL_IDLE;
		}
		return;
	}

	int next = state.offer;
	if (down & KEY_RIGHT) next++;
	if (down & KEY_LEFT) next--;
	if (down & KEY_DOWN) next += SHOP_COLUMNS;
	if (down & KEY_UP) next -= SHOP_COLUMNS;
	bool buy = down & KEY_A;
	if (hit.kind == HIT_OFFER) {
		buy = hit.index == state.offer;
		next = hit.index;
	}
	if (next >= 0 && next < shop.count) state.offer = next;

	if (buy && !uiShopRefusal(&state)) state.panel = PANEL_CONFIRM;
}

static void stopJob(void) {
	if (job.kind == JOB_NONE) return;

	syncCancel();
	threadJoin(job.thread, U64_MAX);
	threadFree(job.thread);
	job.kind = JOB_NONE;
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
	state.waiting = waiting;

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
		if (job.kind != JOB_NONE && job.quiet) followJob();

		if (job.kind != JOB_NONE && !job.quiet) {
			// While something runs, only B (cancel) and START (exit) do anything.
			if (down & KEY_B) syncCancel();
			followJob();
		} else if (state.count > 0) {
			UiHit hit = { HIT_NONE, 0 };
			if (down & KEY_TOUCH) {
				touchPosition touch;
				hidTouchRead(&touch);
				hit = uiHitAt(&state, touch);
			}
			if (state.panel == PANEL_RESULT) {
				loadChangeSprites();
				useResult(down, hit);
				uiDraw(&state);
				continue;
			}
			if (down || hit.kind != HIT_NONE) clearResult();

			if (hit.kind == HIT_TAB && hit.index != (int)state.tab) {
				openTab((Tab)hit.index);
			} else if (down & KEY_SELECT) {
				openTab((Tab)((state.tab + 1) % TAB_COUNT));
			} else if ((down & KEY_B) && state.tab != TAB_GAMES && state.panel != PANEL_CONFIRM) {
				openTab(TAB_GAMES);
			} else if (state.tab == TAB_GAMES) {
				useGames(down, hit);
			} else if (state.tab == TAB_BOXES) {
				useBoxes(down, hit);
			} else {
				useShop(down, hit);
			}
			loadNextSprite();
			loadBoxSprites();
			askWaiting();
		}

		uiDraw(&state);
	}

	stopJob();
	freeShop();
	freeBoxSprites();
	for (int i = 0; i < MAX_CHANGES; i++) spriteFree(&changeSprites[i]);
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
