#ifndef LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_
#define LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_

// Alpaca master Drive page (reached from the master EQ): the shaper's transfer curve with a live
// marker for how hard the music hits it, the harmonics on a test tone, the eight modes, the
// selected mode's own two controls, and a readout of every value. The Master screen fills in a
// strMasterDriveView and passes it with setData(); this file only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterDrivePoints = 96; // one cycle of a sine through the shaper (a loop for Tape)
constexpr int kMasterDriveHarmonics = 8; // fundamental + 2nd..8th
constexpr int kMasterDriveFields = 8;

// Transfer curve box in screen pixels (inclusive).
constexpr int kMasterDriveTfX0 = 24;
constexpr int kMasterDriveTfX1 = 304;
constexpr int kMasterDriveTfY0 = 40;
constexpr int kMasterDriveTfY1 = 320;

struct strMasterDriveView
{
    int16_t tfX[kMasterDrivePoints]; // 1/16 pixel
    int16_t tfY[kMasterDrivePoints];
    float harmDb[kMasterDriveHarmonics]; // [0] fundamental = 0 dB, then 2nd..8th relative to it
    uint8_t mode;     // 0..7, highlighted in the grid
    uint8_t enabled;
    uint8_t selected; // field being edited, 0..7 (0 = Mode)
    int16_t liveX, liveY; // where the music sits on the curve (pixels), liveX < 0: nothing
    int16_t liveBar0, liveBar1;
    char liveText[24];
    char note[48];
    char abName[2][8];
    char abValue[2][12];
    float abBar[2]; // 0..1
    char fieldLabel[kMasterDriveFields][8];
    char fieldValue[kMasterDriveFields][12];
    char status[64];
    char hint[96];
};

// Pixel helpers for the transfer box: v in -1..1.
int masterDriveTfX16(float v);
int masterDriveTfY16(float v);

class cMasterDriveControl : public cDisplayControl
{
  public:
    cMasterDriveControl(strControlProperties* properties = nullptr);
    virtual ~cMasterDriveControl();

    virtual void update();  // stage 0: background, boxes, grid, captions
    virtual void update2(); // stage 1: transfer curve, live marker, harmonic bars
    virtual void update3(); // stage 2: mode grid, mode panel, readout, status

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterDriveView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_ */
