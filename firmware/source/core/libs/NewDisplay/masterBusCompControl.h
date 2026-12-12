#ifndef LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_
#define LIBS_NEWDISPLAY_MASTERBUSCOMPCONTROL_H_

// Alpaca master Bus Comp, two pages in the stock look. Page 1: Threshold, Ratio, Attack, Release,
// Make-up, Color. Page 2: Mix, S/C HPF, Key, Ceiling, Limiter (opens Tracker CE's limiter page),
// Color quality. Gain reduction + input meters in column 7 on both pages.
// The Master screen fills in a strMasterBusCompView and passes it with setData(); this file
// only draws.

#include "displayControls.h"
#include <stdint.h>

constexpr int kMasterBusCompKnobs = 8;

// One slot per soft button; column = slot % 6.
enum MasterBusCompSlot : uint8_t
{
    kBusCompSlotThreshold,
    kBusCompSlotRatio,
    kBusCompSlotAttack,
    kBusCompSlotRelease,
    kBusCompSlotMakeup,
    kBusCompSlotColor,
    kBusCompSlotMix,
    kBusCompSlotHpf,
    kBusCompSlotKey,
    kBusCompSlotCeiling,
    kBusCompSlotLimiter, // a button only: opens the limiter page
    kBusCompSlotQuality,
    kBusCompSlotCount
};

constexpr int kMasterBusCompKeys = 16;
constexpr int kMasterBusCompListLen = 12;

struct strMasterBusCompView
{
    uint8_t enabled;
    uint8_t page;        // 0 or 1
    uint8_t selected;    // MasterBusCompSlot
    float thresh, makeup, mix, ceiling, color; // bar positions, 0..1
    uint8_t ratio, attack, release, hpf, key, keyCount, colorHq; // list selections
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
