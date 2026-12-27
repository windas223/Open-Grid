// =============================================================================
//  Spectra Grid - v19 disk modules (see FileModules.h)
// =============================================================================
#include "FileModules.h"
#include <mutex>
#include <set>

namespace sgfile
{
using namespace sg;
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
// one shared background thread for read-ahead and file writing
struct IOThread : public juce::TimeSliceThread
{
    IOThread() : juce::TimeSliceThread ("SG file IO") { startThread (juce::Thread::Priority::normal); }
    ~IOThread() override { stopThread (4000); }
};

juce::AudioFormatManager& formats()
{
    static juce::AudioFormatManager m;
    static bool init = [] { m.registerBasicFormats(); return true; }();
    juce::ignoreUnused (init);
    return m;
}

//==============================================================================
class FilePlayerNode : public Node
{
public:
    enum { pPlay, pLoop, pStart, pSpeed, pGain, pSync };
    explicit FilePlayerNode (const NodeSpec& s) : Node (s) {}
    void collectGarbage() override { stream.collect(); }

    struct Stream
    {
        std::unique_ptr<juce::BufferingAudioReader> reader;
        juce::int64 length = 0; double rate = 44100.0; int channels = 2;
        juce::String name;
    };

    void open (const juce::File& f)
    {
        path = f.getFullPathName();
        std::unique_ptr<juce::AudioFormatReader> rd (formats().createReaderFor (f));
        if (rd == nullptr) { lastError = "cannot read " + f.getFileName(); return; }
        auto st = std::make_unique<Stream>();
        st->length = rd->lengthInSamples; st->rate = rd->sampleRate > 0 ? rd->sampleRate : 44100.0; st->channels = (int) rd->numChannels;
        st->name = f.getFileNameWithoutExtension();
        st->reader.reset (new juce::BufferingAudioReader (rd.release(), *io, (int) juce::jlimit (65536.0, 4.0e6, st->rate * 4.0)));
        st->reader->setReadTimeout (0);                              // the audio thread never waits: unbuffered = silence
        streamStatus = st->name + "  " + juce::String (st->length / st->rate, 1) + " s";
        stream.publish (std::move (st));
        lastError.clear();
    }
    void saveExtra (ExtraData& ex) const override { if (path.isNotEmpty()) ex.strings["file"] = path.toStdString(); }
    void loadExtra (const ExtraData& ex) override
    {
        if (auto it = ex.strings.find ("file"); it != ex.strings.end() && ! it->second.empty())
        {
            const juce::File f (juce::String (it->second));
            if (f.existsAsFile()) open (f); else { path = f.getFullPathName(); lastError = "missing: " + f.getFileName(); }
        }
    }
    void prepare (float s) override { Node::prepare (s); pos = 0; playing = false; prevGate = 0; scratch.setSize (2, 4096); }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        Stream* st = stream.acquire();
        auto silence = [&] { for (int o = 0; o < 3; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); };
        if (st == nullptr || st->length <= 1) { silence(); return; }
        const bool loop = pi (pLoop) == 1, hostSync = pi (pSync) == 1;
        const double len = (double) st->length;
        const double startPos = juce::jlimit (0.0, 1.0, (double) p (pStart)) * len;
        const double ratio = st->rate / (double) c.sr * (double) p (pSpeed);
        const float gain = juce::Decibels::decibelsToGain (p (pGain));
        // transport: the Play gate (if patched) or the Play switch; host sync follows the song position
        const bool gateConnected = (connectedIns.load (std::memory_order_relaxed) & 1u) != 0;
        const float g = SG_IN (0, 0)[0];
        if (hostSync)
        {
            playing = c.gi != nullptr && c.gi->playing;
            if (playing) pos = startPos + c.gi->ppq * 60.0 / juce::jmax (20.0, c.gi->bpm) * st->rate * (double) p (pSpeed);
            if (loop && playing) pos = std::fmod (pos, len);
        }
        else if (gateConnected)
        {
            if (g > 0.5f && prevGate <= 0.5f) { pos = startPos; playing = true; }
            if (g <= 0.5f) playing = false;
        }
        else
        {
            const bool on = pi (pPlay) == 1;
            if (on && ! wasOn) { pos = startPos; }
            playing = on; wasOn = on;
        }
        prevGate = g;
        if (! playing || pos >= len) { silence(); for (int i = 0; i < c.n; ++i) SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = (float) (pos / len); return; }

