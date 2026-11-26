// The app's two screens, drawn with citro2d: the games as cards on top, the chosen game's actions
// and messages below.
#pragma once

#include <3ds.h>

#include "games.h"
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
} UiState;

typedef enum {
	BUTTON_NONE,
	BUTTON_SEND,
	BUTTON_SEND_ALL,
	BUTTON_SIGN_OUT,
} UiButton;

bool uiInit(void);
void uiExit(void);

// Draws both screens for one frame (and waits for the screens' refresh).
void uiDraw(const UiState* state);

// The button under a touch on the bottom screen.
UiButton uiButtonAt(const UiState* state, touchPosition touch);

// How many cards a row holds on the top screen.
#define CARD_COLUMNS 2
