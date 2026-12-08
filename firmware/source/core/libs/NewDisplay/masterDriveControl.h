#ifndef LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_
#define LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_

// Alpaca master Drive screen (reached from the master EQ): the saturator's transfer curve, its
// harmonics on a test tone, the four modes and a status line. The Master screen fills in a
// strMasterDriveView and passes it with setData(); this file only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterDrivePoints = 61;
constexpr int kMasterDriveHarmonics = 8; // fundamental + 2nd..8th
constexpr int kMasterDriveModes = 4;

// Transfer curve box in screen pixels (inclusive).
constexpr int kMasterDriveTfX0 = 24;
constexpr int kMasterDriveTfX1 = 324;
constexpr int kMasterDriveTfY0 = 44;
constexpr int kMasterDriveTfY1 = 344;

struct strMasterDriveView
{
    int16_t transfer[kMasterDrivePoints]; // y in 1/16 pixel, x evenly spaced across the box
    float harmDb[kMasterDriveHarmonics];  // [0] fundamental = 0 dB, then 2nd..8th relative to it
    uint8_t mode;                         // 0..3, highlighted in the list
    uint8_t enabled;
    uint8_t modeSelected;                 // the Mode value is the one being edited
    char status[96];
    char hint[96];
};

// y (1/16 pixel) for a transfer value in -1..1.
int masterDriveTfY16(float v);

class cMasterDriveControl : public cDisplayControl
{
  public:
    cMasterDriveControl(strControlProperties* properties = nullptr);
    virtual ~cMasterDriveControl();

    virtual void update();  // stage 0: background, boxes, grid, captions
    virtual void update2(); // stage 1: transfer curve and harmonic bars
    virtual void update3(); // stage 2: mode list, status line

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterDriveView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_ */
