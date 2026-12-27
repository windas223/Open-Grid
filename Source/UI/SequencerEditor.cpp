// =============================================================================
//  Spectra Grid - sequencer editor (piano roll, step lanes, MIDI drag & drop)
// =============================================================================
#include "SequencerEditor.h"
#include "ProductLayout.h"
#include "../Core/SGMusicalScale.h"
#include "../Core/SGGenerative.h"
#include "../Core/SGMusicalGenerator.h"

namespace sgui
{
static constexpr auto& kScaleMasksUI=sg::musicalscale::masks;
static const juce::Colour kNoteCol (0xff5ee8d2), kSelCol (0xffffffff);

static bool isBlackKey (int p) { const int k = p % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
static bool inScale (int p, uint16_t mask, int root) { return sg::musicalscale::contains(p,mask,root); }

juce::String noteName (int pitch)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[((pitch % 12) + 12) % 12]) + juce::String (pitch / 12 - 1);
}

bool isMidiFile (const juce::String& path) { return juce::File (path).hasFileExtension ("mid;midi;smf"); }

bool midiFileToPattern (const juce::File& f, sg::SeqPattern& out)
{
    juce::FileInputStream in (f);
    if (! in.openedOk()) return false;
    juce::MidiFile mf;
    if (! mf.readFrom (in)) return false;
    if (mf.getTimeFormat() <= 0) return false;
    const int ppq = mf.getTimeFormat();
    out = {};
    float end = 0;
    for (int t = 0; t < mf.getNumTracks(); ++t)
    {
        juce::MidiMessageSequence seq (*mf.getTrack (t));
        seq.updateMatchedPairs();
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            auto* ev = seq.getEventPointer (i);
            if (! ev->message.isNoteOn()) continue;
            sg::SeqNote n;
            n.start = (float) (ev->message.getTimeStamp() / ppq);
            const double offT = ev->noteOffObject ? ev->noteOffObject->message.getTimeStamp() : ev->message.getTimeStamp() + ppq / 4;
            n.len = std::max (1.0f / ppq, (float) ((offT - ev->message.getTimeStamp()) / ppq));
            n.pitch = ev->message.getNoteNumber();
            n.vel = ev->message.getFloatVelocity();
            // Approximate channel pitch expression using the existing two-point model.
            int range=2, rpnMsb=127, rpnLsb=127, bend=8192, mid=8192, last=8192;
            const double startT=ev->message.getTimeStamp(), midT=(startT+offT)*.5;
            for(int j=0;j<seq.getNumEvents() && seq.getNumEvents()<=20000;++j){const auto& m=seq.getEventPointer(j)->message; if(m.getTimeStamp()>=offT)break; if(m.getChannel()!=ev->message.getChannel())continue;
                if(m.isController() && m.getTimeStamp()<=startT){int cc=m.getControllerNumber(); if(cc==101)rpnMsb=m.getControllerValue(); if(cc==100)rpnLsb=m.getControllerValue(); if(cc==6&&rpnMsb==0&&rpnLsb==0)range=std::clamp(m.getControllerValue(),1,96);}
                if(m.isPitchWheel()){bend=m.getPitchWheelValue(); if(m.getTimeStamp()<=midT)mid=bend; last=bend;}
            }
            n.pitchMid=std::clamp((mid-8192)*range/8192.f,-24.f,24.f); n.pitchEnd=std::clamp((last-8192)*range/8192.f,-24.f,24.f);
            out.notes.push_back (n);
            end = std::max (end, n.start + n.len);
        }
    }
    if (out.notes.empty()) return false;
    // drop leading silence that is a whole number of bars
    float first = 1.0e9f; for (auto& n : out.notes) first = std::min (first, n.start);
    const float shift = std::floor (first / 4.0f) * 4.0f;
    for (auto& n : out.notes) n.start -= shift;
    end -= shift;
    out.lengthBeats = std::max (1.0f, std::ceil (end / 4.0f) * 4.0f);
    out.sortNotes();
    return true;
}

static juce::File writeMidi (const sg::SeqPattern& p, const juce::String& name, bool mpe)
{
    constexpr int ppq=960;
    juce::MidiMessageSequence seq;
    seq.addEvent(juce::MidiMessage::textMetaEvent(3,"Open Grid - "+name),0);
    auto rpn=[&](int ch,int msb,int lsb,int value){ for(auto pair : {std::pair<int,int>{101,msb},{100,lsb},{6,value},{38,0},{101,127},{100,127}}) seq.addEvent(juce::MidiMessage::controllerEvent(ch,pair.first,pair.second),0); };
    if(mpe){ rpn(1,0,6,15); for(int ch=2;ch<=16;++ch) rpn(ch,0,0,48); }
    auto notes=p.notes; std::stable_sort(notes.begin(),notes.end(),[](auto& a,auto& b){return a.start<b.start;});
    std::array<double,17> busy{}; std::array<double,128> plainBusy{};
    double end=std::max(0.f,p.lengthBeats)*ppq; int count=0;
    for(const auto& n:notes){
        if(n.muted || !std::isfinite(n.start) || !std::isfinite(n.len) || n.len<=0 || n.start<0 || n.start>=p.lengthBeats || n.pitch<0 || n.pitch>127) continue;
        int reps=std::clamp(n.ratchet,1,128); double sub=n.len/double(reps);
        for(int r=0;r<reps && count<100000;++r){
            double t0=std::round((n.start+sub*r)*ppq), t1=std::max(t0+1,std::round(t0+sub*ppq*(reps>1?std::clamp(n.repeatGate,.05f,1.f):1.f)));
            int ch=1;
            if(mpe){ for(ch=2;ch<=16 && busy[ch]>=t0 && busy[ch]!=0;++ch){} if(ch>16) return {}; else busy[ch]=t1; }
            if(ch==1){ if(plainBusy[n.pitch]>t0) continue; plainBusy[n.pitch]=t1; }
            auto vel=(juce::uint8)std::clamp(int(std::lround(n.vel*127)),1,127);
            if(mpe && ch>1){
                seq.addEvent(juce::MidiMessage::pitchWheel(ch,8192),t0);
                for(int k=1;k<=32;++k){ double u=k/32.0; double v=u<=.5?2*u*n.pitchMid:n.pitchMid+(2*u-1)*(n.pitchEnd-n.pitchMid); double t=std::round(t0+u*(t1-t0)); if(t>=t1) break; seq.addEvent(juce::MidiMessage::pitchWheel(ch,std::clamp(int(std::lround(8192+v*8192/48)),0,16383)),t); }
            }
            seq.addEvent(juce::MidiMessage::noteOn(ch,n.pitch,vel),t0);
            seq.addEvent(juce::MidiMessage::noteOff(ch,n.pitch),t1);
            if(mpe && ch>1) seq.addEvent(juce::MidiMessage::pitchWheel(ch,8192),t1);
            end=std::max(end,t1); ++count;
        }
    }
    seq.addEvent(juce::MidiMessage::endOfTrack(),end+1); seq.sort();
    juce::MidiFile mf; mf.setTicksPerQuarterNote(ppq); mf.addTrack(seq);
    auto dir=juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("Spectra Grid MIDI"); dir.createDirectory();
    auto f=dir.getNonexistentChildFile(juce::File::createLegalFileName(name.isEmpty()?juce::String("Sequence"):name),".mid");
    juce::FileOutputStream os(f); if(!os.openedOk() || !mf.writeTo(os,1)) return {}; os.flush(); return f;
}
juce::File patternToMidiFile(const sg::SeqPattern& p,const juce::String& name){return writeMidi(p,name,false);}

bool importMidiFileIntoNode (SpectraGridProcessor& proc, int nodeId, const juce::File& f)
{
    sg::SeqPattern pat;
    if (! midiFileToPattern (f, pat)) return false;
    proc.pushUndo ("import midi");
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId))
        if (auto* sq = dynamic_cast<sg::SequencerNode*> (n->node.get())) { sq->setPattern (pat); return true; }
    return false;
}

//==============================================================================
//  Piano roll
//==============================================================================
PianoRoll::PianoRoll()
{
    setWantsKeyboardFocus (true);
    addAndMakeVisible (pitchBar);
    pitchBar.setName ("Scroll piano roll pitches");
    pitchBar.setRangeLimits (0.0, 128.0);
    pitchBar.setSingleStepSize (1.0);
    pitchBar.setColour (juce::ScrollBar::thumbColourId, col::textDim);
    pitchBar.setColour (juce::ScrollBar::trackColourId, col::panel2);
    pitchBar.addListener (this);
}

PianoRoll::~PianoRoll() { pitchBar.removeListener (this); }

void PianoRoll::resized()
{
    const auto area = rollArea().toNearestInt();
    pitchBar.setBounds (area.getRight(), area.getY(), pitchBarWidth, area.getHeight());
    setPitchScroll (scrollY);
}

void PianoRoll::setPitchScroll (float position)
{
    const float first = (float) (topPitch - 127);
    const float rows = std::clamp (rollArea().getHeight() / rowH, 1.0f, 128.0f);
    scrollY = std::clamp (position, first, first + 128.0f - rows);
    pitchBar.setCurrentRange (scrollY - first, rows, juce::dontSendNotification);
    pitchBar.setVisible (rows < 128.0f);
}

void PianoRoll::scrollBarMoved (juce::ScrollBar*, double start)
{
    setPitchScroll ((float) (topPitch - 127) + (float) start);
    repaint();
}

juce::Rectangle<float> PianoRoll::rulerArea() const { return getLocalBounds().toFloat().withTrimmedLeft (56.0f).withTrimmedRight ((float) pitchBarWidth).removeFromTop (20.0f); }
juce::Rectangle<float> PianoRoll::keysArea() const  { auto r = getLocalBounds().toFloat().withTrimmedTop (20.0f).withTrimmedBottom (86.0f); return r.removeFromLeft (56.0f); }
juce::Rectangle<float> PianoRoll::rollArea() const  { return getLocalBounds().toFloat().withTrimmedTop (20.0f).withTrimmedBottom (86.0f).withTrimmedLeft (56.0f).withTrimmedRight ((float) pitchBarWidth); }
juce::Rectangle<float> PianoRoll::laneArea() const  { return getLocalBounds().toFloat().removeFromBottom (80.0f).withTrimmedLeft (56.0f).withTrimmedRight ((float) pitchBarWidth); }

float PianoRoll::beatToX (float b) const { return rollArea().getX() + (b - scrollX) * zoomX; }
float PianoRoll::xToBeat (float x) const { return (x - rollArea().getX()) / zoomX + scrollX; }
float PianoRoll::pitchToY (int p) const  { return rollArea().getY() + ((float) topPitch - scrollY - (float) p) * rowH; }
int   PianoRoll::yToPitch (float y) const { return juce::jlimit (0, 127, (int) std::ceil ((float) topPitch - scrollY - (y - rollArea().getY()) / rowH)); }

