//
// NoteTracker: keeps track of the notes a MIDI-generating plugin has sent
// and makes sure they are released again.
//
// Why the resend window: Logic drops MIDI FX output in the block in which the
// transport stops, so a single note-off sent at that moment never reaches the
// instrument. After a stop, the note-offs are therefore repeated for a short
// window and finished with All Notes Off (CC 123) on every channel that was used.
// Repeated note-offs are harmless, an instrument ignores a note-off for a note
// that is not sounding.
//
// Header-only, only depends on juce_audio_basics, so it can move into rausch as is.
//

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <set>
#include <utility>

class NoteTracker
{
public:
    enum class ResendResult { idle, resent, finished };

    void setResendWindowSeconds (double seconds) noexcept { resendWindowSeconds = seconds; }

    // Call for every message the plugin outputs.
    void track (const juce::MidiMessage& msg)
    {
        if (msg.isNoteOn())       active.insert ({ msg.getChannel(), msg.getNoteNumber() });
        else if (msg.isNoteOff()) active.erase  ({ msg.getChannel(), msg.getNoteNumber() });
    }

    // Releases everything that is sounding, once. Safe while playing (loop jumps, seeks),
    // because nothing is resent that could cut off a note started right after.
    int releaseAll (juce::MidiBuffer& out, int sampleOffset = 0)
    {
        const int n = static_cast<int> (active.size());
        for (const auto& [channel, note] : active)
            out.addEvent (juce::MidiMessage::noteOff (channel, note), sampleOffset);
        active.clear();
        return n;
    }

    // Releases everything and arms the resend window. Use on transport stop.
    int releaseAllAndArmResend (juce::MidiBuffer& out)
    {
        if (active.empty())
            return 0;

        pending.insert (active.begin(), active.end());
        samplesSinceArmed = 0;
        return releaseAll (out);
    }

    // Call once per block while the transport is stopped, in blocks where
    // releaseAllAndArmResend() did not just release something.
    ResendResult processResend (juce::MidiBuffer& out, int numSamples, double sampleRate)
    {
        if (pending.empty())
            return ResendResult::idle;

        for (const auto& [channel, note] : pending)
            out.addEvent (juce::MidiMessage::noteOff (channel, note), 0);

        samplesSinceArmed += numSamples;
        const auto windowSamples = static_cast<juce::int64> (resendWindowSeconds * sampleRate);
        if (samplesSinceArmed < windowSamples)
            return ResendResult::resent;

        std::set<int> channels;
        for (const auto& entry : pending)
            channels.insert (entry.first);
        for (const int channel : channels)
            out.addEvent (juce::MidiMessage::allNotesOff (channel), 0);

        pending.clear();
        return ResendResult::finished;
    }

    // Call when playback starts again, so no stale note-offs cut new notes.
    void cancelResend() noexcept { pending.clear(); }

    size_t numActive()  const noexcept { return active.size(); }
    size_t numPending() const noexcept { return pending.size(); }

private:
    std::set<std::pair<int, int>> active;   // pair<channel, note>
    std::set<std::pair<int, int>> pending;  // released on stop, still being resent
    juce::int64 samplesSinceArmed = 0;
    double resendWindowSeconds = 0.05;
};
