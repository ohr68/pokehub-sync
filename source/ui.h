// The app's two screens, drawn with citro2d: the games as cards on top, the chosen game's actions
// and messages below.
#pragma once

#include <3ds.h>

#include "games.h"
#include "sprites.h"
#include "status.h"
#include "sync.h"

#define TOP_WIDTH 400
#define BOTTOM_WIDTH 320
#define SCREEN_HEIGHT 240

typedef enum {
	PANEL_IDLE,
	// A send is under way: the message is its progress, and a pending sign-in shows its code.
	PANEL_BUSY,
	PANEL_DONE,
	PANEL_FAILED,
	// Picking PC box Pokémon to move to the hub.
	PANEL_BOXES,
	// The shop, and the question before buying.
	PANEL_SHOP,
	PANEL_SHOP_CONFIRM,
} Panel;

typedef struct {
	FoundGame* games;
	int count;
	int selected;
	// Per game: whether this console keeps a sign-in for it.
	bool signedIn[MAX_GAMES];
	// Per game: its last send.
	GameStatus status[MAX_GAMES];
	bool networkReady;
	const char* server;

	Panel panel;
	const char* message;
	const SyncSignInCode* signIn;
	// Counts frames, for the spinner.
	u32 tick;

	// The box screen: the save's PC box Pokémon, which are picked, the box shown (from 0) and
	// the slot under the cursor (0 to 29).
	const BoxPokemon* boxPokemon;
	const bool* picked;
	int boxCount;
	int pickedCount;
	int box;
	int cursor;

	// The shop: its offers and their pictures, the one chosen, and whether the game it was opened
	// from can take items.
	const ShopData* shop;
	const Sprite* sprites;
	int offer;
	bool takesItems;
} UiState;

typedef enum {
	BUTTON_NONE,
	BUTTON_SEND,
	BUTTON_SEND_ALL,
	BUTTON_SIGN_OUT,
	BUTTON_TO_HUB,
	// On the box screen.
	BUTTON_MOVE,
	BUTTON_BACK,
	// In the shop.
	BUTTON_BUY,
} UiButton;

// A row of the shop holds this many offers.
#define SHOP_COLUMNS 4

// Why the chosen offer can't be bought, or NULL when it can.
const char* uiShopRefusal(const UiState* state);

bool uiInit(void);
void uiExit(void);

// Draws both screens for one frame (and waits for the screens' refresh).
void uiDraw(const UiState* state);

// The button under a touch on the bottom screen.
UiButton uiButtonAt(const UiState* state, touchPosition touch);

// How many cards a row holds on the top screen.
#define CARD_COLUMNS 2

// A PC box: 6 columns, 5 rows; 14 boxes.
#define BOX_COLUMNS 6
#define BOX_SLOTS 30
#define BOX_COUNT 14

// The Pokémon in the shown box's slot (0 to 29), or -1 when it's empty.
int uiBoxPokemonAt(const UiState* state, int slot);
