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
// it is ready. Then the reverb send runs through the 224X.

#include <cstdint>

class FileSystem;

namespace reverb224x
{

enum class Status : uint8_t
{
    kNoRoms,     // no chips found (yet): the stock reverb runs
    kWrongRoms,  // chips found, not the v8.1 set: the stock reverb runs
    kBooting,    // the 224X is booting: the stock reverb runs meanwhile
    kRunning,    // the reverb send runs through the 224X
};

// Main loop: find the chips, then boot a slice at a time.
void idle(FileSystem* fs);

Status status();

// The audio side (the reverb effect's update): true once the 224X runs.
bool active();

// Process one block of the reverb send in place (stereo, 44.1 kHz). Returns
// false when the reverb is asleep (silent in, silent tail): nothing to send.
bool process(int16_t* left, int16_t* right, unsigned frames, bool silentInput);

// PROGRAM buttons (the catalog's identity: 1 = PROG 1, 5 = PROG 1+3, ...).
void selectProgram(uint8_t buttons);
uint8_t program();

}  // namespace reverb224x
