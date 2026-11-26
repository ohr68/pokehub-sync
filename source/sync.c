#include "sync.h"

#include <curl/curl.h>
#include <jansson.h>
#include <malloc.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define APP_DIR "sdmc:/3ds/pokehub-sync"
#define DEFAULT_SERVER "http://192.168.0.100:5100/api/"
#define SOC_BUFFER_SIZE 0x100000
#define UPLOAD_LABEL "Do 3DS"

static u32* socBuffer;
static bool psReady;
// The network settings service, to tell "no Wi-Fi" apart from "PokeHub isn't answering".
static bool acReady;
static char server[256] = DEFAULT_SERVER;

// What the screens show: the latest progress or result, and the code while one is pending.
// Written by the worker thread, read by the drawing one, so both go through the lock.
static LightLock lock;
static char message[256];
static SyncSignInCode signInCode;
static bool signInPending;
static volatile bool cancelled;

static void report(const char* format, ...) {
	LightLock_Lock(&lock);
	va_list args;
	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);
	LightLock_Unlock(&lock);
}

void syncSetMessage(const char* text) {
	report("%s", text);
}

void syncCopyMessage(char* out, size_t size) {
	LightLock_Lock(&lock);
	snprintf(out, size, "%s", message);
	LightLock_Unlock(&lock);
}

bool syncCopySignIn(SyncSignInCode* out) {
	LightLock_Lock(&lock);
	bool pending = signInPending;
	if (pending) *out = signInCode;
	LightLock_Unlock(&lock);
	return pending;
}

void syncCancel(void) {
	cancelled = true;
}

void syncResetCancel(void) {
	cancelled = false;
}

bool syncCancelled(void) {
	return cancelled;
}

// ---- Setup ---------------------------------------------------------------------------------

static void trimEnd(char* text) {
	size_t length = strlen(text);
	while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r' || text[length - 1] == ' ')) {
		text[--length] = '\0';
	}
}

static void readServer(void) {
	FILE* file = fopen(APP_DIR "/server.txt", "r");
	if (!file) return;

	char line[sizeof(server)];
	if (fgets(line, sizeof(line), file)) {
		trimEnd(line);
		size_t length = strlen(line);
		// Requests are made relative to it, so it ends in a slash.
		if (length > 0 && length < sizeof(server) - 1) {
			snprintf(server, sizeof(server), "%s%s", line, line[length - 1] == '/' ? "" : "/");
		}
	}
	fclose(file);
}

bool syncInit(void) {
	LightLock_Init(&lock);
	mkdir(APP_DIR, 0777);
	readServer();

	socBuffer = memalign(0x1000, SOC_BUFFER_SIZE);
	if (!socBuffer) return false;
	if (R_FAILED(socInit(socBuffer, SOC_BUFFER_SIZE))) {
		free(socBuffer);
		socBuffer = NULL;
		return false;
	}

	psReady = R_SUCCEEDED(psInit());
	acReady = R_SUCCEEDED(acInit());
	curl_global_init(CURL_GLOBAL_DEFAULT);
	return true;
}

void syncExit(void) {
	if (!socBuffer) return;

	curl_global_cleanup();
	if (acReady) acExit();
	if (psReady) psExit();
	socExit();
	free(socBuffer);
	socBuffer = NULL;
}

const char* syncServer(void) {
	return server;
}

// ---- HTTP ----------------------------------------------------------------------------------

typedef struct {
	char* data;
	size_t size;
} Buffer;

static size_t onBody(void* chunk, size_t itemSize, size_t count, void* user) {
	Buffer* body = user;
	size_t length = itemSize * count;
	char* grown = realloc(body->data, body->size + length + 1);
	if (!grown) return 0;

	memcpy(grown + body->size, chunk, length);
	body->data = grown;
	body->size += length;
	body->data[body->size] = '\0';
	return length;
}

// A save sent as a multipart form, the way PokeHub's page uploads one.
typedef struct {
	const u8* data;
	u32 size;
	// Catch keys to take out of the save, for save/edits; NULL for none.
	const char* withdraw;
} SaveUpload;

