// The app's two screens, drawn with citro2d, in three tabs: Games (the games as cards on top,
// the chosen one's actions below), Boxes (a game's PC boxes, to move Pokémon to the hub) and
// Shop. What you pick from sits on the bottom screen, which takes touch; the top screen shows
// what's chosen.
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
	TAB_GAMES,
	TAB_BOXES,
	TAB_SHOP,
	TAB_COUNT,
} Tab;

typedef enum {
	PANEL_IDLE,
	// Something is under way: the message is its progress, and a pending sign-in shows its code.
	PANEL_BUSY,
	PANEL_DONE,
	PANEL_FAILED,
	// The question before buying.
	PANEL_CONFIRM,
	// What a send or a move changed, a row each, until OK.
	PANEL_RESULT,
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
	// Per game: what PokeHub has waiting for it, once asked.
	const SyncWaiting* waiting;

	Tab tab;
	Panel panel;
	const char* message;
	const SyncSignInCode* signIn;
	// Counts frames, for the spinner.
	u32 tick;

	// Boxes: the save's PC box Pokémon (once read), which are picked, the box shown (from 0) and
	// the slot under the cursor (0 to 29).
	bool boxesLoaded;
	const BoxPokemon* boxPokemon;
	// The shown box's pictures, by slot (only the loaded ones are drawn).
	const Sprite* boxSprites;
	const bool* picked;
	int boxCount;
	int pickedCount;
	int box;
	int cursor;

	// Result screen: the changes, their pictures, and the first row shown.
	const SyncChange* changes;
	const Sprite* changeSprites;
	int changeCount;
	int changeScroll;

	// Shop: its offers and their pictures (once read), the one chosen, and whether the game it
	// was opened from can take items.
	const ShopData* shop;
	const Sprite* sprites;
	int offer;
	bool takesItems;
} UiState;

// What a touch on the bottom screen landed on.
typedef enum {
	HIT_NONE,
	HIT_TAB,
	// Games: Send, Send all, Sign out.
	HIT_SEND,
	HIT_SEND_ALL,
	HIT_SIGN_OUT,
	// Boxes: a slot, the previous or next box, Move to hub.
	HIT_BOX_SLOT,
	HIT_BOX_PREVIOUS,
	HIT_BOX_NEXT,
	HIT_MOVE,
	// Shop: an offer; Buy and Cancel in the question.
	HIT_OFFER,
	HIT_BUY,
	HIT_CANCEL,
	// Result screen: OK.
	HIT_OK,
} HitKind;

// Rows the result screen shows at once.
#define CHANGE_ROWS_SHOWN 5

typedef struct {
	HitKind kind;
	// The tab, box slot or offer touched.
	int index;
} UiHit;

bool uiInit(void);
void uiExit(void);

// Draws both screens for one frame (and waits for the screens' refresh).
void uiDraw(const UiState* state);

UiHit uiHitAt(const UiState* state, touchPosition touch);

// How many cards a row holds on the top screen.
#define CARD_COLUMNS 2

// A PC box: 6 columns, 5 rows; 14 boxes.
#define BOX_COLUMNS 6
#define BOX_SLOTS 30
#define BOX_COUNT 14

// The Pokémon in the shown box's slot (0 to 29), or -1 when it's empty.
int uiBoxPokemonAt(const UiState* state, int slot);

// A row of the shop holds this many offers.
#define SHOP_COLUMNS 4
#define SHOP_ROWS_SHOWN 2

// Why the chosen offer can't be bought, or NULL when it can.
const char* uiShopRefusal(const UiState* state);
