#include "ui.h"

#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "qr.h"

// PokeHub's colours, on a dark background like the console's own menus.
#define COLOR_BACKGROUND C2D_Color32(0x18, 0x18, 0x1B, 0xFF)
#define COLOR_BAR C2D_Color32(0x0F, 0x0F, 0x11, 0xFF)
#define COLOR_CARD C2D_Color32(0x27, 0x27, 0x2A, 0xFF)
#define COLOR_CARD_SELECTED C2D_Color32(0x3F, 0x3F, 0x46, 0xFF)
#define COLOR_RED C2D_Color32(0xDC, 0x26, 0x26, 0xFF)
#define COLOR_RED_DARK C2D_Color32(0x99, 0x1B, 0x1B, 0xFF)
#define COLOR_SECONDARY C2D_Color32(0x3F, 0x3F, 0x46, 0xFF)
#define COLOR_WHITE C2D_Color32(0xFA, 0xFA, 0xFA, 0xFF)
#define COLOR_HEADER_MUTED C2D_Color32(0xFE, 0xCA, 0xCA, 0xFF)
#define COLOR_MUTED C2D_Color32(0xA1, 0xA1, 0xAA, 0xFF)
#define COLOR_DISABLED C2D_Color32(0x52, 0x52, 0x5B, 0xFF)
#define COLOR_GREEN C2D_Color32(0x4A, 0xDE, 0x80, 0xFF)
#define COLOR_AMBER C2D_Color32(0xFB, 0xBF, 0x24, 0xFF)
#define COLOR_ERROR C2D_Color32(0xF8, 0x71, 0x71, 0xFF)
#define COLOR_ICON_BACK C2D_Color32(0x3F, 0x3F, 0x46, 0xFF)

// The console's own font has its buttons' symbols (private use characters).
#define GLYPH_A ""
#define GLYPH_B ""
#define GLYPH_X ""
#define GLYPH_Y ""
#define GLYPH_L ""
#define GLYPH_R ""
#define GLYPH_DPAD ""

// Top screen.
#define HEADER_HEIGHT 28
#define CARD_WIDTH 188
#define CARD_HEIGHT 60
#define CARD_GAP 6
#define CARD_MARGIN 8
#define CARD_ROWS_SHOWN 3

// Bottom screen: tabs on top, the hint bar below, the content between.
#define TABS_HEIGHT 26
#define TAB_WIDTH (BOTTOM_WIDTH / TAB_COUNT)
#define HINTS_Y 214
#define CONTENT_TOP (TABS_HEIGHT + 6)

// Games: the action buttons.
#define BUTTON_Y 152
#define BUTTON_HEIGHT 54
#define SEND_X 10
#define SEND_WIDTH 150
#define SEND_ALL_X 166
#define SEND_ALL_WIDTH 70
#define SIGN_OUT_X 242
#define SIGN_OUT_WIDTH 68

// Boxes: the box's row with its arrows, then the slots.
#define BOX_ROW_Y CONTENT_TOP
#define BOX_ARROW_WIDTH 44
#define BOX_GRID_X 10
#define BOX_GRID_Y (CONTENT_TOP + 24)
#define BOX_CELL_WIDTH 50
#define BOX_CELL_HEIGHT 30
// Move to hub, in the hint bar's right end.
#define MOVE_X 196
#define MOVE_WIDTH 120

// Shop: the offers' cards, and the question's buttons.
#define OFFER_X 8
#define OFFER_Y CONTENT_TOP
#define OFFER_WIDTH 74
#define OFFER_HEIGHT 88
#define OFFER_GAP 4
#define QUESTION_BUTTON_Y 150
#define BUY_X 10
#define BUY_WIDTH 196
#define CANCEL_X 212
#define CANCEL_WIDTH 98

static C3D_RenderTarget* top;
static C3D_RenderTarget* bottom;
static C2D_TextBuf textBuffer;

static const char* TAB_NAMES[TAB_COUNT] = { "Games", "Boxes", "Shop" };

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

