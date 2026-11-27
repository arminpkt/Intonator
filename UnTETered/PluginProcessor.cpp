#include "PluginProcessor.h"

#include "CrashLog.h"
#include "PluginEditor.h"
#include "DAWbackends/AbletonBackend.h"
#include "DAWbackends/LogicBackend.h"
#include "DAWbackends/BackendLog.h"

//==============================================================================
UnTETeredAudioProcessor::UnTETeredAudioProcessor()
     : AudioProcessor (BusesProperties()
                     #if ! JucePlugin_IsMidiEffect
                      #if ! JucePlugin_IsSynth
                       .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                      #endif
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                     #endif
                       ), dawBackend(createDAWBackend()) {
    editMarker = new juce::AudioParameterFloat(juce::ParameterID { "editMarker", 1 },
                                                "Edit Marker",
                                                juce::NormalisableRange<float> (0.0f, 1.0f),
                                                0.0f);
    addParameter (editMarker);
    juce::SystemStats::setApplicationCrashHandler([](void*) {
        CrashLog::logCrash();
    });

    JUCE_LOG_ASSERTIONS;
    CrashLog::flushLogIfBig();
    CrashLog::log("\n===========================================\nCreated instance");
}

UnTETeredAudioProcessor::~UnTETeredAudioProcessor()
{
}

//==============================================================================
const juce::String UnTETeredAudioProcessor::getName() const { return JucePlugin_Name; }

bool UnTETeredAudioProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool UnTETeredAudioProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool UnTETeredAudioProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double UnTETeredAudioProcessor::getTailLengthSeconds() const { return 0.0; }
int    UnTETeredAudioProcessor::getNumPrograms()              { return 1; }
int    UnTETeredAudioProcessor::getCurrentProgram()           { return 0; }
void   UnTETeredAudioProcessor::setCurrentProgram(int index)  { juce::ignoreUnused(index); }

const juce::String UnTETeredAudioProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return {};
}

void UnTETeredAudioProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

//==============================================================================
void UnTETeredAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    // DEBUG (hanging notes in Logic): remove before release
    BACKEND_LOG("prepareToPlay sr=" << sampleRate << " block=" << samplesPerBlock
                << " host=" << juce::PluginHostType().getHostDescription()
                << " wrapper=" << juce::AudioProcessor::getWrapperTypeDescription(wrapperType)
                << " nonRealtime=" << (int) isNonRealtime());
}

void UnTETeredAudioProcessor::releaseResources()
{
    BACKEND_LOG("releaseResources()"); // DEBUG
}

void UnTETeredAudioProcessor::reset()
{
    // DEBUG: Logic calls this (AU Reset) on stop/seek. Possibly from a non-audio thread,
    // so only log here, don't touch noteTracker.
    BACKEND_LOG("reset()");
}

bool UnTETeredAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
  #if JucePlugin_IsMidiEffect
    juce::ignoreUnused(layouts);
    return true;
  #else
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;
   #if ! JucePlugin_IsSynth
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
   #endif
    return true;
  #endif
}

void UnTETeredAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                           juce::MidiBuffer& midiMessages)
{
    midiMessages.clear();

    {
        const juce::ScopedLock sl(previewMessagesLock);
        for (const auto& msg : pendingPreviewMessages)
            midiMessages.addEvent(msg, 0);
        pendingPreviewMessages.clear();
    }

    auto* playHead = getPlayHead();
    if (playHead == nullptr)
    {
        if (!dbgLoggedNoPlayhead) { BACKEND_LOG("processBlock: no playhead"); dbgLoggedNoPlayhead = true; } // DEBUG
        return;
    }
    dbgLoggedNoPlayhead = false;

    setTransportStateFromHost(playHead);

    // DEBUG (hanging notes in Logic): log transport transitions + first blocks after stop
    {
        const bool dbgPlaying = transportState.isPlaying.load(std::memory_order_relaxed);
        if (dbgPlaying != dbgLastPlaying)
        {
            BACKEND_LOG("transport " << (dbgPlaying ? "PLAY" : "STOP")
                        << " ppq=" << transportState.ppqPosition.load(std::memory_order_relaxed)
                        << " block=" << buffer.getNumSamples()
                        << " activeNotes=" << (int) noteTracker.numActive());
            dbgLastPlaying     = dbgPlaying;
            dbgBlocksAfterStop = 0;
        }
        else if (!dbgPlaying && dbgBlocksAfterStop < 5)
        {
            ++dbgBlocksAfterStop;
            BACKEND_LOG("  block while stopped #" << dbgBlocksAfterStop
                        << " size=" << buffer.getNumSamples()
                        << " activeNotes=" << (int) noteTracker.numActive());
        }
    }
    playMidi(midiMessages, buffer.getNumSamples());

    const bool licensed = license.isLicensed();

    if (!licensed)
    {
        midiMessages.clear();

        if (wasLicensed)   // just lost the license: no hanging notes
            for (int ch = 1; ch <= 16; ++ch)
                midiMessages.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
    }

    wasLicensed = licensed;
}