juce::Rectangle<float> PianoRoll::noteRect (const sg::SeqNote& n) const
{
    return { beatToX (n.start), pitchToY (n.pitch), std::max (3.0f, n.len * zoomX), rowH };
}

int PianoRoll::hitNote (juce::Point<float> p, bool& edge) const
{
    for (int i = (int) pat.notes.size() - 1; i >= 0; --i)
    {
        const auto r = noteRect (pat.notes[(size_t) i]);
        if (r.contains (p)) { edge = p.x > r.getRight() - std::min (7.0f, r.getWidth() * 0.35f); return i; }
    }
    edge = false;
    return -1;
}

void PianoRoll::centreOnNotes()
{
    int lo = 127, hi = 0;
    for (auto& n : pat.notes) { lo = std::min (lo, n.pitch); hi = std::max (hi, n.pitch); }
    if (lo > hi) { lo = 48; hi = 72; }
    const float rows = rollArea().getHeight() / rowH;
    setPitchScroll ((float) topPitch - ((float) (lo + hi) * 0.5f + rows * 0.5f));
    scrollX = 0;
    if (pat.lengthBeats > 0 && rollArea().getWidth() > 50) zoomX = juce::jlimit (12.0f, 400.0f, (rollArea().getWidth() - 10.0f) / pat.lengthBeats);
}

void PianoRoll::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    const auto roll = rollArea(), keys = keysArea(), lanes = laneArea(), ruler = rulerArea();

    // rows
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (roll.toNearestInt());
        const int pTop = yToPitch (roll.getY() + 1.0f), pBot = yToPitch (roll.getBottom() - 1.0f);
        for (int p = pBot; p <= pTop; ++p)
        {
            const float y = pitchToY (p);
            juce::Colour c = isBlackKey (p) ? juce::Colour (0xff12151a) : juce::Colour (0xff181c22);
            if (scaleMask != 0xFFF) c = inScale (p, scaleMask, root) ? c.brighter (0.12f) : c.darker (0.35f);
            if (((p - root) % 12 + 12) % 12 == 0 && scaleMask != 0xFFF) c = c.interpolatedWith (kNoteCol, 0.06f);
            g.setColour (c); g.fillRect (roll.getX(), y, roll.getWidth(), rowH);
            if (p % 12 == 0) { g.setColour (col::outline); g.drawHorizontalLine ((int) (y + rowH), roll.getX(), roll.getRight()); }
        }
        // vertical grid
        const float b0 = std::floor (xToBeat (roll.getX())), b1 = xToBeat (roll.getRight());
        const float sub = snap > 0 ? snap : 0.25f;
        if (sub * zoomX > 5.0f)
            for (double b = b0; b <= b1; b += sub)
            {
                const bool beat = std::abs (b - std::round (b)) < 1.0e-3f;
                const bool bar = beat && ((int) std::round (b)) % 4 == 0;
                g.setColour (bar ? col::gridMajor.brighter (0.25f) : (beat ? col::gridMajor : col::grid.brighter (0.05f)));
                g.drawVerticalLine ((int) ((b - scrollX) * zoomX + roll.getX()), roll.getY(), roll.getBottom());
            }
        // beyond the loop end
        const float xe = beatToX (pat.lengthBeats);
        if (xe < roll.getRight()) { g.setColour (juce::Colours::black.withAlpha (0.45f)); g.fillRect (juce::Rectangle<float> (xe, roll.getY(), roll.getRight() - xe, roll.getHeight())); }

        // notes
        for (int i = 0; i < (int) pat.notes.size(); ++i)
        {
            const auto& n = pat.notes[(size_t) i];
            auto r = noteRect (n);
            if (r.getRight() < roll.getX() || r.getX() > roll.getRight()) continue;
            const bool s = sel.count (i) > 0, hot = i == hoverNote;
            auto base = kNoteCol.withRotatedHue (-0.18f * (1.0f - n.vel)).withBrightness (0.55f + 0.45f * n.vel);
            g.setColour (n.muted ? col::textDim.withAlpha (0.36f) : base.withAlpha (0.35f + 0.65f * n.prob));
            g.fillRoundedRectangle (r.reduced (0.5f, 0.5f), 3.0f);
            if (n.ratchet > 1)
            {
                g.setColour (juce::Colours::black.withAlpha (0.45f));
                for (int k = 1; k < n.ratchet; ++k) g.drawVerticalLine ((int) (r.getX() + r.getWidth() * (float) k / (float) n.ratchet), r.getY() + 2.0f, r.getBottom() - 2.0f);
            }
            if(n.pitchMid!=0 || n.pitchEnd!=0){juce::Path curve;curve.startNewSubPath(r.getX(),r.getCentreY());curve.lineTo(r.getCentreX(),r.getCentreY()-n.pitchMid*rowH);curve.lineTo(r.getRight(),r.getCentreY()-n.pitchEnd*rowH);g.setColour(col::accent2);g.strokePath(curve,juce::PathStrokeType(1.5f));}
            if (n.slide)
            {
                juce::Path a; a.addTriangle (r.getRight() - 1.0f, r.getCentreY(), r.getRight() - 7.0f, r.getY() + 2.0f, r.getRight() - 7.0f, r.getBottom() - 2.0f);
                g.setColour (col::accent2); g.fillPath (a);
            }
            g.setColour (s ? kSelCol : (hot ? base.brighter (0.6f) : base.darker (0.5f)));
            g.drawRoundedRectangle (r.reduced (0.5f, 0.5f), 3.0f, s ? 1.6f : 1.0f);
            // note name drawn inside the note
            if (r.getWidth() > 20.0f && rowH >= 9.0f)
            {
                g.setColour (juce::Colours::black.withAlpha (0.85f));
                g.setFont (uiFont (juce::jlimit (8.0f, 12.0f, rowH - 2.5f), true));
                juce::String label = noteName (n.pitch);
                if (r.getWidth() > 70.0f && n.prob < 0.999f) label << "  " << (int) std::lround (n.prob * 100.0f) << "%";
                if (r.getWidth() > 90.0f && n.ratchet > 1) label << "  x" << n.ratchet;
                g.drawText (label, r.reduced (4.0f, 0.0f).withTrimmedRight (n.slide ? 7.0f : 0.0f), juce::Justification::centredLeft, true);
            }
        }
        if (playhead >= 0)
        {
            g.setColour (col::text.withAlpha (0.85f));
            g.drawVerticalLine ((int) beatToX (playhead), roll.getY(), roll.getBottom());
        }
        if (mode == Mode::Marquee)
        {
            g.setColour (juce::Colour (0xff3399ff).withAlpha (0.16f)); g.fillRect (marquee);
            g.setColour (juce::Colour (0xff3399ff)); g.drawRect (marquee, 1.0f);
        }
    }

    // ruler
    g.setColour (col::panel); g.fillRect (ruler);
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (ruler.toNearestInt());
        g.setFont (uiFont (10.5f));
        const int step = zoomX < 10.0f ? 16 : (zoomX < 22.0f ? 8 : 4);
        for (int b = (int) std::floor (xToBeat (ruler.getX()) / 4.0f) * 4; b < (int) xToBeat (ruler.getRight()) + 4; b += 1)
        {
            const float x = beatToX ((float) b);
            if (b % step == 0) { g.setColour (col::text); g.drawText (juce::String (b / 4 + 1), juce::Rectangle<float> (x + 3.0f, ruler.getY(), 40.0f, ruler.getHeight()), juce::Justification::centredLeft); }
            g.setColour (col::outline); g.drawVerticalLine ((int) x, ruler.getBottom() - (b % 4 == 0 ? 8.0f : 4.0f), ruler.getBottom());
        }
        const float xe = beatToX (pat.lengthBeats);
        juce::Path m; m.addTriangle (xe, ruler.getBottom(), xe - 7.0f, ruler.getY() + 4.0f, xe + 7.0f, ruler.getY() + 4.0f);
        g.setColour (col::accent2); g.fillPath (m);
        if (playhead >= 0) { g.setColour (col::text); g.fillRect (beatToX (playhead) - 1.0f, ruler.getY(), 2.0f, ruler.getHeight()); }
    }

    // keyboard
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (keys.toNearestInt());
        const int pTop = yToPitch (keys.getY() + 1.0f), pBot = yToPitch (keys.getBottom() - 1.0f);
        for (int p = pBot; p <= pTop; ++p)
        {
            const float y = pitchToY (p);
            const bool blk = isBlackKey (p);
            auto kr = juce::Rectangle<float> (keys.getX(), y, keys.getWidth(), rowH);
            g.setColour (blk ? juce::Colour (0xff1a1d22) : juce::Colour (0xffd5d9de));
            g.fillRect (blk ? kr.withWidth (keys.getWidth() * 0.62f) : kr);
            if (blk) { g.setColour (juce::Colour (0xffd5d9de)); g.fillRect (kr.withTrimmedLeft (keys.getWidth() * 0.62f)); }
            g.setColour (juce::Colour (0xff8a9099)); g.drawHorizontalLine ((int) (y + rowH), keys.getX(), keys.getRight());
            if (scaleMask != 0xFFF && inScale (p, scaleMask, root)) { g.setColour (kNoteCol.withAlpha (0.8f)); g.fillRect (keys.getRight() - 3.0f, y + 1.0f, 3.0f, rowH - 2.0f); }
            if (p % 12 == 0 || rowH >= 13.0f)
            {
                g.setFont (uiFont (juce::jmin (10.5f, rowH - 2.5f), p % 12 == 0));
                if (blk)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.6f));
                    g.drawText (noteName (p), kr.withWidth (keys.getWidth() * 0.62f).withTrimmedRight (4.0f), juce::Justification::centredRight);
                }
                else
                {
                    g.setColour (p % 12 == 0 ? juce::Colours::black : juce::Colours::black.withAlpha (0.55f));
                    g.drawText (noteName (p), kr.withTrimmedRight (6.0f), juce::Justification::centredRight);
                }
            }
        }
    }
    g.setColour (col::outline); g.drawVerticalLine ((int) roll.getX() - 1, (float) 0, (float) getHeight());

    // lane (velocity / probability / ratchet / slide)
    g.setColour (col::panel); g.fillRect (lanes.withX (0.0f).withWidth ((float) getWidth()));
    g.setColour (col::outline); g.drawHorizontalLine ((int) lanes.getY() - 3, 0.0f, (float) getWidth());
    static const char* laneNames[] = { "Velocity", "Probability", "Ratchet", "Slide" };
    g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
    g.drawFittedText (laneNames[juce::jlimit (0, 3, lane)], juce::Rectangle<int> (2, (int) lanes.getY(), 52, 30), juce::Justification::centred, 2);
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (lanes.toNearestInt());
        const float xe = beatToX (pat.lengthBeats);
        if (xe < lanes.getRight()) { g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRect (juce::Rectangle<float> (xe, lanes.getY(), lanes.getRight() - xe, lanes.getHeight())); }
        for (int i = 0; i < (int) pat.notes.size(); ++i)
        {
            const auto& n = pat.notes[(size_t) i];
            const float v = lane == 0 ? n.vel : lane == 1 ? n.prob : lane == 2 ? (float) (n.ratchet - 1) / 127.0f : (n.slide ? 1.0f : 0.0f);
            const float x = beatToX (n.start);
            const float h = std::max (2.0f, v * (lanes.getHeight() - 6.0f));
            const bool s = sel.count (i) > 0;
            g.setColour ((s ? kSelCol : kNoteCol).withAlpha (0.85f));
            g.fillRect (x, lanes.getBottom() - h - 2.0f, std::max (3.0f, std::min (9.0f, n.len * zoomX - 1.0f)), h);
            g.fillEllipse (x - 2.0f, lanes.getBottom() - h - 4.0f, 6.0f, 6.0f);
        }
    }
    drawMinimap (g);
}

