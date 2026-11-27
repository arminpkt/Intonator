#pragma once
#include <juce_core/juce_core.h>
#include "../CrashLog.h"

// All backend / playback debug output goes into the CrashLog file
// (~/Library/UnTETered/log.txt on macOS), so there is only one log to look at.
// indent = false: this is called from the audio thread too, and the ScopeLog
// indentation string is only meant to be touched from the message thread.
inline void backendLog (const juce::String& message)
{
    CrashLog::log (message, false);
}

// Same usage as DBG: BACKEND_LOG ("value: " << x);
#define BACKEND_LOG(textToWrite) \
    do { juce::String backendLogBuffer; backendLogBuffer << textToWrite; backendLog (backendLogBuffer); } while (false)