//==============================================================================
bool UnTETeredAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* UnTETeredAudioProcessor::createEditor()
{
    return new UnTETeredAudioProcessorEditor(*this);
}

//==============================================================================
void UnTETeredAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::ValueTree root("STATE");
    {
        const juce::ScopedLock sl(gridStateLock);
        root.addChild(GridStateSerialiser::toValueTree(gridState), -1, nullptr);
    }
    {
        const juce::ScopedLock sl(pianoRollStateLock);
        root.addChild(PianoRollStateSerialiser::toValueTree(pianoRollState), -1, nullptr);
    }
    if (auto xml = root.createXml())
        copyXmlToBinary(*xml, destData);
}

void UnTETeredAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (!xml) return;

    const auto root = juce::ValueTree::fromXml(*xml);
    if (!root.isValid()) return;

    const auto gridTree = root.getChildWithName(GridStateSerialiser::treeType());
    if (gridTree.isValid())
        setGridState(GridStateSerialiser::fromValueTree(gridTree));

    const auto pianoRollTree = root.getChildWithName(PianoRollStateSerialiser::treeType());
    if (pianoRollTree.isValid())
        setPianoRollState(PianoRollStateSerialiser::fromValueTree(pianoRollTree));

    sendChangeMessage();
}

//==============================================================================
GridState UnTETeredAudioProcessor::getGridState() const
{
    const juce::ScopedLock sl(gridStateLock);
    return gridState;
}

void UnTETeredAudioProcessor::setGridState(const GridState& s)
{
    const juce::ScopedLock sl(gridStateLock);
    gridState = s;
}

void UnTETeredAudioProcessor::updateGridState(std::function<void(GridState&)> fn)
{
    const juce::ScopedLock sl(gridStateLock);
    fn(gridState);
}

PianoRollState UnTETeredAudioProcessor::getPianoRollState() const
{
    const juce::ScopedLock sl(pianoRollStateLock);
    return pianoRollState;
}

void UnTETeredAudioProcessor::setPianoRollState(const PianoRollState& s)
{
    const juce::ScopedLock sl(pianoRollStateLock);
    pianoRollState = s;
    playbackDirty.store(true, std::memory_order_release);
}

void UnTETeredAudioProcessor::setPianoRollViewState(float octaveHeightPxF,
                                                     float barWidthPxF,
                                                     double freqBottomScreen,
                                                     float barLeftScreen)
{
    const juce::ScopedLock sl(pianoRollStateLock);
    pianoRollState.octaveHeightPxF  = octaveHeightPxF;
    pianoRollState.barWidthPxF      = barWidthPxF;
    pianoRollState.freqBottomScreen = freqBottomScreen;
    pianoRollState.barLeftScreen    = barLeftScreen;
}

void UnTETeredAudioProcessor::updatePianoRollState(std::function<void(PianoRollState&)> fn)
{
    const juce::ScopedLock sl(pianoRollStateLock);
    fn(pianoRollState);
}

