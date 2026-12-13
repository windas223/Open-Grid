# Open Grid V29.3 / V29.4 — native CLAP host

Based on V29.2 AutoScan Partial (kept unchanged except as listed).

## Implemented
- **Native CLAP host** (`Source/Plugin/ClapHost.*`, `ClapAbi.h`). It needs no SDK download. CLAP plugins become `juce::AudioPluginInstance`s, so the existing VST3 host code works unchanged for them: the plugin list, patch save/load (plugin state through `clap.state`), the 4 mappable modulation inputs (CLAP params), MIDI (CLAP note events or MIDI, whichever the plugin's note port supports), audio ports (up to 64 channels), latency, tail and the plugin window.
  - The plugin GUI is embedded through `clap.gui` (win32 / cocoa / x11). If it can't be embedded, the generic parameter editor opens instead.
  - Host extensions provided: params (request_flush, rescan), gui (request_resize), log, thread-check, latency.
- **CLAP fault guard.** Every call into a CLAP library goes through `sg::faultguard`: loading, `clap_entry.init`, the factory, `create_plugin`, `init`, activate / deactivate, state save / load, parameter text, and GUI create / size / parent / show / destroy. A crash marks that plugin faulty; it is never called again and its memory is leaked on purpose. `process()` runs inside the node's existing fault guard, which silences the module.
- **Automatic CLAP scanner.** The CLAP format is registered in the plugin host and in the `--sg-scan` helper process. The existing automatic, crash-proof helper scan therefore also covers the CLAP folders:
  - Windows: `%COMMONPROGRAMFILES%\CLAP` and `%LOCALAPPDATA%\Programs\Common\CLAP`
  - macOS: `/Library/Audio/Plug-Ins/CLAP` and `~/Library/Audio/Plug-Ins/CLAP`
  - Linux: `~/.clap`, `/usr/lib/clap` and `/usr/local/lib/clap`
  - plus `CLAP_PATH` on all platforms

  Plugins that crash while being scanned are blacklisted, as with VST3. `.clap` files can also be dropped on the grid.
- The module is shown as "Plugin (VST3 / CLAP)". Its id stays `vst_plugin`, so existing patches load unchanged.

## Not verified
- Not compiled: there is no JUCE in this environment. The `AudioPluginFormat` overrides follow the JUCE 7/8 API; if JUCE 9 changed a signature, the compiler will name it.
- The ABI header was written from the CLAP 1.x specification. Struct sizes were checked (note 40, param_value 56, param_info 1320 bytes on 64-bit). For extra certainty, define `OG_USE_OFFICIAL_CLAP` and add the official `clap/` headers to the include path.
- Not run against real CLAP plugins.

## V29.4 additions
- **Transport.** The plugin module now gives every hosted plugin (CLAP and VST3) a play head: tempo, beat position, seconds, samples, playing, bar start and bar number, with a 4/4 time signature because the engine has no other. CLAP plugins receive it as `clap_event_transport` with the matching flags, plus loop and recording when the host play head reports them.
- **Note expressions.** For CLAP plugins that understand CLAP notes but not MIDI:
  - poly aftertouch → PRESSURE on that key; channel pressure → PRESSURE on the channel
  - pitch bend → TUNING (±2 semitones; ±48 on MPE member channels)
  - CC74 → BRIGHTNESS, CC7 → VOLUME, CC10 → PAN, CC11 → EXPRESSION

  Plugins with a MIDI dialect keep receiving the original MIDI.
- **Presets.** Presets are found through the plugin's preset discovery factory (`clap.preset-discovery-factory/2`, plus the draft id): built-in presets and preset files in the declared folders, filtered by file type and by plugin id, up to 4096. They load through `clap.preset-load/2`. The plugin window has a **Presets** menu, split into groups of 100; it also lists the programs of VST3 plugins. Every call is fault-guarded.
- **MIDI output.** Note and MIDI events the plugin sends are converted to MIDI. With the new **MIDI Out = To grid** parameter (added last, so old patches keep their parameter numbers) they go into the grid like a sequencer's output, marked so that no plugin ever receives its own MIDI back.
- **Instant latency and port changes.** `request_restart`, the host latency extension and the audio-port / note-port rescans now restart the plugin straight away. The audio thread stops processing at its next block; the message thread then deactivates the plugin, re-reads its ports and latency, and reactivates it. The plugin is silent for one block. If no audio is running, the restart happens after about 100 ms. The new latency is reported to the engine through the module's `latencySamples()`.

## Known limits
- Time signature: the engine has none, so 4/4 is sent.
- A port change that adds channels beyond the module's current buffer is clamped to the existing channels until the plugin is reloaded.
- Not compiled and not tested with real plugins (no JUCE here). The new ABI structs match CLAP 1.x sizes: transport 104 bytes, note expression 40 bytes.