        for (int o0 = 0; o0 < c.n; o0 += 256)
        {
            const int n = juce::jmin (256, c.n - o0);
            const juce::int64 first = (juce::int64) std::floor (pos);
            const int need = juce::jlimit (2, scratch.getNumSamples(), (int) std::ceil (n * std::abs (ratio)) + 3);
            scratch.clear (0, need);
            if (ratio >= 0)
            {
                const juce::int64 avail = juce::jmin ((juce::int64) need, st->length - first);
                if (avail > 0) st->reader->read (&scratch, 0, (int) avail, first, true, st->channels > 1);
                if (st->channels == 1) scratch.copyFrom (1, 0, scratch, 0, 0, need);
            }
            const float* L = scratch.getReadPointer (0); const float* R = scratch.getReadPointer (1);
            for (int i = 0; i < n; ++i)
            {
                const double rel = pos - (double) first;
                const int k = juce::jlimit (0, need - 2, (int) rel);
                const float f = (float) juce::jlimit (0.0, 1.0, rel - k);
                const bool inside = pos < len;
                SG_OUT (0, 0)[o0 + i] = inside ? (L[k] + (L[k + 1] - L[k]) * f) * gain : 0.0f;
                SG_OUT (0, 1)[o0 + i] = inside ? (R[k] + (R[k + 1] - R[k]) * f) * gain : 0.0f;
                SG_OUT (1, 0)[o0 + i] = SG_OUT (1, 1)[o0 + i] = (float) juce::jlimit (0.0, 1.0, pos / len);
                SG_OUT (2, 0)[o0 + i] = SG_OUT (2, 1)[o0 + i] = inside ? 1.0f : 0.0f;
                pos += ratio;
                if (pos >= len) { if (loop) pos = startPos < len - 1 ? startPos : 0.0; }
                if (pos < 0) pos = 0;
            }
        }
        displayValue.store ((float) (pos / len), std::memory_order_relaxed);
    }

    juce::String status() const
    {
        if (lastError.isNotEmpty()) return lastError;
        if (streamStatus.isNotEmpty()) return streamStatus;
        return "no file - Inspector > Choose audio file";
    }

    juce::String path, lastError;
private:
    juce::SharedResourcePointer<IOThread> io;
    RTObject<Stream> stream;
    juce::String streamStatus;  // control thread only
    juce::AudioBuffer<float> scratch { 2, 4096 };
    double pos = 0; bool playing = false, wasOn = false; float prevGate = 0;
};

//==============================================================================
class FileRecorderNode;
std::mutex& liveLock() { static std::mutex m; return m; }
std::set<FileRecorderNode*>& live() { static std::set<FileRecorderNode*> s; return s; }

class FileRecorderNode : public Node
{
public:
    explicit FileRecorderNode (const NodeSpec& s) : Node (s)
    {
        folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Open Grid Recordings");
        std::lock_guard<std::mutex> l (liveLock()); live().insert (this);
    }
    ~FileRecorderNode() override
    {
        { std::lock_guard<std::mutex> l (liveLock()); live().erase (this); }
        delete pending.exchange (nullptr); delete active.exchange (nullptr);
        for (auto& cl : closing) delete cl.exchange (nullptr);
    }
    void saveExtra (ExtraData& ex) const override { ex.strings["folder"] = folder.getFullPathName().toStdString(); }
    void loadExtra (const ExtraData& ex) override
    {
        if (auto it = ex.strings.find ("folder"); it != ex.strings.end() && ! it->second.empty()) folder = juce::File (juce::String (it->second));
    }
    void prepare (float s) override { Node::prepare (s); rate.store (s); prevRec = 0; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        rate.store (c.sr, std::memory_order_relaxed);
        const float g = SG_IN (1, 0)[0];
        const bool rec = g > 0.5f || (pi (1) == 1 && (connectedIns.load (std::memory_order_relaxed) & 2u) == 0);
        if (rec && prevRec <= 0.5f) { wantStart.store (true); samples = 0; }
        if (! rec && prevRec > 0.5f)
        {
            // hand the writer back to the message thread, which closes the file
            // (several slots: a stop / start / stop faster than the message thread's service used to leak a writer)
            if (auto* w = active.load())
                for (auto& cl : closing)
                {
                    juce::AudioFormatWriter::ThreadedWriter* none = nullptr;
                    if (cl.compare_exchange_strong (none, w)) { active.store (nullptr); break; }
                }
            wantStart.store (false);
        }
        prevRec = rec ? 1.0f : 0.0f;
        if (rec && active.load() == nullptr) if (auto* p = pending.exchange (nullptr)) active.store (p);
        if (auto* w = active.load())
        {
            const float* ch[2] { SG_IN (0, 0), SG_IN (0, 1) };
            if (! w->write (ch, c.n)) dropped.fetch_add (c.n);
            samples += c.n;
        }
        for (int i = 0; i < c.n; ++i)
        {
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = active.load() != nullptr ? 1.0f : 0.0f;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = (float) samples / c.sr;
        }
        displayValue.store ((float) samples / c.sr, std::memory_order_relaxed);
    }