static curl_mime* makeForm(CURL* curl, const SaveUpload* upload) {
	curl_mime* form = curl_mime_init(curl);

	curl_mimepart* part = curl_mime_addpart(form);
	curl_mime_name(part, "file");
	curl_mime_filename(part, "main");
	curl_mime_type(part, "application/octet-stream");
	curl_mime_data(part, (const char*)upload->data, upload->size);

	part = curl_mime_addpart(form);
	curl_mime_name(part, "label");
	curl_mime_data(part, UPLOAD_LABEL, CURL_ZERO_TERMINATED);

	if (upload->withdraw && upload->withdraw[0]) {
		part = curl_mime_addpart(form);
		curl_mime_name(part, "withdraw");
		curl_mime_data(part, upload->withdraw, CURL_ZERO_TERMINATED);
	}
	return form;
}

// Called by curl as a transfer goes on: a non-zero answer stops it, so B cancels mid-request.
static int onProgress(void* user, curl_off_t downTotal, curl_off_t downNow, curl_off_t upTotal, curl_off_t upNow) {
	(void)user; (void)downTotal; (void)downNow; (void)upTotal; (void)upNow;
	return cancelled ? 1 : 0;
}

// A request to PokeHub's API, with a JSON body or a save. Returns the HTTP status (-1 when
// PokeHub couldn't be reached) and the answer's JSON in `answer`, if any.
static long request(const char* path, json_t* json, const SaveUpload* upload, const char* accessToken, json_t** answer) {
	*answer = NULL;
	CURL* curl = curl_easy_init();
	if (!curl) return -1;

	curl_mime* form = upload ? makeForm(curl, upload) : NULL;

	char url[512];
	snprintf(url, sizeof(url), "%s%s", server, path);

	struct curl_slist* headers = NULL;
	char* jsonText = NULL;
	char* authorization = NULL;
	Buffer body = { 0 };

	if (json) {
		jsonText = json_dumps(json, JSON_COMPACT);
		headers = curl_slist_append(headers, "Content-Type: application/json");
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, jsonText);
	}
	if (form) curl_easy_setopt(curl, CURLOPT_MIMEPOST, form);
	if (accessToken) {
		size_t length = strlen(accessToken) + 32;
		authorization = malloc(length);
		snprintf(authorization, length, "Authorization: Bearer %s", accessToken);
		headers = curl_slist_append(headers, authorization);
	}

	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "pokehub-sync/0.2");
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onBody);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

	long status = -1;
	CURLcode result = curl_easy_perform(curl);
	if (result == CURLE_OK) {
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
		if (body.size > 0) *answer = json_loadb(body.data, body.size, 0, NULL);
	} else if (result == CURLE_ABORTED_BY_CALLBACK) {
		report("Cancelled.");
	} else if (result == CURLE_COULDNT_CONNECT || result == CURLE_OPERATION_TIMEDOUT || result == CURLE_COULDNT_RESOLVE_HOST) {
		report("PokeHub isn't answering at %s. Is it running, on the same network as the console?", server);
	} else {
		report("Couldn't talk to PokeHub (%s).", curl_easy_strerror(result));
	}

	free(body.data);
	free(authorization);
	free(jsonText);
	curl_mime_free(form);
	curl_slist_free_all(headers);
	curl_easy_cleanup(curl);
	return status;
}

static const char* text(json_t* object, const char* key) {
	return json_string_value(json_object_get(object, key));
}

// PokeHub's errors are problem details, named in their title (like "DeviceSignIn.Pending").
static bool isError(json_t* answer, const char* code) {
	const char* title = text(answer, "title");
	return title && strcmp(title, code) == 0;
}

static void reportError(long status, json_t* answer) {
	if (status < 0) return; // Already reported by request().

	const char* detail = text(answer, "detail");
	report("PokeHub answered %ld. %s", status, detail ? detail : "");
}

// ---- Sign-in by code -----------------------------------------------------------------------

// Base64 for URLs, without padding (RFC 7636's encoding for PKCE).
static void base64Url(const u8* data, size_t length, char* out) {
	static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	size_t o = 0;

	for (size_t i = 0; i < length; i += 3) {
		u32 group = data[i] << 16;
		if (i + 1 < length) group |= data[i + 1] << 8;
		if (i + 2 < length) group |= data[i + 2];

		out[o++] = ALPHABET[(group >> 18) & 63];
		out[o++] = ALPHABET[(group >> 12) & 63];
		if (i + 1 < length) out[o++] = ALPHABET[(group >> 6) & 63];
		if (i + 2 < length) out[o++] = ALPHABET[group & 63];
	}
	out[o] = '\0';
}

