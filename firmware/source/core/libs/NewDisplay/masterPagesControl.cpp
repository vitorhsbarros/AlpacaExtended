#include "masterPagesControl.h"

cMasterPagesControl::cMasterPagesControl(strControlProperties* properties)
  : cDisplayControl(controlIdMasterEq, 3)
{
    colorsCount = 0;
    colors = nullptr;
    posX = 0;
    posY = 30;
    width = 800;
    height = 394;
    style = 0;
    if (properties != nullptr)
    {
        posX = properties->x;
        posY = properties->y;
        width = properties->w;
        height = properties->h;
        style = properties->style;
        if (properties->data != nullptr)
            eq.setData(properties->data);
    }
}

cMasterPagesControl::~cMasterPagesControl()
{
}

cDisplayControl& cMasterPagesControl::pageControl(uint8_t which)
{
    switch (which)
    {
        case kMasterPageDrive: return drive;
        case kMasterPageBusComp: return comp;
        case kMasterPageStereo: return stereo;
        case kMasterPage224x: return reverb224x;
        default: return eq;
    }
}

void cMasterPagesControl::update()
{
    drawnPage = page;
    current().update();
}

void cMasterPagesControl::update2()
{
    current().update2();
}

void cMasterPagesControl::update3()
{
    current().update3();
}

void cMasterPagesControl::setStyle(uint32_t style)
{
    this->style = style;
}

void cMasterPagesControl::setText(const char* text)
{
    (void)text;
}

void cMasterPagesControl::setValue(int value)
{
    this->value = value;
    if (value >= kMasterPageEq && value <= kMasterPage224x)
        page = (uint8_t)value;
}

void cMasterPagesControl::setColors(const uint32_t* colors)
{
    (void)colors;
}

void cMasterPagesControl::setData(void* data)
{
    pageControl(page).setData(data);
}
