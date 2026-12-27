// =============================================================================
//  Open Grid - native CLAP host (see ClapHost.h)
// =============================================================================
// v29.8: compiled through HostedPlugin.cpp (works with Visual Studio projects generated before this file existed).
// Compiled on its own it is empty, so a regenerated project that also compiles it cannot define anything twice.
#ifdef OG_CLAPHOST_FROM_HOSTEDPLUGIN
#include "ClapHost.h"
#include "ClapAbi.h"
#include "../Core/SGFaultGuard.h"
#include <map>
#include <cstring>
#include <mutex>

namespace sghost
{
namespace
{
std::atomic<uint64_t> gFaults { 0 };

// every call into plugin code goes through here: a crash marks the plugin faulty instead of taking the host down
template <class F> bool guarded (std::atomic<int>& fault, F&& f)
{
    if (fault.load (std::memory_order_relaxed) != 0) return false;
    auto fn = std::forward<F> (f);
    if (const int r = sg::faultguard::run (fn, nullptr, 0)) { fault.store (r); ++gFaults; return false; }
    return true;
}

//------------------------------------------------------------------------------ loaded libraries (never unloaded)
struct ClapLib
{
    std::unique_ptr<juce::DynamicLibrary> dl;
    const clap_plugin_entry_t* entry = nullptr;
    const clap_plugin_factory_t* factory = nullptr;
    std::atomic<int> fault { 0 };
};
std::mutex gLibLock;
std::map<juce::String, std::unique_ptr<ClapLib>>& libs() { static std::map<juce::String, std::unique_ptr<ClapLib>> m; return m; }

juce::File binaryOf (const juce::File& clap)
{
   #if JUCE_MAC
    if (clap.isDirectory())
    {
        const auto macos = clap.getChildFile ("Contents").getChildFile ("MacOS");
        const auto name = macos.getChildFile (clap.getFileNameWithoutExtension());
        if (name.existsAsFile()) return name;
        for (const auto& e : juce::RangedDirectoryIterator (macos, false, "*", juce::File::findFiles)) return e.getFile();
    }
   #endif
    return clap;
}

ClapLib* loadLib (const juce::String& path, juce::String& err)
{
    const std::lock_guard<std::mutex> g (gLibLock);
    auto& m = libs();
    if (auto it = m.find (path); it != m.end()) { if (it->second->factory == nullptr) err = "not a usable CLAP file"; return it->second->factory ? it->second.get() : nullptr; }
    auto lib = std::make_unique<ClapLib>();
    auto* L = lib.get();
    m[path] = std::move (lib);
    const auto bin = binaryOf (juce::File (path));
    L->dl = std::make_unique<juce::DynamicLibrary>();
    bool opened = false;
    guarded (L->fault, [&] { opened = L->dl->open (bin.getFullPathName()); });
    if (! opened) { err = "could not load " + bin.getFileName(); return nullptr; }
    L->entry = (const clap_plugin_entry_t*) L->dl->getFunction ("clap_entry");
    if (L->entry == nullptr || ! clap_version_is_compatible (L->entry->clap_version)) { err = "no compatible clap_entry"; L->entry = nullptr; return nullptr; }
    bool ok = false;
    const auto p8 = path.toStdString();
    if (! guarded (L->fault, [&] { ok = L->entry->init (p8.c_str()); })) { err = "the plugin crashed while starting"; return nullptr; }
    if (! ok) { err = "clap_entry.init failed"; return nullptr; }
    guarded (L->fault, [&] { L->factory = (const clap_plugin_factory_t*) L->entry->get_factory (CLAP_PLUGIN_FACTORY_ID); });
    if (L->factory == nullptr) err = "no plugin factory";
    return L->factory ? L : nullptr;
}

int idHash (const char* id) { return juce::String (juce::CharPointer_UTF8 (id)).hashCode(); }

bool hasFeature (const clap_plugin_descriptor_t* d, const char* f)
{
    if (d->features) for (auto p = d->features; *p; ++p) if (std::strcmp (*p, f) == 0) return true;
    return false;
}

//------------------------------------------------------------------------------ event lists
struct EventList
{
    std::vector<uint8_t> mem;                 // packed events (preallocated)
    std::vector<uint32_t> offs;
    clap_input_events_t in { this, &sizeFn, &getFn };
    EventList() { mem.reserve (64 * 1024); offs.reserve (2048); }
    void clear() { mem.clear(); offs.clear(); }
    template <class E> void push (const E& e)
    {
        if (offs.size() >= offs.capacity() || mem.size() + sizeof (E) > mem.capacity()) return;   // never allocates
        offs.push_back ((uint32_t) mem.size());
        const auto* p = (const uint8_t*) &e;
        mem.insert (mem.end(), p, p + sizeof (E));
        while (mem.size() % 8) mem.push_back (0);
    }
    static uint32_t CLAP_ABI sizeFn (const clap_input_events_t* l) { return (uint32_t) static_cast<EventList*> (l->ctx)->offs.size(); }
    static const clap_event_header_t* CLAP_ABI getFn (const clap_input_events_t* l, uint32_t i)
    {
        auto* s = static_cast<EventList*> (l->ctx);
        return i < s->offs.size() ? (const clap_event_header_t*) (s->mem.data() + s->offs[i]) : nullptr;
    }
};

class ClapInstance;

//------------------------------------------------------------------------------ parameters
class ClapParam final : public juce::AudioPluginInstance::HostedParameter
{
public:
    ClapParam (ClapInstance& o, const clap_param_info_t& i, double v) : owner (o), info (i), value (v) {}
    float getValue() const override { return toNorm (value.load()); }
    void setValue (float n) override { value.store (fromNorm (n)); dirty.store (true); markDirty(); }
    float getDefaultValue() const override { return toNorm (info.default_value); }
    juce::String getName (int max) const override { return juce::String (juce::CharPointer_UTF8 (info.name)).substring (0, max); }
    juce::String getLabel() const override { return {}; }
    juce::String getText (float n, int max) const override;
    float getValueForText (const juce::String& t) const override;
    juce::String getParameterID() const override { return juce::String ((juce::int64) info.id); }
    bool isDiscrete() const override { return (info.flags & CLAP_PARAM_IS_STEPPED) != 0; }
    int getNumSteps() const override
    {
        return isDiscrete() ? juce::jlimit (2, 0x7fffffff, (int) std::lround (info.max_value - info.min_value) + 1) : AudioProcessorParameter::getNumSteps();
    }
    bool isAutomatable() const override { return (info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0; }
    float toNorm (double v) const { const double r = info.max_value - info.min_value; return r > 0 ? (float) juce::jlimit (0.0, 1.0, (v - info.min_value) / r) : 0.0f; }
    double fromNorm (float n) const { double v = info.min_value + (double) n * (info.max_value - info.min_value); return isDiscrete() ? std::round (v) : v; }
    void markDirty();
    ClapInstance& owner;
    clap_param_info_t info;
    std::atomic<double> value;
    std::atomic<bool> dirty { false };
};

//------------------------------------------------------------------------------ the instance
class ClapInstance final : public juce::AudioPluginInstance
{
public:
    // the stereo start layout is built here: BusesProperties is protected in juce::AudioProcessor (MSVC C2248 outside)
    static BusesProperties startBuses (bool instrument)
    {
        return BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), ! instrument).withOutput ("Output", juce::AudioChannelSet::stereo(), true);
    }
    ClapInstance (ClapLib& lib, const clap_plugin_descriptor_t* d, const juce::PluginDescription& pd)
        : AudioPluginInstance (startBuses (pd.isInstrument)), lib (lib), desc (pd), descriptor (d)
    {
        host.clap_version = CLAP_VERSION_INIT;
        host.host_data = this;
        host.name = "Open Grid"; host.vendor = "Open Grid"; host.url = ""; host.version = "1.0";
        host.get_extension = &hostGetExtension;
        host.request_restart = [] (const clap_host_t* h) { self (h)->requestRestart(); };
        host.request_process = [] (const clap_host_t*) {};
        host.request_callback = [] (const clap_host_t* h) { self (h)->requestCallbackAsync (false); };
    }
    ~ClapInstance() override
    {
        alive->store (false);
        if (plugin != nullptr && fault.load() == 0)
        {
            if (processing) guarded (fault, [&] { plugin->stop_processing (plugin); });
            if (activated) guarded (fault, [&] { plugin->deactivate (plugin); });
            guarded (fault, [&] { plugin->destroy (plugin); });
        }
        // after a crash the plugin is leaked on purpose: its memory can not be trusted any more
    }
    const clap_host_t* hostPtr() const noexcept { return &host; }

