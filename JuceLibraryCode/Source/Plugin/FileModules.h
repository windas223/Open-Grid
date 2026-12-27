// =============================================================================
//  Spectra Grid - v19 disk modules (JUCE audio formats)
//    File Player    streams a file from disk (read-ahead on a background thread, never blocks the audio thread):
//                   play / loop / start point / speed / host-synced playback, any sample rate
//    File Recorder  records its input to WAV on disk (lock-free FIFO, a background thread writes)
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "../Core/SGEngine.h"

namespace sgfile
{
void registerModules();
void service();                                      // message thread (processor timer): opens / closes recorder files
juce::String statusText (const sg::Node&);           // for the grid display
float progress (const sg::Node&);                    // 0..1 play position / -1
bool isFileModule (const sg::Node&);
// Inspector actions
void setPlayerFile (sg::Node&, const juce::File&);
void setRecorderFolder (sg::Node&, const juce::File&);
juce::File recorderFolder (const sg::Node&);
}