void UnTETeredAudioProcessor::markStateDirtyForHost() {
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withNonParameterStateChanged(true));

    if (wrapperType == wrapperType_AudioUnit && editMarker != nullptr) {
        const float newValue = editMarker->get() < 0.5f ? 1.0f : 0.0f;
        editMarker->beginChangeGesture();
        editMarker->setValueNotifyingHost(newValue);
        editMarker->endChangeGesture();
    }
}


void UnTETeredAudioProcessor::addPreviewMessages(std::initializer_list<juce::MidiMessage> msgs)
{
    const juce::ScopedLock sl(previewMessagesLock);
    for (const auto& msg : msgs)
        pendingPreviewMessages.push_back(msg);
}

//==============================================================================
const TransportState& UnTETeredAudioProcessor::getTransportState() { return transportState; }

std::unique_ptr<DAWBackend> UnTETeredAudioProcessor::createDAWBackend() {
    juce::PluginHostType hostType;
    if (hostType.isAbletonLive())
        return std::make_unique<AbletonBackend>();
        // return std::make_unique<LogicBackend>(transportState);
    if (hostType.isLogic())
        return std::make_unique<LogicBackend>(transportState);
    return std::make_unique<NullBackend>();
}

void UnTETeredAudioProcessor::setTransportStateFromHost(juce::AudioPlayHead* ph)
{
    if (!ph) return;
    if (auto pos = ph->getPosition()) {
        transportState.isPlaying.store(pos->getIsPlaying(), std::memory_order_relaxed);
        transportState.isRecording.store(pos->getIsRecording(), std::memory_order_relaxed);
        if (auto bpm     = pos->getBpm())             transportState.bpm.store(*bpm, std::memory_order_relaxed);
        if (auto ppq     = pos->getPpqPosition())     transportState.ppqPosition.store(*ppq, std::memory_order_relaxed);
        if (auto samples = pos->getTimeInSamples())   transportState.timeInSamples.store(*samples, std::memory_order_relaxed);
        if (auto sig     = pos->getTimeSignature()) {
            transportState.numerator.store(sig->numerator, std::memory_order_relaxed);
            transportState.denominator.store(sig->denominator, std::memory_order_relaxed);
        }
        dbgLoggedNoPosition = false;
    }
    else if (!dbgLoggedNoPosition) // DEBUG: if this fires after stop, isPlaying stays stuck on true
    {
        BACKEND_LOG("getPosition() returned nothing, isPlaying stays "
                    << (int) transportState.isPlaying.load(std::memory_order_relaxed));
        dbgLoggedNoPosition = true;
    }
    transportState.sampleRate.store(getSampleRate(), std::memory_order_relaxed);
}

void UnTETeredAudioProcessor::rebuildPlaybackSequence()
{
    PianoRollState stateCopy;
    {
        const juce::ScopedLock sl(pianoRollStateLock);
        stateCopy = pianoRollState;
    }
    auto region = PianoRollStateHelpers::makeNoteRegionFromState(stateCopy);
    PlaybackSequence newSeq;
    newSeq.messages      = region.midiMessages;
    newSeq.pitchBendRange = stateCopy.pitchBendRange;
    newSeq.valid          = true;
    {
        const juce::ScopedLock sl(playbackLock);
        playbackSequence = std::move(newSeq);
    }
    playbackDirty.store(false, std::memory_order_release);
}

