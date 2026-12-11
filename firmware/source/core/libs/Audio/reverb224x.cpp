// Snake Leg: the 224X reverb (see reverb224x.h).
#include "reverb224x.h"

#include "Platform.h"
#include <cr_section_macros.h>
#include <new>
#include <math.h>
#include <stdio.h>
#include <string.h>

// No exceptions in this build: the 8255/8251 models carry on past a state
// they do not cover (the v8.1 firmware never makes one).
#define SBC_FAULT(message) ((void)0)
// The Cortex-M7 cycle counter (DWT_CYCCNT; TimeControl turns it on) and the core clock.
extern "C" uint32_t SystemCoreClock;
static inline uint32_t cycleCount()
{
    return *(volatile uint32_t*)0xE0001004u;
}
// The code that runs every pass (the 8080, the bus, the converter work):
// ITCM. From the QSPI flash it ran about 5x slower than the compiled DSP.
// (One section per function: inline header functions are COMDAT, and GCC
// will not mix them with plain ones in a section.)
#define R224X_STR2(x) #x
#define R224X_STR(x) R224X_STR2(x)
#define FAST224X_HOT __attribute__((section(".audio_ram_functions.224x." R224X_STR(__COUNTER__))))
// The 8080's step() and interrupt() are inlined into Host::cpu_step()/cpu_interrupt(),
// size-optimised there (2 KB instead of 8 KB of ITCM).
#define CPU8080_HOT __attribute__((always_inline))
#define CPU8080_HELPER FAST224X_HOT
#define FAST224X_SMALL __attribute__((optimize("Os")))
// The engine adds up its time by part (shown on the 224X page).
#define FAST224X_CYCLES() cycleCount()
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
constexpr size_t kCodeBytes = 5760;   // factory programs need <= 5.1 KB (104-105 rows)
__NOINIT(SRAM_ITC) uint16_t s_code[kCodeBytes / 2];

// The machine (~6 KB, its DSP tables read every row): OCRAM, cached (DTCM is nearly full).
__BSS(SRAM_OC) alignas(8) uint8_t s_engineStorage[sizeof(fast224x::Engine)];
fast224x::Engine* s_engine = nullptr;

volatile bool s_running = false;
Status s_status = Status::kNoRoms;
uint32_t s_idleCalls = 0;
Settings s_settings;
volatile float s_inPeak[2] = {0, 0};

// Sleep: after this many silent input samples, once the tail is below the floor.
constexpr uint32_t kSleepAfter = 44100 * 4;
constexpr int kSleepFloor = 4;   // LSB, over a whole block
uint32_t s_silentFrames = 0;
bool s_asleep = false;

// The v8.1 chips, told apart by content (FNV-1a of each), so any file names do.
struct Chip
{
    unsigned base, size;
    uint32_t fnv;
};
constexpr Chip kChips[8] = {
  {0x0000, 2048, 0x0f950b43u}, {0x0800, 2048, 0x919433a9u}, {0x8000, 4096, 0x5f15a10du}, {0x9000, 4096, 0xf77d3edfu},
  {0xa000, 4096, 0xf91d3ad7u}, {0xb000, 4096, 0x42030049u}, {0xc000, 4096, 0x2576c001u}, {0xd000, 4096, 0xec9390b3u},
};

uint8_t s_chipsFound = 0;    // bit n: kChips[n]
uint8_t s_romFiles = 0;      // ROM-sized files seen
bool s_folderFound = false;