void PianoRoll::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    downPos = e.position;
    before = pat.notes;
    const auto p = e.position;
    if (miniRect().contains (p)) { mode = Mode::Minimap; miniJump (p); return; }
    if (e.mods.isMiddleButtonDown()) { mode = Mode::Pan; panLast = p; setMouseCursor (juce::MouseCursor::DraggingHandCursor); return; }
    if (rulerArea().contains (p))
    {
        if (onBeginEdit) onBeginEdit();
        mode = Mode::Ruler; mouseDrag (e); return;
    }
    if (laneArea().contains (p))
    {
        if (onBeginEdit) onBeginEdit();
        mode = Mode::Lane; lanePrevX = -1; laneEdit (p, true); return;
    }
    if (! rollArea().contains (p)) return;
    bool edge = false;
    const int hit = hitNote (p, edge);
    if (e.mods.isPopupMenu())
    {
        if (hit >= 0)
        {
            if (onBeginEdit) onBeginEdit();
            if (sel.count (hit)) { std::vector<sg::SeqNote> keep; for (int i = 0; i < (int) pat.notes.size(); ++i) if (! sel.count (i)) keep.push_back (pat.notes[(size_t) i]); pat.notes = keep; }
            else pat.notes.erase (pat.notes.begin() + hit);
            sel.clear(); hoverNote = -1;
            changed();
        }
        return;
    }
    if (hit >= 0)
    {
        if (onBeginEdit) onBeginEdit();
        if (! sel.count (hit)) { if (! e.mods.isShiftDown() && ! e.mods.isCommandDown()) sel.clear(); sel.insert (hit); }
        else if (e.mods.isCommandDown()) { sel.erase (hit); repaint(); return; }
        if (e.mods.isAltDown())          // alt-drag duplicates the selection
        {
            std::set<int> ns;
            for (int i : sel) { pat.notes.push_back (pat.notes[(size_t) i]); ns.insert ((int) pat.notes.size() - 1); }
            sel = ns; before = pat.notes;
        }
        primaryNote = hit;
        lastLen = pat.notes[(size_t) hit].len;
        mode = edge ? Mode::Resize : Mode::Move;
        repaint();
        return;
    }
    if (drawTool && ! e.mods.isShiftDown() && ! e.mods.isCommandDown())
    {
        if (onBeginEdit) onBeginEdit();
        sg::SeqNote n;
        const float b = xToBeat (p.x);
        n.start = std::max (0.0f, snap > 0 ? std::floor (b / snap) * snap : b);
        n.pitch = yToPitch (p.y);
        n.len = lastLen > 0 ? lastLen : std::max (0.0625f, snap);
        n.vel = 0.8f;
        pat.notes.push_back (n);
        sel = { (int) pat.notes.size() - 1 };
        before = pat.notes;
        primaryNote = (int) pat.notes.size() - 1;
        mode = Mode::Move;
        if (n.start + n.len > pat.lengthBeats) pat.lengthBeats = std::ceil ((n.start + n.len) / 4.0f) * 4.0f;
        changed();
        return;
    }
    mode = Mode::Marquee;
    marqueeBase = (e.mods.isShiftDown() || e.mods.isCommandDown()) ? sel : std::set<int>();
    if (marqueeBase.empty()) sel.clear();
    marquee = { p, p };
    repaint();
}

void PianoRoll::mouseDrag (const juce::MouseEvent& e)
{
    const auto p = e.position;
    const bool noSnap = e.mods.isShiftDown() && mode != Mode::Marquee;
    if (mode == Mode::Minimap) { miniJump (p); return; }
    if (mode == Mode::Pan)
    {
        scrollX = std::max (0.0f, scrollX - (p.x - panLast.x) / zoomX);
        setPitchScroll (scrollY - (p.y - panLast.y) / rowH);
        panLast = p; repaint(); return;
    }
    switch (mode)
    {
        case Mode::Ruler:
        {
            const float b = std::max (snap > 0 ? snap : 0.25f, snapB (xToBeat (p.x), noSnap));
            if (std::abs (b - pat.lengthBeats) > 1.0e-4f) { pat.lengthBeats = b; changed(); }
            break;
        }
        case Mode::Lane: laneEdit (p, false); break;
        case Mode::Move:
        {
            if (primaryNote < 0 || primaryNote >= (int) before.size()) break;
            const float rawD = (p.x - downPos.x) / zoomX;
            const auto& pn = before[(size_t) primaryNote];
            const float target = snapB (pn.start + rawD, noSnap);
            float dB = target - pn.start;
            const int dP = (int) std::round ((downPos.y - p.y) / rowH);
            for (int i : sel) dB = std::max (dB, -before[(size_t) i].start);
            for (int i : sel)
            {
                auto& n = pat.notes[(size_t) i];
                n.start = before[(size_t) i].start + dB;
                n.pitch = juce::jlimit (0, 127, before[(size_t) i].pitch + dP);
            }
            changed();
            break;
        }
        case Mode::Resize:
        {
            if (primaryNote < 0) break;
            const auto& pn = before[(size_t) primaryNote];
            const float minLen = (snap > 0 && ! noSnap) ? snap : 1.0f / 64.0f;
            const float newEnd = snapB (pn.start + pn.len + (p.x - downPos.x) / zoomX, noSnap);
            const float dL = std::max (minLen, newEnd - pn.start) - pn.len;
            for (int i : sel) pat.notes[(size_t) i].len = std::max (minLen, before[(size_t) i].len + dL);
            lastLen = pat.notes[(size_t) primaryNote].len;
            changed();
            break;
        }
        case Mode::Marquee:
        {
            marquee = juce::Rectangle<float> (downPos, p);
            sel = marqueeBase;
            for (int i = 0; i < (int) pat.notes.size(); ++i)
                if (marquee.intersects (noteRect (pat.notes[(size_t) i]))) { if (e.mods.isCommandDown() && marqueeBase.count (i)) sel.erase (i); else sel.insert (i); }
            repaint();
            break;
        }
        default: break;
    }
}

void PianoRoll::mouseUp (const juce::MouseEvent&)
{
    if (mode == Mode::Pan) setMouseCursor (juce::MouseCursor::NormalCursor);
    mode = Mode::None;
    primaryNote = -1;
    repaint();
}

void PianoRoll::mouseMove (const juce::MouseEvent& e)
{
    bool edge = false;
    const int h = rollArea().contains (e.position) ? hitNote (e.position, edge) : -1;
    if (h != hoverNote || edge != hoverEdge) { hoverNote = h; hoverEdge = edge; repaint(); }
    setMouseCursor (h >= 0 ? (edge ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::DraggingHandCursor)
                           : (rulerArea().contains (e.position) ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor));
}

void PianoRoll::mouseDoubleClick (const juce::MouseEvent& e)
{
    bool edge = false;
    const int h = hitNote (e.position, edge);
    if (h >= 0 && ! drawTool)
    {
        if (onBeginEdit) onBeginEdit();
        pat.notes.erase (pat.notes.begin() + h); sel.clear(); hoverNote = -1; changed();
    }
}

void PianoRoll::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    // wheel zooms time around the mouse; Ctrl + wheel zooms the rows; Shift + wheel scrolls in time, Alt + wheel scrolls pitch
    const float dy = std::abs (d.deltaY) >= std::abs (d.deltaX) ? d.deltaY : d.deltaX;
    if (e.mods.isShiftDown())
        scrollX = std::max (0.0f, scrollX - dy * 600.0f / zoomX);
    else if (e.mods.isAltDown())
        setPitchScroll (scrollY - dy * 24.0f);
    else if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        const int pitchAtMouse = yToPitch (e.position.y);
        rowH = juce::jlimit (6.0f, 30.0f, rowH * std::pow (1.2f, dy * 4.0f));
        // keep the pitch under the mouse in place
        setPitchScroll ((float) topPitch - (float) pitchAtMouse - (e.position.y - rollArea().getY()) / rowH + 0.5f);
    }
    else
    {
        const float b = xToBeat (e.position.x);
        zoomX = juce::jlimit (8.0f, 600.0f, zoomX * std::pow (1.25f, dy * 4.0f));
        scrollX = std::max (0.0f, b - (e.position.x - rollArea().getX()) / zoomX);
    }
    repaint();
}

juce::Rectangle<float> PianoRoll::miniRect() const
{
    const auto r = rollArea();
    if (! showMinimap || r.getWidth() < 300 || r.getHeight() < 120) return {};
    return { r.getRight() - 172.0f, r.getY() + 8.0f, 160.0f, 64.0f };
}

void PianoRoll::miniBounds (float& b0, float& b1, int& p0, int& p1) const
{
    b0 = 0; b1 = std::max (pat.lengthBeats, 1.0f);
    p0 = 127; p1 = 0;
    for (auto& n : pat.notes) { b1 = std::max (b1, n.start + n.len); p0 = std::min (p0, n.pitch); p1 = std::max (p1, n.pitch); }
    const int vt = yToPitch (rollArea().getY() + 1.0f), vb = yToPitch (rollArea().getBottom() - 1.0f);
    p0 = std::min ({ p0, vb, 127 }) - 2; p1 = std::max ({ p1, vt, 0 }) + 2;
    if (p1 - p0 < 24) { const int c = (p0 + p1) / 2; p0 = c - 12; p1 = c + 12; }
    b1 = std::max (b1, xToBeat (rollArea().getRight()));
}

