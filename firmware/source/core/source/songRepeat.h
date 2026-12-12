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

// Snake Leg: Performance FX scenes per slot. A slot points at one of kSongFxScenes captured
// scenes (0 = none). While the song plays, the sequencer switches the scene's FX on the slot's
// first step and clears them when a slot without that scene starts.
constexpr uint8_t kSongFxScenes = 16;
constexpr uint8_t kSongFxPerScene = 12;
struct SongFxScene
{
    uint16_t tracks;                // affected tracks, bit n = track n
    uint8_t fx[kSongFxPerScene];    // Performance FX id, 0 = unused entry
    int16_t value[kSongFxPerScene]; // value as on the Performance screen
};
extern uint8_t songSlotFx[SONG_MAX];
extern SongFxScene songFxScene[kSongFxScenes];

// In performanceFx.cpp. Apply: -1 clears; does nothing while the Performance screen is open.
void songFxApplySlot(int slot);
void songFxForget();
// Captures the current Performance setup into a scene for this slot. Returns the scene (1..16),
// 0 when nothing is switched on, -1 when all 16 scenes are in use.
int songFxCaptureToSlot(uint8_t slot);

// Pass of the slot now playing, from 0. Reset whenever the song position is set.
extern volatile uint8_t songRepeatPass;

// Codes for slots that play only part of their pattern once (1/2, 1/4, 1/8).
constexpr uint8_t kSongRepeatHalf = 0xFD;
constexpr uint8_t kSongRepeatQuarter = 0xFE;
constexpr uint8_t kSongRepeatEighth = 0xFF;

inline bool songRepeatIsFraction(uint8_t code)
{
    return code >= kSongRepeatHalf;
}

// Stored code, 0 read as 1: 1..99 = whole passes, kSongRepeatHalf.. = part of one pass.
inline uint8_t songRepeatCode(uint8_t slot)
{
    const uint8_t c = slot < SONG_MAX ? songRepeatCount[slot] : 1;
    return c ? c : 1;
}

// Whole passes the slot plays (a fraction plays once, cut short).
inline uint8_t songRepeatTimes(uint8_t slot)
{
    const uint8_t c = songRepeatCode(slot);
    return songRepeatIsFraction(c) ? 1 : c;
}

// 1 for a whole pattern, else 2, 4 or 8: the slot plays the first 1/n of its pattern.
inline uint8_t songRepeatDivider(uint8_t slot)
{
    const uint8_t c = songRepeatCode(slot);
    return c == kSongRepeatHalf ? 2 : (c == kSongRepeatQuarter ? 4 : (c == kSongRepeatEighth ? 8 : 1));
}

// Moves the slot's value along 1/8, 1/4, 1/2, x1, x2 .. x99 (clamped).
void songRepeatStep(uint8_t slot, int delta);
void songRepeatSet(uint8_t slot, int value); // clamped to 1..kSongRepeatMax
// Shifts the slots from `slot` down by one; the new slot gets `value` and `mutes`.
void songRepeatInsert(uint8_t slot, uint8_t value, uint16_t mutes = 0, uint8_t fxScene = 0);
void songRepeatRemove(uint8_t slot);                // shifts the slots after `slot` up by one
void songRepeatReset();

bool songRepeatSaveFile(const char* path);
void songRepeatLoadFile(const char* path); // all slots once when the file is missing or broken
bool songRepeatCopyFile(const char* src, const char* dest);

#endif /* SOURCE_SONGREPEAT_H_ */
