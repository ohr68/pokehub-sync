#include "ui.h"

#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "qr.h"

// PokeHub's colours, on a dark background like the console's own menus.
#define COLOR_BACKGROUND C2D_Color32(0x18, 0x18, 0x1B, 0xFF)
#define COLOR_CARD C2D_Color32(0x27, 0x27, 0x2A, 0xFF)
#define COLOR_CARD_SELECTED C2D_Color32(0x3F, 0x3F, 0x46, 0xFF)
#define COLOR_RED C2D_Color32(0xDC, 0x26, 0x26, 0xFF)
#define COLOR_RED_DARK C2D_Color32(0x99, 0x1B, 0x1B, 0xFF)
#define COLOR_WHITE C2D_Color32(0xFA, 0xFA, 0xFA, 0xFF)
#define COLOR_MUTED C2D_Color32(0xA1, 0xA1, 0xAA, 0xFF)
#define COLOR_DISABLED C2D_Color32(0x52, 0x52, 0x5B, 0xFF)
#define COLOR_GREEN C2D_Color32(0x4A, 0xDE, 0x80, 0xFF)
#define COLOR_AMBER C2D_Color32(0xFB, 0xBF, 0x24, 0xFF)
#define COLOR_ICON_BACK C2D_Color32(0x3F, 0x3F, 0x46, 0xFF)

#define HEADER_HEIGHT 32
#define CARD_WIDTH 188
#define CARD_HEIGHT 60
#define CARD_GAP 6
#define CARD_MARGIN 8
#define CARD_ROWS_SHOWN 3

#define BUTTON_Y 170
#define BUTTON_HEIGHT 56
#define SEND_X 12
#define SEND_WIDTH 70
#define SEND_ALL_X 86
#define SEND_ALL_WIDTH 70
#define TO_HUB_X 160
#define TO_HUB_WIDTH 70
#define SIGN_OUT_X 234
#define SIGN_OUT_WIDTH 74
// The box screen's two buttons.
#define MOVE_X 12
#define MOVE_WIDTH 200
#define BACK_X 216
#define BACK_WIDTH 92

#define BOX_TOP 58
#define BOX_CELL_WIDTH 64
#define BOX_CELL_HEIGHT 36

static C3D_RenderTarget* top;
static C3D_RenderTarget* bottom;
static C2D_TextBuf textBuffer;

bool uiInit(void) {
	if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE)) return false;
	if (!C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) return false;
	C2D_Prepare();

	top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	textBuffer = C2D_TextBufNew(4096);
	return top && bottom && textBuffer;
}

void uiExit(void) {
	C2D_TextBufDelete(textBuffer);
	C2D_Fini();
	C3D_Fini();
}

// ---- Drawing helpers -----------------------------------------------------------------------

// Text in the console's own font, which has accents. `flags` adds alignment
// (C2D_AlignRight, C2D_AlignCenter); a `wrap` above 0 wraps it at that width.
static void drawText(const char* string, float x, float y, float size, u32 color, u32 flags, float wrap) {
	C2D_Text text;
	C2D_TextParse(&text, textBuffer, string);
	C2D_TextOptimize(&text);

	if (wrap > 0) {
		C2D_DrawText(&text, C2D_WithColor | C2D_WordWrap | flags, x, y, 0.5f, size, size, color, wrap);
	} else {
		C2D_DrawText(&text, C2D_WithColor | flags, x, y, 0.5f, size, size, color);
	}
}

static void drawRect(float x, float y, float width, float height, u32 color) {
	C2D_DrawRectSolid(x, y, 0.5f, width, height, color);
}

// Eight dots in a circle, the brightest one going round.
static void drawSpinner(float centerX, float centerY, u32 tick) {
	const int dots = 8;
	int lead = (tick / 6) % dots;
	for (int i = 0; i < dots; i++) {
		float angle = i * 2.0f * (float)M_PI / dots - (float)M_PI / 2;
		int age = (lead - i + dots) % dots;
		u8 alpha = (u8)(0xFF - age * 0x1C);
		C2D_DrawCircleSolid(centerX + cosf(angle) * 12, centerY + sinf(angle) * 12, 0.5f, 2.5f, C2D_Color32(0xFA, 0xFA, 0xFA, alpha));
	}
}

// The "Pokémon" every name starts with is drawn small above the rest.
static const char* shortName(const char* name) {
	static const char PREFIX[] = "Pokémon ";
	return strncmp(name, PREFIX, sizeof(PREFIX) - 1) == 0 ? name + sizeof(PREFIX) - 1 : name;
}

