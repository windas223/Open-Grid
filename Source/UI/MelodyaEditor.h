#pragma once
#include <mutex>
#include "../Core/SGMelodya.h"
namespace sgui {
class MelodyaEditor final : public juce::Component, private juce::Timer {
    using Score=sg::melodya::Score;
    using Source=std::shared_ptr<const sg::SampleData>;
    SpectraGridProcessor& proc;
    int id, selected=-1, topKey=80, rows=36;
    Source original, current;
    Score score;
    double initial=0, zoom=1, offset=0, progress=0;
    float head=-1;
    void describe() {
        int lo=127,hi=0,poly=0;
        for(auto& e:score){lo=std::min(lo,e.note.pitch);hi=std::max(hi,e.note.pitch);poly+=e.poly;}
        rows=std::max(24,hi-lo+9); topKey=(hi+lo+rows)/2;
        status=score.empty()?juce::String(progress<1?"Analysing...":"No notes detected"):
            juce::String(poly==0?"Mono":poly==int(score.size())?"Poly":"Mono + Poly")+"   /   "+juce::String(int(score.size()))+" notes";
        if(progress<1) status<<"   "<<int(progress*100)<<"%";
        repaint();
    }
    juce::String status;
    juce::TextButton tune{"Center"}, reset{"Reset"}, apply{"Apply"}, mute{"Reduce"};
    struct Work {
        std::mutex guard;
        Score preview;
        double fraction=0;
        std::atomic<bool> cancel{false};
        Score notes;
        std::vector<float> l,r;
        bool rendering=false,failed=false;
        std::atomic<bool> done{false};
    };
    std::shared_ptr<Work> job;
    sg::SamplerNode* sampler() {
        auto* n=proc.patch.find(id);
        return n && n->node->spec.id=="melodya" ? dynamic_cast<sg::SamplerNode*>(n->node.get()) : nullptr;
    }
    void run(bool render) {
        auto w=std::make_shared<Work>();
        w->rendering=render;
        if(render) w->notes=score;
        job=w;
        status=render?"Rendering...":"Analysing...";
        updateControls();
        static juce::ThreadPool workers(2);
        workers.addJob([w,s=original] {
            try {
                if(w->rendering) {
                    w->l=sg::melodya::render(s->ch[0],s->sampleRate,w->notes);
                    w->r=sg::melodya::render(s->ch[1],s->sampleRate,w->notes);
                } else w->notes=sg::melodya::progressive(s->ch[0],s->ch[1],s->sampleRate,
                    [&](const Score& partial,double fraction) {
                        Score snapshot=partial;
                        std::lock_guard<std::mutex> lock(w->guard);
                        w->preview.swap(snapshot);
                        w->fraction=fraction;
                    },[&]{return w->cancel.load();});
            } catch(...) {w->failed=true;}
            w->done.store(true);
        });
    }
    void updateControls() {
        for(auto* b:{&tune,&reset,&apply,&mute}) b->setEnabled(!job && !score.empty());
        mute.setEnabled(!job && selected>=0);
        mute.setButtonText(selected>=0 && score[selected].gain==0?"Restore":"Reduce");
        repaint();
    }
    void timerCallback() override {
        if(!isShowing()) return;
        Source s;
        float pos=-1;
        {const juce::ScopedTryLock lock(proc.patchLock); if(!lock.isLocked()) return;
         if(auto* sm=sampler()) {s=sm->transcriptionSource();pos=sm->uiPlayhead();}}
        if(pos!=head){head=pos;repaint();}
        if(s!=current) {
            if(job) job->cancel.store(true);
            progress=offset=0; zoom=1;
            original=current=s; score.clear(); selected=-1; job.reset(); status.clear();
            if(s && s->length()>0 && s->sampleRate>0) {
                if(!sg::melodya::validLength(s->length(),s->sampleRate)) status="Use audio up to 10 minutes (8–384 kHz)";
                else run(false);
            }
            updateControls();
        }
        if(!job || !job->done.load()) {
            if(job && !job->rendering) {
                std::unique_lock<std::mutex> lock(job->guard,std::try_to_lock);
                if(lock && job->fraction>progress) {
                    score.swap(job->preview);
                    progress=job->fraction;
                    lock.unlock();
                    describe();
                }
            }
            return;
        }
        auto w=std::move(job);
        if(w->failed) { if(!w->rendering) score.clear(); status="Processing failed"; }
        else if(w->rendering) {
            proc.pushUndo("MELODYA edit");
            const juce::ScopedLock lock(proc.patchLock);
            if(auto* sm=sampler(); sm && sm->transcriptionSource()==s) {
                sm->setSample(std::move(w->l),std::move(w->r),original->sampleRate,original->name);
                sm->setMetaTempo(original->metaTempo);
                current=sm->transcriptionSource();
                ++proc.patchVersion;
                status="Applied";
            }
        } else {
            score=std::move(w->notes);
            progress=1;
            describe();
        }
        updateControls();
    }
    float row() const {return std::max(1.f,(getHeight()-94.f)/rows);}
    float scale() const {return float(zoom)*(getWidth()-53.f)*original->sampleRate/original->length();}
    juce::Rectangle<float> box(const sg::melodya::Event& e) const {
        return {52.f+float(e.note.start)*scale()-float(offset*zoom*(getWidth()-53)),42.f+float(topKey-e.note.pitch-e.shift)*row(),
                std::max(2.f,float(e.note.end-e.note.start)*scale()-1),std::max(2.f,row()-1)};
    }
public:
    ~MelodyaEditor() override { if(job) job->cancel.store(true); }
    MelodyaEditor(SpectraGridProcessor& p,int node):proc(p),id(node) {
        for(auto* b:{&tune,&reset,&apply,&mute}) addAndMakeVisible(b);
        apply.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff196d64));
        apply.onClick=[this]{run(true);};
        tune.onClick=[this]{
            for(auto& e:score) if(selected<0 || &e==&score[selected]) e.shift=std::round(e.shift)-e.cents/100;
            status="Pending"; repaint();
        };
        reset.onClick=[this]{for(auto& e:score){e.shift=0;e.gain=1;} status="Pending";updateControls();};
        mute.onClick=[this]{if(selected>=0){auto& e=score[selected];e.gain=1-e.gain;status="Pending";updateControls();}};
        mute.setTooltip("Reduce isolated harmonics. Shared partials and noise remain.");
        tune.setTooltip("Correct local tuning for the selection or all notes");
        reset.setTooltip("Reset edits to the opening audio, then Apply");
        apply.setTooltip("Render edits for playback and export");
        updateControls();startTimerHz(30);
    }
    void resized() override {
        auto r=getLocalBounds().reduced(5).removeFromTop(30);
        int width=std::min(104,r.getWidth()/6);
        for(auto* b:{&apply,&reset,&mute,&tune}) b->setBounds(r.removeFromRight(width).reduced(2,0));
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff11151d));g.setFont(uiFont(13.f,true));g.setColour(col::accent);
        g.drawFittedText(status,10,4,std::max(1,getWidth()-std::min(104,(getWidth()-10)/6)*4-22),32,juce::Justification::centredLeft,1);
        if(!original || !original->length() || getWidth()<60 || getHeight()<100) {
            g.drawText("Drop audio here",getLocalBounds(),juce::Justification::centred);return;
        }
        for(int i=0;i<rows;++i) {
            int key=topKey-i; float y=42+i*row();
            bool black=(0x54a>>( (key%12+12)%12 ))&1;
            g.setColour(juce::Colour(black?0xff171c27:0xff202734));g.fillRect(0.f,y,float(getWidth()),row()-.5f);
            if(key%12==0 && key>=0 && key<=127) {
                g.setColour(juce::Colours::white);
                g.drawText(juce::MidiMessage::getMidiNoteName(key,true,true,4),2,int(y),46,16,juce::Justification::centred);
            }
        }
        g.saveState();
        g.reduceClipRegion(52,41,getWidth()-53,getHeight()-92);
        for(int i=0;i<int(score.size());++i) {
            auto& e=score[i];auto b=box(e);
            if(b.getRight()<52 || b.getX()>getWidth()) continue;
            auto colour=i==selected?juce::Colour(0xffffcc69):e.poly?juce::Colour(0xffac9bf4):col::accent;
            g.setColour(colour.withAlpha(e.gain==0?.23f:.9f));
            g.fillRoundedRectangle(b,std::min(4.f,b.getHeight()/3));
            if(b.getWidth()>40 && b.getHeight()>12) {
                g.setColour(juce::Colour(0xff101621));
                g.drawFittedText(juce::MidiMessage::getMidiNoteName(e.note.pitch+int(std::round(e.shift)),true,true,4),b.toNearestInt(),juce::Justification::centred,1);
            }
        }
        g.setColour(col::accent);
        if(head>=0) {
            g.setColour(juce::Colours::white);
            g.drawVerticalLine(52+int((head-offset)*zoom*(getWidth()-53)),42.f,float(getHeight()-52));
        }
        g.restoreState();
        g.setColour(col::accent);
        g.fillRect(52.f,37.f,float(progress*(getWidth()-53)),2.f);
        if(zoom>1) {
            g.setColour(col::accent.withAlpha(.18f));
            g.fillRect(float(52+offset*(getWidth()-53)),float(getHeight()-50),float((getWidth()-53)/zoom),48.f);
            g.setColour(col::accent);
        }
        auto& x=original->ch[0];
        for(int i=52;i<getWidth()-1;++i) {
            float peak=0;
            for(int j=0;j<12;++j) peak=std::max(peak,std::abs(x[std::min(int(x.size())-1,int((i-52+j/12.f)*x.size()/(getWidth()-53.f)))]));
            g.drawVerticalLine(i,getHeight()-26-peak*21,getHeight()-25+peak*21);
        }
    }
    void mouseWheelMove(const juce::MouseEvent& m,const juce::MouseWheelDetails& wheel) override {
        if(!original || getWidth()<60) return;
        double u=std::clamp((m.x-52.)/(getWidth()-53.),0.,1.);
        double anchor=offset+u/zoom;
        zoom=std::clamp(zoom*std::exp(2.*wheel.deltaY),1.,512.);
        offset=std::clamp(anchor-u/zoom,0.,1.-1./zoom);
        repaint();
    }
    void mouseDown(const juce::MouseEvent& m) override {
        if(m.y>=getHeight()-50 && getWidth()>60){
            offset=std::clamp((m.x-52.)/(getWidth()-53.)-.5/zoom,0.,1.-1./zoom);
            repaint();return;
        }
        if(m.x<52)return;
        if(job)return;
        selected=-1;
        for(int i=int(score.size())-1;i>=0;--i) if(box(score[i]).contains(m.position)){selected=i;initial=score[i].shift;break;}
        updateControls();
    }
    void mouseDrag(const juce::MouseEvent& m) override {
        if(m.getMouseDownY()>=getHeight()-50 || m.getMouseDownX()<52 || job || selected<0)return;
        auto& e=score[selected];
        double d=initial-m.getDistanceFromDragStartY()/row()*(m.mods.isShiftDown()?.1:1.);
        e.shift=std::clamp(m.mods.isShiftDown()?d:std::round(d),std::max(-24.,double(topKey-rows+1-e.note.pitch)),std::min(24.,double(topKey-e.note.pitch)));
        status=juce::String(e.shift*100,1)+" ct   /   Apply"; repaint();
    }
};
}
