#include "songRepeat.h"

#include "fileTransfer.h"

#include <cr_section_macros.h>

#include <string.h>

__BSS(SRAM_OC) uint8_t songRepeatCount[SONG_MAX];
__BSS(SRAM_OC) uint16_t songSlotMute[SONG_MAX];
__BSS(SRAM_OC) uint8_t songSlotFx[SONG_MAX];
__BSS(SRAM_OC) SongFxScene songFxScene[kSongFxScenes];
volatile uint8_t songRepeatPass = 0;

namespace
{
constexpr uint32_t kMagic = 0x50525341; // "ASRP"
constexpr uint16_t kVersion = 3; // 2: per-slot track mutes; 3: Performance FX scenes
constexpr size_t kHeader = 8;    // magic, version, slot count
constexpr size_t kV2Size = kHeader + SONG_MAX + SONG_MAX * sizeof(uint16_t);
constexpr size_t kFileSize = kV2Size + SONG_MAX + sizeof(songFxScene);

uint8_t clampCount(int v)
{
    if (v >= kSongRepeatHalf && v <= kSongRepeatEighth)
        return (uint8_t)v;
    return v < 1 ? 1 : (v > kSongRepeatMax ? kSongRepeatMax : (uint8_t)v);
}

// Edit order: 0 = 1/8, 1 = 1/4, 2 = 1/2, 3 = x1 .. 101 = x99.
int codeToIndex(uint8_t c)
{
    if (c == kSongRepeatEighth)
        return 0;
    if (c == kSongRepeatQuarter)
        return 1;
    if (c == kSongRepeatHalf)
        return 2;
    return (c ? c : 1) + 2;
}

uint8_t indexToCode(int i)
{
    if (i <= 0)
        return kSongRepeatEighth;
    if (i == 1)
        return kSongRepeatQuarter;
    if (i == 2)
        return kSongRepeatHalf;
    return clampCount(i - 2);
}
} // namespace

void songRepeatSet(uint8_t slot, int value)
{
    if (slot < SONG_MAX)
        songRepeatCount[slot] = clampCount(value);
}

void songRepeatStep(uint8_t slot, int delta)
{
    if (slot < SONG_MAX)
        songRepeatCount[slot] = indexToCode(codeToIndex(songRepeatCount[slot]) + delta);
}

void songRepeatInsert(uint8_t slot, uint8_t value, uint16_t mutes, uint8_t fxScene)
{
    if (slot >= SONG_MAX)
        return;
    memmove(&songRepeatCount[slot + 1], &songRepeatCount[slot], SONG_MAX - 1 - slot);
    memmove(&songSlotMute[slot + 1], &songSlotMute[slot], (SONG_MAX - 1 - slot) * sizeof(uint16_t));
    memmove(&songSlotFx[slot + 1], &songSlotFx[slot], SONG_MAX - 1 - slot);
    songRepeatCount[slot] = clampCount(value);
    songSlotMute[slot] = mutes;
    songSlotFx[slot] = fxScene;
}

void songRepeatRemove(uint8_t slot)
{
    if (slot >= SONG_MAX)
        return;
    memmove(&songRepeatCount[slot], &songRepeatCount[slot + 1], SONG_MAX - 1 - slot);
    memmove(&songSlotMute[slot], &songSlotMute[slot + 1], (SONG_MAX - 1 - slot) * sizeof(uint16_t));
    songRepeatCount[SONG_MAX - 1] = 1;
    songSlotMute[SONG_MAX - 1] = 0;
    memmove(&songSlotFx[slot], &songSlotFx[slot + 1], SONG_MAX - 1 - slot);
    songSlotFx[SONG_MAX - 1] = 0;
}

void songRepeatReset()
{
    memset(songRepeatCount, 1, sizeof(songRepeatCount));
    memset(songSlotMute, 0, sizeof(songSlotMute));
    memset(songSlotFx, 0, sizeof(songSlotFx));
    memset(songFxScene, 0, sizeof(songFxScene));
    songRepeatPass = 0;
}

bool songRepeatSaveFile(const char* path)
{
    uint8_t buf[kFileSize];
    const uint16_t slots = SONG_MAX;
    memcpy(buf, &kMagic, 4);
    memcpy(buf + 4, &kVersion, 2);
    memcpy(buf + 6, &slots, 2);
    memcpy(buf + kHeader, songRepeatCount, SONG_MAX);
    memcpy(buf + kHeader + SONG_MAX, songSlotMute, sizeof(songSlotMute));
    memcpy(buf + kV2Size, songSlotFx, SONG_MAX);
    memcpy(buf + kV2Size + SONG_MAX, songFxScene, sizeof(songFxScene));

    uint8_t status;
    do
        status = fileTransfer.saveMemoryToFile(buf, path, (uint32_t)sizeof(buf));
    while (status == fileTransferInProgress);
    return status == fileTransferEnd;
}

void songRepeatLoadFile(const char* path)
{
    uint8_t buf[kFileSize];
    memset(buf, 0, sizeof(buf));
    uint8_t status;
    do
        status = fileTransfer.loadFileToMemory(path, buf, sizeof(buf), fileWholeOnce);
    while (status == fileTransferInProgress);

    songRepeatReset();

    uint32_t magic = 0;
    uint16_t version = 0, slots = 0;
    memcpy(&magic, buf, 4);
    memcpy(&version, buf + 4, 2);
    memcpy(&slots, buf + 6, 2);
    if (status != fileTransferEnd || magic != kMagic || version == 0)
        return;

    if (slots > SONG_MAX)
        slots = SONG_MAX;
    for (uint16_t i = 0; i < slots; i++)
        songRepeatCount[i] = clampCount(buf[kHeader + i]);
    if (version >= 2 && slots == SONG_MAX) // version 1 files have no mutes: none muted
        memcpy(songSlotMute, buf + kHeader + SONG_MAX, sizeof(songSlotMute));
    if (version >= 3 && slots == SONG_MAX)
    {
        memcpy(songSlotFx, buf + kV2Size, SONG_MAX);
        memcpy(songFxScene, buf + kV2Size + SONG_MAX, sizeof(songFxScene));
        for (uint16_t i = 0; i < SONG_MAX; i++)
            if (songSlotFx[i] > kSongFxScenes)
                songSlotFx[i] = 0;
    }
}

bool songRepeatCopyFile(const char* src, const char* dest)
{
    uint8_t status;
    do
        status = fileTransfer.copyFile(src, dest);
    while (status == fileTransferInProgress);
    return status == fileTransferEnd || status == fileTransferFileNoExist;
}
