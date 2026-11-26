// When each game's save was last sent and how it went, kept on the SD card
// (sdmc:/3ds/pokehub-sync/status.json) so the cards show it the next time the app opens.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

typedef enum {
	SENT_NEVER,
	// PokeHub took it as a new backup.
	SENT_NEW,
	// PokeHub already had this save.
	SENT_SAME,
	SENT_FAILED,
} SentResult;

typedef struct {
	SentResult result;
	// By the console's clock.
	time_t when;
} GameStatus;

void statusLoad(void);
void statusFree(void);

GameStatus statusOf(const char* clientId);
void statusRecord(const char* clientId, SentResult result);

// "Sent today 21:01", or "Sent 25/11 21:01" on another day.
void statusDescribe(const GameStatus* status, char* out, size_t size);