static void cardStatus(const UiState* state, int i, const char** text, u32* color) {
	static char described[48];
	const GameStatus* status = &state->status[i];

	if (!state->games[i].game->supported) {
		*text = "PokeHub doesn't read it yet";
		*color = COLOR_AMBER;
	} else if (status->result != SENT_NEVER && (state->signedIn[i] || status->result == SENT_FAILED)) {
		statusDescribe(status, described, sizeof(described));
		*text = described;
		*color = status->result == SENT_FAILED ? COLOR_RED : COLOR_GREEN;
	} else if (state->signedIn[i]) {
		*text = "Signed in";
		*color = COLOR_GREEN;
	} else {
		*text = "Not signed in";
		*color = COLOR_MUTED;
	}
}

// ---- Top screen ----------------------------------------------------------------------------

static void drawSignInTop(const SyncSignInCode* code);

static void drawCard(const UiState* state, int i, float x, float y) {
	const FoundGame* found = &state->games[i];
	bool selected = i == state->selected;

	if (selected) drawRect(x - 2, y - 2, CARD_WIDTH + 4, CARD_HEIGHT + 4, COLOR_RED);
	drawRect(x, y, CARD_WIDTH, CARD_HEIGHT, selected ? COLOR_CARD_SELECTED : COLOR_CARD);

	if (found->hasIcon) {
		C2D_DrawImageAt(found->icon, x + 6, y + 6, 0.5f, NULL, 1.0f, 1.0f);
	} else {
		drawRect(x + 6, y + 6, 48, 48, COLOR_ICON_BACK);
	}

	drawText("Pokémon", x + 62, y + 5, 0.38f, COLOR_MUTED, 0, 0);
	drawText(found->media == MEDIATYPE_GAME_CARD ? "CARTRIDGE" : "SD", x + CARD_WIDTH - 6, y + 5, 0.34f, COLOR_MUTED, C2D_AlignRight, 0);
	drawText(shortName(found->game->name), x + 62, y + 17, 0.55f, COLOR_WHITE, 0, 0);

	const char* status;
	u32 color;
	cardStatus(state, i, &status, &color);
	drawText(status, x + 62, y + 41, 0.38f, color, 0, 0);
}

int uiBoxPokemonAt(const UiState* state, int slot) {
	for (int i = 0; i < state->boxCount; i++) {
		if (state->boxPokemon[i].box == state->box + 1 && state->boxPokemon[i].slot == slot + 1) return i;
	}
	return -1;
}