// PKCE: a random verifier the console keeps, and its SHA-256 sent with the sign-in.
static bool makePkce(char verifier[64], char challenge[64]) {
	u8 random[32];
	if (!psReady || R_FAILED(PS_GenerateRandomBytes(random, sizeof(random)))) return false;
	base64Url(random, sizeof(random), verifier);

	u8 hash[32];
	if (mbedtls_sha256_ret((const u8*)verifier, strlen(verifier), hash, 0) != 0) return false;
	base64Url(hash, sizeof(hash), challenge);
	return true;
}

static void tokenPath(const char* clientId, char* path, size_t size) {
	snprintf(path, size, APP_DIR "/%s.token", clientId);
}

static char* loadRefreshToken(const char* clientId) {
	char path[128];
	tokenPath(clientId, path, sizeof(path));
	FILE* file = fopen(path, "r");
	if (!file) return NULL;

	char* token = calloc(4096, 1);
	if (token && !fgets(token, 4096, file)) token[0] = '\0';
	fclose(file);

	if (token) trimEnd(token);
	if (!token || token[0] == '\0') {
		free(token);
		return NULL;
	}
	return token;
}

static void storeRefreshToken(const char* clientId, const char* token) {
	char path[128];
	tokenPath(clientId, path, sizeof(path));
	FILE* file = fopen(path, "w");
	if (!file) return;

	fputs(token, file);
	fclose(file);
}

void syncSignOut(const char* clientId) {
	char path[128];
	tokenPath(clientId, path, sizeof(path));
	remove(path);
}

bool syncIsSignedIn(const char* clientId) {
	char path[128];
	tokenPath(clientId, path, sizeof(path));
	struct stat info;
	return stat(path, &info) == 0 && info.st_size > 0;
}

// Takes the tokens from PokeHub's answer: the refresh token is kept on the SD card, the access
// token returned.
static char* keepTokens(const char* clientId, json_t* answer) {
	const char* access = text(answer, "accessToken");
	const char* refresh = text(answer, "refreshToken");
	if (!access || !refresh) return NULL;

	storeRefreshToken(clientId, refresh);
	return strdup(access);
}

// The device flow: PokeHub gives a code, the player approves it on another device, and the
// console asks every few seconds until it's approved.
static SyncStatus signInByCode(const char* clientId, char** accessToken) {
	char verifier[64], challenge[64];
	if (!makePkce(verifier, challenge)) {
		report("Could not make the sign-in's random key.");
		return SYNC_FAILED;
	}

	json_t* answer;
	json_t* body = json_pack("{s:s, s:s}", "clientId", clientId, "codeChallenge", challenge);
	long status = request("games/device/code", body, NULL, NULL, &answer);
	json_decref(body);

	if (status != 200) {
		reportError(status, answer);
		json_decref(answer);
		return SYNC_FAILED;
	}

	char* deviceCode = strdup(text(answer, "deviceCode") ? text(answer, "deviceCode") : "");
	int interval = json_integer_value(json_object_get(answer, "interval"));
	int expiresIn = json_integer_value(json_object_get(answer, "expiresIn"));
	if (interval < 1) interval = 5;

	const char* userCode = text(answer, "userCode");
	const char* uri = text(answer, "verificationUri");
	const char* uriComplete = text(answer, "verificationUriComplete");
	LightLock_Lock(&lock);
	snprintf(signInCode.userCode, sizeof(signInCode.userCode), "%s", userCode ? userCode : "");
	snprintf(signInCode.verificationUri, sizeof(signInCode.verificationUri), "%s", uri ? uri : "");
	snprintf(signInCode.verificationUriComplete, sizeof(signInCode.verificationUriComplete), "%s", uriComplete ? uriComplete : "");
	signInPending = true;
	LightLock_Unlock(&lock);
	report("Waiting for you to approve...");
	json_decref(answer);

	u64 deadline = osGetTime() + (u64)expiresIn * 1000;
	u64 next = osGetTime() + (u64)interval * 1000;
	SyncStatus result = SYNC_FAILED;

	// This runs on the worker thread: it naps between checks, and the drawing thread shows the
	// code meanwhile.
	for (;;) {
		svcSleepThread(100 * 1000 * 1000);
		if (cancelled) {
			result = SYNC_CANCELLED;
			report("Cancelled.");
			break;
		}
		if (osGetTime() >= deadline) {
			report("The code expired. Send again for a new one.");
			break;
		}

		if (osGetTime() >= next) {
			body = json_pack("{s:s, s:s, s:s}", "clientId", clientId, "deviceCode", deviceCode, "codeVerifier", verifier);
			status = request("games/device/token", body, NULL, NULL, &answer);
			json_decref(body);

			bool done = true;
			if (status == 200) {
				*accessToken = keepTokens(clientId, answer);
				result = *accessToken ? SYNC_OK : SYNC_FAILED;
			} else if (isError(answer, "DeviceSignIn.Pending")) {
				done = false;
			} else if (isError(answer, "DeviceSignIn.SlowDown")) {
				interval += 5;
				done = false;
			} else {
				reportError(status, answer);
			}
			json_decref(answer);

			if (done) break;
			next = osGetTime() + (u64)interval * 1000;
		}
	}

	LightLock_Lock(&lock);
	signInPending = false;
	LightLock_Unlock(&lock);
	free(deviceCode);
	return result;
}

