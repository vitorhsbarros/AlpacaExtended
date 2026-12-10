#ifndef LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_
#define LIBS_NEWDISPLAY_MASTERDRIVECONTROL_H_

// Alpaca master Drive page (reached from the master EQ), in the stock look: the eight modes as a
// list in column 1, Drive/Depth/Asym/Tone/Mix as bars in columns 2-6, the mode's own two
// controls as half bars in column 7 and a live boost meter in column 8. The Master screen fills
// in a strMasterDriveView and passes it with setData(); this file only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterDriveModes = 8;

struct strMasterDriveView
{
    uint8_t mode;     // 0..7, outlined in the list
    uint8_t enabled;
    uint8_t selected; // field being edited: 0 Mode, 1 Drive, 2 Depth, 3 Asym, 4 Tone, 5 Mix, 6 A, 7 B
    char modeName[kMasterDriveModes][12];
    float bar[7];     // Drive, Depth, Asym, Tone (-1..1, centred), Mix, A, B; others 0..1
    char abName[2][8];
    float live;       // boost hitting the shaper now, 0..1; < 0: nothing
    char liveText[8];
    char status[16];  // under the mode list: "Bands 2,5", "Whole mix", "Off" ...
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
