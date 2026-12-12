#ifndef SOURCE_SONGREPEAT_H_
#define SOURCE_SONGREPEAT_H_

// Snake Leg: how many times each Song slot plays before the song moves on.
// The counts live in their own small file next to project.mt ("songRepeat.bin"), so Tracker CE's
// project file and old projects stay untouched. A project without the file plays every slot once.

#include "mtStructs.h"

#include <stdint.h>

constexpr uint8_t kSongRepeatMax = 99;

constexpr char cSongRepeatFileNameInWorkspace[] = "Workspace/songRepeat.bin";
constexpr char cSongRepeatFileInProjectsFormat[] = "%s/%s/songRepeat.bin";

// Count per slot; 0 and 1 both mean "once", so a cleared table plays like stock.
extern uint8_t songRepeatCount[SONG_MAX];
// Snake Leg: per-slot track mutes, bit n = track n (0-7 sample tracks, 8-15 MIDI tracks). They add
// to the project's own track mutes while the song plays; the patterns are untouched.
extern uint16_t songSlotMute[SONG_MAX];

inline bool songSlotTrackMuted(uint8_t slot, uint8_t track)
{
    return slot < SONG_MAX && track < 16 && (songSlotMute[slot] >> track) & 1;
}

// Pass of the slot now playing, from 0. Reset whenever the song position is set.
extern volatile uint8_t songRepeatPass;

inline uint8_t songRepeatTimes(uint8_t slot)
{
    const uint8_t c = slot < SONG_MAX ? songRepeatCount[slot] : 1;
    return c ? c : 1;
}

void songRepeatSet(uint8_t slot, int value); // clamped to 1..kSongRepeatMax
// Shifts the slots from `slot` down by one; the new slot gets `value` and `mutes`.
void songRepeatInsert(uint8_t slot, uint8_t value, uint16_t mutes = 0);
void songRepeatRemove(uint8_t slot);                // shifts the slots after `slot` up by one
void songRepeatReset();

bool songRepeatSaveFile(const char* path);
void songRepeatLoadFile(const char* path); // all slots once when the file is missing or broken
bool songRepeatCopyFile(const char* src, const char* dest);

#endif /* SOURCE_SONGREPEAT_H_ */
