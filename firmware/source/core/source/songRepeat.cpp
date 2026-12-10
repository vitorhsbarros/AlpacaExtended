#include "songRepeat.h"

#include "fileTransfer.h"

#include <cr_section_macros.h>

#include <string.h>

__BSS(SRAM_OC) uint8_t songRepeatCount[SONG_MAX];
volatile uint8_t songRepeatPass = 0;

namespace
{
constexpr uint32_t kMagic = 0x50525341; // "ASRP"
constexpr uint16_t kVersion = 1;
constexpr size_t kHeader = 8; // magic, version, slot count
constexpr size_t kFileSize = kHeader + SONG_MAX;

uint8_t clampCount(int v)
{
    return v < 1 ? 1 : (v > kSongRepeatMax ? kSongRepeatMax : (uint8_t)v);
}
} // namespace

void songRepeatSet(uint8_t slot, int value)
{
    if (slot < SONG_MAX)
        songRepeatCount[slot] = clampCount(value);
}

void songRepeatInsert(uint8_t slot, uint8_t value)
{
    if (slot >= SONG_MAX)
        return;
    memmove(&songRepeatCount[slot + 1], &songRepeatCount[slot], SONG_MAX - 1 - slot);
    songRepeatCount[slot] = clampCount(value);
}

void songRepeatRemove(uint8_t slot)
{
    if (slot >= SONG_MAX)
        return;
    memmove(&songRepeatCount[slot], &songRepeatCount[slot + 1], SONG_MAX - 1 - slot);
    songRepeatCount[SONG_MAX - 1] = 1;
}

void songRepeatReset()
{
    memset(songRepeatCount, 1, sizeof(songRepeatCount));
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
}

bool songRepeatCopyFile(const char* src, const char* dest)
{
    uint8_t status;
    do
        status = fileTransfer.copyFile(src, dest);
    while (status == fileTransferInProgress);
    return status == fileTransferEnd || status == fileTransferFileNoExist;
}