// The box shown, as the game lays it out: 6 columns, 5 rows. Picked Pokémon are red; the
// cursor is a white frame.
static void drawBoxes(const UiState* state) {
	char title[32];
	snprintf(title, sizeof(title), "Box %d of %d", state->box + 1, BOX_COUNT);
	drawText("L", 12, HEADER_HEIGHT + 6, 0.5f, COLOR_MUTED, 0, 0);
	drawText(title, TOP_WIDTH / 2, HEADER_HEIGHT + 4, 0.55f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText("R", TOP_WIDTH - 12, HEADER_HEIGHT + 6, 0.5f, COLOR_MUTED, C2D_AlignRight, 0);

	for (int slot = 0; slot < BOX_SLOTS; slot++) {
		float x = 8 + (slot % BOX_COLUMNS) * BOX_CELL_WIDTH;
		float y = BOX_TOP + (slot / BOX_COLUMNS) * BOX_CELL_HEIGHT;
		int i = uiBoxPokemonAt(state, slot);
		bool picked = i >= 0 && state->picked[i];

		if (slot == state->cursor) drawRect(x - 1, y - 1, BOX_CELL_WIDTH, BOX_CELL_HEIGHT, COLOR_WHITE);
		drawRect(x + 1, y + 1, BOX_CELL_WIDTH - 4, BOX_CELL_HEIGHT - 4, picked ? COLOR_RED : i >= 0 ? COLOR_CARD_SELECTED : COLOR_CARD);
		if (i < 0) continue;

		const BoxPokemon* pokemon = &state->boxPokemon[i];
		char level[16];
		snprintf(level, sizeof(level), "Lv %d%s", pokemon->level, pokemon->isShiny ? "  shiny" : "");
		drawText(pokemon->name, x + 5, y + 4, 0.38f, COLOR_WHITE, 0, 0);
		drawText(level, x + 5, y + 18, 0.34f, pokemon->isShiny ? COLOR_AMBER : COLOR_MUTED, 0, 0);
	}
}

static void drawTop(const UiState* state) {
	C2D_TargetClear(top, COLOR_BACKGROUND);
	C2D_SceneBegin(top);

	drawRect(0, 0, TOP_WIDTH, HEADER_HEIGHT, COLOR_RED);
	drawText("PokeHub Sync", 12, 6, 0.62f, COLOR_WHITE, 0, 0);
	drawText("START: exit", TOP_WIDTH - 12, 10, 0.42f, COLOR_WHITE, C2D_AlignRight, 0);

	if (state->panel == PANEL_BUSY && state->signIn) {
		drawSignInTop(state->signIn);
		return;
	}

	if (state->panel == PANEL_BOXES) {
		drawBoxes(state);
		return;
	}

	if (state->count == 0) {
		drawText("No Pokémon 3DS game found, on the cartridge or installed.", TOP_WIDTH / 2, 110, 0.5f, COLOR_MUTED, C2D_AlignCenter, 0);
		return;
	}

	// Scrolls so the chosen card's row is always among the rows shown.
	int selectedRow = state->selected / CARD_COLUMNS;
	int firstRow = selectedRow < CARD_ROWS_SHOWN ? 0 : selectedRow - CARD_ROWS_SHOWN + 1;

	for (int i = firstRow * CARD_COLUMNS; i < state->count; i++) {
		int row = i / CARD_COLUMNS - firstRow;
		if (row >= CARD_ROWS_SHOWN) break;

		float x = CARD_MARGIN + (i % CARD_COLUMNS) * (CARD_WIDTH + CARD_GAP + 2);
		float y = HEADER_HEIGHT + CARD_MARGIN + row * (CARD_HEIGHT + CARD_GAP);
		drawCard(state, i, x, y);
	}
}

// ---- Bottom screen -------------------------------------------------------------------------

static void drawButton(const char* label, const char* key, float x, float width, u32 color, bool enabled) {
	drawRect(x, BUTTON_Y, width, BUTTON_HEIGHT, enabled ? color : COLOR_DISABLED);
	u32 textColor = enabled ? COLOR_WHITE : COLOR_MUTED;
	drawText(label, x + width / 2, BUTTON_Y + 12, 0.52f, textColor, C2D_AlignCenter, 0);
	drawText(key, x + width / 2, BUTTON_Y + 34, 0.4f, textColor, C2D_AlignCenter, 0);
}

// The QR code for the approval page with the code filled in, made once per code.
static QrCode qrCode;
static char qrFor[sizeof(((SyncSignInCode*)0)->verificationUriComplete)];
static bool hasQrCode;

static void drawQrCode(const SyncSignInCode* code) {
	if (strcmp(qrFor, code->verificationUriComplete) != 0) {
		snprintf(qrFor, sizeof(qrFor), "%s", code->verificationUriComplete);
		hasQrCode = qrEncode(qrFor, &qrCode);
	}
	if (!hasQrCode) {
		drawText("The link is too long for a QR code: type the code instead.", 12, 80, 0.5f, COLOR_MUTED, 0, BOTTOM_WIDTH - 24);
		return;
	}

	// Black on white, with the four-module white border readers need.
	int modules = qrCode.size + 8;
	int pixel = 200 / modules;
	if (pixel > 5) pixel = 5;
	float side = modules * pixel;
	float left = (BOTTOM_WIDTH - side) / 2, top = 8;

	drawRect(left, top, side, side, C2D_Color32(0xFF, 0xFF, 0xFF, 0xFF));
	for (int y = 0; y < qrCode.size; y++) {
		for (int x = 0; x < qrCode.size; x++) {
			if (qrCode.dark[y][x]) drawRect(left + (x + 4) * pixel, top + (y + 4) * pixel, pixel, pixel, C2D_Color32(0, 0, 0, 0xFF));
		}
	}
}

static void drawSignInTop(const SyncSignInCode* code) {
	drawText("Sign in to PokeHub", TOP_WIDTH / 2, HEADER_HEIGHT + 14, 0.7f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText("Scan the code below with your phone and approve. Or open this page and type the code:",
		24, HEADER_HEIGHT + 46, 0.45f, COLOR_MUTED, 0, TOP_WIDTH - 48);
	drawText(code->verificationUri, TOP_WIDTH / 2, HEADER_HEIGHT + 90, 0.45f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText(code->userCode, TOP_WIDTH / 2, HEADER_HEIGHT + 118, 1.5f, COLOR_WHITE, C2D_AlignCenter, 0);
}

static void drawSignInBottom(const SyncSignInCode* code) {
	drawQrCode(code);
	drawText("Waiting for you to approve...   B: cancel", BOTTOM_WIDTH / 2, 218, 0.42f, COLOR_MUTED, C2D_AlignCenter, 0);
}

static void drawBottom(const UiState* state) {
	C2D_TargetClear(bottom, COLOR_BACKGROUND);
	C2D_SceneBegin(bottom);

	if (state->panel == PANEL_BUSY && state->signIn) {
		drawSignInBottom(state->signIn);
		return;
	}

	if (state->count == 0) {
		drawText("Put a Pokémon cartridge in, or install a game, then open the app again.", 12, 20, 0.5f, COLOR_MUTED, 0, BOTTOM_WIDTH - 24);
		return;
	}

	const FoundGame* found = &state->games[state->selected];
	drawText(found->game->name, 12, 10, 0.6f, COLOR_WHITE, 0, 0);

	if (state->panel == PANEL_BOXES) {
		drawText("Pick the Pokémon to move to the hub. They leave the game's save, which is backed up first.",
			12, 42, 0.48f, COLOR_MUTED, 0, BOTTOM_WIDTH - 24);
		drawText("D-Pad: move   A: pick   L/R: box", BOTTOM_WIDTH / 2, 120, 0.42f, COLOR_MUTED, C2D_AlignCenter, 0);

		char label[32];
		snprintf(label, sizeof(label), state->pickedCount ? "Move %d to hub" : "Move to hub", state->pickedCount);
		drawButton(label, "X", MOVE_X, MOVE_WIDTH, COLOR_RED, state->pickedCount > 0);
		drawButton("Back", "B", BACK_X, BACK_WIDTH, COLOR_RED_DARK, true);
		return;
	}

	const char* message = state->message;
	u32 color = COLOR_MUTED;
	if (state->panel == PANEL_DONE) color = COLOR_GREEN;
	if (state->panel == PANEL_FAILED) color = COLOR_RED;
	if (state->panel == PANEL_IDLE && !message) {
		message = !found->game->supported ? "PokeHub doesn't read this game's saves yet."
			: !state->networkReady ? "The network isn't on: turn on Wi-Fi and open the app again."
			: found->game->sdSavePath ? "Sends this game's save to PokeHub, and puts in the Pokémon waiting for it (the old save is backed up first)."
			: found->game->gba ? "Sends this game's save to PokeHub as a new backup. The GBA games' pages don't pick it up yet."
			: "Sends this game's save to PokeHub as a new backup. The game's page in PokeHub then syncs it.";
	}
	drawText(message ? message : "", 12, 42, 0.48f, color, 0, BOTTOM_WIDTH - 24);
	if (state->panel == PANEL_BUSY) {
		drawSpinner(BOTTOM_WIDTH / 2, 128, state->tick);
		drawText("B: cancel", BOTTOM_WIDTH / 2, 146, 0.4f, COLOR_MUTED, C2D_AlignCenter, 0);
	}

	bool idle = state->panel != PANEL_BUSY;
	bool canSend = idle && found->game->supported && state->networkReady;
	bool canSignOut = idle && state->signedIn[state->selected];
	bool anySignedIn = false;
	for (int i = 0; i < state->count; i++) anySignedIn |= state->signedIn[i] && state->games[i].game->supported;

	drawButton(state->panel == PANEL_BUSY ? "Sending..." : "Send", "A", SEND_X, SEND_WIDTH, COLOR_RED, canSend);
	drawButton("Send all", "Y", SEND_ALL_X, SEND_ALL_WIDTH, COLOR_RED, idle && state->networkReady && anySignedIn);
	drawButton("To hub", "R", TO_HUB_X, TO_HUB_WIDTH, COLOR_RED, canSend && found->game->sdSavePath);
	drawButton("Sign out", "X", SIGN_OUT_X, SIGN_OUT_WIDTH, COLOR_RED_DARK, canSignOut);

	drawText(state->server, BOTTOM_WIDTH / 2, 228, 0.34f, COLOR_DISABLED, C2D_AlignCenter, 0);
}

void uiDraw(const UiState* state) {
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(textBuffer);
	drawTop(state);
	drawBottom(state);
	C3D_FrameEnd(0);
}

UiButton uiButtonAt(const UiState* state, touchPosition touch) {
	if (touch.py < BUTTON_Y || touch.py >= BUTTON_Y + BUTTON_HEIGHT) return BUTTON_NONE;
	if (state->panel == PANEL_BOXES) {
		if (touch.px >= MOVE_X && touch.px < MOVE_X + MOVE_WIDTH) return BUTTON_MOVE;
		if (touch.px >= BACK_X && touch.px < BACK_X + BACK_WIDTH) return BUTTON_BACK;
		return BUTTON_NONE;
	}
	if (touch.px >= SEND_X && touch.px < SEND_X + SEND_WIDTH) return BUTTON_SEND;
	if (touch.px >= TO_HUB_X && touch.px < TO_HUB_X + TO_HUB_WIDTH) return BUTTON_TO_HUB;
	if (touch.px >= SEND_ALL_X && touch.px < SEND_ALL_X + SEND_ALL_WIDTH) return BUTTON_SEND_ALL;
	if (touch.px >= SIGN_OUT_X && touch.px < SIGN_OUT_X + SIGN_OUT_WIDTH) return BUTTON_SIGN_OUT;
	return BUTTON_NONE;
}
