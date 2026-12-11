#ifndef LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_
#define LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_

// Alpaca master Drive pages (opened with button 6 on the Master screen), in the stock look.
// Page 1: On/Off, Mode list, Drive and Mix bars, Applies to (EQ-linked / whole mix), Quality
// (2x / 1x eco) and a live boost meter. Page 2: Depth, Asym, Tone, the mode's own two controls
// and Tracker CE's mix-bus clip list. The Master screen fills in a strMasterDriveView and passes
// it with setData(); this file only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterDriveModes = 8;
constexpr int kMasterDriveClips = 5;

// One slot per soft button; page 1 = slots 0-5, page 2 = slots 6-11 (column = slot % 6).
enum MasterDriveSlot : uint8_t
{
    kDriveSlotOn,
    kDriveSlotMode,
    kDriveSlotGain,
    kDriveSlotMix,
    kDriveSlotScope,
    kDriveSlotQuality,
    kDriveSlotDepth,
    kDriveSlotAsym,
    kDriveSlotTone,
    kDriveSlotA,
    kDriveSlotB,
    kDriveSlotClip,
    kDriveSlotCount
};

struct strMasterDriveView
{
    uint8_t page;     // 0 or 1
    uint8_t selected; // MasterDriveSlot
    uint8_t mode;     // 0..7
    uint8_t enabled, wholeMix, eco, clip;
    char modeName[kMasterDriveModes][12];
    char clipName[kMasterDriveClips][12];
    float gain, mix, depth, asym, tone, a, b; // bars 0..1 (tone -1..1, centred)
    float live;       // boost hitting the shaper now, 0..1; < 0: nothing
    char liveText[8];
    char status[16];  // "Bands 2,5", "Whole mix", "Off" ...
};

class cMasterDriveControl : public cDisplayControl
{
  public:
    cMasterDriveControl(strControlProperties* properties = nullptr);
    virtual ~cMasterDriveControl();

    virtual void update();  // stage 0: mode list and bars
    virtual void update2(); // stage 1: live meter and selection
    virtual void update3(); // stage 2: unused

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterDriveView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_ */