    // message thread
    void service (juce::TimeSliceThread& t)
    {
        for (auto& cl : closing) if (auto* w = cl.exchange (nullptr)) delete w;   // flushes and closes the file
        if (wantStart.load() && pending.load() == nullptr && active.load() == nullptr)
        {
            folder.createDirectory();
            const auto f = folder.getNonexistentChildFile ("Recording " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S"), ".wav");
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
            if (os == nullptr) { lastError = "cannot write " + f.getFullPathName(); wantStart.store (false); return; }
            juce::WavAudioFormat wav;
            const int bits = pi (0) == 1 ? 32 : 24;
            const auto opts = juce::AudioFormatWriterOptions().withSampleRate ((double) rate.load()).withNumChannels (2).withBitsPerSample (bits);
            auto wr = wav.createWriterFor (os, opts);                     // takes the stream on success
            if (wr == nullptr) { lastError = "WAV writer failed"; wantStart.store (false); return; }
            pending.store (new juce::AudioFormatWriter::ThreadedWriter (wr.release(), t, 1 << 17));
            lastFile = f; lastError.clear();
            wantStart.store (false);
        }
    }

    juce::String status() const
    {
        if (lastError.isNotEmpty()) return lastError;
        if (active.load() != nullptr) return "REC  " + juce::String (samples / juce::jmax (1.0f, rate.load()), 1) + " s" + (dropped.load() ? "  (disk too slow!)" : "");
        return lastFile != juce::File() ? "saved: " + lastFile.getFileName() : "Rec gate records to " + folder.getFileName();
    }

    juce::File folder, lastFile;
    juce::String lastError;
private:
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> pending { nullptr }, active { nullptr };
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> closing[4] { nullptr, nullptr, nullptr, nullptr };
    std::atomic<bool> wantStart { false };
    std::atomic<float> rate { 48000.0f };
    std::atomic<int> dropped { 0 };
    float prevRec = 0;
    juce::int64 samples = 0;
};
} // namespace

//==============================================================================
void registerModules()
{
    static bool done = false;
    if (done) return;
    done = true;
    auto& r = Registry::get();
    {
        NodeSpec s; s.id = "file_player"; s.name = "File Player"; s.cat = Category::IO; s.editor = "fileplayer";
        s.help = "Streams an audio file from disk (WAV, AIFF, FLAC, OGG, MP3 where supported) - long recordings, stems, backing tracks, field recordings "
                 "without loading them into memory. Play switch, or a Play gate (restarts at Start), or Host sync (follows the song position). "
                 "Speed changes pitch and tempo together; any file sample rate. Choose the file in the Inspector.";
        s.params = { choice ("Play", { "Stop", "Play" }), choice ("Loop", { "Off", "On" }, 1), prm ("Start", 0, 1, 0), prm ("Speed", 0.05f, 4, 1, "x", 0.6f),
                     prm ("Gain", -60, 12, 0, "dB"), choice ("Sync", { "Free", "Host" }) };
        s.ins = { pin ("Play", SigType::Gate) };
        s.outs = { pout ("Out", SigType::Audio), pout ("Phase", SigType::Mod), pout ("Playing", SigType::Gate) };
        s.defaultGlobal = true; s.forceGlobal = true; s.keepDC = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new FilePlayerNode (sp)); });
    }
    {
        NodeSpec s; s.id = "file_recorder"; s.name = "File Recorder"; s.cat = Category::IO; s.editor = "filerec";
        s.help = "Records its input to a new WAV file (24-bit or 32-bit float) every time the Rec gate goes high (or while Always is on). "
                 "Written on a background thread - long takes are fine. Choose the folder in the Inspector.";
        s.params = { choice ("Format", { "WAV 24-bit", "WAV 32-bit float" }), choice ("Without gate", { "Wait for Rec", "Always record" }) };
        s.ins = { pin ("In", SigType::Audio), pin ("Rec", SigType::Gate) };
        s.outs = { pout ("Recording", SigType::Gate), pout ("Seconds", SigType::Mod) };
        s.isSink = true; s.defaultGlobal = true; s.forceGlobal = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new FileRecorderNode (sp)); });
    }
}

void service()
{
    static juce::SharedResourcePointer<IOThread> io;
    std::lock_guard<std::mutex> l (liveLock());
    for (auto* rn : live()) rn->service (*io);
}

bool isFileModule (const Node& n) { return dynamic_cast<const FilePlayerNode*> (&n) != nullptr || dynamic_cast<const FileRecorderNode*> (&n) != nullptr; }

juce::String statusText (const Node& n)
{
    if (auto* p = dynamic_cast<const FilePlayerNode*> (&n)) return p->status();
    if (auto* r = dynamic_cast<const FileRecorderNode*> (&n)) return r->status();
    return {};
}

float progress (const Node& n)
{
    if (dynamic_cast<const FilePlayerNode*> (&n) != nullptr) return n.displayValue.load();
    return -1.0f;
}

void setPlayerFile (Node& n, const juce::File& f) { if (auto* p = dynamic_cast<FilePlayerNode*> (&n)) p->open (f); }
void setRecorderFolder (Node& n, const juce::File& f) { if (auto* r = dynamic_cast<FileRecorderNode*> (&n)) r->folder = f; }
juce::File recorderFolder (const Node& n) { if (auto* r = dynamic_cast<const FileRecorderNode*> (&n)) return r->folder; return {}; }
} // namespace sgfile
