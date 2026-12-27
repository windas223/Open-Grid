# MELODYA preview
Open Spectral > MELODYA. Drop a clip up to 10 minutes (subject to available RAM). Mint indicates an isolated note, violet indicates overlapping note events. Gold indicates selection. Drag vertically by semitones, Shift-drag for cents. Center corrects the estimated midpoint tuning of the selected note or all notes when the background is selected. Reduce suppresses isolated partials. Reset returns to the source from the current editor session. Press Apply before playback, export or closing. Save a separate patch before editing.

Apply replaces the sampler audio and clears its warp markers. The patch stores rendered audio, not the editable score. Reopening analyses the rendered clip. MIDI export transcribes the applied audio again. Shared harmonics and residual noise remain in place. The overlap label is a heuristic, not source separation. Use moderate shifts. Check levels after rendering.

Run the portable test from the project root with g++ -std=c++17 -O2 -ISource/Core Tests/MelodyaTest.cpp -o melodya-test and run the resulting executable.

After file decoding, a background worker analyses the first 0.75 seconds with context and continues in two-second blocks. The editor polls for previews at 30 Hz. The progress bar shows analysed time. Scroll over the notes to zoom and click the waveform to navigate. Editing becomes available when the analysis finishes. Mono + Poly means that both isolated and overlapping note events have been found. This is a progressive file preview, not live microphone capture.
