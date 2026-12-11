#ifndef LIBS_NEWDISPLAY_MASTERSTEREOCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERSTEREOCONTROL_H_

// Alpaca "Master Stereo & Filter" page (Master screen button 8), in the stock look: Width
// (centred bar), Bass mono list, Filter (centred bar: up = high-pass, down = low-pass),
// Character list, Tracker CE's codec Space as a bar, and a live stereo correlation meter.
// The Master screen fills in a strMasterStereoView and passes it with setData(); this file
// only draws.

#include "displayControls.h"
#include <stdint.h>

enum MasterStereoSlot : uint8_t
{
    kStereoSlotWidth,
    kStereoSlotBassMono,
    kStereoSlotFilter,
    kStereoSlotCharacter,
    kStereoSlotSpace,
    kStereoSlotCount
};

struct strMasterStereoView
{
    uint8_t selected;  // MasterStereoSlot
    float width;       // -1..1 (0 = as it is)
    float filter;      // -1..1
    float space;       // 0..1
    float corr;        // -1..1
    uint8_t bassMono, character;
    char monoName[5][8];
    char charName[3][8];
};

class cMasterStereoControl : public cDisplayControl
{
  public:
    cMasterStereoControl(strControlProperties* properties = nullptr);
    virtual ~cMasterStereoControl();

    virtual void update();  // stage 0: bars and lists
    virtual void update2(); // stage 1: correlation meter, selection
    virtual void update3(); // stage 2: unused

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterStereoView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERSTEREOCONTROL_H_ */