void UnTETeredAudioProcessor::playMidi(juce::MidiBuffer& midiMessages, int numSamples)
{
    if (playbackDirty.load(std::memory_order_acquire))
        rebuildPlaybackSequence();

    const bool   isPlaying   = transportState.isPlaying.load(std::memory_order_relaxed);
    const double bpm         = transportState.bpm.load(std::memory_order_relaxed);
    const double ppq         = transportState.ppqPosition.load(std::memory_order_relaxed);
    const double sr          = transportState.sampleRate.load(std::memory_order_relaxed);
    const int    numerator   = transportState.numerator.load(std::memory_order_relaxed);
    const int    denominator = transportState.denominator.load(std::memory_order_relaxed);

    if (!isPlaying || bpm <= 0.0 || sr <= 0.0 || denominator <= 0 || numSamples <= 0)
    {
        // Logic drops MIDI FX output in the block where transport stops,
        // so the note-offs are repeated for a short window (see NoteTracker).
        const int released = noteTracker.releaseAllAndArmResend(midiMessages);
        if (released > 0)
        {
            BACKEND_LOG("stop: released " << released << " notes, resending note-offs for 50 ms"); // DEBUG
        }
        else
        {
            const auto result = noteTracker.processResend(midiMessages, numSamples, sr);
            if (result == NoteTracker::ResendResult::finished)
                BACKEND_LOG("stop: resend window done, sent All Notes Off"); // DEBUG
        }
        lastExpectedBar = -1.0;
        return;
    }

    noteTracker.cancelResend();

    const double qnPerBar = 4.0 * static_cast<double>(numerator) / static_cast<double>(denominator);
    const double startBar = ppq / qnPerBar;
    const double blockSeconds      = static_cast<double>(numSamples) / sr;
    const double blockQuarterNotes = blockSeconds / (60.0 / bpm);
    const double blockBars         = blockQuarterNotes / qnPerBar;
    const double endBar            = startBar + blockBars;

    // A jump in either direction, or the first block after playback started.
    const bool playbackStarted = lastExpectedBar < 0.0;
    const bool positionJumped  = !playbackStarted
                              && std::abs(startBar - lastExpectedBar) > 0.5 * blockBars;
    lastExpectedBar = endBar;

    PlaybackSequence seqCopy;
    {
        const juce::ScopedLock sl(playbackLock);
        seqCopy = playbackSequence;
    }

    if (playbackStarted || positionJumped)
    {
        // DEBUG measurement: where did the host actually land compared to what UnTETered asked for?
        const double requestedBar = dbgRequestedJumpBar.exchange(-1.0);
        const double barMs = qnPerBar * 60.0 / bpm * 1000.0;
        if (requestedBar >= 0.0)
            BACKEND_LOG((playbackStarted ? "play start" : "jump") << ": requested bar " << requestedBar
                        << ", host at bar " << startBar
                        << ", offset " << (startBar - requestedBar) * barMs << " ms"
                        << ", " << juce::Time::getMillisecondCounterHiRes() - dbgRequestedJumpTimeMs.load()
                        << " ms after request");
        else
            BACKEND_LOG((playbackStarted ? "play start" : "jump") << " (not from UnTETered): host at bar " << startBar);

        // Release what was sounding, then start every note that overlaps the new position.
        const int released = noteTracker.releaseAll(midiMessages);
        const int chased   = seqCopy.valid ? noteTracker.chase(seqCopy.messages, startBar, midiMessages) : 0;
        BACKEND_LOG("  released " << released << ", chased " << chased << " notes"); // DEBUG
    }

    if (!seqCopy.valid) return;

    for (const auto& msg : seqCopy.messages)
    {
        const double eventBar = msg.getTimeStamp();
        if (eventBar < startBar || eventBar >= endBar) continue;

        const double relBars = eventBar - startBar;
        const int sampleOffset = juce::jlimit(
            0, numSamples - 1,
            static_cast<int>(std::floor(relBars * qnPerBar * (60.0 / bpm) * sr)));

        midiMessages.addEvent(msg, sampleOffset);

        noteTracker.track(msg);
    }
}

void UnTETeredAudioProcessor::requestHostPlayheadJumpToBar(double targetBar) noexcept
{
    dbgRequestedJumpTimeMs.store(juce::Time::getMillisecondCounterHiRes()); // DEBUG measurement
    dbgRequestedJumpBar.store(targetBar);
    double targetPpq = TimelineHelpers::barToPpqClamped(targetBar, transportState.numerator, transportState.denominator);
    dawBackend->requestPlayheadJump(targetPpq);
}

void UnTETeredAudioProcessor::requestHostPlaybackStartStop(double targetBar) noexcept
{
    const bool isPlaying = transportState.isPlaying.load(std::memory_order_relaxed);
    if (!isPlaying) {
        double targetPpq = TimelineHelpers::barToPpqClamped(targetBar, transportState.numerator, transportState.denominator);
        dawBackend->requestPlay(targetPpq);
    } else {
        dawBackend->requestStop();
    }
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new UnTETeredAudioProcessor();
}