void PianoRoll::drawMinimap (juce::Graphics& g)
{
    const auto m = miniRect();
    if (m.isEmpty()) return;
    float b0, b1; int p0, p1; miniBounds (b0, b1, p0, p1);
    auto bx = [&] (float b) { return m.getX() + (b - b0) / (b1 - b0) * m.getWidth(); };
    auto py = [&] (float p) { return m.getBottom() - (p - (float) p0) / (float) (p1 - p0) * m.getHeight(); };
    g.setColour (col::bg.withAlpha (0.88f)); g.fillRoundedRectangle (m, 5.0f);
    g.setColour (col::outline); g.drawRoundedRectangle (m, 5.0f, 1.0f);
    g.setColour (col::accent.withAlpha (0.25f));
    g.fillRect (juce::Rectangle<float> (bx (0), m.getY(), bx (pat.lengthBeats) - bx (0), m.getHeight()));
    for (auto& n : pat.notes)
    {
        g.setColour (col::accent);
        g.fillRect (juce::Rectangle<float> (bx (n.start), py ((float) n.pitch + 0.5f), std::max (1.5f, bx (n.start + n.len) - bx (n.start)), std::max (1.5f, m.getHeight() / (float) (p1 - p0))));
    }
    const auto r = rollArea();
    const float vx0 = bx (xToBeat (r.getX())), vx1 = bx (xToBeat (r.getRight()));
    const float vy0 = py ((float) yToPitch (r.getY() + 1.0f) + 1.0f), vy1 = py ((float) yToPitch (r.getBottom() - 1.0f));
    auto v = juce::Rectangle<float>::leftTopRightBottom (vx0, vy0, vx1, vy1).getIntersection (m);
    g.setColour (col::select.withAlpha (0.15f)); g.fillRect (v);
    g.setColour (col::select.withAlpha (0.9f)); g.drawRect (v, 1.0f);
}

void PianoRoll::miniJump (juce::Point<float> pt)
{
    const auto m = miniRect();
    if (m.isEmpty()) return;
    float b0, b1; int p0, p1; miniBounds (b0, b1, p0, p1);
    const float beat = b0 + (pt.x - m.getX()) / m.getWidth() * (b1 - b0);
    const float pitch = (float) p0 + (m.getBottom() - pt.y) / m.getHeight() * (float) (p1 - p0);
    const auto r = rollArea();
    scrollX = std::max (0.0f, beat - r.getWidth() * 0.5f / zoomX);
    setPitchScroll ((float) topPitch - pitch - r.getHeight() * 0.5f / rowH);
    repaint();
}

bool PianoRoll::keyPressed (const juce::KeyPress& k)
{
    const auto m = k.getModifiers();
    auto targets = [&] { std::vector<int> t; if (sel.empty()) { for (int i = 0; i < (int) pat.notes.size(); ++i) t.push_back (i); } else t.assign (sel.begin(), sel.end()); return t; };
    if (k.isKeyCode (juce::KeyPress::deleteKey) || k.isKeyCode (juce::KeyPress::backspaceKey))
    {
        if (sel.empty()) return true;
        if (onBeginEdit) onBeginEdit();
        std::vector<sg::SeqNote> keep;
        for (int i = 0; i < (int) pat.notes.size(); ++i) if (! sel.count (i)) keep.push_back (pat.notes[(size_t) i]);
        pat.notes = keep; sel.clear(); changed(); return true;
    }
    if (m.isCommandDown() && k.getKeyCode() == 'A') { sel.clear(); for (int i = 0; i < (int) pat.notes.size(); ++i) sel.insert (i); repaint(); return true; }
    if (m.isCommandDown() && k.getKeyCode() == 'C') { clipboard.clear(); for (int i : sel) clipboard.push_back (pat.notes[(size_t) i]); return true; }
    if (m.isCommandDown() && (k.getKeyCode() == 'V' || k.getKeyCode() == 'D'))
    {
        std::vector<sg::SeqNote> src;
        if (k.getKeyCode() == 'D') { for (int i : sel) src.push_back (pat.notes[(size_t) i]); } else src = clipboard;
        if (src.empty()) return true;
        if (onBeginEdit) onBeginEdit();
        float lo = 1e9f, hi = 0; for (auto& n : src) { lo = std::min (lo, n.start); hi = std::max (hi, n.start + n.len); }
        const float span = k.getKeyCode() == 'D' ? std::ceil ((hi - lo) / std::max (0.0625f, snap > 0 ? snap : 0.25f)) * (snap > 0 ? snap : 0.25f) : 0.0f;
        const float shift = k.getKeyCode() == 'D' ? span : (playhead >= 0 ? 0.0f : 0.0f);
        sel.clear();
        for (auto n : src) { n.start += shift; pat.notes.push_back (n); sel.insert ((int) pat.notes.size() - 1); }
        float end = 0; for (auto& n : pat.notes) end = std::max (end, n.start + n.len);
        if (end > pat.lengthBeats) pat.lengthBeats = std::ceil (end / 4.0f) * 4.0f;
        changed(); return true;
    }
    if (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::downKey))
    {
        if (onBeginEdit) onBeginEdit();
        const int d = (k.isKeyCode (juce::KeyPress::upKey) ? 1 : -1) * (m.isShiftDown() ? 12 : 1);
        for (int i : targets()) pat.notes[(size_t) i].pitch = juce::jlimit (0, 127, pat.notes[(size_t) i].pitch + d);
        changed(); return true;
    }
    if (k.isKeyCode (juce::KeyPress::leftKey) || k.isKeyCode (juce::KeyPress::rightKey))
    {
        if (sel.empty()) return true;
        if (onBeginEdit) onBeginEdit();
        const float d = (k.isKeyCode (juce::KeyPress::rightKey) ? 1.0f : -1.0f) * (snap > 0 ? snap : 0.25f);
        for (int i : sel) pat.notes[(size_t) i].start = std::max (0.0f, pat.notes[(size_t) i].start + d);
        changed(); return true;
    }
    if (k.getKeyCode() == 'Q' && ! m.isCommandDown())
    {
        if (onBeginEdit) onBeginEdit();
        const float q = snap > 0 ? snap : 0.25f;
        for (int i : targets()) pat.notes[(size_t) i].start = std::round (pat.notes[(size_t) i].start / q) * q;
        changed(); return true;
    }
    if (k.isKeyCode (juce::KeyPress::escapeKey) && ! sel.empty()) { sel.clear(); repaint(); return true; }
    return false;
}

void PianoRoll::laneEdit (juce::Point<float> p, bool begin)
{
    const auto la = laneArea();
    const float v = juce::jlimit (0.0f, 1.0f, (la.getBottom() - 2.0f - p.y) / (la.getHeight() - 6.0f));
    const float x0 = begin || lanePrevX < 0 ? p.x - 3.0f : std::min (lanePrevX, p.x);
    const float x1 = begin || lanePrevX < 0 ? p.x + 3.0f : std::max (lanePrevX, p.x);
    bool any = false;
    for (int i = 0; i < (int) pat.notes.size(); ++i)
    {
        if (! sel.empty() && ! sel.count (i)) continue;
        auto& n = pat.notes[(size_t) i];
        const float x = beatToX (n.start);
        if (x < x0 - 4.0f || x > x1 + 4.0f) continue;
        // interpolate along the mouse sweep (draw a ramp)
        float vv = v;
        if (! begin && lanePrevX >= 0 && std::abs (p.x - lanePrevX) > 1.0f)
            vv = juce::jlimit (0.0f, 1.0f, juce::jmap (x, lanePrevX, p.x, lanePrevV, v));
        switch (lane)
        {
            case 0: n.vel = std::max (0.01f, vv); break;
            case 1: n.prob = vv; break;
            case 2: n.ratchet = 1 + (int) std::round (vv * 127.0f); break;
            default: n.slide = vv > 0.5f; break;
        }
        any = true;
    }
    lanePrevX = p.x; lanePrevV = v;
    if (any) changed();
}

//==============================================================================
//  Step lanes
//==============================================================================
static const char* kLaneNames[] = { "Gate", "Note", "Octave", "Velocity", "Length", "Chance", "Ratchet" };

int StepLanes::totalSteps() const
{
    return pat ? (int) std::clamp (std::ceil ((double) pat->lengthBeats / stepBeats - 1.0e-3), 1.0, (double) (INT32_MAX / 2)) : 16;
}

int StepLanes::numSteps() const { return std::min (64, totalSteps()); }

void StepLanes::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    const auto delta = std::abs (wheel.deltaX) > std::abs (wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
    if (delta != 0.0f)
    {
        firstStep = std::clamp (firstStep + (delta < 0.0f ? 16 : -16), 0, totalSteps() - numSteps());
        repaint();
    }
}

int StepLanes::noteAtStep (int s) const
{
    if (! pat) return -1;
    const float a = (float) s * stepBeats - 1.0e-3f, b = (float) (s + 1) * stepBeats - 1.0e-3f;
    for (int i = 0; i < (int) pat->notes.size(); ++i) if (pat->notes[(size_t) i].start >= a && pat->notes[(size_t) i].start < b) return i;
    return -1;
}

juce::Rectangle<float> StepLanes::laneRect (int lane) const
{
    auto r = getLocalBounds().toFloat().withTrimmedLeft (70.0f).withTrimmedBottom (20.0f).reduced (0.0f, 4.0f);
    const float gateH = 26.0f;
    if (lane == 0) return r.removeFromTop (gateH);
    r.removeFromTop (gateH + 6.0f);
    const float h = r.getHeight() / (float) (kLanes - 1);
    return { r.getX(), r.getY() + h * (float) (lane - 1), r.getWidth(), h - 6.0f };
}

