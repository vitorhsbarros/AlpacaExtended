#ifndef LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_

// Alpaca master Bus Comp page in the stock look: Threshold, Make-up and Mix as bars, Ratio,
// Attack, Release and S/C HPF (or the key source) as lists, and gain reduction + input meters
// in column 8.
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

constexpr int kMasterBusCompKeys = 16;
constexpr int kMasterBusCompListLen = 12;

struct strMasterBusCompView
{
    uint8_t enabled;
    uint8_t selected;    // MasterBusCompSlot
    float thresh, makeup, mix, ceiling; // bar positions, 0..1
    uint8_t ratio, attack, release, hpf, key, keyCount; // list selections
    char ratioName[3][8];
    char attackName[6][8];
    char releaseName[5][8];
    char hpfName[4][8];
    char keyName[kMasterBusCompKeys][kMasterBusCompListLen];
    float needleDb;      // gain reduction, 0..20
    float inDb;          // input peak, dBFS
    char grText[8];
    char knobValue[kMasterBusCompKnobs][14]; // bottom label values
};

class cMasterBusCompControl : public cDisplayControl
{
  public:
    cMasterBusCompControl(strControlProperties* properties = nullptr);
    virtual ~cMasterBusCompControl();

    virtual void update();  // stage 0: bars and lists
    virtual void update2(); // stage 1: GR and input meters, selection
    virtual void update3(); // stage 2: unused

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    const strMasterBusCompView* view = nullptr;
};

#endif /* LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_ */