    bool initialise (const clap_plugin_t* p, juce::String& err)
    {
        plugin = p;
        bool ok = false;
        if (! guarded (fault, [&] { ok = plugin->init (plugin); }) || ! ok) { err = fault ? "the plugin crashed in init" : "init failed"; return false; }
        guarded (fault, [&]
        {
            params = (const clap_plugin_params_t*) plugin->get_extension (plugin, CLAP_EXT_PARAMS);
            state = (const clap_plugin_state_t*) plugin->get_extension (plugin, CLAP_EXT_STATE);
            latency = (const clap_plugin_latency_t*) plugin->get_extension (plugin, CLAP_EXT_LATENCY);
            tail = (const clap_plugin_tail_t*) plugin->get_extension (plugin, CLAP_EXT_TAIL);
            gui = (const clap_plugin_gui_t*) plugin->get_extension (plugin, CLAP_EXT_GUI);
            ports = (const clap_plugin_audio_ports_t*) plugin->get_extension (plugin, CLAP_EXT_AUDIO_PORTS);
            notes = (const clap_plugin_note_ports_t*) plugin->get_extension (plugin, CLAP_EXT_NOTE_PORTS);
        });
        if (fault) { err = "the plugin crashed while starting"; return false; }
        readPorts();
        if (params)
        {
            uint32_t n = 0;
            guarded (fault, [&] { n = params->count (plugin); });
            for (uint32_t i = 0; i < n && i < 16384; ++i)
            {
                clap_param_info_t info {};
                bool ok2 = false;
                guarded (fault, [&] { ok2 = params->get_info (plugin, i, &info); });
                if (! ok2 || (info.flags & CLAP_PARAM_IS_HIDDEN)) continue;
                info.name[CLAP_NAME_SIZE - 1] = 0;
                double v = info.default_value;
                guarded (fault, [&] { params->get_value (plugin, info.id, &v); });
                auto prm = std::make_unique<ClapParam> (*this, info, v);
                byId[info.id] = prm.get();
                all.push_back (prm.get());
                addHostedParameter (std::move (prm));
            }
        }
        return fault.load() == 0;
    }

    struct PortSet { std::vector<uint32_t> channels; uint32_t total = 0; };
    PortSet inPorts, outPorts;
    bool midiIn = false, clapNotes = false, midiDialect = false, midiOut = false;
    void readPorts()
    {
        inPorts = {}; outPorts = {};
        if (ports)
            for (int dir = 0; dir < 2; ++dir)
            {
                auto& ps = dir == 0 ? inPorts : outPorts;
                uint32_t n = 0;
                guarded (fault, [&] { n = ports->count (plugin, dir == 0); });
                for (uint32_t i = 0; i < n && i < 32; ++i)
                {
                    clap_audio_port_info_t pi {};
                    bool ok = false;
                    guarded (fault, [&] { ok = ports->get (plugin, i, dir == 0, &pi); });
                    uint32_t ch = ok ? juce::jlimit (0u, 32u, pi.channel_count) : 0u;
                    ch = juce::jmin (ch, 64u - juce::jmin (64u, ps.total));                    // at most 64 channels per direction
                    ps.channels.push_back (ch); ps.total += ch;
                }
            }
        else { outPorts.channels = { 2 }; outPorts.total = 2; }
        midiOut = false;
        if (notes)
        {
            uint32_t no = 0;
            guarded (fault, [&] { no = notes->count (plugin, false); });
            midiOut = no > 0;
            uint32_t n = 0;
            guarded (fault, [&] { n = notes->count (plugin, true); });
            for (uint32_t i = 0; i < n && i < 16; ++i)
            {
                clap_note_port_info_t ni {};
                bool ok = false;
                guarded (fault, [&] { ok = notes->get (plugin, i, true, &ni); });
                if (! ok) continue;
                midiIn = true;
                clapNotes = clapNotes || (ni.supported_dialects & CLAP_NOTE_DIALECT_CLAP);
                midiDialect = midiDialect || (ni.supported_dialects & CLAP_NOTE_DIALECT_MIDI);
            }
        }
    }

