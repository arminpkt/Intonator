#include "LogicBackend.h"

#include "../PluginProcessor.h"

LogicBackend::LogicBackend(const TransportState& tState) : DAWBackend(), transportState(tState) {
    midiOutput = juce::MidiOutput::createNewDevice("UnTETered Sync");
    if (midiOutput) {
        BACKEND_LOG("LogicBackend: created MIDI port ‘UnTETered Sync");
    } else {
        BACKEND_LOG("LogicBackend: could not create virtual MIDI port, nothing will be sent");
    }
}

void LogicBackend::requestPlayheadJump(double targetBeat) noexcept {
    sendMessage(beatsToGotoMessage(targetBeat).value());
}

void LogicBackend::requestPlay(double targetBeat) noexcept {
    auto fullFrame = beatsToGotoMessage(targetBeat);
    if (!fullFrame) {
        BACKEND_LOG("LogicBackend: Play skipped, no valid start position");
        return;
    }

    //sendMessage(*fullFrame);
    sendMessage(juce::MidiMessage::midiMachineControlCommand(juce::MidiMessage::mmc_play));
    BACKEND_LOG("LogicBackend: Play");
}

void LogicBackend::requestStop() noexcept {
    sendMessage(juce::MidiMessage::midiMachineControlCommand(juce::MidiMessage::mmc_stop));
    BACKEND_LOG("LogicBackend: Stop");
}

const char* LogicBackend::getName() const noexcept  { return "Logic"; }

void LogicBackend::sendMessage(const juce::MidiMessage &message) noexcept {
    if (midiOutput) {
        midiOutput->sendMessageNow(message);
    } else {
        BACKEND_LOG("LogicBackend: no MIDI port, message dropped");
    }
}

bool LogicBackend::canControlTransport() const noexcept { return midiOutput != nullptr; }

std::optional<juce::MidiMessage> LogicBackend::beatsToGotoMessage(double targetBeat) noexcept {
    double currentBpm = transportState.bpm.load(std::memory_order_relaxed);
    double currentSampleRate = transportState.sampleRate.load(std::memory_order_relaxed);
    if (currentSampleRate <= 0.0 || currentBpm <= 0.0) {
        BACKEND_LOG("LogicBackend: cannot convert, sampleRate = " << currentSampleRate
            << ", bpm = " << currentBpm);
        return std::nullopt;
    }
    double currentTimeSeconds = transportState.timeInSamples.load(std::memory_order_relaxed)
                                    / currentSampleRate;
    double currentPositionBeats = transportState.ppqPosition.load(std::memory_order_relaxed);
    double targetTimeSeconds = currentTimeSeconds + (targetBeat - currentPositionBeats) * 60.0 / currentBpm;
    double totalSeconds = std::max(0.0, targetTimeSeconds + SMPTE_OFFSET_SECONDS);

    int wholeSeconds = static_cast<int>(totalSeconds);
    int targetHours = std::min(wholeSeconds / 3600, 23);
    int targetMinutes = wholeSeconds % 3600 / 60;
    int targetSeconds = wholeSeconds % 60;

    const double framePosition = (totalSeconds - wholeSeconds) * FRAME_RATE;
    int targetFrames = std::min(static_cast<int>(framePosition), static_cast<int>(FRAME_RATE) - 1);
    int targetSubframes = juce::jlimit(0, 99, static_cast<int>((framePosition - targetFrames) * 100.0));

    BACKEND_LOG("LogicBackend: target beat " << targetBeat
        << ", now at beat " << currentPositionBeats
        << " / " << currentTimeSeconds << " s, bpm " << currentBpm
        << " -> " << juce::String(targetHours).paddedLeft('0', 2)
        << ":"    << juce::String(targetMinutes).paddedLeft('0', 2)
        << ":"    << juce::String(targetSeconds).paddedLeft('0', 2)
        << ":"    << juce::String(targetFrames).paddedLeft('0', 2)
        << "."    << juce::String(targetSubframes).paddedLeft('0', 2)
        << " @ " << FRAME_RATE << " fps");

    juce::MidiMessage::MidiMachineControlGoto locate {};
    locate.deviceId  = 0;
    locate.hours = static_cast<uint8_t>((static_cast<int>(FRAME_RATE_ENUM) << 5) | targetHours);
    locate.minutes = static_cast<uint8_t>(targetMinutes);
    locate.seconds = static_cast<uint8_t>(targetSeconds);
    locate.frames = static_cast<uint8_t>(targetFrames);
    locate.subframes = static_cast<uint8_t>(targetSubframes);
    return juce::MidiMessage::midiMachineControlGoto(locate);
}
