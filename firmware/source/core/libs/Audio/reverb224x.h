#pragma once
// Snake Leg: the 224X reverb on the reverb send, from the user's own 224X
// v8.1 ROM chips on the SD card. Without them the stock reverb runs.
//
// The chips go in /Lexicon224X on the SD card, named as dumped:
//   SBC1_2716.BIN SBC2_2716.BIN NVS1_2732.BIN ... NVS6_2732.BIN
// They are checked against the v8.1 set (the program list is made for it).
//
// The machine boots in the background from the main loop (about 9 s of
// machine time, run faster than real time); the stock reverb plays until
// it is ready. Then the reverb send runs through the 224X, unless the
// project's Engine setting is Stock.

#include <cstddef>
#include <cstdint>

class FileSystem;

namespace reverb224x
{

enum class Status : uint8_t
{
    kNoRoms,     // no chips found (yet): the stock reverb runs
    kWrongRoms,  // chips found, not the v8.1 set: the stock reverb runs
    kBooting,    // the 224X is booting: the stock reverb runs meanwhile
    kRunning,    // the 224X is ready
};

// The project's 224X settings (saved in reverb224x.bin next to project.mt).
struct Settings
{
    uint8_t engineOn = 1;      // 1: the 224X on the reverb send, 0: the stock reverb
    uint8_t program = 1;       // the program's identity (its PROGRAM button mask)
    uint8_t variation = 1;     // 1-7
    int8_t inputDb = -3;       // into the 224X's converters
    int8_t outputDb = 0;       // its return
    uint8_t valueSet[8] = {};  // per record column: bit n = pot n's value below is the user's
    uint8_t values[48] = {};   // raw pot values, 6 per record column
};
constexpr int kInputDbMin = -24, kInputDbMax = 12;
constexpr int kOutputDbMin = -24, kOutputDbMax = 12;

// Main loop: find the chips, then boot a slice at a time.
void idle(FileSystem* fs);

Status status();
// For the stock Reverb page's title: "224X: no Lexicon224X folder", "224X: starting 40%", ...
void statusText(char* out, size_t n);
// The engine's share of the processor while it runs, in percent (about every half second).
unsigned cpuPercent();
// Test builds: the parts of it (8080, compiled DSP code, converter work and calls); the rest is I/O and filters.
void cpuParts(unsigned& cpu8080, unsigned& dsp, unsigned& converters);

// The audio side (the reverb effect's update): true while the 224X runs the send.
bool active();

// Process one block of the reverb send in place (stereo, 44.1 kHz). Returns
// false when the reverb is asleep (silent in, silent tail): nothing to send.
bool process(int16_t* left, int16_t* right, unsigned frames, bool silentInput);

// ---- Settings ----------------------------------------------------------------
Settings& settings();
// After a project load (or reset): send everything to the machine.
void applySettings();
void resetSettings();
// The UI's edits (each also updates settings()).
void setEngineOn(bool on);
void setProgram(uint8_t identity, uint8_t variation);
void setVariation(uint8_t variation);
void setSlider(unsigned column, unsigned slot, uint8_t raw);
void setInputDb(int db);
void setOutputDb(int db);

// What the machine has now (or is about to: a pending pot move).
uint8_t sliderValue(unsigned column, unsigned slot);
uint8_t loadedProgram();
uint8_t loadedVariation();
bool busy();

// Input peak since the last call, 0..1.
float takeInputPeak(unsigned channel);

// Settings file (versioned; a missing or broken file gives the defaults).
size_t pack(uint8_t* out, size_t cap);
void unpack(const uint8_t* in, size_t len);

}  // namespace reverb224x