    // ---- AudioProcessor ----
    const juce::String getName() const override { return desc.name; }
    void fillInPluginDescription (juce::PluginDescription& d) const override { d = desc; }
    void prepareToPlay (double sr, int block) override
    {
        if (plugin == nullptr || fault) return;
        stopAndDeactivate();
        maxFrames = (uint32_t) juce::jmax (32, block);
        inScratch.setSize ((int) juce::jmax (1u, inPorts.total), (int) maxFrames);
        bool ok = false;
        guarded (fault, [&] { ok = plugin->activate (plugin, sr, 1, maxFrames); });
        activated = ok && fault == 0;
        if (latency && activated) { uint32_t l = 0; guarded (fault, [&] { l = latency->get (plugin); }); setLatencySamples ((int) l); }
        for (auto* p : all) p->dirty.store (true);      // send every value once (the plugin may have reset)
        anyDirty.store (true);
    }
    void releaseResources() override { stopAndDeactivate(); }
    void stopAndDeactivate()
    {
        if (processing) { guarded (fault, [&] { plugin->stop_processing (plugin); }); processing = false; }
        if (activated) { guarded (fault, [&] { plugin->deactivate (plugin); }); activated = false; }
    }

    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi) override
    {
        const int n = buf.getNumSamples();
        processCalls.fetch_add (1, std::memory_order_relaxed);
        if (restartState.load (std::memory_order_acquire) != 0)
        {   // restart requested: stop here (audio thread) and let the message thread reactivate
            if (processing) { guarded (fault, [&] { plugin->stop_processing (plugin); }); processing = false; }
            int one = 1; restartState.compare_exchange_strong (one, 2);
            buf.clear(); midi.clear(); return;
        }
        if (plugin == nullptr || ! activated || fault.load() != 0) { buf.clear(); return; }
        if (! processing)
        {
            bool ok = false;
            guarded (fault, [&] { ok = plugin->start_processing (plugin); });
            processing = ok;
            if (! ok) { buf.clear(); return; }
        }
        // events: parameter changes first (time 0), then MIDI in time order
        events.clear();
        if (anyDirty.exchange (false))
            for (auto* p : all)
                if (p->dirty.exchange (false))
                {
                    clap_event_param_value_t e {};
                    e.header = { (uint32_t) sizeof (e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
                    e.param_id = p->info.id; e.cookie = p->info.cookie; e.note_id = -1; e.port_index = -1; e.channel = -1; e.key = -1;
                    e.value = p->value.load();
                    events.push (e);
                }
        // CLAP-only plugins (no MIDI dialect) get MIDI expression as CLAP note expressions
        auto expr = [&] (uint32_t t, int id, int ch, int key, double v)
        {
            clap_event_note_expression_t e {};
            e.header = { (uint32_t) sizeof (e), t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0 };
            e.expression_id = id; e.note_id = -1; e.port_index = 0; e.channel = (int16_t) ch; e.key = (int16_t) key; e.value = v;
            events.push (e);
        };
        if (midiIn)
            for (const auto m : midi)
            {
                const auto msg = m.getMessage();
                const uint32_t t = (uint32_t) juce::jlimit (0, n - 1, m.samplePosition);
                if (clapNotes && ! midiDialect && ! msg.isNoteOn() && ! msg.isNoteOff())
                {
                    const int ch = msg.getChannel() - 1;
                    if (msg.isAftertouch()) expr (t, CLAP_NOTE_EXPRESSION_PRESSURE, ch, msg.getNoteNumber(), msg.getAfterTouchValue() / 127.0);
                    else if (msg.isChannelPressure()) expr (t, CLAP_NOTE_EXPRESSION_PRESSURE, ch, -1, msg.getChannelPressureValue() / 127.0);
                    else if (msg.isPitchWheel())
                    {   // MPE member channels use +-48 semitones, the master / ordinary channel +-2
                        const double range = (mpeBendMember && ch != 0) ? 48.0 : 2.0;
                        expr (t, CLAP_NOTE_EXPRESSION_TUNING, ch, -1, (msg.getPitchWheelValue() - 8192) / 8192.0 * range);
                    }
                    else if (msg.isController() && msg.getControllerNumber() == 74) expr (t, CLAP_NOTE_EXPRESSION_BRIGHTNESS, ch, -1, msg.getControllerValue() / 127.0);
                    else if (msg.isController() && msg.getControllerNumber() == 7) expr (t, CLAP_NOTE_EXPRESSION_VOLUME, ch, -1, msg.getControllerValue() / 100.0);
                    else if (msg.isController() && msg.getControllerNumber() == 10) expr (t, CLAP_NOTE_EXPRESSION_PAN, ch, -1, msg.getControllerValue() / 127.0);
                    else if (msg.isController() && msg.getControllerNumber() == 11) expr (t, CLAP_NOTE_EXPRESSION_EXPRESSION, ch, -1, msg.getControllerValue() / 127.0);
                    continue;
                }
                if (clapNotes && (msg.isNoteOn() || msg.isNoteOff()))
                {
                    clap_event_note_t e {};
                    e.header = { (uint32_t) sizeof (e), t, CLAP_CORE_EVENT_SPACE_ID, (uint16_t) (msg.isNoteOn() ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0 };
                    e.note_id = -1; e.port_index = 0; e.channel = (int16_t) (msg.getChannel() - 1); e.key = (int16_t) msg.getNoteNumber();
                    e.velocity = msg.getFloatVelocity();
                    events.push (e);
                }
                else if (midiDialect && msg.getRawDataSize() <= 3)
                {
                    clap_event_midi_t e {};
                    e.header = { (uint32_t) sizeof (e), t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
                    e.port_index = 0;
                    for (int k = 0; k < msg.getRawDataSize(); ++k) e.data[k] = msg.getRawData()[k];
                    events.push (e);
                }
            }
        // audio: inputs from a scratch copy (CLAP plugins need not support in-place), outputs straight into the buffer
        const int chans = buf.getNumChannels();
        for (uint32_t c = 0; c < inPorts.total && (int) c < chans && (int) c < inScratch.getNumChannels(); ++c)
            inScratch.copyFrom ((int) c, 0, buf, (int) c, 0, juce::jmin (n, inScratch.getNumSamples()));
        float* inPtr[64] {}; float* outPtr[64] {};
        clap_audio_buffer_t ins[32] {}, outs[32] {};
        uint32_t ci = 0;
        for (size_t p = 0; p < inPorts.channels.size(); ++p)
        {
            ins[p].data32 = inPtr + ci; ins[p].channel_count = inPorts.channels[p];
            for (uint32_t k = 0; k < inPorts.channels[p]; ++k, ++ci) inPtr[ci] = inScratch.getWritePointer ((int) juce::jmin (ci, (uint32_t) inScratch.getNumChannels() - 1));
        }
        uint32_t co = 0;
        for (size_t p = 0; p < outPorts.channels.size(); ++p)
        {
            outs[p].data32 = outPtr + co; outs[p].channel_count = outPorts.channels[p];
            for (uint32_t k = 0; k < outPorts.channels[p]; ++k, ++co) outPtr[co] = buf.getWritePointer ((int) juce::jmin (co, (uint32_t) chans - 1));
        }
        // transport from the host play head (tempo, position, time signature, loop, playing / recording)
        clap_event_transport_t tr {};
        bool haveTransport = false;
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
            {
                haveTransport = true;
                tr.header = { (uint32_t) sizeof (tr), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
                if (auto bpm = pos->getBpm()) { tr.flags |= CLAP_TRANSPORT_HAS_TEMPO; tr.tempo = *bpm; }
                if (auto q = pos->getPpqPosition()) { tr.flags |= CLAP_TRANSPORT_HAS_BEATS_TIMELINE; tr.song_pos_beats = (clap_beattime) std::llround (*q * (double) CLAP_BEATTIME_FACTOR); }
                if (auto sec = pos->getTimeInSeconds()) { tr.flags |= CLAP_TRANSPORT_HAS_SECONDS_TIMELINE; tr.song_pos_seconds = (clap_sectime) std::llround (*sec * (double) CLAP_SECTIME_FACTOR); }
                if (auto ts = pos->getTimeSignature()) { tr.flags |= CLAP_TRANSPORT_HAS_TIME_SIGNATURE; tr.tsig_num = (uint16_t) ts->numerator; tr.tsig_denom = (uint16_t) ts->denominator; }
                if (auto bs = pos->getPpqPositionOfLastBarStart()) tr.bar_start = (clap_beattime) std::llround (*bs * (double) CLAP_BEATTIME_FACTOR);
                if (auto bc = pos->getBarCount()) tr.bar_number = (int32_t) *bc;
                if (auto lp = pos->getLoopPoints()) { tr.loop_start_beats = (clap_beattime) std::llround (lp->ppqStart * (double) CLAP_BEATTIME_FACTOR); tr.loop_end_beats = (clap_beattime) std::llround (lp->ppqEnd * (double) CLAP_BEATTIME_FACTOR); }
                if (pos->getIsPlaying()) tr.flags |= CLAP_TRANSPORT_IS_PLAYING;
                if (pos->getIsRecording()) tr.flags |= CLAP_TRANSPORT_IS_RECORDING;
                if (pos->getIsLooping()) tr.flags |= CLAP_TRANSPORT_IS_LOOP_ACTIVE;
            }
        outMidiCount = 0;
        clap_output_events_t out { this, &tryPush };
        clap_process_t pr {};
        pr.steady_time = steady; pr.frames_count = (uint32_t) n; pr.transport = haveTransport ? &tr : nullptr;
        pr.audio_inputs = ins; pr.audio_outputs = outs;
        pr.audio_inputs_count = (uint32_t) inPorts.channels.size(); pr.audio_outputs_count = (uint32_t) outPorts.channels.size();
        pr.in_events = &events.in; pr.out_events = &out;
        clap_process_status st = CLAP_PROCESS_ERROR;
        // processBlock already runs under the node's fault guard; a crash there is caught by the caller as well
        st = plugin->process (plugin, &pr);
        steady += n;
        if (st == CLAP_PROCESS_ERROR) buf.clear();
        for (int c = (int) outPorts.total; c < chans; ++c) buf.clear (c, 0, n);
        // MIDI the plugin produced (note ports out) replaces the input events, as JUCE plugins do
        midi.clear();
        for (int k = 0; k < outMidiCount; ++k) midi.addEvent (outMidi[k].data, outMidi[k].size, juce::jlimit (0, n - 1, (int) outMidi[k].time));
    }
    struct OutMidi { uint32_t time; uint8_t data[3]; int size; };
    OutMidi outMidi[512];
    int outMidiCount = 0;
    void addOut (uint32_t t, uint8_t a, uint8_t b, uint8_t c, int size) { if (outMidiCount < 512) outMidi[outMidiCount++] = { t, { a, b, c }, size }; }
    static bool CLAP_ABI tryPush (const clap_output_events_t* l, const clap_event_header_t* e)
    {
        auto* s = static_cast<ClapInstance*> (l->ctx);
        if (e && e->space_id == CLAP_CORE_EVENT_SPACE_ID)
        {
            if ((e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF) && e->size >= sizeof (clap_event_note_t))
            {
                const auto* ne = (const clap_event_note_t*) e;
                const uint8_t ch = (uint8_t) juce::jlimit (0, 15, (int) ne->channel), key = (uint8_t) juce::jlimit (0, 127, (int) ne->key);
                const uint8_t vel = (uint8_t) juce::jlimit (e->type == CLAP_EVENT_NOTE_ON ? 1 : 0, 127, (int) std::lround (ne->velocity * 127.0));
                if (ne->key >= 0) s->addOut (e->time, (uint8_t) ((e->type == CLAP_EVENT_NOTE_ON ? 0x90 : 0x80) | ch), key, vel, 3);
            }
            else if (e->type == CLAP_EVENT_MIDI && e->size >= sizeof (clap_event_midi_t))
            {
                const auto* me = (const clap_event_midi_t*) e;
                const int st = me->data[0] & 0xf0;
                s->addOut (e->time, me->data[0], me->data[1], me->data[2], (st == 0xC0 || st == 0xD0) ? 2 : 3);
            }
        }
        if (e && e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE && e->size >= sizeof (clap_event_param_value_t))
        {
            const auto* pv = (const clap_event_param_value_t*) e;
            if (auto it = s->byId.find (pv->param_id); it != s->byId.end()) it->second->value.store (pv->value);
        }
        return true;
    }

    double getTailLengthSeconds() const override
    {
        if (! tail || ! activated) return 0.0;
        uint32_t t = 0;
        guarded (const_cast<std::atomic<int>&> (fault), [&] { t = tail->get (plugin); });
        return t >= 0x7fffffffu ? 10.0 : (double) t / juce::jmax (1.0, getSampleRate());
    }
    bool acceptsMidi() const override { return midiIn; }
    bool producesMidi() const override { return midiOut; }
    bool hasEditor() const override { return gui != nullptr && fault == 0; }
    juce::AudioProcessorEditor* createEditor() override;
    // presets found through the plugin's preset discovery factory, loaded with clap.preset-load (message thread)
    struct Preset { juce::String name, location, loadKey; uint32_t kind = 0; };
    std::vector<Preset> presets;
    bool presetsScanned = false;
    int currentPreset = 0;
    void scanPresets();
    int getNumPrograms() override { if (! presetsScanned && juce::MessageManager::existsAndIsCurrentThread()) scanPresets(); return juce::jmax (1, (int) presets.size()); }
    int getCurrentProgram() override { return currentPreset; }
    void setCurrentProgram (int i) override;
    const juce::String getProgramName (int i) override { return juce::isPositiveAndBelow (i, (int) presets.size()) ? presets[(size_t) i].name : juce::String(); }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& mb) override
    {
        if (! state || fault) return;
        juce::MemoryOutputStream os (mb, false);
        clap_ostream_t s { &os, [] (const clap_ostream_t* st, const void* b, uint64_t size) -> int64_t
                           { return static_cast<juce::MemoryOutputStream*> (st->ctx)->write (b, (size_t) size) ? (int64_t) size : -1; } };
        guarded (fault, [&] { state->save (plugin, &s); });
    }
    void setStateInformation (const void* data, int size) override
    {
        if (! state || fault || data == nullptr || size <= 0) return;
        juce::MemoryInputStream is (data, (size_t) size, false);
        clap_istream_t s { &is, [] (const clap_istream_t* st, void* b, uint64_t n) -> int64_t
                           { return (int64_t) static_cast<juce::MemoryInputStream*> (st->ctx)->read (b, (int) juce::jmin<uint64_t> (n, 1u << 30)); } };
        guarded (fault, [&] { state->load (plugin, &s); });
        if (params) for (auto* p : all) { double v = p->value.load(); guarded (fault, [&] { params->get_value (plugin, p->info.id, &v); }); p->value.store (v); }
    }

    // ---- host side ----
    static ClapInstance* self (const clap_host_t* h) { return static_cast<ClapInstance*> (h->host_data); }
    void requestCallbackAsync (bool restart)
    {
        auto a = alive;
        juce::MessageManager::callAsync ([this, a, restart]
        {
            if (! a->load() || fault) return;
            if (restart) return;
            guarded (fault, [&] { plugin->on_main_thread (plugin); });
        });
    }
    // ---- restart (latency / port changes): the audio thread stops processing at its next block, then the message
    // thread deactivates, re-reads ports and latency and reactivates; meanwhile the plugin outputs silence.
    // 0 running, 1 requested, 2 audio side stopped, 3 reactivating
    std::atomic<int> restartState { 0 };
    std::atomic<uint32_t> processCalls { 0 };
    void requestRestart()
    {
        int z = 0;
        if (! restartState.compare_exchange_strong (z, 1)) return;
        pollRestart (0, processCalls.load());
    }
    void pollRestart (int tries, uint32_t callsAtStart)
    {
        auto a = alive;
        juce::Timer::callAfterDelay (5, [this, a, tries, callsAtStart]
        {
            if (! a->load()) return;
            // the audio side acknowledged, or no audio is running at all (nothing called process for ~100 ms)
            const bool idle = processCalls.load() == callsAtStart && tries >= 20;
            if (restartState.load() == 1 && ! idle) { pollRestart (tries + 1, callsAtStart); return; }
            restartState.store (3);
            if (processing && idle) { guarded (fault, [&] { plugin->stop_processing (plugin); }); processing = false; }
            const double sr = getSampleRate() > 0 ? getSampleRate() : 48000.0;
            if (activated) { guarded (fault, [&] { plugin->deactivate (plugin); }); activated = false; }
            readPorts();
            inScratch.setSize ((int) juce::jmax (1u, inPorts.total), (int) maxFrames);
            bool ok = false;
            guarded (fault, [&] { ok = plugin->activate (plugin, sr, 1, maxFrames); });
            activated = ok && fault == 0;
            if (latency && activated) { uint32_t l = 0; guarded (fault, [&] { l = latency->get (plugin); }); setLatencySamples ((int) l); }
            for (auto* p : all) p->dirty.store (true);
            anyDirty.store (true);
            restartState.store (0);
        });
    }
    static const void* CLAP_ABI hostGetExtension (const clap_host_t*, const char* id);
    static const clap_host_params_t hostParams;
    static const clap_host_log_t hostLog;
    static const clap_host_thread_check_t hostThreads;
    static const clap_host_gui_t hostGui;
    static const clap_host_latency_t hostLatency;
    static const clap_host_audio_ports_t hostAudioPorts;
    static const clap_host_note_ports_t hostNotePorts;

    std::function<void (int, int)> onGuiResize;        // set by the editor
    ClapLib& lib;
    juce::PluginDescription desc;
    const clap_plugin_descriptor_t* descriptor;
    const clap_plugin_t* plugin = nullptr;
    clap_host_t host {};
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const clap_plugin_latency_t* latency = nullptr;
    const clap_plugin_tail_t* tail = nullptr;
    const clap_plugin_gui_t* gui = nullptr;
    const clap_plugin_audio_ports_t* ports = nullptr;
    const clap_plugin_note_ports_t* notes = nullptr;
    std::map<clap_id, ClapParam*> byId;
    std::vector<ClapParam*> all;
    std::atomic<bool> anyDirty { false };
    bool mpeBendMember = true;
    std::atomic<int> fault { 0 };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    bool activated = false, processing = false;
    uint32_t maxFrames = 512;
    int64_t steady = 0;
    juce::AudioBuffer<float> inScratch;
    EventList events;
};

void ClapParam::markDirty() { owner.anyDirty.store (true); }

namespace
{
    struct PresetIndexer
    {
        ClapInstance* inst;
        std::vector<std::pair<uint32_t, juce::String>> locations;     // kind, location
        juce::StringArray extensions;
        juce::String currentName, currentKey; bool currentForUs = true, open = false, seenId = false;
        std::vector<ClapInstance::Preset>* out; uint32_t kind = 0; juce::String location;
        void flush() { if (open && currentForUs && out->size() < 4096) out->push_back ({ currentName, location, currentKey, kind }); open = false; }
    };
}

void ClapInstance::scanPresets()
{
    presetsScanned = true;
    presets.clear();
    if (fault || plugin == nullptr) return;
    const clap_preset_discovery_factory_t* f = nullptr;
    guarded (lib.fault, [&] { f = (const clap_preset_discovery_factory_t*) lib.entry->get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID);
                               if (! f) f = (const clap_preset_discovery_factory_t*) lib.entry->get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT); });
    if (f == nullptr) return;
    PresetIndexer ix; ix.inst = this; ix.out = &presets;
    clap_preset_discovery_indexer_t indexer {};
    indexer.clap_version = CLAP_VERSION_INIT;
    indexer.name = "Open Grid"; indexer.vendor = "Open Grid"; indexer.url = ""; indexer.version = "1.0";
    indexer.indexer_data = &ix;
    indexer.declare_filetype = [] (const clap_preset_discovery_indexer_t* i, const clap_preset_discovery_filetype_t* t)
    { auto* x = (PresetIndexer*) i->indexer_data; if (t && t->file_extension && *t->file_extension) x->extensions.add (juce::String (juce::CharPointer_UTF8 (t->file_extension))); return true; };
    indexer.declare_location = [] (const clap_preset_discovery_indexer_t* i, const clap_preset_discovery_location_t* l)
    { auto* x = (PresetIndexer*) i->indexer_data; if (l) x->locations.push_back ({ l->kind, l->location ? juce::String (juce::CharPointer_UTF8 (l->location)) : juce::String() }); return true; };
    indexer.declare_soundpack = [] (const clap_preset_discovery_indexer_t*, const clap_preset_discovery_soundpack_t*) { return true; };
    indexer.get_extension = [] (const clap_preset_discovery_indexer_t*, const char*) -> const void* { return nullptr; };
    clap_preset_discovery_metadata_receiver_t rc {};
    rc.receiver_data = &ix;
    rc.on_error = [] (const clap_preset_discovery_metadata_receiver_t*, int32_t, const char*) {};
    rc.begin_preset = [] (const clap_preset_discovery_metadata_receiver_t* r, const char* name, const char* key)
    {
        auto* x = (PresetIndexer*) r->receiver_data; x->flush();
        x->currentName = name ? juce::String (juce::CharPointer_UTF8 (name)) : juce::File (x->location).getFileNameWithoutExtension();
        x->currentKey = key ? juce::String (juce::CharPointer_UTF8 (key)) : juce::String();
        x->currentForUs = true; x->seenId = false; x->open = true; return true;
    };
    rc.add_plugin_id = [] (const clap_preset_discovery_metadata_receiver_t* r, const clap_universal_plugin_id_t* id)
    {   // a preset names the plugins it is for: keep it only if one of them is this plugin
        auto* x = (PresetIndexer*) r->receiver_data;
        if (id && id->abi && id->id && std::strcmp (id->abi, "clap") == 0)
        {
            const bool us = x->inst->descriptor && x->inst->descriptor->id && std::strcmp (id->id, x->inst->descriptor->id) == 0;
            x->currentForUs = x->seenId ? (x->currentForUs || us) : us;
            x->seenId = true;
        }
    };
    rc.set_soundpack_id = [] (const clap_preset_discovery_metadata_receiver_t*, const char*) {};
    rc.set_flags = [] (const clap_preset_discovery_metadata_receiver_t*, uint32_t) {};
    rc.add_creator = [] (const clap_preset_discovery_metadata_receiver_t*, const char*) {};
    rc.set_description = [] (const clap_preset_discovery_metadata_receiver_t*, const char*) {};
    rc.set_timestamps = [] (const clap_preset_discovery_metadata_receiver_t*, clap_timestamp, clap_timestamp) {};
    rc.add_feature = [] (const clap_preset_discovery_metadata_receiver_t*, const char*) {};
    rc.add_extra_info = [] (const clap_preset_discovery_metadata_receiver_t*, const char*, const char*) {};
    uint32_t np = 0;
    guarded (lib.fault, [&] { np = f->count (f); });
    for (uint32_t pi = 0; pi < np && pi < 16; ++pi)
    {
        const clap_preset_discovery_provider_descriptor_t* pd = nullptr;
        guarded (lib.fault, [&] { pd = f->get_descriptor (f, pi); });
        if (pd == nullptr || pd->id == nullptr) continue;
        const clap_preset_discovery_provider_t* prov = nullptr;
        ix.locations.clear(); ix.extensions.clear();
        guarded (lib.fault, [&] { prov = f->create (f, &indexer, pd->id); });
        if (prov == nullptr) continue;
        bool ok = false;
        guarded (lib.fault, [&] { ok = prov->init (prov); });
        if (ok)
            for (auto& loc : ix.locations)
            {
                std::vector<juce::String> targets;
                if (loc.first == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) targets.push_back ({});
                else if (juce::File (loc.second).isDirectory())
                {
                    for (const auto& e : juce::RangedDirectoryIterator (juce::File (loc.second), true, "*", juce::File::findFiles))
                    {
                        if (targets.size() >= 4000) break;
                        const auto ext = e.getFile().getFileExtension().trimCharactersAtStart (".");
                        if (ix.extensions.isEmpty() || ix.extensions.contains (ext, true)) targets.push_back (e.getFile().getFullPathName());
                    }
                }
                else targets.push_back (loc.second);
                for (auto& t : targets)
                {
                    ix.kind = loc.first; ix.location = t; ix.open = false;
                    const auto t8 = t.toStdString();
                    guarded (lib.fault, [&] { prov->get_metadata (prov, loc.first, loc.first == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN ? nullptr : t8.c_str(), &rc); });
                    ix.flush();
                }
            }
        guarded (lib.fault, [&] { prov->destroy (prov); });
    }
}

void ClapInstance::setCurrentProgram (int i)
{
    if (! juce::isPositiveAndBelow (i, (int) presets.size()) || fault || plugin == nullptr) return;
    const clap_plugin_preset_load_t* pl = nullptr;
    guarded (fault, [&] { pl = (const clap_plugin_preset_load_t*) plugin->get_extension (plugin, CLAP_EXT_PRESET_LOAD);
                          if (! pl) pl = (const clap_plugin_preset_load_t*) plugin->get_extension (plugin, CLAP_EXT_PRESET_LOAD_COMPAT); });
    if (pl == nullptr) return;
    const auto& p = presets[(size_t) i];
    const auto loc = p.location.toStdString(), key = p.loadKey.toStdString();
    bool ok = false;
    guarded (fault, [&] { ok = pl->from_location (plugin, p.kind, p.kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN ? nullptr : loc.c_str(), key.empty() ? nullptr : key.c_str()); });
    if (ok)
    {
        currentPreset = i;
        if (params) for (auto* q : all) { double v = q->value.load(); guarded (fault, [&] { params->get_value (plugin, q->info.id, &v); }); q->value.store (v); }
    }
}

juce::String ClapParam::getText (float n, int max) const
{
    char buf[256] {};
    bool ok = false;
    if (owner.params && juce::MessageManager::existsAndIsCurrentThread())
        guarded (owner.fault, [&] { ok = owner.params->value_to_text (owner.plugin, info.id, fromNorm (n), buf, sizeof buf); });
    buf[255] = 0;
    return (ok ? juce::String (juce::CharPointer_UTF8 (buf)) : juce::String (fromNorm (n), 3)).substring (0, max);
}

float ClapParam::getValueForText (const juce::String& t) const
{
    double v = t.getDoubleValue();
    if (owner.params && juce::MessageManager::existsAndIsCurrentThread())
    {
        const auto s = t.toStdString();
        guarded (owner.fault, [&] { owner.params->text_to_value (owner.plugin, info.id, s.c_str(), &v); });
    }
    return toNorm (v);
}

const clap_host_params_t ClapInstance::hostParams {
    [] (const clap_host_t* h, uint32_t) { auto* s = self (h); auto a = s->alive;
        juce::MessageManager::callAsync ([s, a] { if (! a->load() || ! s->params) return;
            for (auto* p : s->all) { double v = p->value.load(); guarded (s->fault, [&] { s->params->get_value (s->plugin, p->info.id, &v); }); p->value.store (v); } }); },
    [] (const clap_host_t*, clap_id, uint32_t) {},
    [] (const clap_host_t* h) { self (h)->anyDirty.store (true); }      // the next process() flushes
};
const clap_host_log_t ClapInstance::hostLog { [] (const clap_host_t*, clap_log_severity, const char* msg) { if (msg != nullptr) { DBG ("CLAP: " << msg); } juce::ignoreUnused (msg); } };
const clap_host_thread_check_t ClapInstance::hostThreads {
    [] (const clap_host_t*) { return juce::MessageManager::existsAndIsCurrentThread(); },
    [] (const clap_host_t*) { return ! juce::MessageManager::existsAndIsCurrentThread(); }
};
const clap_host_gui_t ClapInstance::hostGui {
    [] (const clap_host_t*) {},
    [] (const clap_host_t* h, uint32_t w, uint32_t ht) { auto* s = self (h); auto a = s->alive;
        juce::MessageManager::callAsync ([s, a, w, ht] { if (a->load() && s->onGuiResize) s->onGuiResize ((int) w, (int) ht); }); return true; },
    [] (const clap_host_t*) { return false; },
    [] (const clap_host_t*) { return false; },
    [] (const clap_host_t*, bool) {}
};
const clap_host_latency_t ClapInstance::hostLatency { [] (const clap_host_t* h) { self (h)->requestRestart(); } };
const clap_host_audio_ports_t ClapInstance::hostAudioPorts { [] (const clap_host_t*, uint32_t) { return true; }, [] (const clap_host_t* h, uint32_t) { self (h)->requestRestart(); } };
const clap_host_note_ports_t ClapInstance::hostNotePorts {
    [] (const clap_host_t*) { return (uint32_t) (CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI); },
    [] (const clap_host_t* h, uint32_t) { self (h)->requestRestart(); } };

const void* CLAP_ABI ClapInstance::hostGetExtension (const clap_host_t*, const char* id)
{
    if (id == nullptr) return nullptr;
    if (! std::strcmp (id, CLAP_EXT_PARAMS)) return &hostParams;
    if (! std::strcmp (id, CLAP_EXT_LOG)) return &hostLog;
    if (! std::strcmp (id, CLAP_EXT_THREAD_CHECK)) return &hostThreads;
    if (! std::strcmp (id, CLAP_EXT_GUI)) return &hostGui;
    if (! std::strcmp (id, CLAP_EXT_LATENCY_HOST)) return &hostLatency;
    if (! std::strcmp (id, CLAP_EXT_AUDIO_PORTS)) return &hostAudioPorts;
    if (! std::strcmp (id, CLAP_EXT_NOTE_PORTS)) return &hostNotePorts;
    return nullptr;
}

//------------------------------------------------------------------------------ embedded plugin GUI
class ClapEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit ClapEditor (ClapInstance& i) : AudioProcessorEditor (i), inst (i)
    {
        setSize (400, 300);
        inst.onGuiResize = [this] (int w, int h) { setSize (juce::jmax (50, w), juce::jmax (50, h)); };
        startTimer (30);                       // attach once the window exists (we need its native handle)
    }
    ~ClapEditor() override
    {
        inst.onGuiResize = nullptr;
        if (created) { guarded (inst.fault, [&] { inst.gui->hide (inst.plugin); inst.gui->destroy (inst.plugin); }); }
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff11141b));
        if (failed) { g.setColour (juce::Colours::white); g.drawText ("This CLAP plugin's window could not be opened", getLocalBounds(), juce::Justification::centred); }
    }
    void resized() override
    {
        if (created && ! inResize && isResizable()) guarded (inst.fault, [&] { inst.gui->set_size (inst.plugin, (uint32_t) getWidth(), (uint32_t) getHeight()); });
    }
