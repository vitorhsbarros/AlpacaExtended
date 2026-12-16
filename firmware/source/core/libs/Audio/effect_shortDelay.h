#ifndef LIBS_AUDIO_EFFECT_SHORTDELAY_H_
#define LIBS_AUDIO_EFFECT_SHORTDELAY_H_
#include "AudioStream.h"

constexpr uint8_t MAX_SHORT_DELAY_VOICES = 12;
constexpr uint16_t MAX_SHORT_DELAY_TIME = 3500;
constexpr uint32_t MAX_DELAYLINE_LENGTH = 262144;

// Snake Leg: the master send delay, extended with a low cut (high-pass) in the
// repeats, Analog/Tape saturation on what goes into the line, tape wow and
// smoothed time changes (time glides instead of jumping).
class AudioEffectShortDelay : public AudioStream
{
  public:
    enum SaturationMode : uint8_t
    {
        kSaturationOff = 0,
        kSaturationAnalog,
        kSaturationTape,
        kSaturationCount
    };

    AudioEffectShortDelay(void)
      : AudioStream(1, inputQueueArray)
    {
        blockUpdate();
    }

    void begin(float feedback,
               uint32_t time,
               bool pingPongEnabled,
               bool syncEnabled,
               uint8_t syncRatioIdx,
               float frequency);
    void setBuffer(int16_t* buffer);
    void setFeedback(float f);
    void setTime(float t);
    int getTime();
    void setRate(uint8_t r);
    void setPingpongEnable(bool pp);
    void setSyncEnable(bool se);
    void setFilterFrequency(float frequency);
    // Snake Leg additions
    void setLowCutFrequency(float frequency); // <= 20 Hz = off
    void setSaturation(uint8_t mode, float drive); // drive 0..1
    void setWow(float amount);                     // 0..1, Tape mode only
    virtual void update(void);
    bool process(int16_t input[], int16_t outputLeft[], int16_t outputRight[], int sampleCount);
    void clear();
    void blockUpdate();
    void unblockUpdate();
    bool isSilent() const
    {
        return silentSamplesCount >= timeInSamples;
    }

  private:
    struct ChannelState
    {
        float lpIn;
        float lpOut;
        float hpIn;
        float hpOut;
        float tapeLp;
    };

    float saturate(float x) const;
    void resetFilters();

    static constexpr float kMaxFeedback = 0.99f;
    static constexpr uint32_t delaylineLengthMask = MAX_DELAYLINE_LENGTH - 1;
    int16_t* pingpongDelaylineRight;
    int16_t* pingpongDelaylineLeft;
    int16_t* monoDelayline;
    uint32_t headIdx;
    audio_block_t* inputQueueArray[1];
    uint32_t timeInSamples;
    float currentDelay = 0.0f; // smoothed read distance in samples
    float feedbackGain;
    bool noRefresh;
    uint8_t isPingpong;
    uint8_t wasPingpong = 0xff;
    bool isSync;

    // filters (float, one pole each)
    float lpA0 = 1.0f; // y = lpA0 * (x + x1) - lpB1 * y1
    float lpB1 = 0.0f;
    float hpCoeff = 1.0f; // y = hpCoeff * (y1 + x - x1)
    bool lowCutOn = false;
    ChannelState ch[3]; // 0 = left, 1 = right, 2 = mono

    // saturation
    uint8_t satMode = kSaturationOff;
    float satGain = 1.0f;
    float satInvGain = 1.0f;
    float satBias = 0.0f;
    float satBiasOut = 0.0f;
    float satBlend = 1.0f; // saturated share, fades in over the first quarter of Drive
    float tapeLpCoeff = 1.0f; // extra high loss per pass in Tape mode

    // wow (Tape mode)
    float wowDepth = 0.0f; // samples
    float wowPhase = 0.0f;
    float flutterPhase = 0.0f;
    float lastMod = 0.0f;

    uint32_t silentSamplesCount = MAX_DELAYLINE_LENGTH;
};

#endif /* LIBS_AUDIO_EFFECT_SHORTDELAY_H_ */
