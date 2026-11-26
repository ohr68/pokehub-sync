#include "agb.h"

#include <stdlib.h>
#include <string.h>

Result svcControlService(u32 op, Handle* out, const char* name);
#define SERVICEOP_STEAL_CLIENT_SESSION 0

#define HEADER_SIZE 0x200
// The save file inside a VC title's archive, always at this binary path.
static const u32 SAVE_PATH[5] = { 1, 1, 3, 0, 0 };

static Handle pxi;

bool agbInit(void) {
	return R_SUCCEEDED(svcControlService(SERVICEOP_STEAL_CLIENT_SESSION, &pxi, "PxiFS0")) && pxi;
}

void agbExit(void) {
	if (pxi) svcCloseHandle(pxi);
	pxi = 0;
}

static Result openSave(FS_MediaType media, u64 titleId, FSPXI_Archive* archive, FSPXI_File* file) {
	u32 archivePath[4] = { (u32)titleId, (u32)(titleId >> 32), media, 1 };
	Result result = FSPXI_OpenArchive(pxi, archive, ARCHIVE_SAVEDATA_AND_CONTENT,
		(FS_Path){ PATH_BINARY, sizeof(archivePath), archivePath });
	if (R_FAILED(result)) return result;

	result = FSPXI_OpenFile(pxi, file, *archive, (FS_Path){ PATH_BINARY, sizeof(SAVE_PATH), SAVE_PATH }, FS_OPEN_READ, 0);
	if (R_FAILED(result)) FSPXI_CloseArchive(pxi, *archive);
	return result;
}

bool agbHasSave(FS_MediaType media, u64 titleId) {
	if (!pxi) return false;

	FSPXI_Archive archive;
	FSPXI_File file;
	if (R_FAILED(openSave(media, titleId, &archive, &file))) return false;

	FSPXI_CloseFile(pxi, file);
	FSPXI_CloseArchive(pxi, archive);
	return true;
}

// ---- The container ---------------------------------------------------------------------------

static u32 readU32(const u8* at) {
	return at[0] | at[1] << 8 | at[2] << 16 | (u32)at[3] << 24;
}

static bool isSaveSize(u32 size) {
	return size == 0x200 || size == 0x2000 || size == 0x8000 || size == 0x10000 || size == 0x20000;
}

// A slot's header, if it holds a save: ".SAV", the save right after the header, a GBA size.
static bool isSlot(const u8* file, u64 fileSize, u64 offset, u32* saveSize, u32* timesSaved) {
	if (offset + HEADER_SIZE > fileSize) return false;
	const u8* header = file + offset;
	u32 size = readU32(header + 0x54);
	if (memcmp(header, ".SAV", 4) != 0 || readU32(header + 0x50) != HEADER_SIZE || !isSaveSize(size)) return false;
	if (offset + HEADER_SIZE + size > fileSize) return false;

	*saveSize = size;
	*timesSaved = readU32(header + 0x34);
	return true;
}

// The slot saved last: the top one (at 0) or the bottom one (after the top's save). With an
// empty top slot, the bottom one's place depends on the save's size, so each size is tried.
static bool currentSlot(const u8* file, u64 fileSize, u64* offset, u32* saveSize) {
	u32 topSize = 0, topTimes = 0, bottomSize = 0, bottomTimes = 0;
	bool top = isSlot(file, fileSize, 0, &topSize, &topTimes);

	if (top) {
		bool bottom = isSlot(file, fileSize, HEADER_SIZE + topSize, &bottomSize, &bottomTimes);
		bool useBottom = bottom && bottomSize == topSize && bottomTimes > topTimes;
		*offset = useBottom ? HEADER_SIZE + topSize : 0;
		*saveSize = topSize;
		return true;
	}

	static const u32 SIZES[] = { 0x20000, 0x10000, 0x8000, 0x2000, 0x200 };
	for (size_t i = 0; i < sizeof(SIZES) / sizeof(SIZES[0]); i++) {
		if (isSlot(file, fileSize, HEADER_SIZE + SIZES[i], &bottomSize, &bottomTimes) && bottomSize == SIZES[i]) {
			*offset = HEADER_SIZE + SIZES[i];
			*saveSize = bottomSize;
			return true;
		}
	}
	return false;
}

u32 agbReadSave(FS_MediaType media, u64 titleId, u8** out, Result* error) {
	*out = NULL;
	*error = 0;
	if (!pxi) return 0;

	FSPXI_Archive archive;
	FSPXI_File file;
	*error = openSave(media, titleId, &archive, &file);
	if (R_FAILED(*error)) return 0;

	u64 fileSize = 0;
	u8* container = NULL;
	u32 read = 0;
	*error = FSPXI_GetFileSize(pxi, file, &fileSize);
	if (R_SUCCEEDED(*error) && fileSize > 0 && fileSize <= 0x80000) {
		container = malloc((size_t)fileSize);
		if (container) *error = FSPXI_ReadFile(pxi, file, &read, 0, container, (u32)fileSize);
	}
	FSPXI_CloseFile(pxi, file);
	FSPXI_CloseArchive(pxi, archive);

	u64 offset = 0;
	u32 saveSize = 0;
	if (R_SUCCEEDED(*error) && container && read == fileSize && currentSlot(container, fileSize, &offset, &saveSize)) {
		*out = malloc(saveSize);
		if (*out) {
			memcpy(*out, container + offset + HEADER_SIZE, saveSize);
			free(container);
			return saveSize;
		}
	}

	free(container);
	return 0;
}
