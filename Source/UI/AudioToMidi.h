// =============================================================================
//  Open Grid - Options > Analysis > Audio to MIDI: polyphonic note detection of an audio file, exported as .mid
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include <thread>
#include "../Core/SGPolyTranscribe.h"
#include "../Core/SGGranular.h"

namespace sgui
{
inline void openTranscription (juce::File src, double defaultBpm, std::shared_ptr<const sg::SampleData> sample = {}, std::function<void(juce::File)> completed = {})
{
        auto* w = new juce::AlertWindow ("Transcribe to MIDI", "Detect polyphonic notes in " + src.getFileName() + (sample ? " (full source, before warp)." : "."), juce::MessageBoxIconType::NoIcon);
        w->addComboBox ("sens", { "Clear notes only", "Balanced", "Everything plausible" }, "Sensitivity");
        w->getComboBoxComponent ("sens")->setSelectedItemIndex (1);
        w->addComboBox ("range", { "Full range (A0 - C8)", "Bass (E1 - C4)", "Melody / keys (C2 - C7)" }, "Note range");
        w->getComboBoxComponent ("range")->setSelectedItemIndex (0);
        w->addComboBox ("voices", { "1", "2", "4", "6", "8", "12", "16" }, "Maximum simultaneous notes");
        w->getComboBoxComponent ("voices")->setSelectedItemIndex (4);
        w->addComboBox ("duration", { "30 ms", "50 ms", "80 ms", "120 ms" }, "Minimum duration");
        w->getComboBoxComponent ("duration")->setSelectedItemIndex (1);
        w->addTextEditor ("bpm", juce::String (defaultBpm, 2), "Tempo written into the MIDI file (BPM)");
        w->addButton ("Detect", 1); w->addButton ("Cancel", 0);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([w, src, sample, completed] (int r)
        {
            std::unique_ptr<juce::AlertWindow> owned (w);
            if (r != 1) { if (completed) completed ({}); return; }
            sg::transcribe::Settings st;
            const int sens = w->getComboBoxComponent ("sens")->getSelectedItemIndex();
            st.sensitivity = sens == 0 ? 0.2f : sens == 2 ? 0.85f : 0.5f;
            const int range = w->getComboBoxComponent ("range")->getSelectedItemIndex();
            if (range == 1) { st.lowNote = 28; st.highNote = 60; }
            if (range == 2) { st.lowNote = 36; st.highNote = 96; }
            st.maxPolyphony = w->getComboBoxComponent ("voices")->getText().getIntValue();
            st.minNoteMs = w->getComboBoxComponent ("duration")->getText().getFloatValue();
            const double bpm = juce::jlimit (20.0, 400.0, w->getTextEditorContents ("bpm").getDoubleValue() > 0 ? w->getTextEditorContents ("bpm").getDoubleValue() : 120.0);
            // decode + analyse off the message thread
            std::thread ([src, st, bpm, sample, completed]
            {
                juce::AudioFormatManager fm; fm.registerBasicFormats();
                juce::String msg; std::vector<sg::transcribe::Note> notes;
                try
                {
                    std::unique_ptr<juce::AudioFormatReader> rd (sample ? nullptr : fm.createReaderFor (src));
                    const double rate=sample ? sample->sampleRate : rd ? rd->sampleRate : 0.;
                    const juce::int64 length=sample ? sample->length() : rd ? rd->lengthInSamples : 0;
                    if (!(rate>=8000 && rate<=384000) || length<1024) msg="Unreadable or very short sample.";
                    else if (length>rate*1200.) msg="Select a recording of up to 20 minutes.";
                    else
                    {
                        const int len=(int)length;
                        std::vector<float> mono((size_t)len);
                        juce::AudioBuffer<float> block(2,32768);
                        bool ok=true;
                        for(int start=0;start<len;start+=32768)
                        {
                            const int n=std::min(32768,len-start);
                            if(rd && !rd->read(&block,0,n,start,true,true)){ok=false;break;}
                            const float* l=sample?sample->ch[0].data()+start:block.getReadPointer(0);
                            const float* right=sample?(sample->ch[1].size()>=(size_t)len?sample->ch[1].data()+start:l):
                                (rd->numChannels>1?block.getReadPointer(1):l);
                            double sum=0,power=0;
                            for(int i=0;i<n;++i){sum+=double(l[i]+right[i])*(l[i]+right[i]); power+=double(l[i])*l[i]+double(right[i])*right[i];}
                            for(int i=0;i<n;++i)mono[start+i]=sum<.05*power?l[i]:.5f*(l[i]+right[i]);
                        }
                        if(!ok)msg="Audio decoding failed.";
                        else {
                            auto result=sg::transcribe::transcribe(mono,rate,st);
                            notes=std::move(result.notes);
                            msg=juce::String((int)notes.size())+" notes detected (tuning "+juce::String(result.tuningCents,1)+" cents).";
                        }
                    }
                }
                catch (...) { msg="Could not analyse this recording. Try a shorter sample."; }
                juce::MessageManager::callAsync ([src, notes, msg, bpm, completed]
                {
                    if (notes.empty()) { if (completed) completed ({}); juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Audio to MIDI", msg.isNotEmpty() ? msg : "No notes found."); return; }
                    if (completed)
                    {
                        const auto out = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile (juce::File::createLegalFileName (src.getFileNameWithoutExtension()) + "-OpenGrid", ".mid");
                        const auto bytes = sg::transcribe::toMidiFile (notes, bpm, 0, src.getFileNameWithoutExtension().toStdString());
                        if (out.replaceWithData (bytes.data(), bytes.size())) completed (out);
                        else { completed ({}); juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Audio to MIDI", "Could not create MIDI file."); }
                        return;
                    }
                    auto save = std::make_shared<juce::FileChooser> ("Save MIDI file - " + msg, src.withFileExtension ("mid"), "*.mid");
                    save->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [save, notes, bpm, src] (const juce::FileChooser& sc)
                    {
                        auto out = sc.getResult();
                        if (out == juce::File()) return;
                        if (! out.hasFileExtension ("mid")) out = out.withFileExtension ("mid");
                        const auto bytes = sg::transcribe::toMidiFile (notes, bpm, 0, src.getFileNameWithoutExtension().toStdString());
                        if (! out.replaceWithData (bytes.data(), bytes.size()))
                            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Audio to MIDI", "Could not write " + out.getFullPathName());
                    });
                });
            }).detach();
        }));
}
inline void runAudioToMidi (double defaultBpm)
{
    auto chooser = std::make_shared<juce::FileChooser> ("Audio file to transcribe (polyphonic notes)", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [chooser, defaultBpm] (const juce::FileChooser& fc)
    {
        const auto src = fc.getResult();
        if (! src.existsAsFile()) return;
        openTranscription (src, defaultBpm);
    });
}
} // namespace sgui
