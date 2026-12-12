#pragma once
// Snake Leg: lets an idle synth part skip rendering.
//
// The PolySynth library renders every voice of a part on every audio block,
// whether or not it is sounding, so a part with 8 voices costs about 8x a part
// with 1 voice even when nothing is playing. PolySynth::update() asks
// shouldRender() before rendering a part. A part goes to sleep only when:
//   - no note is held on it (and the sustain pedal is up), and
//   - everything it rendered (dry and sends) stayed below about -108 dBFS
//     for kSleepAfterBlocks blocks in a row (about 1.5 s), and
//   - nothing poked it in that time (any MIDI note/CC/bend/pressure for that
//     part, a patch edit, a patch load or a voice-count change).
// Below -108 dBFS the part's output is all zeros once converted to int16,
// even at the +12 dB maximum part gain, so skipping it changes nothing you
// can hear. Any poke renders the very next block.
#include "config.h"
#include <cstdint>

#ifdef FEATURE_SYNTH
class SynthActivity
{
  public:
    static constexpr int kSleepAfterBlocks = 520;          // ~1.5 s at 128 samples / 44.1 kHz
    static constexpr float kSilenceThreshold = 3.8e-6f;    // ~-108 dBFS

    void poke(int part)
    {
        if (part >= 0 && part < kSynthParts)
        {
            parts[part].pokes = parts[part].pokes + 1;
        }
    }

    void noteOn(int part, uint8_t note)
    {
        if (part >= 0 && part < kSynthParts && note < 128)
        {
            parts[part].held[note >> 5] = parts[part].held[note >> 5] | (1u << (note & 31));
            parts[part].pokes = parts[part].pokes + 1;
        }
    }

    void noteOff(int part, uint8_t note)
    {
        if (part >= 0 && part < kSynthParts && note < 128)
        {
            parts[part].held[note >> 5] = parts[part].held[note >> 5] & ~(1u << (note & 31));
            parts[part].pokes = parts[part].pokes + 1;
        }
    }

    void controlChange(int part, uint8_t index, uint8_t value)
    {
        if (part < 0 || part >= kSynthParts)
        {
            return;
        }
        auto& p = parts[part];
        if (index == 64)
        {
            p.sustain = value >= 64;
        }
        else if (index == 120 || index == 123) // all sound off / all notes off
        {
            for (auto& word : p.held)
            {
                word = 0;
            }
            p.sustain = false;
        }
        p.pokes = p.pokes + 1;
    }

    void pokeAll()
    {
        for (int part = 0; part < kSynthParts; part++)
        {
            parts[part].pokes = parts[part].pokes + 1;
        }
    }

    // Audio thread: may this part skip rendering this block?
    bool canSkip(int part)
    {
        auto& p = parts[part];
        const uint32_t pokes = p.pokes;
        if (pokes != p.seenPokes)
        {
            p.seenPokes = pokes;
            p.silentBlocks = 0;
            return false;
        }
        if (p.sustain || (p.held[0] | p.held[1] | p.held[2] | p.held[3]) != 0)
        {
            p.silentBlocks = 0;
            return false;
        }
        return p.silentBlocks >= kSleepAfterBlocks;
    }

    // Audio thread: report what the part just rendered.
    void rendered(int part, bool silent)
    {
        auto& p = parts[part];
        if (!silent)
        {
            p.silentBlocks = 0;
        }
        else if (p.silentBlocks < kSleepAfterBlocks)
        {
            p.silentBlocks++;
        }
    }

  private:
    struct Part
    {
        volatile uint32_t held[4] = {};
        volatile bool sustain = false;
        volatile uint32_t pokes = 0;
        uint32_t seenPokes = 0;
        int silentBlocks = 0;
    };
    Part parts[kSynthParts > 0 ? kSynthParts : 1];
};

extern SynthActivity synthActivity;
#endif
