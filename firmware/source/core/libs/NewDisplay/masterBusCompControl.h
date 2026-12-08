#ifndef LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_

// Alpaca master Bus Comp page: a navy console-style panel with lit buttons, an input LED
// column, a gain-reduction readout and needle meter, and seven knobs over soft buttons 1-7.
// The Master screen fills in a strMasterBusCompView and passes it with setData(); this file
// only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterBusCompKnobs = 7;

enum MasterBusCompSlot : uint8_t
{
    kBusCompSlotThreshold,
    kBusCompSlotRatio,
    kBusCompSlotAttack,
    kBusCompSlotRelease,
    kBusCompSlotMakeup,
    kBusCompSlotHpf,
    kBusCompSlotKey,     // shown on the S/C HPF knob's value box and the "ext key" button
    kBusCompSlotMix,
    kBusCompSlotCeiling, // shown on the Mix knob's value box and the "ceiling" button
    kBusCompSlotCount
};

struct strMasterBusCompView
{
    uint8_t enabled;
    uint8_t selected;    // MasterBusCompSlot
    uint8_t keyOn;       // a sidechain source is chosen
    uint8_t hpfOn;
    uint8_t autoRelease;
    float needleDb;      // gain reduction for the needle, 0..20
    float inDb;          // input peak, dBFS
    float knob[kMasterBusCompKnobs]; // 0..1 pointer positions
    char grText[8];
    char knobValue[kMasterBusCompKnobs][14];
    char ceilingText[8];
    char hint[100];
};

class cMasterBusCompControl : public cDisplayControl
{
  public:
    cMasterBusCompControl(strControlProperties* properties = nullptr);
    virtual ~cMasterBusCompControl();

    virtual void update();  // stage 0: panel, buttons, knob scales and captions
    virtual void update2(); // stage 1: meter, LEDs, readout (the live parts)
    virtual void update3(); // stage 2: knobs, values, hint

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterBusCompView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_ */