void StepLanes::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    if (! pat) return;
    const int N = numSteps();
    firstStep = std::clamp (firstStep, 0, totalSteps() - N);
    g.setColour (col::textDim);
    g.setFont (uiFont (11.0f));
    g.drawText ("Steps " + juce::String (firstStep + 1) + "-" + juce::String (firstStep + N)
                    + " / " + juce::String (totalSteps()) + "   |   Wheel to scroll",
                getLocalBounds().removeFromBottom (20).reduced (6, 0), juce::Justification::centredLeft);
    std::array<int, 64> visibleNotes;
    visibleNotes.fill (-1);
    const float begin = firstStep * stepBeats - 1.0e-3f;
    const float end = (firstStep + N) * stepBeats - 1.0e-3f;
    for (size_t i = 0; i < pat->notes.size(); ++i)
    {
        const float start = pat->notes[i].start;
        if (start < begin || start >= end) continue;
        const int column = std::clamp ((int) ((start - begin) / stepBeats), 0, N - 1);
        if (visibleNotes[(size_t) column] < 0) visibleNotes[(size_t) column] = (int) i;
    }
    for (int lane = 0; lane < kLanes; ++lane)
    {
        const auto r = laneRect (lane);
        g.setColour (col::textDim); g.setFont (uiFont (11.0f, true));
        g.drawText (kLaneNames[lane], juce::Rectangle<float> (6.0f, r.getY(), 60.0f, std::min (r.getHeight(), 20.0f)), juce::Justification::centredLeft);
        const float w = r.getWidth() / (float) N;
        for (int column = 0; column < N; ++column)
        {
            const int s = firstStep + column;
            auto cell = juce::Rectangle<float> (r.getX() + (float) column * w + 1.0f, r.getY(), w - 2.0f, r.getHeight());
            const double beatPosition = s * (double) stepBeats;
            const bool beat = std::abs (beatPosition - std::round (beatPosition)) < 0.001;
            g.setColour ((beat ? col::panel2.brighter (0.06f) : col::panel2)); g.fillRoundedRectangle (cell, 2.0f);
            const int ni = visibleNotes[(size_t) column];
            const bool playing = playhead >= 0 && playhead >= (float) s * stepBeats && playhead < (float) (s + 1) * stepBeats;
            if (playing) { g.setColour (col::text.withAlpha (0.15f)); g.fillRoundedRectangle (cell, 2.0f); }
            if (ni < 0) continue;
            const auto& n = pat->notes[(size_t) ni];
            const int rel = n.pitch - basePitch;
            const int semi = ((rel % 12) + 12) % 12, oct = (int) std::floor ((float) rel / 12.0f);
            juce::Colour c = n.muted ? col::textDim.withAlpha (0.36f) : kNoteCol.withAlpha (0.4f + 0.6f * n.prob);
            g.setColour (c);
            switch (lane)
            {
                case 0: g.fillRoundedRectangle (cell.reduced (2.0f), 3.0f);
                        g.setColour (juce::Colours::black.withAlpha (0.8f)); g.setFont (uiFont (std::min (11.0f, w * 0.38f), true));
                        if (w > 18.0f) g.drawText (noteName (n.pitch), cell, juce::Justification::centred);
                        break;
                case 1: { const float h = cell.getHeight() * (float) (semi + 1) / 12.0f; g.fillRect (cell.withTop (cell.getBottom() - h));
                          g.setColour (juce::Colours::black.withAlpha (0.75f)); g.setFont (uiFont (std::min (10.0f, w * 0.35f), true));
                          { if (w > 16.0f) g.drawText (noteName (n.pitch).dropLastCharacters (1).trimCharactersAtEnd ("-"), cell.removeFromBottom (14.0f), juce::Justification::centred); } break; }
                case 2: { const float cy = cell.getCentreY(), hh = cell.getHeight() * 0.5f * (float) oct / 2.0f;
                          g.fillRect (juce::Rectangle<float> (cell.getX(), std::min (cy, cy - hh), cell.getWidth(), std::abs (hh) + 2.0f)); break; }
                case 3: g.fillRect (cell.withTop (cell.getBottom() - cell.getHeight() * n.vel)); break;
                case 4: g.fillRect (cell.withTop (cell.getBottom() - cell.getHeight() * juce::jlimit (0.0f, 1.0f, n.len / stepBeats / 4.0f))); break;
                case 5: g.fillRect (cell.withTop (cell.getBottom() - cell.getHeight() * n.prob)); break;
                case 6: for (int k = 0; k < std::min(n.ratchet,8); ++k) g.fillRect (cell.getX() + 2.0f, cell.getBottom() - (float) (k + 1) * cell.getHeight() / 8.0f + 1.0f, cell.getWidth() - 4.0f, cell.getHeight() / 8.0f - 2.0f); break;
                default: break;
            }
        }
    }
}

void StepLanes::mouseDown (const juce::MouseEvent& e)
{
    if (onBeginEdit) onBeginEdit();
    dragLane = -1;
    for (int l = 0; l < kLanes; ++l) if (laneRect (l).expanded (0, 3).contains (e.position)) dragLane = l;
    if (dragLane == 0)
    {
        const auto r = laneRect (0);
        const int s = (int) ((e.position.x - r.getX()) / r.getWidth() * (float) numSteps());
        gatePaint = noteAtStep (firstStep + s) < 0;
    }
    editAt (e.position, true, e.mods.isPopupMenu());
}

void StepLanes::mouseDrag (const juce::MouseEvent& e) { editAt (e.position, false, e.mods.isPopupMenu()); }

void StepLanes::editAt (juce::Point<float> p, bool, bool erase)
{
    if (! pat || dragLane < 0) return;
    const auto r = laneRect (dragLane);
    const int N = numSteps();
    const int column = (int) std::floor ((p.x - r.getX()) / r.getWidth() * (float) N);
    if (column < 0 || column >= N) return;
    const int s = firstStep + column;
    int ni = noteAtStep (s);
    if (dragLane == 0 || erase)
    {
        if ((! gatePaint || erase) && ni >= 0) pat->notes.erase (pat->notes.begin() + ni);
        else if (gatePaint && ! erase && ni < 0)
        {
            sg::SeqNote n; n.start = (float) s * stepBeats; n.len = stepBeats; n.pitch = basePitch; n.vel = 0.8f;
            pat->notes.push_back (n);
        }
        if (onChange) onChange();
        repaint();
        return;
    }
    if (ni < 0)
    {
        sg::SeqNote n; n.start = (float) s * stepBeats; n.len = stepBeats; n.pitch = basePitch; n.vel = 0.8f;
        pat->notes.push_back (n); ni = (int) pat->notes.size() - 1;
    }
    auto& n = pat->notes[(size_t) ni];
    const float v = juce::jlimit (0.0f, 1.0f, (r.getBottom() - p.y) / r.getHeight());
    const int rel = n.pitch - basePitch;
    const int semi = ((rel % 12) + 12) % 12, oct = (int) std::floor ((float) rel / 12.0f);
    switch (dragLane)
    {
        case 1: n.pitch = juce::jlimit (0, 127, basePitch + oct * 12 + juce::jlimit (0, 11, (int) (v * 12.0f))); break;
        case 2: n.pitch = juce::jlimit (0, 127, basePitch + semi + 12 * juce::jlimit (-2, 2, (int) std::round ((v - 0.5f) * 4.0f))); break;
        case 3: n.vel = std::max (0.01f, v); break;
        case 4: n.len = stepBeats * std::max (0.1f, v * 4.0f); break;
        case 5: n.prob = v; break;
        case 6: n.ratchet = 1 + juce::jlimit (0, 7, (int) (v * 8.0f)); break;
        default: break;
    }
    if (onChange) onChange();
    repaint();
}

//==============================================================================
//  Editor shell
//==============================================================================
SequencerEditor::SequencerEditor (SpectraGridProcessor& p) : proc (p), settingsPanel(p)
{
    addAndMakeVisible (roll);
    addChildComponent (steps);
    addAndMakeVisible(settingsBtn);
    addChildComponent(settingsPanel);
    settingsBtn.setClickingTogglesState(true);
    settingsBtn.setTooltip("Show playback, swing, humanization and generation parameters");
    settingsBtn.onClick=[this]{settingsPanel.setVisible(settingsBtn.getToggleState());resized();};
    settingsPanel.cellW=86; settingsPanel.cellH=78;
    settingsBtn.setToggleState(true,juce::dontSendNotification); settingsPanel.setVisible(true);
    steps.pat = &roll.pat;
    for (auto* b : { &rollBtn, &stepBtn, &drawBtn, &selBtn, &genBtn, &toolBtn, &importBtn, &exportBtn, &closeBtn }) addAndMakeVisible (b);
    for (auto* c : { &snapBox, &lenBox, &laneBox, &playBox, &outputBox, &gridBox, &scaleBox, &rootBox }) addAndMakeVisible (c);
    playBox.setTooltip ("Connect Clock for external pulses. All other modes require Run high. Reset returns to the start.");
    outputBox.setTooltip ("Choose patch signals, generated MIDI, or generated MIDI plus the grid's voices.");
    rollBtn.setClickingTogglesState (true); stepBtn.setClickingTogglesState (true);
    rollBtn.setRadioGroupId (811); stepBtn.setRadioGroupId (811);
    rollBtn.setToggleState (true, juce::dontSendNotification);
    drawBtn.setClickingTogglesState (true); selBtn.setClickingTogglesState (true);
    drawBtn.setRadioGroupId (812); selBtn.setRadioGroupId (812);
    drawBtn.setToggleState (true, juce::dontSendNotification);
    rollBtn.onClick = [this] { roll.setVisible (true); steps.setVisible (false); resized(); };
    stepBtn.onClick = [this] { roll.setVisible (false); steps.setVisible (true); resized(); };
    drawBtn.onClick = [this] { roll.drawTool = true; };
    selBtn.onClick = [this] { roll.drawTool = false; };
    drawBtn.setTooltip ("Draw: click empty space to add notes, drag to move, drag the right edge to resize, right-click deletes");
    selBtn.setTooltip ("Select: drag a marquee (Shift adds, Ctrl toggles); Alt-drag duplicates");

    const char* snaps[] = { "Snap 1/4", "Snap 1/8", "Snap 1/16", "Snap 1/32", "Snap 1/8T", "Snap 1/16T", "Snap off" };
    for (int i = 0; i < 7; ++i) snapBox.addItem (snaps[i], i + 1);
    snapBox.setSelectedId (3, juce::dontSendNotification);
    snapBox.onChange = [this]
    {
        const float v[] = { 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 0.0f };
        roll.snap = v[juce::jlimit (0, 6, snapBox.getSelectedId() - 1)]; roll.repaint();
    };
    const int lens[] = { 1, 2, 4, 8, 16, 32, 64 };
    const char* lenNames[] = { "1 beat", "2 beats", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars" };
    for (int i = 0; i < 7; ++i) lenBox.addItem (lenNames[i], lens[i]);
    lenBox.setEditableText (true);
    lenBox.setTooltip ("Pattern length in beats. Type a length or choose a preset.");
    lenBox.onChange = [this]
    {
        const int preset = lenBox.getSelectedId();
        const float length = preset > 0 ? (float) preset : lenBox.getText().getFloatValue();
        if (std::isfinite (length) && length >= 0.25f && length <= (float) (INT32_MAX / 32)
            && length != roll.pat.lengthBeats)
        {
            proc.pushUndo ("Pattern length");
            roll.pat.lengthBeats = length;
            push(); roll.centreOnNotes(); repaint();
        }
        lenBox.setText (juce::String (roll.pat.lengthBeats, 2) + " beats", juce::dontSendNotification);
    };
    for (auto* l : { "Velocity", "Probability", "Ratchet", "Slide" }) laneBox.addItem (juce::String ("Lane: ") + l, laneBox.getNumItems() + 1);
    laneBox.setSelectedId (1, juce::dontSendNotification);
    laneBox.onChange = [this] { roll.lane = laneBox.getSelectedId() - 1; roll.repaint(); };

    auto bindChoice = [this] (juce::ComboBox& box, int param)
    {
        box.onChange = [this, &box, param]
        {
            if (auto* n = node())
            {
                if (box.getSelectedId() <= 0) return;
                proc.pushUndo ("Sequencer settings");
                n->setParam (param, (float) (box.getSelectedId() - 1));
                ++proc.patchVersion;
                roll.scaleMask = kScaleMasksUI[juce::jlimit (0, 9, n->pi (sg::SequencerNode::pScale))];
                roll.root = n->pi (sg::SequencerNode::pRoot);
                steps.stepBeats = n->gridBeats();
                roll.repaint(); steps.repaint();
            }
        };
    };
    bindChoice (playBox, sg::SequencerNode::pPlay);
    bindChoice (outputBox, sg::SequencerNode::pOutput);
    bindChoice (gridBox, sg::SequencerNode::pGrid);
    bindChoice (scaleBox, sg::SequencerNode::pScale);
    bindChoice (rootBox, sg::SequencerNode::pRoot);

    roll.onBeginEdit = [this] { proc.pushUndo ("sequence"); };
    roll.onChange = [this] { push(); };
    steps.onBeginEdit = [this] { proc.pushUndo ("steps"); };
    steps.onChange = [this] { push(); roll.repaint(); };

    genBtn.onClick = [this]
    {
        juce::PopupMenu m;
        m.addItem (11, "Intelligent Melody - Strict Harmony");
        m.addItem (12, "Intelligent Chords - Strict Harmony");
        m.addSeparator();
        m.addItem (1, "Random melody (in scale)"); m.addItem (2, "Acid line (slides + accents)"); m.addItem (3, "Arp: up / down chord");
        m.addItem (4, "Euclidean rhythm 5/16"); m.addItem (5, "Euclidean rhythm 7/16"); m.addItem (6, "Chord progression I-V-vi-IV");
        m.addItem (7, "Octave bass"); m.addItem (8, "Trance gate 16ths"); m.addItem (9, "Variation of current (mutate 25%)"); m.addItem (10, "Demo pattern");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (genBtn), [safe = juce::Component::SafePointer<SequencerEditor> (this)] (int r) { if (safe && r > 0) safe->generate (r); });
    };
    toolBtn.onClick = [this]
    {
        juce::PopupMenu m;
        m.addSectionHeader (roll.sel.empty() ? "Apply to: all notes" : "Apply to: " + juce::String ((int) roll.sel.size()) + " selected");
        m.addItem (1, "Quantize start (Q)"); m.addItem (2, "Quantize length"); m.addItem (3, "Legato"); m.addItem (4, "Reverse");
        m.addItem (5, "Invert pitches"); m.addSeparator();
        m.addItem (19, "Chop at grid"); m.addItem (20, "Glue touching notes");
        m.addItem (21, "Strum chords"); m.addItem (22, "Staccato (50%)");
        m.addItem (27, "Flam (1/32 beat grace note)");
        juce::PopupMenu ops;
        ops.addItem(28,"Repeat x8"); ops.addItem(29,"Repeat x16"); ops.addItem(30,"Repeat x32"); ops.addItem(31,"Repeat x128");
        ops.addItem(32,"Every second loop"); ops.addItem(33,"Every fourth loop"); ops.addItem(34,"If previous played"); ops.addItem(35,"If previous skipped"); ops.addItem(36,"Velocity spread 20%"); ops.addItem(37,"Reset operators");
        ops.addItem(60,"Timing spread 50%");ops.addItem(61,"Length spread 50%");ops.addItem(62,"Octave variation");ops.addItem(63,"Repeat gate 25%");ops.addItem(64,"Repeat gate 90%");
        m.addSubMenu("Note Operators",ops);
        juce::PopupMenu expr; expr.addItem(38,"Pitch rise +2 st");expr.addItem(39,"Pitch fall -2 st");expr.addItem(40,"Pitch arch +2 st");expr.addItem(41,"Clear pitch expression");
        m.addSubMenu("Pitch Expression (signal output)",expr);
        m.addItem (23, "Mute notes"); m.addItem (24, "Unmute notes"); m.addSeparator();
        m.addItem (25, "Pattern playback: Loop");
        m.addItem (26, "Pattern playback: One Shot");
        m.addSeparator();
        m.addItem (6, "Transpose +1"); m.addItem (7, "Transpose -1"); m.addItem (8, "Octave up"); m.addItem (9, "Octave down");
        m.addItem (18, "Snap pitches to scale"); m.addSeparator();
        m.addItem (10, "Duplicate pattern (double length)"); m.addItem (11, "Double speed"); m.addItem (12, "Half speed"); m.addSeparator();
        m.addItem (13, "Humanize velocity"); m.addItem (14, "Randomize probability"); m.addItem (15, "Add ratchets (random)"); m.addItem (16, "Remove duplicates");
        m.addSeparator(); m.addItem (17, "Clear all notes");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (toolBtn), [safe = juce::Component::SafePointer<SequencerEditor> (this)] (int r) { if (safe && r > 0) safe->tool (r); });
    };
    importBtn.onClick = [this] { importMidi(); };
    exportBtn.onClick = [this] { exportMidi(); };
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    startTimerHz (30);
}

