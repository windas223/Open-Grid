// =============================================================================
//  Open Grid - Options > Analysis > Audio to MIDI: polyphonic note detection of an audio file, exported as .mid
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include <thread>
#include "../Core/SGPolyTranscribe.h"

namespace sgui
{
inline void runAudioToMidi (double defaultBpm)
{
    auto chooser = std::make_shared<juce::FileChooser> ("Audio file to transcribe (polyphonic notes)", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [chooser, defaultBpm] (const juce::FileChooser& fc)
    {
        const auto src = fc.getResult();
        if (! src.existsAsFile()) return;
        auto* w = new juce::AlertWindow ("Audio to MIDI", "Detect the notes in " + src.getFileName() + " (polyphonic).", juce::MessageBoxIconType::NoIcon);
        w->addComboBox ("sens", { "Clear notes only", "Balanced", "Everything plausible" }, "Sensitivity");
        w->getComboBoxComponent ("sens")->setSelectedItemIndex (1);
        w->addComboBox ("range", { "Full range (A0 - C8)", "Bass (E1 - C4)", "Melody / keys (C2 - C7)" }, "Note range");
        w->getComboBoxComponent ("range")->setSelectedItemIndex (0);
        w->addTextEditor ("bpm", juce::String (defaultBpm, 2), "Tempo written into the MIDI file (BPM)");
        w->addButton ("Detect", 1); w->addButton ("Cancel", 0);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([w, src] (int r)
        {
            std::unique_ptr<juce::AlertWindow> owned (w);
            if (r != 1) return;
            sg::transcribe::Settings st;
            const int sens = w->getComboBoxComponent ("sens")->getSelectedItemIndex();
            st.sensitivity = sens == 0 ? 0.2f : sens == 2 ? 0.85f : 0.5f;
            const int range = w->getComboBoxComponent ("range")->getSelectedItemIndex();
            if (range == 1) { st.lowNote = 28; st.highNote = 60; st.maxPolyphony = 3; }
            if (range == 2) { st.lowNote = 36; st.highNote = 96; }
            const double bpm = juce::jlimit (20.0, 400.0, w->getTextEditorContents ("bpm").getDoubleValue() > 0 ? w->getTextEditorContents ("bpm").getDoubleValue() : 120.0);
            // decode + analyse off the message thread
            std::thread ([src, st, bpm]
            {
                juce::AudioFormatManager fm; fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (src));
                juce::String msg; std::vector<sg::transcribe::Note> notes; float tuning = 0;
                if (rd == nullptr) msg = "Could not read " + src.getFileName();
                else
                {
                    const auto len = (int) juce::jmin<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 1200.0));   // 20 minutes max
                    juce::AudioBuffer<float> b ((int) rd->numChannels, len);
                    rd->read (&b, 0, len, 0, true, true);
                    std::vector<float> mono ((size_t) len, 0.0f);
                    for (int c = 0; c < b.getNumChannels(); ++c) { const float* p = b.getReadPointer (c); for (int i = 0; i < len; ++i) mono[(size_t) i] += p[i] / (float) b.getNumChannels(); }
                    auto res = sg::transcribe::transcribe (mono, rd->sampleRate, st);
                    notes = res.notes; tuning = res.tuningCents;
                    msg = juce::String ((int) notes.size()) + " notes detected (tuning " + juce::String (tuning, 1) + " cents from A440).";
                }
                juce::MessageManager::callAsync ([src, notes, msg, bpm]
                {
                    if (notes.empty()) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Audio to MIDI", msg.isNotEmpty() ? msg : "No notes found."); return; }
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
    });
}
} // namespace sgui
