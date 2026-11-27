#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <unordered_set>
#include <array>
#include <vector>
#include <functional>
#include <set>
#include "view/interfaces/GridState.h"
#include "view/interfaces/GridStateSerialiser.h"
#include "view/interfaces/PianoRollState.h"
#include "view/interfaces/PianoRollStateSerialiser.h"
#include "view/interfaces/PianoRollStateHelpers.h"
#include "DAWbackends/DAWBackend.h"
#include "DRM/LicenseGuard.h"
#include "logic/NoteTracker.h"

struct PlaybackSequence
{
    std::vector<juce::MidiMessage> messages; // timestamps in bars, not samples
    double pitchBendRange = 2.0;
    bool valid = false;
};

struct TransportState
{
    std::atomic<bool>    isPlaying    { false };
    std::atomic<bool>    isRecording  { false };
    std::atomic<double>  bpm          { 120.0 };
    std::atomic<double>  ppqPosition  { 0.0 };
    std::atomic<int64_t> timeInSamples{ 0 };
    std::atomic<double>  sampleRate   { 44100.0 };
    std::atomic<int>     numerator    { 4 };
    std::atomic<int>     denominator  { 4 };
};

//==============================================================================
class UnTETeredAudioProcessor final : public juce::AudioProcessor,
                                        public juce::ChangeBroadcaster
{
public:
    //==============================================================================
    UnTETeredAudioProcessor();
    ~UnTETeredAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override; // DEBUG logging only for now

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    //==============================================================================
    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    //==============================================================================
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    //==============================================================================
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    const TransportState& getTransportState();
    void requestHostPlayheadJumpToBar(double targetBar) noexcept;
    void requestHostPlaybackStartStop(double targetBar) noexcept;
    bool canControlHostTransport() const noexcept { return dawBackend->canControlTransport(); }

    //==============================================================================
    GridState getGridState() const;
    void setGridState(const GridState& s);
    void updateGridState(std::function<void(GridState&)> fn);

    PianoRollState getPianoRollState() const;

    void setPianoRollState(const PianoRollState& s);

    void setPianoRollViewState(float octaveHeightPxF,
                               float barWidthPxF,
                               double freqBottomScreen,
                               float barLeftScreen);

    void updatePianoRollState(std::function<void(PianoRollState&)> fn);

    void markStateDirtyForHost();

    void addPreviewMessages(std::initializer_list<juce::MidiMessage> msgs);

    //==============================================================================
    juce::MidiBuffer midiBuffer;

    unTETered::LicenseGuard license;
    juce::String VERSION = "1.0.0";

private:
    std::unique_ptr<DAWBackend> createDAWBackend();
    void setTransportStateFromHost(juce::AudioPlayHead*);
    void rebuildPlaybackSequence();
    void playMidi(juce::MidiBuffer& midiMessages, int numSamples);

    NoteTracker noteTracker; // releases sequence notes on stop / jumps (Logic workaround inside)
    double lastExpectedBar = -1.0;

    // DEBUG (hanging notes in Logic): remove before release
    bool dbgLastPlaying      = false;
    int  dbgBlocksAfterStop  = 0;
    bool dbgLoggedNoPlayhead = false;
    bool dbgLoggedNoPosition = false;
    std::atomic<double> dbgRequestedJumpBar    { -1.0 }; // set on the message thread, read on the audio thread
    std::atomic<double> dbgRequestedJumpTimeMs { 0.0 };

    mutable juce::CriticalSection gridStateLock;
    GridState gridState;

    mutable juce::CriticalSection pianoRollStateLock;
    PianoRollState pianoRollState;
    TransportState transportState;

    mutable juce::CriticalSection playbackLock;
    PlaybackSequence playbackSequence;
    std::atomic<bool> playbackDirty { true };

    mutable juce::CriticalSection previewMessagesLock;
    std::vector<juce::MidiMessage> pendingPreviewMessages;

    // has to be declared after transport state since it needs the transportState to be already constructed
    std::unique_ptr<DAWBackend> dawBackend;

    juce::AudioParameterFloat* editMarker = nullptr; //dummy parameter for logic

    bool wasLicensed = true;

    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UnTETeredAudioProcessor)
};