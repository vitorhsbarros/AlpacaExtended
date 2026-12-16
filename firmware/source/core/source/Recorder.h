#ifndef MTRECORDER_H_
#define MTRECORDER_H_

#include "mtAudioEngine.h"

class Recorder
{
  public:
    Recorder();

    struct Config
    {
        enum Source
        {
            kUsb,
            kI2s,
#ifdef TRACKER_MINI
            kMasterMix,
#endif
        };
        int16_t* destinationBufferAddress;
        uint32_t destinationBufferSize;
        int destinationChannels;
        int sourceChannels;
        Source source = Source::kI2s;
        bool useRightChannelForMono = false;
    };
    int16_t* getAddress(AudioInput::InputChannels channel);
    uint32_t getLength();
    uint32_t getSize();
    bool isRecordingActive();

    void update();
    void setConfig(Config config);
    void setFullMemoryCallback(std::function<void(void)> fullMemoryCallback);

    void record();
    void stop();
    void crop(uint16_t startPoint, uint16_t endPoint);

#ifdef TRACKER_MINI
    // Snake Leg: Master Mix recording that starts on a pattern start and can stop after N patterns.
    // armOnPatternStart() before record(); onPatternStart() is called by the sequencer inside the
    // audio interrupt, before the block that plays step 1 is rendered.
    void armOnPatternStart(uint16_t patternsToRecord);
    void onPatternStart();
    bool isWaitingForPatternStart() const { return gateState == kGateArmed; }
    uint16_t getRecordedPatternIndex() const { return gatePattern; }
    uint16_t getPatternsToRecord() const { return gateTarget; }
    bool takeLengthReached()
    {
        bool reached = gateLengthReached;
        gateLengthReached = false;
        return reached;
    }
#endif
    void undo(std::vector<int16_t*> address, uint32_t length);

  private:
    struct DestinationChannelConfig
    {
        int16_t* initialAddress;
        int16_t* addresToSave;
        static uint32_t length;
        static uint32_t maxLength;
    };

    struct DataToSave
    {
        std::vector<int16_t*> addressToSave;
        uint32_t lengthOffset;
    };

    void finishRecording();

    Config config;
    std::vector<DestinationChannelConfig> channelConfig;

    AudioRecordQueue* recordingQueue[AudioInput::InputChannels::kChannelsCount] = {};
    AudioStereoToMono* inputStereoToMono = nullptr;

    bool isActive = false;
#ifdef TRACKER_MINI
    enum GateState : uint8_t
    {
        kGateOff,
        kGateArmed,
        kGateRecording,
        kGateDone,
    };
    volatile GateState gateState = kGateOff;
    bool gateRequested = false;
    volatile uint16_t gatePattern = 0;
    uint16_t gateTarget = 0;
    volatile bool gateLengthReached = false;
#endif
    uint32_t recordingHeadIdx;
    std::function<void(void)> fullMemoryCallback = nullptr;
};

extern Recorder recorder;
extern int16_t externalRamSampleMemory[];

#endif /* SOURCE_MTRECORDER_H_ */