SequencerEditor::~SequencerEditor() { stopTimer(); }

sg::SequencerNode* SequencerEditor::node()
{
    if (auto* n = proc.patch.find (nodeId)) return dynamic_cast<sg::SequencerNode*> (n->node.get());
    return nullptr;
}

bool SequencerEditor::open (int id)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (id);
    if (! n || n->node->spec.editor != "sequencer") return false;
    nodeId = id;
    title = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
    auto fill = [] (juce::ComboBox& b, const sg::ParamSpec& ps, int value)
    {
        b.clear (juce::dontSendNotification);
        for (int i = 0; i < (int) ps.choices.size(); ++i) b.addItem (ps.choices[(size_t) i], i + 1);
        b.setSelectedId (value + 1, juce::dontSendNotification);
    };
    const auto& sp = n->node->spec;
    using P=sg::SequencerNode;
    patternNode=n->node;
    settingsPanel.setNode(id, {{"Playback",{P::pSpeed,P::pDirection,P::pSwing,P::pRepeat,P::pGate},col::accent},
                               {"Pitch",{P::pTranspose,P::pOctJump,P::pKeyFollow,P::pChord,P::pStrum},col::accent2},
                               {"Performance",{P::pVelScale,P::pHumTime,P::pHumVel,P::pDensity,P::pRatchetDecay,P::pSeed},col::warn},
                               {"__hidden__",{P::pPlay,P::pGrid,P::pScale,P::pRoot,P::pOutput},{}}}, "Sequencer settings");
    fill (playBox, sp.params[sg::SequencerNode::pPlay], n->node->pi (sg::SequencerNode::pPlay));
    fill (outputBox, sp.params[sg::SequencerNode::pOutput], n->node->pi (sg::SequencerNode::pOutput));
    fill (gridBox, sp.params[sg::SequencerNode::pGrid], n->node->pi (sg::SequencerNode::pGrid));
    fill (scaleBox, sp.params[sg::SequencerNode::pScale], n->node->pi (sg::SequencerNode::pScale));
    fill (rootBox, sp.params[sg::SequencerNode::pRoot], n->node->pi (sg::SequencerNode::pRoot));
    pull();
    resized();
    roll.centreOnNotes();
    repaint();
    return true;
}

void SequencerEditor::pull()
{
    if (auto* n = node())
    {
        roll.pat = n->getPattern();
        lastPatternRevision=n->patternRevision();
        roll.sel.clear();
        roll.scaleMask = kScaleMasksUI[juce::jlimit (0, 9, n->pi (sg::SequencerNode::pScale))];
        roll.root = n->pi (sg::SequencerNode::pRoot);
        steps.stepBeats = n->gridBeats();
        int lo = 127; for (auto& nt : roll.pat.notes) lo = std::min (lo, nt.pitch);
        steps.basePitch = lo <= 127 && ! roll.pat.notes.empty() ? lo - ((lo - roll.root) % 12 + 12) % 12 : 48 + roll.root;
        lenBox.setText (juce::String (roll.pat.lengthBeats, 2) + " beats", juce::dontSendNotification);
    }
}

void SequencerEditor::push()
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = node()) { n->setPattern (roll.pat); lastPatternRevision=n->patternRevision(); ++proc.patchVersion; }
    lenBox.setText (juce::String (roll.pat.lengthBeats, 2) + " beats", juce::dontSendNotification);
}

void SequencerEditor::timerCallback()
{
    if (! isShowing()) return;
    float ph = -1;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = node())
        {
            ph = n->uiPlayhead();
            if (auto* entry=proc.patch.find(nodeId);entry &&
                (entry->node!=patternNode.lock() || n->patternRevision()!=lastPatternRevision))
            {
                // Presets, import and undo can replace the pattern (or the node) while
                // this editor remains open. Never leave stale notes on screen.
                patternNode=entry->node;
                pull(); roll.repaint(); steps.repaint();
            }
            const auto sync = [n] (juce::ComboBox& box, int param)
            {
                const int id = n->pi (param) + 1;
                if (id == box.getSelectedId()) return false;
                box.setSelectedId (id, juce::dontSendNotification);
                return true;
            };
            sync (playBox, sg::SequencerNode::pPlay);
            sync (outputBox, sg::SequencerNode::pOutput);
            const bool gridChanged = sync (gridBox, sg::SequencerNode::pGrid);
            const bool scaleChanged = sync (scaleBox, sg::SequencerNode::pScale);
            const bool rootChanged = sync (rootBox, sg::SequencerNode::pRoot);
            if (gridChanged || scaleChanged || rootChanged)
            {
                roll.scaleMask = kScaleMasksUI[juce::jlimit (0, 9, n->pi (sg::SequencerNode::pScale))];
                roll.root = n->pi (sg::SequencerNode::pRoot);
                steps.stepBeats = n->gridBeats();
                roll.repaint(); steps.repaint();
            }
        }
        else { if (onClose) onClose(); return; }
    }
    if (std::abs (ph - roll.playhead) > 1.0e-4f) { roll.playhead = ph; steps.playhead = ph; roll.repaint(); steps.repaint(); }
}

static int snapToScale (int p, uint16_t mask, int root)
{
    return sg::musicalscale::nearest(p,mask,root,0,127);
}

