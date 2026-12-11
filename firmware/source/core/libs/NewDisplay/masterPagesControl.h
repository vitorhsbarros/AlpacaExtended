#ifndef LIBS_NEWDISPLAY_MASTERPAGESCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERPAGESCONTROL_H_

// Alpaca master pages (EQ, Drive, Bus Comp, Stereo & Filter, Snake Leg's 224X reverb) in ONE display control. The display has a fixed
// table of 65 controls and the Master module already uses nearly all of them, so the three
// pages share a slot: setValue() picks the page, setData() gives that page its view data.

#include "masterBusCompControl.h"
#include "masterDriveControl.h"
#include "masterEqControl.h"
#include "masterStereoControl.h"
#include "masterReverb224xControl.h"

enum MasterPage : uint8_t
{
    kMasterPageEq,
    kMasterPageDrive,
    kMasterPageBusComp,
    kMasterPageStereo,
    kMasterPage224x
};

class cMasterPagesControl : public cDisplayControl
{
  public:
    cMasterPagesControl(strControlProperties* properties = nullptr);
    virtual ~cMasterPagesControl();

    virtual void update();
    virtual void update2();
    virtual void update3();

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value); // MasterPage
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data); // the current page's view

  private:
    cDisplayControl& pageControl(uint8_t which);
    cDisplayControl& current() { return pageControl(drawnPage); }
    cMasterEqControl eq;
    cMasterDriveControl drive;
    cMasterBusCompControl comp;
    cMasterStereoControl stereo;
    cMasterReverb224xControl reverb224x;
    uint8_t page = kMasterPageEq;      // the page asked for
    uint8_t drawnPage = kMasterPageEq; // the page being drawn: the display draws a control's
                                       // stages over several loop passes, so a page switch only
                                       // takes effect at the next stage 0 (no mixed frames)
};

#endif /* LIBS_NEWDISPLAY_MASTERPAGESCONTROL_H_ */
