// Snake Leg: the 224X reverb (see reverb224x.h).
#include "reverb224x.h"

#include "Platform.h"
#include <cr_section_macros.h>
#include <new>
#include <stdio.h>

// No exceptions in this build: the 8255/8251 models carry on past a state
// they do not cover (the v8.1 firmware never makes one).
#define SBC_FAULT(message) ((void)0)
#include "lex224x/mini-port/engine224x.hpp"

namespace reverb224x
{
namespace
{

// The 8080's 64 KB and the DSP's 64K words of delay memory: external SDRAM
// (taken from the sample memory, see mtStructs.h).
__NOINIT(EXTERNAL_RAM) uint8_t s_cpuMemory[65536];
__NOINIT(EXTERNAL_RAM) uint16_t s_delayMemory[65536];

// The DSP program compiled to Thumb-2: ITCM (executable, no cache). A
// program too long for it runs on the interpreter instead (slower).
constexpr size_t kCodeBytes = 6656;
__NOINIT(SRAM_ITC) uint16_t s_code[kCodeBytes / 2];

// The machine (~6 KB, its DSP tables read every row): OCRAM, cached (DTCM is nearly full).
__BSS(SRAM_OC) alignas(8) uint8_t s_engineStorage[sizeof(fast224x::Engine)];
fast224x::Engine* s_engine = nullptr;

volatile bool s_active = false;
Status s_status = Status::kNoRoms;
uint32_t s_idleCalls = 0;
uint8_t s_program = 1;

// Sleep: after this many silent input samples, once the tail is below the floor.
constexpr uint32_t kSleepAfter = 44100 * 4;
constexpr int kSleepFloor = 4;   // LSB, over a whole block
uint32_t s_silentFrames = 0;
bool s_asleep = false;

struct Chip
{
    const char* name;
    unsigned base, size;
};
constexpr Chip kChips[8] = {
  {"SBC1_2716.BIN", 0x0000, 2048}, {"SBC2_2716.BIN", 0x0800, 2048}, {"NVS1_2732.BIN", 0x8000, 4096},
  {"NVS2_2732.BIN", 0x9000, 4096}, {"NVS3_2732.BIN", 0xa000, 4096}, {"NVS4_2732.BIN", 0xb000, 4096},
  {"NVS5_2732.BIN", 0xc000, 4096}, {"NVS6_2732.BIN", 0xd000, 4096},
};

// Straight into the 8080's memory (the engine is made, so its fill is done).
bool loadChips(FileSystem* fs)
{
    char path[48];
    for (const Chip& chip : kChips)
    {
        snprintf(path, sizeof(path), "/Lexicon224X/%s", chip.name);
        auto [isOpen, file] = fs->openFile(path, FileSystem::kRead);
        if (!isOpen || !file)
        {
            return false;
        }
        size_t got = fs->readFile(s_cpuMemory + chip.base, chip.size, file);
        fs->closeFile(file);
        if (got != chip.size)
        {
            return false;
        }
    }
    return true;
}

}  // namespace

void idle(FileSystem* fs)
{
    s_idleCalls++;
    switch (s_status)
    {
        case Status::kNoRoms:
        {
            // Look for the chips now and then (the card can go in later).
            if (fs == nullptr || (s_idleCalls & 1023) != 1 || !fs->exists("/Lexicon224X"))
            {
                return;
            }
            if (s_engine == nullptr)
            {
                s_engine = new (s_engineStorage) fast224x::Engine(s_cpuMemory, s_delayMemory);
            }
            if (!loadChips(fs))
            {
                return;
            }
            if (s_engine->rom_fingerprint() != fast224x::Engine::kRomSetV81)
            {
                s_status = Status::kWrongRoms;
                return;
            }
            s_engine->power_on(s_code, sizeof(s_code), s_program);
            s_status = Status::kBooting;
            return;
        }
        case Status::kBooting:
            // 16384 CPU states (8 ms of machine time) per call: well under 1 ms here.
            if (s_engine->background(16384))
            {
                s_status = Status::kRunning;
                __atomic_signal_fence(__ATOMIC_SEQ_CST);
                s_active = true;
            }
            return;
        default:
            return;
    }
}

Status status()
{
    return s_status;
}

bool active()
{
    return s_active;
}

bool process(int16_t* left, int16_t* right, unsigned frames, bool silentInput)
{
    if (silentInput)
    {
        s_silentFrames += frames;
        if (s_asleep)
        {
            return false;
        }
    }
    else
    {
        s_silentFrames = 0;
        if (s_asleep)
        {
            s_asleep = false;
            s_engine->wake();
        }
    }
    s_engine->process(left, right, left, right, frames);
    if (s_silentFrames >= kSleepAfter)
    {
        int peak = 0;
        for (unsigned i = 0; i < frames; i++)
        {
            int l = left[i] < 0 ? -left[i] : left[i];
            int r = right[i] < 0 ? -right[i] : right[i];
            peak = l > peak ? l : peak;
            peak = r > peak ? r : peak;
        }
        if (peak <= kSleepFloor)
        {
            s_asleep = true;
        }
    }
    return true;
}

void selectProgram(uint8_t buttons)
{
    s_program = buttons;
    if (s_engine != nullptr && s_status == Status::kRunning)
    {
        s_engine->select_program(buttons);
    }
}

uint8_t program()
{
    return s_program;
}

}  // namespace reverb224x