private:
    void timerCallback() override
    {
        auto* peer = getPeer();
        if (peer == nullptr) return;
        stopTimer();
        clap_window_t w {};
       #if JUCE_WINDOWS
        w.api = CLAP_WINDOW_API_WIN32; w.win32 = peer->getNativeHandle();
       #elif JUCE_MAC
        w.api = CLAP_WINDOW_API_COCOA; w.cocoa = peer->getNativeHandle();
       #else
        w.api = CLAP_WINDOW_API_X11; w.x11 = (unsigned long) (juce::pointer_sized_uint) peer->getNativeHandle();
       #endif
        bool ok = false;
        guarded (inst.fault, [&]
        {
            if (! inst.gui->is_api_supported (inst.plugin, w.api, false)) return;
            if (! inst.gui->create (inst.plugin, w.api, false)) return;
            created = true;
            uint32_t width = 0, height = 0;
            if (inst.gui->get_size (inst.plugin, &width, &height) && width > 0 && height > 0)
            { inResize = true; setSize ((int) width, (int) height); inResize = false; }
            setResizable (inst.gui->can_resize != nullptr && inst.gui->can_resize (inst.plugin), false);
            ok = inst.gui->set_parent (inst.plugin, &w);
            if (ok) inst.gui->show (inst.plugin);
        });
        failed = ! ok;
        repaint();
    }
    ClapInstance& inst;
    bool created = false, failed = false, inResize = false;
};