// An access token for the game: from the refresh token kept on the SD card, or by signing in.
static SyncStatus signIn(const char* clientId, bool allowSignIn, char** accessToken) {
	*accessToken = NULL;
	char* refreshToken = loadRefreshToken(clientId);

	if (refreshToken) {
		report("Signing in...");
		json_t* answer;
		json_t* body = json_pack("{s:s, s:s}", "clientId", clientId, "refreshToken", refreshToken);
		long status = request("games/device/refresh", body, NULL, NULL, &answer);
		json_decref(body);
		free(refreshToken);

		if (status == 200) *accessToken = keepTokens(clientId, answer);
		bool signedOut = isError(answer, "DeviceSignIn.SignedOut");
		if (!*accessToken && !signedOut) reportError(status, answer);
		json_decref(answer);

		if (*accessToken) return SYNC_OK;
		if (!signedOut) return SYNC_FAILED;

		// The sign-in ended (revoked, or unused for too long): sign in again.
		syncSignOut(clientId);
	}

	if (!allowSignIn) {
		report("Needs a sign-in: send this game on its own to get a code.");
		return SYNC_NEEDS_SIGN_IN;
	}
	return signInByCode(clientId, accessToken);
}

// ---- Upload --------------------------------------------------------------------------------

// Signs in and sends the save to `path` as a form. Returns the HTTP status (-1 when PokeHub
// wasn't reached or nothing was sent, with the reason reported) and PokeHub's answer.
static long sendSave(const char* clientId, const u8* save, u32 size, bool allowSignIn, const char* path, const char* withdraw, json_t** answer, SyncStatus* status) {
	*answer = NULL;

	u32 wifi = 0;
	if (acReady && R_SUCCEEDED(ACU_GetWifiStatus(&wifi)) && wifi == 0) {
		report("No Wi-Fi: connect the console to the network PokeHub is on.");
		*status = SYNC_FAILED;
		return -1;
	}

	char* accessToken;
	*status = signIn(clientId, allowSignIn, &accessToken);
	if (cancelled) *status = SYNC_CANCELLED;
	if (*status != SYNC_OK) {
		free(accessToken);
		return -1;
	}

	report("Sending the save...");
	SaveUpload upload = { save, size, withdraw };
	long code = request(path, NULL, &upload, accessToken, answer);
	free(accessToken);

	if (code == 401) {
		// The token was refused (the sign-in was revoked in PokeHub, say): forget it.
		syncSignOut(clientId);
		report("PokeHub refused this console's sign-in. Send again to get a new code.");
	} else if (code != 200) {
		reportError(code, *answer);
	}

	*status = cancelled ? SYNC_CANCELLED : code == 200 ? SYNC_OK : SYNC_FAILED;
	return code;
}

// "PIKACHU (box 1, slot 1), BLAZE (box 1, slot 2)": what went into the save.
static void describeDelivered(json_t* list, char* out, size_t size) {
	size_t used = 0;
	out[0] = '\0';
	size_t i;
	json_t* entry;
	json_array_foreach(list, i, entry) {
		used += snprintf(out + used, used < size ? size - used : 0, "%s%s (box %d, slot %d)",
			i ? ", " : "", text(entry, "name") ? text(entry, "name") : "?",
			(int)json_integer_value(json_object_get(entry, "box")), (int)json_integer_value(json_object_get(entry, "slot")));
		if (used >= size) break;
	}
}