uint32_t fnv(const uint8_t* p, unsigned n)
{
    uint32_t h = 0x811c9dc5u;
    for (unsigned i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

// Every 2 KB or 4 KB file in /Lexicon224X, whatever its name: a chip of the set goes to its
// address in the 8080's memory. Read through the delay memory (cleared afterwards).
bool loadChips(FileSystem* fs)
{
    static const char* const kDirs[2] = {"Lexicon224X", "/Lexicon224X"};
    const char* dir = nullptr;
    for (const char* d : kDirs)
        if (fs->exists(d))
        {
            dir = d;
            break;
        }
    s_folderFound = dir != nullptr;
    if (dir == nullptr)
        return false;

    static __NOINIT(EXTERNAL_RAM) char names[24 * 64];
    static __NOINIT(EXTERNAL_RAM) char* list[24];
    int count = 24;
    fs->listDirContents(dir, FileSystem::DirContentType::kFiles, [](const char*) { return true; }, names,
                        sizeof(names), 63, count, list);
    uint8_t* scratch = reinterpret_cast<uint8_t*>(s_delayMemory);
    char path[96];
    s_chipsFound = 0;
    s_romFiles = 0;
    for (int i = 0; i < count && i < 24; i++)
    {
        if (list[i] == nullptr || list[i][0] == 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, list[i]);
        auto [isOpen, file] = fs->openFile(path, FileSystem::kRead);
        if (!isOpen || !file)
            continue;
        const size_t size = fs->getFileSize(file);
        size_t got = 0;
        if (size == 2048 || size == 4096)
            got = fs->readFile(scratch, size, file);
        fs->closeFile(file);
        if (got != size || (size != 2048 && size != 4096))
            continue;
        s_romFiles++;
        const uint32_t h = fnv(scratch, (unsigned)size);
        for (unsigned c = 0; c < 8; c++)
            if (kChips[c].size == size && kChips[c].fnv == h)
            {
                memcpy(s_cpuMemory + kChips[c].base, scratch, size);
                s_chipsFound |= uint8_t(1u << c);
            }
    }
    memset(s_delayMemory, 0, sizeof(s_delayMemory));
    return s_chipsFound == 0xff;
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
            if (fs == nullptr || (s_idleCalls & (s_folderFound ? 4095u : 255u)) != 1 || !fs->isSdCardInserted())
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
                s_status = Status::kWrongRoms;   // cannot happen with every chip matched; kept as a guard
                return;
            }
            s_engine->power_on(s_code, sizeof(s_code), s_settings.program, s_settings.variation);
            s_status = Status::kBooting;
            return;
        }
        case Status::kBooting:
            // 16384 CPU states (8 ms of machine time) per call: well under 1 ms here.
            if (s_engine->background(16384))
            {
                s_status = Status::kRunning;
                applySettings();
                __atomic_signal_fence(__ATOMIC_SEQ_CST);
                s_running = true;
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

void statusText(char* out, size_t n)
{
    switch (s_status)
    {
        case Status::kNoRoms:
            if (!s_folderFound)
                snprintf(out, n, "224X: no Lexicon224X folder");
            else
            {
                int found = 0;
                for (unsigned c = 0; c < 8; c++)
                    found += (s_chipsFound >> c) & 1;
                snprintf(out, n, "224X: %d of 8 chips (%d files)", found, s_romFiles);
            }
            return;
        case Status::kWrongRoms: snprintf(out, n, "224X: not the v8.1 set"); return;
        case Status::kBooting:
        {
            unsigned pct = s_engine ? s_engine->boot_percent() : 0;
            snprintf(out, n, "224X: starting %u%%", pct);
            return;
        }
        default: snprintf(out, n, "224X"); return;
    }
}

// The engine's share of the processor, measured with the cycle counter over
// about half a second of blocks (only while it runs; asleep counts as 0).
static uint32_t s_loadCycles = 0, s_loadFrames = 0;
static uint8_t s_loadPercent = 0;
static fast224x::Profile s_profileStart;
static uint8_t s_partPercent[3] = {0, 0, 0};   // 8080, DSP code, converter/run overhead

static void countLoad(uint32_t cycles, unsigned frames)
{
    s_loadCycles += cycles;
    s_loadFrames += frames;
    if (s_loadFrames >= 22050)
    {
        const float available = (float)s_loadFrames * ((float)SystemCoreClock / 44100.0f);
        const float pct = 100.0f * (float)s_loadCycles / available + 0.5f;
        s_loadPercent = (uint8_t)(pct > 99.0f ? 99.0f : pct);
        const fast224x::Profile now = fast224x::profile();
        const uint32_t parts[3] = {now.cpu - s_profileStart.cpu, now.code - s_profileStart.code,
                                   (now.jit - s_profileStart.jit) - (now.code - s_profileStart.code)};
        for (unsigned i = 0; i < 3; i++)
        {
            const float p = 100.0f * (float)parts[i] / available + 0.5f;
            s_partPercent[i] = (uint8_t)(p > 99.0f ? 99.0f : p);
        }
        s_profileStart = now;
        s_loadCycles = 0;
        s_loadFrames = 0;
    }
}

unsigned cpuPercent()
{
    return active() ? s_loadPercent : 0;
}

void cpuParts(unsigned& cpu8080, unsigned& dsp, unsigned& converters)
{
    cpu8080 = s_partPercent[0];
    dsp = s_partPercent[1];
    converters = s_partPercent[2];
}

bool active()
{
    return s_running && s_settings.engineOn;
}

bool process(int16_t* left, int16_t* right, unsigned frames, bool silentInput)
{
    if (silentInput)
    {
        s_silentFrames += frames;
        if (s_asleep)
        {
            countLoad(0, frames);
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
    const uint32_t start = cycleCount();
    for (unsigned c = 0; c < 2; c++)
    {
        const int16_t* x = c ? right : left;
        int peak = 0;
        for (unsigned i = 0; i < frames; i++)
        {
            int a = x[i] < 0 ? -x[i] : x[i];
            peak = a > peak ? a : peak;
        }
        float p = (float)peak * (1.0f / 32768.0f);
        if (p > s_inPeak[c])
            s_inPeak[c] = p;
    }
    s_engine->process(left, right, left, right, frames);
    countLoad(cycleCount() - start, frames);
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

namespace
{
float dbToGain(int db)
{
    return powf(10.0f, (float)db / 20.0f);
}
int clampInt(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
bool ready()
{
    return s_engine != nullptr && s_status == Status::kRunning;
}
}  // namespace

Settings& settings()
{
    return s_settings;
}

void applySettings()
{
    if (s_engine == nullptr || (s_status != Status::kRunning && s_status != Status::kBooting))
        return;
    s_engine->input_gain = dbToGain(s_settings.inputDb) * 0.7f;
    s_engine->output_gain = dbToGain(s_settings.outputDb);
    if (s_status != Status::kRunning)
        return;   // the boot loads the program; the pots follow once it runs
    s_engine->want_program(s_settings.program, s_settings.variation);
    for (unsigned c = 0; c < 8; c++)
        for (unsigned k = 0; k < 6; k++)
            if (s_settings.valueSet[c] >> k & 1)
                s_engine->want_slider(c, k, s_settings.values[6 * c + k]);
}

void resetSettings()
{
    s_settings = Settings();
    applySettings();
}

void setEngineOn(bool on)
{
    s_settings.engineOn = on ? 1 : 0;
}

void setProgram(uint8_t identity, uint8_t variation)
{
    s_settings.program = identity;
    s_settings.variation = variation;
    memset(s_settings.valueSet, 0, sizeof(s_settings.valueSet));
    if (ready())
        s_engine->want_program(identity, variation);
}

void setVariation(uint8_t variation)
{
    setProgram(s_settings.program, variation);
}

void setSlider(unsigned column, unsigned slot, uint8_t raw)
{
    if (column >= 8 || slot >= 6)
        return;
    s_settings.valueSet[column] |= uint8_t(1u << slot);
    s_settings.values[6 * column + slot] = raw;
    if (ready())
        s_engine->want_slider(column, slot, raw);
}

void setInputDb(int db)
{
    s_settings.inputDb = (int8_t)clampInt(db, kInputDbMin, kInputDbMax);
    if (s_engine != nullptr)
        s_engine->input_gain = dbToGain(s_settings.inputDb) * 0.7f;
}

void setOutputDb(int db)
{
    s_settings.outputDb = (int8_t)clampInt(db, kOutputDbMin, kOutputDbMax);
    if (s_engine != nullptr)
        s_engine->output_gain = dbToGain(s_settings.outputDb);
}

uint8_t sliderValue(unsigned column, unsigned slot)
{
    if (!ready())
        return (column < 8 && slot < 6) ? s_settings.values[6 * column + slot] : 0;
    return s_engine->shown(column, slot);
}

uint8_t loadedProgram()
{
    return ready() ? s_engine->loaded_program() : 0;
}

uint8_t loadedVariation()
{
    return ready() ? s_engine->loaded_variation() : 0;
}

bool busy()
{
    return ready() && s_engine->busy();
}

float takeInputPeak(unsigned channel)
{
    channel &= 1;
    float p = s_inPeak[channel];
    s_inPeak[channel] = 0;
    return p;
}

namespace
{
constexpr uint32_t kMagic = 0x34323252;   // "R224"
constexpr uint16_t kVersion = 1;
constexpr size_t kPackedSize = 8 + 5 + 8 + 48;
}  // namespace

size_t pack(uint8_t* out, size_t cap)
{
    if (cap < kPackedSize)
        return 0;
    // The machine's values for the pots the user set (they may have been clamped).
    if (ready())
        for (unsigned c = 0; c < 8; c++)
            for (unsigned k = 0; k < 6; k++)
                if (s_settings.valueSet[c] >> k & 1)
                    s_settings.values[6 * c + k] = s_engine->shown(c, k);
    const uint16_t size = (uint16_t)kPackedSize;
    memcpy(out, &kMagic, 4);
    memcpy(out + 4, &kVersion, 2);
    memcpy(out + 6, &size, 2);
    uint8_t* p = out + 8;
    *p++ = s_settings.engineOn;
    *p++ = s_settings.program;
    *p++ = s_settings.variation;
    *p++ = (uint8_t)s_settings.inputDb;
    *p++ = (uint8_t)s_settings.outputDb;
    memcpy(p, s_settings.valueSet, 8);
    memcpy(p + 8, s_settings.values, 48);
    return kPackedSize;
}

void unpack(const uint8_t* in, size_t len)
{
    Settings s;
    uint32_t magic = 0;
    uint16_t version = 0;
    if (in != nullptr && len >= kPackedSize)
    {
        memcpy(&magic, in, 4);
        memcpy(&version, in + 4, 2);
    }
    if (magic == kMagic && version >= 1)
    {
        const uint8_t* p = in + 8;
        s.engineOn = p[0] ? 1 : 0;
        s.program = p[1];
        s.variation = (p[2] >= 1 && p[2] <= 7) ? p[2] : 1;
        s.inputDb = (int8_t)clampInt((int8_t)p[3], kInputDbMin, kInputDbMax);
        s.outputDb = (int8_t)clampInt((int8_t)p[4], kOutputDbMin, kOutputDbMax);
        memcpy(s.valueSet, p + 5, 8);
        memcpy(s.values, p + 13, 48);
        for (uint8_t& v : s.values)
            v = v > 253 ? 253 : v;
    }
    s_settings = s;
    applySettings();
}

}  // namespace reverb224x
