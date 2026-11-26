#include "sync.h"

#include <curl/curl.h>
#include <jansson.h>
#include <malloc.h>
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
static char server[256] = DEFAULT_SERVER;

// What the screens show: the latest progress or result, and the code while one is pending.
static char message[256];
static SyncSignInCode signInCode;
static bool signInPending;
static SyncFrame drawFrame;

static void report(const char* format, ...) {
	va_list args;
	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);
}

// Draws a frame (so the screen shows the latest message before a blocking request), and says
// whether the player cancelled.
static bool frame(void) {
	return drawFrame ? drawFrame() : false;
}

const char* syncMessage(void) {
	return message;
}

const SyncSignInCode* syncPendingSignIn(void) {
	return signInPending ? &signInCode : NULL;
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
	curl_global_init(CURL_GLOBAL_DEFAULT);
	return true;
}

void syncExit(void) {
	if (!socBuffer) return;

	curl_global_cleanup();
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
	return form;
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

	long status = -1;
	CURLcode result = curl_easy_perform(curl);
	if (result == CURLE_OK) {
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
		if (body.size > 0) *answer = json_loadb(body.data, body.size, 0, NULL);
	} else {
		report("Can't reach PokeHub at %s (%s).", server, curl_easy_strerror(result));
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
	snprintf(signInCode.userCode, sizeof(signInCode.userCode), "%s", userCode ? userCode : "");
	snprintf(signInCode.verificationUri, sizeof(signInCode.verificationUri), "%s", uri ? uri : "");
	snprintf(signInCode.verificationUriComplete, sizeof(signInCode.verificationUriComplete), "%s", uriComplete ? uriComplete : "");
	signInPending = true;
	report("Waiting for you to approve...");
	json_decref(answer);

	u64 deadline = osGetTime() + (u64)expiresIn * 1000;
	u64 next = osGetTime() + (u64)interval * 1000;
	SyncStatus result = SYNC_FAILED;

	while (aptMainLoop()) {
		if (frame()) {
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

	signInPending = false;
	free(deviceCode);
	return result;
}

// An access token for the game: from the refresh token kept on the SD card, or by signing in.
static SyncStatus signIn(const char* clientId, bool allowSignIn, char** accessToken) {
	*accessToken = NULL;
	char* refreshToken = loadRefreshToken(clientId);

	if (refreshToken) {
		report("Signing in...");
		frame();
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

SyncStatus syncSave(const char* clientId, const u8* save, u32 size, bool allowSignIn, SyncFrame onFrame, bool* isNew) {
	drawFrame = onFrame;
	*isNew = false;
	char* accessToken;
	SyncStatus status = signIn(clientId, allowSignIn, &accessToken);
	if (status != SYNC_OK) return status;

	report("Sending the save...");
	frame();

	json_t* answer;
	SaveUpload upload = { save, size };
	long code = request("game/save/files", NULL, &upload, accessToken, &answer);

	if (code == 200) {
		// PokeHub keeps one copy of each save: sending the same one again adds nothing.
		*isNew = json_is_true(json_object_get(answer, "isNew"));
		report(*isNew
				? "Sent: a new backup (%lu bytes). Open the game in PokeHub to sync it."
				: "Sent. PokeHub already had this save (%lu bytes).",
			size);
	} else {
		reportError(code, answer);
	}

	json_decref(answer);
	free(accessToken);
	return code == 200 ? SYNC_OK : SYNC_FAILED;
}