void SequencerEditor::generate (int which)
{
    if (which == 11 || which == 12)
    {
        sg::SeqPattern candidate;
        if (!sg::musical::generate (candidate, roll.pat.lengthBeats, roll.root, roll.scaleMask,
                                    which == 12, (unsigned) juce::Random::getSystemRandom().nextInt(), steps.stepBeats))
        {
            proc.postNotice ("Strict Harmony: choose a scale with a major or minor tonic triad and a pattern up to 1024 bars.");
            return;
        }
        proc.pushUndo ("Intelligent musical generation");
        roll.pat = std::move (candidate); roll.sel.clear(); roll.centreOnNotes();
        push(); roll.repaint(); steps.repaint(); return;
    }
    proc.pushUndo ("generate");
    auto& r = juce::Random::getSystemRandom();
    auto& pat = roll.pat;
    const uint16_t mask = roll.scaleMask == 0xFFF ? (uint16_t) 0x4A9 : roll.scaleMask;   // chromatic -> minor pentatonic
    const int root = roll.root, base = 48 + root;
    const float step = steps.stepBeats > 0 ? steps.stepBeats : 0.25f;
    const double requested = std::ceil ((double) pat.lengthBeats / step - 1.0e-5);
    if (which <= 8 && requested > 1048576.0)
    {
        proc.postNotice ("Generator needs more than 1,048,576 steps. Shorten the pattern or increase the grid division.");
        return;
    }
    const int N = (int) std::clamp (requested, 1.0, 1048576.0);
    auto addN = [&] (float st, float len, int p, float vel, float prob = 1.0f, int rat = 1, bool slide = false)
    {
        sg::SeqNote n; n.start = st; n.len = len; n.pitch = juce::jlimit (0, 127, p); n.vel = vel; n.prob = prob; n.ratchet = rat; n.slide = slide;
        pat.notes.push_back (n);
    };
    auto euclid = [&] (int hits)
    {
        pat.notes.clear();
        for (int i = 0; i < N; ++i) if (((i * hits) % N) < hits) addN ((float) i * step, step * 0.9f, base + 12, 0.75f + 0.25f * (i == 0));
    };
    if (which != 9) pat.notes.clear();
    switch (which)
    {
        case 1: { int p = base + 12;
                  for (int i = 0; i < N; ++i) { if (r.nextFloat() < 0.25f) continue; p = snapToScale (juce::jlimit (base, base + 24, p + r.nextInt (9) - 4), mask, root);
                      addN ((float) i * step, step * (r.nextFloat() < 0.2f ? 2.0f : 0.9f), p, 0.55f + 0.45f * r.nextFloat()); } break; }
        case 2: for (int i = 0; i < N; ++i)
                {
                    if (r.nextFloat() < 0.2f) continue;
                    const int p = snapToScale (base + (r.nextFloat() < 0.3f ? 12 : 0) + r.nextInt (8), mask, root);
                    addN ((float) i * step, step * 0.85f, p, r.nextFloat() < 0.3f ? 1.0f : 0.6f, 1.0f, 1, r.nextFloat() < 0.25f);
                } break;
        case 3: { const int chord[] = { 0, 3, 7, 12, 15, 12, 7, 3 };
                  { for (int i = 0; i < N; ++i) addN ((float) i * step, step * 0.8f, snapToScale (base + 12 + chord[i % 8], mask, root), i % 4 == 0 ? 0.95f : 0.7f); } break; }
        case 4: euclid (5); break;
        case 5: euclid (7); break;
        case 6: { const int degrees[4][3] = { { 0, 4, 7 }, { 7, 11, 14 }, { 9, 12, 16 }, { 5, 9, 12 } };
                  const float bar = pat.lengthBeats / 4.0f;
                  for (int c = 0; c < 4; ++c) for (int k = 0; k < 3; ++k) addN ((float) c * bar, bar * 0.98f, base + 12 + degrees[c][k], 0.7f);
                  break; }
        case 7: for (int i = 0; i < N; ++i) addN ((float) i * step, step * 0.7f, base - 12 + (i % 2 ? 12 : 0), i % 2 ? 0.65f : 0.95f); break;
        case 8: for (int i = 0; i < N; ++i) addN ((float) i * step, step * 0.5f, base + 12, i % 4 == 0 ? 1.0f : 0.6f, i % 4 == 0 ? 1.0f : 0.85f); break;
        case 9: for (auto& n : pat.notes)
                {
                    if (r.nextFloat() > 0.25f) continue;
                    switch (r.nextInt (4))
                    {
                        case 0: n.pitch = snapToScale (n.pitch + r.nextInt (7) - 3, mask, root); break;
                        case 1: n.vel = juce::jlimit (0.2f, 1.0f, n.vel + r.nextFloat() * 0.4f - 0.2f); break;
                        case 2: n.ratchet = n.ratchet > 1 ? 1 : 2 + r.nextInt (2); break;
                        default: n.pitch += r.nextBool() ? 12 : -12; break;
                    }
                } break;
        default: pat = sg::SequencerNode::demoPattern(); break;
    }
    roll.sel.clear();
    push();
    roll.repaint(); steps.repaint();
}

void SequencerEditor::tool (int which)
{
    if (which == 25 || which == 26)
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* seq = node())
        {
            proc.pushUndo ("Pattern playback");
            seq->setParam (sg::SequencerNode::pRepeat, (float) (which - 25));
            ++proc.patchVersion;
        }
        return;
    }
    proc.pushUndo ("tool");
    auto& pat = roll.pat;
    std::vector<int> t;
    if (roll.sel.empty()) { for (int i = 0; i < (int) pat.notes.size(); ++i) t.push_back (i); } else t.assign (roll.sel.begin(), roll.sel.end());
    const float q = roll.snap > 0 ? roll.snap : 0.25f;
    auto& r = juce::Random::getSystemRandom();
    switch (which)
    {
        case 1: for (int i : t) pat.notes[(size_t) i].start = std::round (pat.notes[(size_t) i].start / q) * q; break;
        case 2: for (int i : t) pat.notes[(size_t) i].len = std::max (q, std::round (pat.notes[(size_t) i].len / q) * q); break;
        case 3: { std::vector<int> s = t; std::sort (s.begin(), s.end(), [&] (int a, int b) { return pat.notes[(size_t) a].start < pat.notes[(size_t) b].start; });
                  for (size_t k = 0; k < s.size(); ++k)
                  {
                      auto& n = pat.notes[(size_t) s[k]];
                      float next = pat.lengthBeats;
                      for (size_t j = k + 1; j < s.size(); ++j) if (pat.notes[(size_t) s[j]].start > n.start + 1.0e-3f) { next = pat.notes[(size_t) s[j]].start; break; }
                      n.len = std::max (1.0f / 64.0f, next - n.start);
                  } break; }
        case 4: for (int i : t) { auto& n = pat.notes[(size_t) i]; n.start = std::max (0.0f, pat.lengthBeats - n.start - n.len); } break;
        case 5: { int lo = 127, hi = 0; for (int i : t) { lo = std::min (lo, pat.notes[(size_t) i].pitch); hi = std::max (hi, pat.notes[(size_t) i].pitch); }
                  { for (int i : t) pat.notes[(size_t) i].pitch = lo + hi - pat.notes[(size_t) i].pitch; } break; }
        case 6: case 7: case 8: case 9: { const int d = which == 6 ? 1 : which == 7 ? -1 : which == 8 ? 12 : -12;
                  { for (int i : t) pat.notes[(size_t) i].pitch = juce::jlimit (0, 127, pat.notes[(size_t) i].pitch + d); } break; }
        case 18: for (int i : t) pat.notes[(size_t) i].pitch = snapToScale (pat.notes[(size_t) i].pitch, roll.scaleMask, roll.root); break;
        case 10: { const auto copy = pat.notes; for (auto n : copy) { n.start += pat.lengthBeats; pat.notes.push_back (n); }
                   pat.lengthBeats *= 2.0f; break; }
        case 11: { for (auto& n : pat.notes) { n.start *= 0.5f; n.len *= 0.5f; } } pat.lengthBeats = std::max (1.0f, pat.lengthBeats * 0.5f); break;
        case 12: { for (auto& n : pat.notes) { n.start *= 2.0f; n.len *= 2.0f; } } pat.lengthBeats *= 2.0f; break;
        case 13: for (int i : t) pat.notes[(size_t) i].vel = juce::jlimit (0.05f, 1.0f, pat.notes[(size_t) i].vel + (r.nextFloat() - 0.5f) * 0.3f); break;
        case 14: for (int i : t) pat.notes[(size_t) i].prob = 0.5f + 0.5f * r.nextFloat(); break;
        case 15: for (int i : t) pat.notes[(size_t) i].ratchet = r.nextFloat() < 0.3f ? 2 + r.nextInt (3) : 1; break;
        case 16: { std::vector<sg::SeqNote> keep;
                   for (auto& n : pat.notes)
                       if (std::none_of (keep.begin(), keep.end(), [&] (const sg::SeqNote& k) { return k.pitch == n.pitch && std::abs (k.start - n.start) < 1.0e-3f; })) keep.push_back (n);
                   pat.notes = keep; roll.sel.clear(); break; }
        case 17: pat.notes.clear(); roll.sel.clear(); break;
        case 27:
        {
            if (pat.notes.size() + t.size() > 1048576u) return;
            for (int i : t)
            {
                auto grace = pat.notes[(size_t) i];
                constexpr float gap = 1.f / 32.f;
                if (grace.start < gap || grace.muted) continue;
                grace.start -= gap; grace.len = gap * .5f;
                grace.vel *= .45f; grace.ratchet = 1; grace.slide = false;
                pat.notes.push_back (grace);
            }
            roll.sel.clear(); break;
        }
        case 19:
        {
            const float grid = std::max (q, 1.0f / 960.0f);
            double slices = 0.0;
            for (int i : t) slices += std::max (1.0, std::ceil ((double) pat.notes[(size_t) i].len / grid));
            if (slices > 1048576.0) { proc.postNotice ("Chop would create more than 1,048,576 notes. Use a larger grid division."); return; }
            for (int i : t)
            {
                const auto note = pat.notes[(size_t) i];
                if (note.len <= grid + 1.0e-5f) continue;
                pat.notes[(size_t) i].len = grid;
                pat.notes[(size_t) i].ratchet = 1;
                for (float offset = grid; offset < note.len - 1.0e-5f;)
                {
                    auto slice = note;
                    slice.start += offset;
                    slice.len = std::min (grid, note.len - offset);
                    slice.ratchet = 1;
                    pat.notes.push_back (slice);
                    const float next = offset + grid;
                    if (next == offset) break;
                    offset = next;
                }
            }
            roll.sel.clear();
            break;
        }
        case 20:
        {
            std::sort (t.begin(), t.end(), [&] (int a, int b)
            {
                const auto& first = pat.notes[(size_t) a];
                const auto& second = pat.notes[(size_t) b];
                return first.pitch != second.pitch ? first.pitch < second.pitch : first.start < second.start;
            });
            std::vector<bool> removed (pat.notes.size(), false);
            int previous = -1;
            for (int i : t)
            {
                const auto& current = pat.notes[(size_t) i];
                if (previous >= 0)
                {
                    auto& last = pat.notes[(size_t) previous];
                    if (last.pitch == current.pitch && last.muted == current.muted
                        && std::abs (last.start + last.len - current.start) <= 1.0f / 960.0f)
                    {
                        last.len = current.start + current.len - last.start;
                        removed[(size_t) i] = true;
                        continue;
                    }
                }
                previous = i;
            }
            size_t index = 0;
            std::erase_if (pat.notes, [&] (const auto&) { return removed[index++]; });
            roll.sel.clear();
            break;
        }
        case 21:
        {
            std::stable_sort (t.begin(), t.end(), [&] (int a, int b) { return pat.notes[(size_t) a].start < pat.notes[(size_t) b].start; });
            for (auto first = t.begin(); first != t.end();)
            {
                const float start = pat.notes[(size_t) *first].start;
                auto end = first + 1;
                while (end != t.end() && pat.notes[(size_t) *end].start - start <= 1.0f / 960.0f) ++end;
                std::stable_sort (first, end, [&] (int a, int b) { return pat.notes[(size_t) a].pitch < pat.notes[(size_t) b].pitch; });
                const float spacing = std::min (q * 0.25f, std::max (0.0f, pat.lengthBeats - start) * 0.5f)
                                      / (float) std::max<std::ptrdiff_t> (1, end - first - 1);
                for (auto i = first; i != end; ++i) pat.notes[(size_t) *i].start += spacing * (float) (i - first);
                first = end;
            }
            break;
        }
        case 22:
            for (int i : t) pat.notes[(size_t) i].len *= 0.5f;
            break;
        case 60: case 61: case 62: case 63: case 64: case 28: case 29: case 30: case 31: case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: case 40: case 41:
            for(int i:t){auto& n=pat.notes[(size_t)i]; switch(which){
            case 60:n.timingSpread=.5f;break;case 61:n.lengthSpread=.5f;break;case 62:n.pitchOctaves=1;break;case 63:n.repeatGate=.25f;break;case 64:n.repeatGate=.9f;break;case 28:n.ratchet=8;break;case 29:n.ratchet=16;break;case 30:n.ratchet=32;break;case 31:n.ratchet=128;break;
            case 32:n.every=2;n.phase=0;break;case 33:n.every=4;n.phase=0;break;case 34:n.condition=1;break;case 35:n.condition=2;break;
            case 36:n.velocitySpread=.2f;break;case 37:n.every=1;n.phase=n.condition=0;n.velocitySpread=0;n.ratchet=1;n.prob=1;n.timingSpread=n.lengthSpread=0;n.pitchOctaves=0;n.repeatGate=.7f;break;
            case 38:n.pitchMid=1;n.pitchEnd=2;break;case 39:n.pitchMid=-1;n.pitchEnd=-2;break;case 40:n.pitchMid=2;n.pitchEnd=0;break;case 41:n.pitchMid=n.pitchEnd=0;break;}}
            break;
        case 23: case 24:
            for (int i : t) pat.notes[(size_t) i].muted = which == 23;
            break;
        default: break;
    }
    push();
    roll.centreOnNotes();
    roll.repaint(); steps.repaint();
}