// "CATERPIE, BLAZE": names from a list of PokeHub's answer.
static void describeNames(json_t* list, char* out, size_t size) {
	size_t used = 0;
	out[0] = '\0';
	size_t i;
	json_t* entry;
	json_array_foreach(list, i, entry) {
		used += snprintf(out + used, used < size ? size - used : 0, "%s%s", i ? ", " : "", text(entry, "name") ? text(entry, "name") : "?");
		if (used >= size) break;
	}
}

SyncStatus syncReadBoxes(const char* clientId, const u8* save, u32 size, bool allowSignIn, BoxPokemon* out, int* count) {
	*count = 0;

	json_t* answer;
	SyncStatus status;
	long code = sendSave(clientId, save, size, allowSignIn, "game/save/boxes", NULL, &answer, &status);
	if (code != 200 || status != SYNC_OK) {
		json_decref(answer);
		return status;
	}

	size_t i;
	json_t* entry;
	json_array_foreach(json_object_get(answer, "pokemon"), i, entry) {
		if (*count >= MAX_BOX_POKEMON) break;
		BoxPokemon* pokemon = &out[(*count)++];
		pokemon->box = (u8)json_integer_value(json_object_get(entry, "box"));
		pokemon->slot = (u8)json_integer_value(json_object_get(entry, "slot"));
		pokemon->level = (u8)json_integer_value(json_object_get(entry, "level"));
		pokemon->isShiny = json_is_true(json_object_get(entry, "isShiny"));
		snprintf(pokemon->name, sizeof(pokemon->name), "%s", text(entry, "name") ? text(entry, "name") : "?");
		snprintf(pokemon->catchKey, sizeof(pokemon->catchKey), "%s", text(entry, "catchKey") ? text(entry, "catchKey") : "");
	}

	report(*count ? "Pick the Pokémon to move to the hub." : "The PC boxes are empty: put a Pokémon in a box in the game first.");
	json_decref(answer);
	return SYNC_OK;
}

SyncStatus syncEdit(const char* clientId, const u8* save, u32 size, bool allowSignIn, const char* withdraw, SyncEdit* edit) {
	*edit = (SyncEdit){ 0 };

	json_t* answer;
	SyncStatus status;
	long code = sendSave(clientId, save, size, allowSignIn, "game/save/edits", withdraw, &answer, &status);
	if (code != 200 || status != SYNC_OK) {
		json_decref(answer);
		return status;
	}

	edit->changed = json_is_true(json_object_get(answer, "changed"));
	json_t* delivered = json_object_get(answer, "delivered");
	json_t* notDelivered = json_object_get(answer, "notDelivered");
	edit->delivered = (int)json_array_size(delivered);
	edit->notDelivered = (int)json_array_size(notDelivered);
	edit->settled = (int)json_integer_value(json_object_get(answer, "settled"));
	describeDelivered(delivered, edit->deliveredText, sizeof(edit->deliveredText));
	json_t* withdrawn = json_object_get(answer, "withdrawn");
	edit->withdrawn = (int)json_array_size(withdrawn);
	describeNames(withdrawn, edit->withdrawnText, sizeof(edit->withdrawnText));

	const char* content = text(answer, "content");
	if (edit->changed) {
		size_t length = 0;
		size_t encoded = content ? strlen(content) : 0;
		edit->content = malloc(encoded);
		if (!content || !edit->content ||
			mbedtls_base64_decode(edit->content, encoded, &length, (const u8*)content, encoded) != 0 || length != size) {
			free(edit->content);
			edit->content = NULL;
			edit->changed = false;
			report("PokeHub sent back a save that couldn't be read. Nothing was written.");
			json_decref(answer);
			return SYNC_FAILED;
		}
		edit->size = (u32)length;
	}

	report(edit->changed ? "PokeHub changed the save." : "Sent. Nothing was waiting for this game.");
	json_decref(answer);
	return SYNC_OK;
}

SyncStatus syncSave(const char* clientId, const u8* save, u32 size, bool allowSignIn, bool* isNew) {
	*isNew = false;

	json_t* answer;
	SyncStatus status;
	long code = sendSave(clientId, save, size, allowSignIn, "game/save/files", NULL, &answer, &status);

	if (code == 200 && status == SYNC_OK) {
		// PokeHub keeps one copy of each save: sending the same one again adds nothing.
		*isNew = json_is_true(json_object_get(answer, "isNew"));
		report(*isNew
				? "Sent: a new backup (%lu bytes). Open the game in PokeHub to sync it."
				: "Sent. PokeHub already had this save (%lu bytes).",
			size);
	}

	json_decref(answer);
	return status;
}