juce::AudioProcessorEditor* ClapInstance::createEditor() { return gui && fault == 0 ? new ClapEditor (*this) : nullptr; }
} // namespace

//==============================================================================
uint64_t ClapPluginFormat::faultsCaught() { return gFaults.load(); }

bool ClapPluginFormat::fileMightContainThisPluginType (const juce::String& f)
{
    const juce::File file (f);
    return file.hasFileExtension ("clap") && file.exists();
}

juce::String ClapPluginFormat::getNameOfPluginFromIdentifier (const juce::String& f) { return juce::File (f).getFileNameWithoutExtension(); }

bool ClapPluginFormat::pluginNeedsRescanning (const juce::PluginDescription& d)
{
    return juce::File (d.fileOrIdentifier).getLastModificationTime() != d.lastFileModTime;
}

bool ClapPluginFormat::doesPluginStillExist (const juce::PluginDescription& d) { return juce::File (d.fileOrIdentifier).exists(); }

void ClapPluginFormat::findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& out, const juce::String& path)
{
    if (! fileMightContainThisPluginType (path)) return;
    juce::String err;
    auto* L = loadLib (path, err);
    if (L == nullptr) return;
    uint32_t n = 0;
    guarded (L->fault, [&] { n = L->factory->get_plugin_count (L->factory); });
    for (uint32_t i = 0; i < n && i < 256; ++i)
    {
        const clap_plugin_descriptor_t* d = nullptr;
        guarded (L->fault, [&] { d = L->factory->get_plugin_descriptor (L->factory, i); });
        if (d == nullptr || d->id == nullptr || ! clap_version_is_compatible (d->clap_version)) continue;
        auto pd = std::make_unique<juce::PluginDescription>();
        auto str = [] (const char* s) { return s ? juce::String (juce::CharPointer_UTF8 (s)) : juce::String(); };
        pd->name = str (d->name).isNotEmpty() ? str (d->name) : str (d->id);
        pd->descriptiveName = str (d->description).isNotEmpty() ? str (d->description) : pd->name;
        pd->pluginFormatName = formatName();
        pd->manufacturerName = str (d->vendor);
        pd->version = str (d->version);
        pd->fileOrIdentifier = path;
        pd->lastFileModTime = juce::File (path).getLastModificationTime();
        pd->lastInfoUpdateTime = juce::Time::getCurrentTime();
        pd->uniqueId = pd->deprecatedUid = idHash (d->id);
        pd->isInstrument = hasFeature (d, "instrument");
        pd->category = pd->isInstrument ? "Instrument" : hasFeature (d, "note-effect") ? "MIDI" : "Effect";
        pd->numInputChannels = pd->isInstrument ? 0 : 2;
        pd->numOutputChannels = 2;
        pd->hasSharedContainer = n > 1;
        out.add (pd.release());
    }
}