void SequencerEditor::exportMidi()
{
    const auto tmp = makeMidi();
    if (!tmp.existsAsFile()) { juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"MIDI export","Export failed or MPE channel limit exceeded. Try MIDI mode."); return; }
    chooser = std::make_unique<juce::FileChooser> ("Export MIDI", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (tmp.getFileName()), "*.mid");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [tmp] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f != juce::File()) tmp.copyFileTo (f.withFileExtension ("mid"));
    });
}

void SequencerEditor::importMidi()
{
    chooser = std::make_unique<juce::FileChooser> ("Import MIDI", juce::File(), "*.mid;*.midi");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
    {
        if (fc.getResult().existsAsFile() && importMidiFileIntoNode (proc, nodeId, fc.getResult())) { const juce::ScopedLock sl (proc.patchLock); pull(); roll.centreOnNotes(); repaint(); roll.repaint(); }
    });
}

void SequencerEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::panel);
    g.setColour (col::text); g.setFont (uiFont (15.0f, true));
    g.drawFittedText(title,12,4,juce::jmax(1,settingsBtn.getX()-18),22,juce::Justification::centredLeft,1,.75f);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    g.drawFittedText(juce::String((int)roll.pat.notes.size())+" notes - "+fmt(roll.pat.lengthBeats/4.f,2)+" bars",12,26,juce::jmax(1,settingsBtn.getX()-18),juce::jmax(14,settingsBtn.getBottom()-26),juce::Justification::centredLeft,1,.75f);
    // MIDI drag handle
    auto d = dragArea.toFloat();
    g.setColour (dragHot ? col::accent.withAlpha (0.35f) : col::panel2); g.fillRoundedRectangle (d, 5.0f);
    g.setColour (col::accent); g.drawRoundedRectangle (d.reduced (0.5f), 5.0f, 1.0f);
    for (int i = 0; i < 3; ++i) g.fillRect (d.getX() + 8.0f, d.getCentreY() - 5.0f + (float) i * 4.0f, 10.0f, 2.0f);
    g.setFont (uiFont (11.5f, true));
    g.drawText (mpeExport ? "Drag MPE" : "Drag MIDI", d.withTrimmedLeft (22.0f), juce::Justification::centredLeft);
}

void SequencerEditor::resized()
{
    auto r=getLocalBounds().reduced(8,4);
    const float scale=juce::jmax(1.f,textScaleRef());
    const int rowH=juce::jmax(32,juce::roundToInt(31.f*scale));
    auto header=r.removeFromTop(juce::jmax(46,rowH));
    closeBtn.setBounds(header.removeFromRight(juce::jmin(100,header.getWidth())).reduced(2,3));
    modulePresetsButton.setBounds(header.removeFromRight(juce::jmin(178,header.getWidth())).reduced(2,3));
    settingsBtn.setBounds(header.removeFromRight(juce::jmin(116,header.getWidth())).reduced(2,3));
    int x=r.getX(), y=r.getY();
    auto next=[&](int natural){
        const int w=juce::jmin(r.getWidth(),juce::roundToInt(natural*scale*.9f));
        if(x!=r.getX() && x+w>r.getRight()){ x=r.getX(); y+=rowH; }
        auto item=juce::Rectangle<int>(x,y,w,rowH).reduced(2,2);
        x+=w;return item;
    };
    auto place=[&](juce::Component& c,int natural){c.setBounds(next(natural));};
    place(rollBtn,100);place(stepBtn,76);place(drawBtn,62);place(selBtn,70);
    place(snapBox,116);place(lenBox,108);place(genBtn,96);place(toolBtn,78);
    place(importBtn,106);place(exportBtn,106);dragArea=next(120);
    place(playBox,168);place(outputBox,174);place(gridBox,96);place(scaleBox,150);place(rootBox,78);
    laneBox.setVisible(roll.isVisible());
    if(laneBox.isVisible()) place(laneBox,174); else laneBox.setBounds({});
    r.setTop(juce::jmin(r.getBottom(),y+rowH+4));
    r.reduce(2,2);
    if(settingsPanel.isVisible()){
        const int h=productlayout::fittedPanelHeight(r.getHeight(),settingsPanel.idealHeight(r.getWidth()),38);
        settingsPanel.setBounds(r.removeFromBottom(h));
        if(h>0) r.removeFromBottom(6);
    }
    roll.setBounds(r);steps.setBounds(r);
}

void SequencerEditor::mouseDown (const juce::MouseEvent& e) {
    dragHot=dragArea.contains(e.getPosition()); repaint(dragArea);
    if(dragHot && e.mods.isPopupMenu()) { dragHot=false; juce::PopupMenu m;
        m.addItem(1,"MIDI (compatible / Auto fallback)",true,!mpeExport); m.addItem(2,"MPE (15 voices, pitch expression)",true,mpeExport);
        m.addItem(3,"Original pattern",true,!generatedExport); m.addItem(4,"Generated variation",true,generatedExport);
        m.addItem(5,"1 cycle",true,exportCycles==1); m.addItem(6,"8 cycles",true,exportCycles==8); m.addItem(7,"32 cycles",true,exportCycles==32); m.addItem(8,"128 cycles",true,exportCycles==128);
        juce::Component::SafePointer<SequencerEditor> safe(this); m.showMenuAsync(juce::PopupMenu::Options(),[safe](int id){if(auto* self=safe.getComponent()){if(id==1||id==2) self->mpeExport=id==2; if(id==3||id==4) self->generatedExport=id==4; if(id>=5&&id<=8) self->exportCycles=id==5?1:id==6?8:id==7?32:128; self->repaint();}});
    }
}
bool SequencerEditor::isInterestedInFileDrag(const juce::StringArray& files){for(auto& f:files) if(isMidiFile(f)) return true; return false;}
void SequencerEditor::filesDropped(const juce::StringArray& files,int,int){for(auto& f:files) if(isMidiFile(f)&&importMidiFileIntoNode(proc,nodeId,juce::File(f))){const juce::ScopedLock sl(proc.patchLock); pull(); roll.centreOnNotes(); repaint(); roll.repaint(); break;}}
juce::File SequencerEditor::makeMidi(){
    auto p=roll.pat; if(!roll.sel.empty()){p.notes.clear(); for(int i:roll.sel) if(i>=0 && i<int(roll.pat.notes.size())) p.notes.push_back(roll.pat.notes[size_t(i)]);}
    if(generatedExport){auto src=p; p.notes.clear(); p.lengthBeats=src.lengthBeats*exportCycles; bool previous=false; int seed=90210; float swing=0,grid=.25f,density=1;
        {const juce::ScopedLock sl(proc.patchLock); if(auto* n=node()){seed=n->pi(sg::SequencerNode::pSeed); swing=n->p(sg::SequencerNode::pSwing); grid=n->gridBeats(); density=n->p(sg::SequencerNode::pDensity);}}
        for(int cycle=0;cycle<exportCycles;++cycle) for(size_t i=0;i<src.notes.size()&&p.notes.size()<100000;++i){auto n=src.notes[i]; if(n.muted)continue; auto key=sg::gen::hash(uint32_t(seed)^sg::gen::hash(uint32_t(cycle))^sg::gen::hash(uint32_t(i))); bool play=sg::gen::occurs(n.every,n.phase,cycle)&&(n.condition==0||(n.condition==1)==previous)&&sg::gen::unit(key)<n.prob*density; previous=play; if(!play)continue;
            n.start+=cycle*src.lengthBeats+(int(n.start/std::max(.001f,grid))&1)*swing*grid*.5f+n.timingSpread*sg::gen::unit(key+3)*.06f; n.len*=1+n.lengthSpread*(sg::gen::unit(key+4)-.5f); n.vel=std::clamp(n.vel*(1+n.velocitySpread*(2*sg::gen::unit(key+1)-1)),.02f,1.f); if(n.pitchOctaves&&sg::gen::unit(key+7)<.25f)n.pitch=std::min(127,n.pitch+12); p.notes.push_back(n);
        }
    } else for(auto& n:p.notes)n.ratchet=1;
    return writeMidi(p,title,mpeExport);
}

void SequencerEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragHot || e.getDistanceFromDragStart() < 6) return;
    dragHot = false; repaint (dragArea);
    const auto f = makeMidi();
    if (!f.existsAsFile()) { juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"MIDI export","Export failed or MPE channel limit exceeded. Try MIDI mode."); return; }
    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
}

} // namespace sgui
