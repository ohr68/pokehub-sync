// GBA Virtual Console saves. A VC title keeps its save in its own save archive, reached only
// through the file system's process-to-process session (PxiFS0), which Luma3DS lets homebrew
// take over. The file holds two slots, each a 0x200-byte header (".SAV", a CMAC made with the
// console's keys, the save's size and a counter) and then the raw GBA save; the slot saved last
// is the current one. See 3dbrew's "3DS Virtual Console" page; Checkpoint and PKSM read it the
// same way.
#pragma once

#include <3ds.h>

// Takes over the PxiFS0 session. False without Luma3DS, and then no VC save can be read.
bool agbInit(void);
void agbExit(void);

// Whether the title is a GBA VC title with a save container.
bool agbHasSave(FS_MediaType media, u64 titleId);

// Reads the current slot's raw GBA save into a new buffer. Returns its size, or 0 on failure
// (with the reason in `error`, or 0 when the container has no valid slot).
u32 agbReadSave(FS_MediaType media, u64 titleId, u8** out, Result* error);
