#ifndef SOURCE_MASTEREQSTORE_H_
#define SOURCE_MASTEREQSTORE_H_

// Alpaca: the master EQ, Drive and Bus Comp settings live in their own small file next to
// project.mt ("masterEq.bin"), so Tracker CE's project file and old projects stay untouched.
// A project without the file opens with everything off, so it sounds as before.

#include <stddef.h>
#include <stdint.h>

constexpr char cMasterEqFileNameInWorkspace[] = "Workspace/masterEq.bin";
constexpr char cMasterEqFileInProjectsFormat[] = "%s/%s/masterEq.bin";

// Packs / unpacks the settings (versioned, fields the file lacks keep their defaults).
size_t masterEqPack(uint8_t* out, size_t cap);
bool masterEqUnpack(const uint8_t* in, size_t len);

// File helpers. Load: defaults when the file is missing or broken, then sent to the engine.
bool masterEqSaveFile(const char* path);
void masterEqLoadFile(const char* path);
bool masterEqCopyFile(const char* src, const char* dest);

// The UI calls this after every edit, so the workspace autosave picks it up.
void masterEqMarkChanged();

#endif /* SOURCE_MASTEREQSTORE_H_ */