static bool inside(touchPosition touch, int x, int y, int width, int height) {
	return touch.px >= x && touch.px < x + width && touch.py >= y && touch.py < y + height;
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

static u32 messageColor(const UiState* state) {
	return state->panel == PANEL_DONE ? COLOR_GREEN : state->panel == PANEL_FAILED ? COLOR_ERROR : COLOR_MUTED;
}

static const FoundGame* selectedGame(const UiState* state) {
	return &state->games[state->selected];
}

// ---- Shared parts --------------------------------------------------------------------------

// The top screen's header: the app's name, and the tabs, the open one underlined.
static void drawHeader(const UiState* state) {
	drawRect(0, 0, TOP_WIDTH, HEADER_HEIGHT, COLOR_RED);
	drawText("PokeHub", 10, 5, 0.6f, COLOR_WHITE, 0, 0);

	for (int tab = 0; tab < TAB_COUNT; tab++) {
		float x = 180 + tab * 74;
		bool open = (int)state->tab == tab;
		drawText(TAB_NAMES[tab], x + 35, 6, 0.5f, open ? COLOR_WHITE : COLOR_HEADER_MUTED, C2D_AlignCenter, 0);
		if (open) drawRect(x + 8, HEADER_HEIGHT - 4, 54, 3, COLOR_WHITE);
	}
}

// The bottom screen's tabs, to touch.
static void drawTabs(const UiState* state) {
	for (int tab = 0; tab < TAB_COUNT; tab++) {
		bool open = (int)state->tab == tab;
		drawRect(tab * TAB_WIDTH, 0, TAB_WIDTH - (tab < TAB_COUNT - 1 ? 1 : 0), TABS_HEIGHT, open ? COLOR_RED : COLOR_CARD);
		drawText(TAB_NAMES[tab], tab * TAB_WIDTH + TAB_WIDTH / 2.0f, 5, 0.48f, open ? COLOR_WHITE : COLOR_MUTED, C2D_AlignCenter, 0);
	}
}

// What each key does here, on a bar along the bottom.
static void drawHints(const char* hints) {
	drawRect(0, HINTS_Y, BOTTOM_WIDTH, SCREEN_HEIGHT - HINTS_Y, COLOR_BAR);
	drawText(hints, 8, HINTS_Y + 7, 0.42f, COLOR_MUTED, 0, 0);
}

static void drawButton(const char* label, const char* key, float x, float y, float width, float height, u32 color, bool enabled) {
	drawRect(x, y, width, height, enabled ? color : COLOR_DISABLED);
	u32 textColor = enabled ? COLOR_WHITE : COLOR_MUTED;
	drawText(label, x + width / 2, y + height / 2 - 14, 0.52f, textColor, C2D_AlignCenter, 0);
	drawText(key, x + width / 2, y + height / 2 + 4, 0.42f, textColor, C2D_AlignCenter, 0);
}

// Work under way: its progress, a spinner, and how to cancel.
static void drawBusy(const UiState* state) {
	drawText(state->message ? state->message : "", 12, CONTENT_TOP + 30, 0.48f, COLOR_MUTED, 0, BOTTOM_WIDTH - 24);
	drawSpinner(BOTTOM_WIDTH / 2, 130, state->tick);
	drawHints(GLYPH_B " Cancel");
}

// ---- Sign-in by code -----------------------------------------------------------------------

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
	int pixel = 196 / modules;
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
	drawText("Sign in to PokeHub", TOP_WIDTH / 2, HEADER_HEIGHT + 16, 0.7f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText("Scan the code below with your phone and approve. Or open this page and type the code:",
		24, HEADER_HEIGHT + 48, 0.45f, COLOR_MUTED, 0, TOP_WIDTH - 48);
	drawText(code->verificationUri, TOP_WIDTH / 2, HEADER_HEIGHT + 92, 0.45f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText(code->userCode, TOP_WIDTH / 2, HEADER_HEIGHT + 120, 1.5f, COLOR_WHITE, C2D_AlignCenter, 0);
}

static void drawSignInBottom(const SyncSignInCode* code) {
	drawQrCode(code);
	drawHints("Waiting for you to approve...   " GLYPH_B " Cancel");
}

// ---- Games ---------------------------------------------------------------------------------

static void cardStatus(const UiState* state, int i, const char** text, u32* color) {
	static char described[48];
	const GameStatus* status = &state->status[i];

	if (!state->games[i].game->supported) {
		*text = "PokeHub doesn't read it yet";
		*color = COLOR_AMBER;
	} else if (status->result != SENT_NEVER && (state->signedIn[i] || status->result == SENT_FAILED)) {
		statusDescribe(status, described, sizeof(described));
		*text = described;
		*color = status->result == SENT_FAILED ? COLOR_ERROR : COLOR_GREEN;
	} else if (state->signedIn[i]) {
		*text = "Signed in";
		*color = COLOR_GREEN;
	} else {
		*text = "Not signed in";
		*color = COLOR_MUTED;
	}
}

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
	drawText(shortName(found->game->name), x + 62, y + 17, 0.55f, COLOR_WHITE, 0, 0);

	const char* status;
	u32 color;
	cardStatus(state, i, &status, &color);
	drawText(status, x + 62, y + 41, 0.38f, color, 0, 0);

	// What PokeHub has waiting for it, once asked.
	const SyncWaiting* waiting = &state->waiting[i];
	int count = waiting->pokemon + waiting->items;
	if (waiting->loaded && count > 0) {
		char badge[24];
		snprintf(badge, sizeof(badge), "%d waiting", count);
		drawText(badge, x + CARD_WIDTH - 6, y + 5, 0.36f, COLOR_AMBER, C2D_AlignRight, 0);
	}
}

static void drawGamesTop(const UiState* state) {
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

static void drawGamesBottom(const UiState* state) {
	if (state->count == 0) {
		drawText("Put a Pokémon cartridge in, or install a game, then open the app again.", 12, CONTENT_TOP + 8, 0.5f, COLOR_MUTED, 0, BOTTOM_WIDTH - 24);
		drawHints("START Exit");
		return;
	}

	const FoundGame* found = selectedGame(state);
	drawText(found->game->name, 12, CONTENT_TOP + 2, 0.6f, COLOR_WHITE, 0, 0);

	if (state->panel == PANEL_BUSY) {
		drawBusy(state);
		return;
	}

	// Its state: last send or sign-in.
	const char* status;
	u32 statusColor;
	cardStatus(state, state->selected, &status, &statusColor);
	drawText(status, BOTTOM_WIDTH - 12, CONTENT_TOP + 6, 0.42f, statusColor, C2D_AlignRight, 0);

	const SyncWaiting* waiting = &state->waiting[state->selected];
	int count = waiting->pokemon + waiting->items;
	bool receives = waiting->loaded && waiting->editable && count > 0;

	if (state->message) {
		drawText(state->message, 12, CONTENT_TOP + 28, 0.46f, messageColor(state), 0, BOTTOM_WIDTH - 24);
	} else if (waiting->loaded && count > 0) {
		drawText(waiting->editable ? "Waiting in PokeHub, comes in on Send:" : "Waiting in PokeHub, from the game's page there:",
			12, CONTENT_TOP + 28, 0.42f, COLOR_MUTED, 0, 0);
		drawText(waiting->text, 12, CONTENT_TOP + 46, 0.48f, COLOR_WHITE, 0, BOTTOM_WIDTH - 24);
	} else {
		const char* message = !found->game->supported ? "PokeHub doesn't read this game's saves yet."
			: !state->networkReady ? "The network isn't on: turn on Wi-Fi and open the app again."
			: !state->signedIn[state->selected] ? "Send signs this game in with a code, then backs its save up on PokeHub."
			: waiting->loaded ? "Nothing waiting in PokeHub for this game. Send backs its save up."
			: found->game->sdSavePath ? "Send backs this game's save up and puts in what's waiting for it."
			: "Send backs this game's save up on PokeHub; the game's page there then syncs it.";
		drawText(message, 12, CONTENT_TOP + 28, 0.46f, COLOR_MUTED, 0, BOTTOM_WIDTH - 24);
	}

	char send[32];
	snprintf(send, sizeof(send), receives ? "Send & get %d" : "Send", count);
	bool canSend = found->game->supported && state->networkReady;
	bool anySignedIn = false;
	for (int i = 0; i < state->count; i++) anySignedIn |= state->signedIn[i] && state->games[i].game->supported;

	drawButton(send, GLYPH_A, SEND_X, BUTTON_Y, SEND_WIDTH, BUTTON_HEIGHT, COLOR_RED, canSend);
	drawButton("Send all", GLYPH_Y, SEND_ALL_X, BUTTON_Y, SEND_ALL_WIDTH, BUTTON_HEIGHT, COLOR_SECONDARY, state->networkReady && anySignedIn);
	drawButton("Sign out", GLYPH_X, SIGN_OUT_X, BUTTON_Y, SIGN_OUT_WIDTH, BUTTON_HEIGHT, COLOR_SECONDARY, state->signedIn[state->selected]);

	drawHints(GLYPH_DPAD " Choose   " GLYPH_A " Send   SELECT Tabs   START Exit");
}

// ---- Boxes ---------------------------------------------------------------------------------

int uiBoxPokemonAt(const UiState* state, int slot) {
	for (int i = 0; i < state->boxCount; i++) {
		if (state->boxPokemon[i].box == state->box + 1 && state->boxPokemon[i].slot == slot + 1) return i;
	}
	return -1;
}

// The chosen Pokémon, and the ones picked so far.
static void drawBoxesTop(const UiState* state) {
	const FoundGame* found = selectedGame(state);
	drawText(found->game->name, 12, HEADER_HEIGHT + 10, 0.55f, COLOR_MUTED, 0, 0);

	if (!found->game->sdSavePath) {
		drawText("Moving Pokémon out of a game works for Twin Embers and Emerald 3DS for now. Choose one of them in Games.",
			12, HEADER_HEIGHT + 50, 0.5f, COLOR_MUTED, 0, TOP_WIDTH - 24);
		return;
	}
	if (!state->boxesLoaded) return;
	if (state->boxCount == 0) {
		drawText("The PC boxes are empty. Put a Pokémon in a box in the game, save, then open Boxes again.",
			12, HEADER_HEIGHT + 50, 0.5f, COLOR_MUTED, 0, TOP_WIDTH - 24);
		return;
	}

	int i = uiBoxPokemonAt(state, state->cursor);
	char line[64];
	snprintf(line, sizeof(line), "Box %d, slot %d", state->box + 1, state->cursor + 1);
	drawText(line, 12, HEADER_HEIGHT + 34, 0.45f, COLOR_MUTED, 0, 0);

	if (i >= 0) {
		const BoxPokemon* pokemon = &state->boxPokemon[i];
		const Sprite* sprite = &state->boxSprites[state->cursor];
		if (sprite->loaded) C2D_DrawImageAt(sprite->image, TOP_WIDTH - 140, HEADER_HEIGHT + 20, 0.5f, NULL, 1.25f, 1.25f);
		drawText(pokemon->name, 12, HEADER_HEIGHT + 54, 1.0f, COLOR_WHITE, 0, 0);
		snprintf(line, sizeof(line), "Level %d%s%s", pokemon->level, pokemon->isShiny ? "   Shiny" : "", state->picked[i] ? "   Picked" : "");
		drawText(line, 12, HEADER_HEIGHT + 90, 0.5f, pokemon->isShiny ? COLOR_AMBER : COLOR_MUTED, 0, 0);
	} else {
		drawText("Empty", 12, HEADER_HEIGHT + 54, 1.0f, COLOR_DISABLED, 0, 0);
	}

	char picked[200];
	size_t used = snprintf(picked, sizeof(picked), state->pickedCount ? "To move to the hub: " : "Pick the Pokémon to move to the hub.");
	for (int p = 0; p < state->boxCount && used < sizeof(picked); p++) {
		if (state->picked[p]) used += snprintf(picked + used, sizeof(picked) - used, "%s%s", used > 20 ? ", " : "", state->boxPokemon[p].name);
	}
	drawText(picked, 12, 180, 0.45f, state->pickedCount ? COLOR_WHITE : COLOR_MUTED, 0, TOP_WIDTH - 24);
}

static void drawBoxesBottom(const UiState* state) {
	if (state->panel == PANEL_BUSY) {
		drawBusy(state);
		return;
	}

	if (!selectedGame(state)->game->sdSavePath || !state->boxesLoaded) {
		const char* message = state->message ? state->message
			: !selectedGame(state)->game->sdSavePath ? "Choose Twin Embers or Emerald 3DS in Games first."
			: "Couldn't read the boxes. Go back and open Boxes again.";
		drawText(message, 12, CONTENT_TOP + 8, 0.48f, messageColor(state), 0, BOTTOM_WIDTH - 24);
		drawHints(GLYPH_B " Back   SELECT Tabs");
		return;
	}

	char title[32];
	snprintf(title, sizeof(title), "Box %d of %d", state->box + 1, BOX_COUNT);
	drawRect(0, BOX_ROW_Y, BOX_ARROW_WIDTH, 20, COLOR_CARD);
	drawRect(BOTTOM_WIDTH - BOX_ARROW_WIDTH, BOX_ROW_Y, BOX_ARROW_WIDTH, 20, COLOR_CARD);
	drawText(GLYPH_L " <", BOX_ARROW_WIDTH / 2, BOX_ROW_Y + 2, 0.45f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText("> " GLYPH_R, BOTTOM_WIDTH - BOX_ARROW_WIDTH / 2, BOX_ROW_Y + 2, 0.45f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText(title, BOTTOM_WIDTH / 2, BOX_ROW_Y + 2, 0.5f, COLOR_WHITE, C2D_AlignCenter, 0);

	for (int slot = 0; slot < BOX_SLOTS; slot++) {
		float x = BOX_GRID_X + (slot % BOX_COLUMNS) * BOX_CELL_WIDTH;
		float y = BOX_GRID_Y + (slot / BOX_COLUMNS) * BOX_CELL_HEIGHT;
		int i = uiBoxPokemonAt(state, slot);
		bool picked = i >= 0 && state->picked[i];

		if (slot == state->cursor) drawRect(x, y, BOX_CELL_WIDTH, BOX_CELL_HEIGHT, COLOR_WHITE);
		drawRect(x + 2, y + 2, BOX_CELL_WIDTH - 4, BOX_CELL_HEIGHT - 4, picked ? COLOR_RED : i >= 0 ? COLOR_CARD_SELECTED : COLOR_CARD);
		if (i < 0) continue;

		const BoxPokemon* pokemon = &state->boxPokemon[i];
		const Sprite* sprite = &state->boxSprites[slot];
		if (sprite->loaded) {
			// 96×96, shown at 29 in the cell's left part.
			C2D_DrawImageAt(sprite->image, x + 4, y + 1, 0.5f, NULL, 0.3f, 0.3f);
		} else {
			drawText(pokemon->name, x + 5, y + 4, 0.3f, COLOR_WHITE, 0, 0);
		}
		char level[8];
		snprintf(level, sizeof(level), "%d", pokemon->level);
		drawText(level, x + BOX_CELL_WIDTH - 5, y + 16, 0.3f, pokemon->isShiny ? COLOR_AMBER : COLOR_MUTED, C2D_AlignRight, 0);
	}

	if (state->message && state->panel != PANEL_IDLE) {
		// A result over the grid's bottom rows, until something is touched or pressed.
		drawRect(6, 150, BOTTOM_WIDTH - 12, 60, COLOR_BAR);
		drawText(state->message, 12, 154, 0.42f, messageColor(state), 0, BOTTOM_WIDTH - 24);
	}

	drawHints(GLYPH_A " Pick   " GLYPH_B " Back");
	if (state->pickedCount > 0) {
		char move[32];
		snprintf(move, sizeof(move), GLYPH_X " Move %d to hub", state->pickedCount);
		drawRect(MOVE_X, HINTS_Y + 2, MOVE_WIDTH, SCREEN_HEIGHT - HINTS_Y - 4, COLOR_RED);
		drawText(move, MOVE_X + MOVE_WIDTH / 2, HINTS_Y + 7, 0.42f, COLOR_WHITE, C2D_AlignCenter, 0);
	}
}

// ---- Shop ----------------------------------------------------------------------------------

const char* uiShopRefusal(const UiState* state) {
	const ShopOffer* offer = &state->shop->offers[state->offer];
	if (offer->stock == 0) return "Sold out.";
	if (offer->kind == OFFER_ITEM && !state->takesItems) return "Items go into a game's bag: open the shop with Twin Embers or Emerald 3DS chosen.";
	if (offer->price > state->shop->balance) return "Not enough coins.";
	return NULL;
}

static void drawSpriteAt(const UiState* state, int i, float centerX, float top, float pokemonScale, float itemScale) {
	const Sprite* sprite = &state->sprites[i];
	if (!sprite->loaded) return;

	float scale = state->shop->offers[i].kind == OFFER_POKEMON ? pokemonScale : itemScale;
	C2D_DrawImageAt(sprite->image, centerX - sprite->area.width * scale / 2, top, 0.5f, NULL, scale, scale);
}

// The chosen offer, large, with where it goes; or the question before buying it.
static void drawShopTop(const UiState* state) {
	char line[200];
	if (!state->shop) return;

	snprintf(line, sizeof(line), "%ld coins", state->shop->balance);
	drawText(line, TOP_WIDTH - 12, HEADER_HEIGHT + 8, 0.6f, COLOR_GREEN, C2D_AlignRight, 0);

	if (state->shop->count == 0) {
		drawText("The shop has nothing for sale right now.", TOP_WIDTH / 2, 110, 0.5f, COLOR_MUTED, C2D_AlignCenter, 0);
		return;
	}

	const ShopOffer* offer = &state->shop->offers[state->offer];
	drawSpriteAt(state, state->offer, 80, HEADER_HEIGHT + 36, 1.25f, 3.0f);

	float x = 160;
	drawText(offer->name, x, HEADER_HEIGHT + 40, 0.8f, COLOR_WHITE, 0, 0);
	if (offer->kind == OFFER_POKEMON) {
		snprintf(line, sizeof(line), "Level %d%s", offer->level, offer->isShiny ? "   Shiny" : "");
	} else {
		snprintf(line, sizeof(line), "%d in one purchase", offer->quantity);
	}
	drawText(line, x, HEADER_HEIGHT + 72, 0.5f, offer->isShiny ? COLOR_AMBER : COLOR_MUTED, 0, 0);

	snprintf(line, sizeof(line), "%d coins", offer->price);
	drawText(line, x, HEADER_HEIGHT + 94, 0.6f, COLOR_GREEN, 0, 0);
	if (offer->stock > 0) {
		snprintf(line, sizeof(line), "%d left", offer->stock);
		drawText(line, x, HEADER_HEIGHT + 118, 0.45f, COLOR_MUTED, 0, 0);
	}

	if (offer->kind == OFFER_ITEM) {
		snprintf(line, sizeof(line), "Goes into the bag in %s on its next send.", shortName(selectedGame(state)->game->name));
	} else {
		snprintf(line, sizeof(line), "Goes to your hub; move it into a game from PokeHub.");
	}
	drawText(line, 12, 186, 0.45f, COLOR_MUTED, 0, TOP_WIDTH - 24);

	const char* refusal = uiShopRefusal(state);
	if (refusal) drawText(refusal, 12, 206, 0.45f, COLOR_AMBER, 0, TOP_WIDTH - 24);
}

static void drawOffer(const UiState* state, int i, float x, float y) {
	const ShopOffer* offer = &state->shop->offers[i];
	bool selected = i == state->offer;

	if (selected) drawRect(x - 2, y - 2, OFFER_WIDTH + 4, OFFER_HEIGHT + 4, COLOR_RED);
	drawRect(x, y, OFFER_WIDTH, OFFER_HEIGHT, selected ? COLOR_CARD_SELECTED : COLOR_CARD);
	drawSpriteAt(state, i, x + OFFER_WIDTH / 2, y + 4, 0.5f, 1.5f);

	char price[24];
	snprintf(price, sizeof(price), offer->stock == 0 ? "Sold out" : "%d coins", offer->price);
	drawText(offer->name, x + OFFER_WIDTH / 2, y + 54, 0.32f, COLOR_WHITE, C2D_AlignCenter, 0);
	drawText(price, x + OFFER_WIDTH / 2, y + 69, 0.32f, offer->price > state->shop->balance ? COLOR_MUTED : COLOR_GREEN, C2D_AlignCenter, 0);
}

static int firstShopRow(const UiState* state) {
	int row = state->offer / SHOP_COLUMNS;
	return row < SHOP_ROWS_SHOWN ? 0 : row - SHOP_ROWS_SHOWN + 1;
}

static void drawShopBottom(const UiState* state) {
	if (state->panel == PANEL_BUSY || !state->shop) {
		if (state->panel == PANEL_BUSY) {
			drawBusy(state);
		} else {
			drawText(state->message ? state->message : "", 12, CONTENT_TOP + 8, 0.48f, messageColor(state), 0, BOTTOM_WIDTH - 24);
			drawHints(GLYPH_B " Back   SELECT Tabs");
		}
		return;
	}

	if (state->panel == PANEL_CONFIRM) {
		const ShopOffer* offer = &state->shop->offers[state->offer];
		char question[200];
		if (offer->kind == OFFER_ITEM) {
			snprintf(question, sizeof(question), "Buy %s x%d for %d coins?", offer->name, offer->quantity, offer->price);
		} else {
			snprintf(question, sizeof(question), "Buy %s (level %d%s) for %d coins?", offer->name, offer->level, offer->isShiny ? ", shiny" : "", offer->price);
		}
		drawText(question, BOTTOM_WIDTH / 2, CONTENT_TOP + 40, 0.6f, COLOR_WHITE, C2D_AlignCenter, BOTTOM_WIDTH - 24);
		drawButton("Buy", GLYPH_A, BUY_X, QUESTION_BUTTON_Y, BUY_WIDTH, BUTTON_HEIGHT, COLOR_RED, true);
		drawButton("Cancel", GLYPH_B, CANCEL_X, QUESTION_BUTTON_Y, CANCEL_WIDTH, BUTTON_HEIGHT, COLOR_SECONDARY, true);
		drawHints(GLYPH_A " Buy   " GLYPH_B " Cancel");
		return;
	}

	int first = firstShopRow(state);
	for (int i = first * SHOP_COLUMNS; i < state->shop->count; i++) {
		int row = i / SHOP_COLUMNS - first;
		if (row >= SHOP_ROWS_SHOWN) break;
		drawOffer(state, i, OFFER_X + (i % SHOP_COLUMNS) * (OFFER_WIDTH + OFFER_GAP), OFFER_Y + row * (OFFER_HEIGHT + OFFER_GAP));
	}

	if (state->message && state->panel != PANEL_IDLE) {
		drawRect(6, 150, BOTTOM_WIDTH - 12, 60, COLOR_BAR);
		drawText(state->message, 12, 154, 0.42f, messageColor(state), 0, BOTTOM_WIDTH - 24);
	}

	drawHints(GLYPH_DPAD " Choose   " GLYPH_A " Buy   " GLYPH_B " Back");
}

// ---- Result --------------------------------------------------------------------------------

#define CHANGE_TOP (HEADER_HEIGHT + 34)
#define CHANGE_HEIGHT 34
#define OK_Y 150
#define OK_X 60
#define OK_WIDTH 200

static const char* changeLabel(ChangeKind kind, u32* color) {
	switch (kind) {
		case CHANGE_IN:
			*color = COLOR_GREEN;
			return "Came in";
		case CHANGE_OUT:
			*color = C2D_Color32(0x60, 0xA5, 0xFA, 0xFF);
			return "To the hub";
		case CHANGE_BAG:
			*color = COLOR_GREEN;
			return "Into the bag";
		default:
			*color = COLOR_AMBER;
			return "Still waiting";
	}
}

// A row per change: its picture, name, where it went, and a label.
static void drawResultTop(const UiState* state) {
	char title[64];
	snprintf(title, sizeof(title), "%s", selectedGame(state)->game->name);
	drawText(title, 12, HEADER_HEIGHT + 8, 0.55f, COLOR_MUTED, 0, 0);

	for (int row = 0; row < CHANGE_ROWS_SHOWN; row++) {
		int i = state->changeScroll + row;
		if (i >= state->changeCount) break;

		const SyncChange* change = &state->changes[i];
		float y = CHANGE_TOP + row * CHANGE_HEIGHT;
		drawRect(8, y, TOP_WIDTH - 16, CHANGE_HEIGHT - 3, COLOR_CARD);

		const Sprite* sprite = &state->changeSprites[i];
		if (sprite->loaded) {
			// Pokémon are 96×96, items 30×30: both shown about 30 high.
			float scale = sprite->area.height > 40 ? 0.32f : 1.0f;
			float side = sprite->area.height * scale;
			C2D_DrawImageAt(sprite->image, 14 + (32 - side) / 2, y + (CHANGE_HEIGHT - 3 - side) / 2, 0.5f, NULL, scale, scale);
		}

		drawText(change->name, 52, y + 3, 0.5f, change->isShiny ? COLOR_AMBER : COLOR_WHITE, 0, 0);
		drawText(change->detail, 52, y + 17, 0.38f, COLOR_MUTED, 0, 0);

		u32 color;
		const char* label = changeLabel(change->kind, &color);
		drawText(label, TOP_WIDTH - 16, y + 9, 0.45f, color, C2D_AlignRight, 0);
	}

	if (state->changeCount > CHANGE_ROWS_SHOWN) {
		char more[32];
		snprintf(more, sizeof(more), "%d of %d", state->changeScroll + 1, state->changeCount);
		drawText(more, TOP_WIDTH - 12, HEADER_HEIGHT + 10, 0.42f, COLOR_MUTED, C2D_AlignRight, 0);
	}
}

static void drawResultBottom(const UiState* state) {
	int in = 0, out = 0, bag = 0, waiting = 0;
	for (int i = 0; i < state->changeCount; i++) {
		ChangeKind kind = state->changes[i].kind;
		in += kind == CHANGE_IN;
		out += kind == CHANGE_OUT;
		bag += kind == CHANGE_BAG;
		waiting += kind == CHANGE_WAITING;
	}

	bool wrote = in + out + bag > 0;
	drawText(wrote ? "Done" : "Nothing changed", BOTTOM_WIDTH / 2, CONTENT_TOP + 8, 1.0f, wrote ? COLOR_GREEN : COLOR_AMBER, C2D_AlignCenter, 0);

	char summary[128];
	size_t used = 0;
	summary[0] = '\0';
	if (in) used += snprintf(summary + used, sizeof(summary) - used, "%d came in", in);
	if (out) used += snprintf(summary + used, sizeof(summary) - used, "%s%d to the hub", used ? " · " : "", out);
	if (bag) used += snprintf(summary + used, sizeof(summary) - used, "%s%d into the bag", used ? " · " : "", bag);
	if (waiting) used += snprintf(summary + used, sizeof(summary) - used, "%s%d still waiting", used ? " · " : "", waiting);
	drawText(summary, BOTTOM_WIDTH / 2, CONTENT_TOP + 50, 0.5f, COLOR_WHITE, C2D_AlignCenter, 0);
	if (wrote) {
		drawText("The old save is backed up on the SD card.", BOTTOM_WIDTH / 2, CONTENT_TOP + 74, 0.42f, COLOR_MUTED, C2D_AlignCenter, 0);
	}

	drawButton("OK", GLYPH_A, OK_X, OK_Y, OK_WIDTH, BUTTON_HEIGHT, COLOR_RED, true);
	drawHints(state->changeCount > CHANGE_ROWS_SHOWN ? GLYPH_A " OK   " GLYPH_DPAD " Scroll" : GLYPH_A " OK");
}

// ---- Frame ---------------------------------------------------------------------------------

void uiDraw(const UiState* state) {
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(textBuffer);

	C2D_TargetClear(top, COLOR_BACKGROUND);
	C2D_SceneBegin(top);
	drawHeader(state);
	bool signingIn = state->panel == PANEL_BUSY && state->signIn;
	bool result = state->panel == PANEL_RESULT;
	if (signingIn) {
		drawSignInTop(state->signIn);
	} else if (result) {
		drawResultTop(state);
	} else if (state->tab == TAB_BOXES && state->count > 0) {
		drawBoxesTop(state);
	} else if (state->tab == TAB_SHOP && state->count > 0) {
		drawShopTop(state);
	} else {
		drawGamesTop(state);
	}

	C2D_TargetClear(bottom, COLOR_BACKGROUND);
	C2D_SceneBegin(bottom);
	if (signingIn) {
		drawSignInBottom(state->signIn);
	} else if (result) {
		drawTabs(state);
		drawResultBottom(state);
	} else {
		drawTabs(state);
		if (state->tab == TAB_BOXES && state->count > 0) {
			drawBoxesBottom(state);
		} else if (state->tab == TAB_SHOP && state->count > 0) {
			drawShopBottom(state);
		} else {
			drawGamesBottom(state);
		}
	}

	C3D_FrameEnd(0);
}

// ---- Touch ---------------------------------------------------------------------------------

UiHit uiHitAt(const UiState* state, touchPosition touch) {
	UiHit hit = { HIT_NONE, 0 };

	if (state->panel == PANEL_RESULT) {
		if (inside(touch, OK_X, OK_Y, OK_WIDTH, BUTTON_HEIGHT)) hit.kind = HIT_OK;
		return hit;
	}

	if (touch.py < TABS_HEIGHT) {
		hit.kind = HIT_TAB;
		hit.index = touch.px / TAB_WIDTH;
		if (hit.index >= TAB_COUNT) hit.index = TAB_COUNT - 1;
		return hit;
	}

	switch (state->tab) {
		case TAB_GAMES:
			if (inside(touch, SEND_X, BUTTON_Y, SEND_WIDTH, BUTTON_HEIGHT)) hit.kind = HIT_SEND;
			if (inside(touch, SEND_ALL_X, BUTTON_Y, SEND_ALL_WIDTH, BUTTON_HEIGHT)) hit.kind = HIT_SEND_ALL;
			if (inside(touch, SIGN_OUT_X, BUTTON_Y, SIGN_OUT_WIDTH, BUTTON_HEIGHT)) hit.kind = HIT_SIGN_OUT;
			break;

		case TAB_BOXES:
			if (!state->boxesLoaded) break;
			if (inside(touch, 0, BOX_ROW_Y, BOX_ARROW_WIDTH, 20)) hit.kind = HIT_BOX_PREVIOUS;
			if (inside(touch, BOTTOM_WIDTH - BOX_ARROW_WIDTH, BOX_ROW_Y, BOX_ARROW_WIDTH, 20)) hit.kind = HIT_BOX_NEXT;
			if (state->pickedCount > 0 && inside(touch, MOVE_X, HINTS_Y, MOVE_WIDTH, SCREEN_HEIGHT - HINTS_Y)) hit.kind = HIT_MOVE;
			if (inside(touch, BOX_GRID_X, BOX_GRID_Y, BOX_COLUMNS * BOX_CELL_WIDTH, BOX_SLOTS / BOX_COLUMNS * BOX_CELL_HEIGHT)) {
				hit.kind = HIT_BOX_SLOT;
				hit.index = (touch.py - BOX_GRID_Y) / BOX_CELL_HEIGHT * BOX_COLUMNS + (touch.px - BOX_GRID_X) / BOX_CELL_WIDTH;
			}
			break;

		case TAB_SHOP:
			if (!state->shop) break;
			if (state->panel == PANEL_CONFIRM) {
				if (inside(touch, BUY_X, QUESTION_BUTTON_Y, BUY_WIDTH, BUTTON_HEIGHT)) hit.kind = HIT_BUY;
				if (inside(touch, CANCEL_X, QUESTION_BUTTON_Y, CANCEL_WIDTH, BUTTON_HEIGHT)) hit.kind = HIT_CANCEL;
				break;
			}
			for (int row = 0; row < SHOP_ROWS_SHOWN; row++) {
				for (int column = 0; column < SHOP_COLUMNS; column++) {
					int x = OFFER_X + column * (OFFER_WIDTH + OFFER_GAP), y = OFFER_Y + row * (OFFER_HEIGHT + OFFER_GAP);
					int i = (firstShopRow(state) + row) * SHOP_COLUMNS + column;
					if (i < state->shop->count && inside(touch, x, y, OFFER_WIDTH, OFFER_HEIGHT)) {
						hit.kind = HIT_OFFER;
						hit.index = i;
					}
				}
			}
			break;

		default:
			break;
	}
	return hit;
}