void ClapPluginFormat::createPluginInstance (const juce::PluginDescription& pd, double sr, int block, PluginCreationCallback callback)
{
    juce::String err;
    auto* L = loadLib (pd.fileOrIdentifier, err);
    if (L == nullptr) { callback (nullptr, "CLAP: " + err); return; }
    uint32_t n = 0;
    guarded (L->fault, [&] { n = L->factory->get_plugin_count (L->factory); });
    const clap_plugin_descriptor_t* found = nullptr;
    for (uint32_t i = 0; i < n && found == nullptr; ++i)
    {
        const clap_plugin_descriptor_t* d = nullptr;
        guarded (L->fault, [&] { d = L->factory->get_plugin_descriptor (L->factory, i); });
        if (d && d->id && (idHash (d->id) == pd.uniqueId || (n == 1 && pd.uniqueId == 0))) found = d;
    }
    if (found == nullptr) { callback (nullptr, "CLAP: plugin " + pd.name + " not found in " + juce::File (pd.fileOrIdentifier).getFileName()); return; }
    // the instance owns the clap_host the plugin keeps a pointer to: build it first, then create the plugin with it
    // (channel layout is known only after init, so the instance starts stereo and the ports decide what is used)
    auto inst = std::make_unique<ClapInstance> (*L, found, pd);
    const clap_plugin_t* p = nullptr;
    const std::string id = found->id;
    guarded (L->fault, [&] { p = L->factory->create_plugin (L->factory, inst->hostPtr(), id.c_str()); });
    if (p == nullptr) { callback (nullptr, "CLAP: " + pd.name + " could not be created"); return; }
    if (! inst->initialise (p, err)) { callback (nullptr, "CLAP: " + pd.name + ": " + err); return; }
    // grow the buses to what the plugin really has (up to 32 channels)
    const int ins = (int) inst->inPorts.total, outs = (int) juce::jmax (1u, inst->outPorts.total);
    auto layout = inst->getBusesLayout();
    if (! layout.inputBuses.isEmpty()) layout.inputBuses.getReference (0) = ins == 0 ? juce::AudioChannelSet::disabled() : ins == 2 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::discreteChannels (ins);
    layout.outputBuses.getReference (0) = outs == 2 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::discreteChannels (outs);
    inst->setBusesLayout (layout);
    inst->setRateAndBufferSizeDetails (sr > 0 ? sr : 48000.0, block > 0 ? block : 512);
    callback (std::move (inst), {});
}

