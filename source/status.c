#include "status.h"

#include <jansson.h>
#include <stdio.h>
#include <string.h>

#define STATUS_FILE "sdmc:/3ds/pokehub-sync/status.json"

static const char* RESULT_NAMES[] = { "never", "new", "same", "failed" };

// {"game-pokemon-x": {"result": "new", "when": 1795651272}, ...}
static json_t* statuses;

void statusLoad(void) {
	json_decref(statuses);
	statuses = json_load_file(STATUS_FILE, 0, NULL);
	if (!json_is_object(statuses)) {
		json_decref(statuses);
		statuses = json_object();
	}
}

void statusFree(void) {
	json_decref(statuses);
	statuses = NULL;
}

GameStatus statusOf(const char* clientId) {
	GameStatus status = { SENT_NEVER, 0 };
	json_t* entry = json_object_get(statuses, clientId);
	const char* result = json_string_value(json_object_get(entry, "result"));
	if (!result) return status;

	for (size_t i = 0; i < sizeof(RESULT_NAMES) / sizeof(RESULT_NAMES[0]); i++) {
		if (strcmp(result, RESULT_NAMES[i]) == 0) status.result = (SentResult)i;
	}
	status.when = (time_t)json_integer_value(json_object_get(entry, "when"));
	return status;
}

void statusRecord(const char* clientId, SentResult result) {
	if (!statuses) statusLoad();

	json_object_set_new(statuses, clientId, json_pack("{s:s, s:I}",
		"result", RESULT_NAMES[result],
		"when", (json_int_t)time(NULL)));
	json_dump_file(statuses, STATUS_FILE, JSON_INDENT(2));
}

void statusDescribe(const GameStatus* status, char* out, size_t size) {
	time_t now = time(NULL);
	struct tm when = *localtime(&status->when);
	struct tm today = *localtime(&now);

	const char* verb = status->result == SENT_FAILED ? "Last send failed" : "Sent";
	if (when.tm_year == today.tm_year && when.tm_yday == today.tm_yday) {
		snprintf(out, size, "%s today %02d:%02d", verb, when.tm_hour, when.tm_min);
	} else {
		snprintf(out, size, "%s %02d/%02d %02d:%02d", verb, when.tm_mday, when.tm_mon + 1, when.tm_hour, when.tm_min);
	}
}
