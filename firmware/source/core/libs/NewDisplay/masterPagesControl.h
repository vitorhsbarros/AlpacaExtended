#ifndef LIBS_NEWDISPLAY_MASTERPAGESCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERPAGESCONTROL_H_

// Alpaca master pages (EQ, Drive, Bus Comp) in ONE display control. The display has a fixed
// table of 65 controls and the Master module already uses nearly all of them, so the three
// pages share a slot: setValue() picks the page, setData() gives that page its view data.

#include "masterBusCompControl.h"
#include "masterDriveControl.h"
#include "masterEqControl.h"

enum MasterPage : uint8_t
{
    kMasterPageEq,
    kMasterPageDrive,
    kMasterPageBusComp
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
    cDisplayControl& current();
    cMasterEqControl eq;
    cMasterDriveControl drive;
    cMasterBusCompControl comp;
    uint8_t page = kMasterPageEq;
};

#endif /* LIBS_NEWDISPLAY_MASTERPAGESCONTROL_H_ */