juce::StringArray ClapPluginFormat::searchPathsForPlugins (const juce::FileSearchPath& paths, bool recursive, bool)
{
    juce::StringArray out;
    for (int i = 0; i < paths.getNumPaths(); ++i)
    {
        const juce::File dir (paths[i]);
        if (! dir.isDirectory()) continue;
        // .clap is a file on Windows / Linux and a bundle (directory) on macOS
        for (const auto& e : juce::RangedDirectoryIterator (dir, recursive, "*.clap", juce::File::findFilesAndDirectories))
        {
            const auto f = e.getFile();
            if (f.hasFileExtension ("clap") && ! f.getParentDirectory().hasFileExtension ("clap")) out.addIfNotAlreadyThere (f.getFullPathName());
        }
    }
    return out;
}

juce::FileSearchPath ClapPluginFormat::getDefaultLocationsToSearch()
{
    juce::FileSearchPath p;
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
   #if JUCE_WINDOWS
    p.add (juce::File (juce::SystemStats::getEnvironmentVariable ("COMMONPROGRAMFILES", "C:\\Program Files\\Common Files")).getChildFile ("CLAP"));
    p.add (juce::File (juce::SystemStats::getEnvironmentVariable ("LOCALAPPDATA", home.getFullPathName())).getChildFile ("Programs").getChildFile ("Common").getChildFile ("CLAP"));
    const juce::String sep = ";";
   #elif JUCE_MAC
    p.add (juce::File ("/Library/Audio/Plug-Ins/CLAP"));
    p.add (home.getChildFile ("Library/Audio/Plug-Ins/CLAP"));
    const juce::String sep = ":";
   #else
    p.add (home.getChildFile (".clap"));
    p.add (juce::File ("/usr/lib/clap"));
    p.add (juce::File ("/usr/local/lib/clap"));
    const juce::String sep = ":";
   #endif
    for (auto& s : juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("CLAP_PATH", {}), sep, {}))
        if (s.trim().isNotEmpty()) p.add (juce::File (s.trim()));
    p.removeNonExistentPaths();
    return p;
}

namespace
{
    // AudioPluginFormatManager::addFormat takes a raw pointer in JUCE 7 and a std::unique_ptr in newer versions
    template <class M> auto addFormatTo (M& m, int) -> decltype (m.addFormat (std::unique_ptr<juce::AudioPluginFormat>()), void())
    { m.addFormat (std::unique_ptr<juce::AudioPluginFormat> (new ClapPluginFormat())); }
    template <class M> void addFormatTo (M& m, long) { m.addFormat (new ClapPluginFormat()); }
}

void addAllFormats (juce::AudioPluginFormatManager& fm)
{
    juce::addDefaultFormatsToManager (fm);
    for (auto* f : fm.getFormats()) if (f->getName() == ClapPluginFormat::formatName()) return;   // JUCE's own CLAP hosting, if any
    addFormatTo (fm, 0);
}
} // namespace sghost

#endif // OG_CLAPHOST_FROM_HOSTEDPLUGIN
