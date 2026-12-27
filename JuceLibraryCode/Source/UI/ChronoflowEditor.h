#pragma once
#include "Theme.h"
#include "../Core/SGChronoflow.h"
#include "../Plugin/PluginProcessor.h"
namespace sgui {
class ChronoflowEditor final : public juce::Component, private juce::Timer {
public:
    explicit ChronoflowEditor(SpectraGridProcessor& p):proc(p) { startTimerHz(20); }
    std::function<void()> onClose;
    bool open(int id) { const juce::ScopedLock sl(proc.patchLock); auto* n=proc.patch.find(id); first=0; node=n?std::dynamic_pointer_cast<sg::ChronoflowNode>(n->node):nullptr; return node!=nullptr; }
    void paint(juce::Graphics& g) override {
        ScopedTextScale scale(textZoom); g.fillAll(col::bg); if(!node)return;
        g.setColour(col::text);g.setFont(uiFont(23,true));g.drawText("CHRONOFLOW",12,4,getWidth()-110,42,juce::Justification::centredLeft);
        g.setFont(uiFont(13));g.drawText("Close",getWidth()-85,4,75,42,juce::Justification::centred);
        g.setColour(col::textDim);g.drawText("Lane name: FX | Steps / direction below | Drag: intensity | Shift-drag: probability | Wheel: scroll | Ctrl-wheel: scale",12,48,getWidth()-24,28,juce::Justification::centredLeft);
        auto a=area(); int visible=visibleRows();
        g.setFont(uiFont(12));g.setColour(col::text);g.drawText("+ Add lane",12,getHeight()-46,130,38,juce::Justification::centred);g.drawText("Clear",150,getHeight()-46,90,38,juce::Justification::centred);g.drawText("Generate rhythm",245,getHeight()-46,150,38,juce::Justification::centred);
        for(int l=first;l<node->laneCount()&&l<first+visible;++l){float y=a.getY()+(l-first)*rowHeight();int count=node->laneSteps(l);float w=a.getWidth()/count,h=rowHeight();g.setColour(col::text);g.setFont(uiFont(13,true));g.drawText(node->laneProcessor(l)?juce::String(node->laneProcessor(l)->node->spec.name):juce::String(sg::ChronoflowNode::laneName(l)),4,(int)y,(int)a.getX()-8,(int)(h*.5f),juce::Justification::centredLeft);g.setFont(uiFont(11));static const char* dirs[]={"Forward","Reverse","Ping-Pong","Random"};g.drawText(juce::String(count)+" steps  |  "+dirs[node->direction(l)],4,(int)(y+h*.5f),(int)a.getX()-8,(int)(h*.5f),juce::Justification::centredLeft);
            for(int k=0;k<count;++k){auto r=juce::Rectangle<float>(a.getX()+k*w,y,w,h).reduced(1);auto c=node->pattern()[l].cells[k];auto hue=juce::Colour::fromHSV(std::fmod(.48f+l*.065f,1.f),.65f,.85f,1.0f);g.setColour(hue.withAlpha(.12f));g.fillRoundedRectangle(r,4);g.setColour(hue.withAlpha(.25f+.75f*c.probability));g.fillRoundedRectangle(r.withTop(r.getBottom()-r.getHeight()*c.amount),3);if(k==node->playhead(l)){g.setColour(col::text);g.drawRoundedRectangle(r,4,1.5f);}if(w>26&&c.amount>0){g.setColour(col::text);g.setFont(uiFont(10));g.drawText(juce::String((int)std::round(c.probability*100))+"%",r.toNearestInt(),juce::Justification::centred);}}
        }
    }
    void mouseDown(const juce::MouseEvent& e) override {if(!node)return;if(e.y<46&&e.x>getWidth()-90){if(onClose)onClose();return;}if(e.y>getHeight()-46){if(e.x<145){proc.pushUndo("Chronoflow add lane");node->addLane();first=std::max(0,node->laneCount()-visibleRows());}else if(e.x<400){proc.pushUndo("Chronoflow pattern");auto p=node->pattern();for(int l=0;l<(int)p.size();++l)for(int k=0;k<(int)p[l].cells.size();++k)p[l].cells[k]={e.x>=245&&(k+l)%4==3?.85f:0.f,1.f};node->setPattern(std::move(p));}repaint();return;}auto a=area();int l=first+(int)((e.y-a.getY())/rowHeight());if(e.y<a.getY()||e.y>=a.getY()+visibleRows()*rowHeight()||l>=node->laneCount())return;if(e.x<a.getX()){if(std::fmod(e.y-a.getY(),rowHeight())<rowHeight()*.5f)laneMenu(l);else settings(l);return;}if(a.contains(e.position)){proc.pushUndo("Chronoflow step");edit(e);}}
    void mouseDrag(const juce::MouseEvent& e) override {edit(e);}
    void mouseWheelMove(const juce::MouseEvent& e,const juce::MouseWheelDetails& d) override {if(e.mods.isCtrlDown())textZoom=juce::jlimit(.75f,2.f,textZoom*(d.deltaY>0?1.1f:1/1.1f));else first+=d.deltaY>0?-1:1;clampScroll();repaint();}
private:
    void laneMenu(int lane){
        juce::PopupMenu menu;menu.addItem(1,"Built-in effect");
        std::vector<std::string> ids;juce::PopupMenu library;
        for(auto& t:sg::Registry::get().all())if(sg::ChronoflowNode::compatible(t->spec)){ids.push_back(t->spec.id);library.addItem(100+(int)ids.size()-1,juce::String(sg::categoryName(t->spec.cat))+" / "+juce::String(t->spec.name));}
        menu.addSubMenu("Open Grid library",library);
        if(auto r=node->laneProcessor(lane)){juce::PopupMenu params;for(int j=0;j<r->node->numParams();++j){auto& p=r->node->spec.params[j];params.addItem(10000+j,juce::String(p.name)+" : "+juce::String(r->node->p(j),3));}menu.addSubMenu("Parameters",params);}
        auto target=node;juce::Component::SafePointer<ChronoflowEditor> self(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),[self,target,lane,ids](int result){if(!self||self->node!=target||result==0)return;if(result>=10000){self->parameterMenu(lane,result-10000);return;}self->proc.pushUndo("Chronoflow lane");if(result==1)target->selectProcessor(lane,{});else if(result>=100&&result-100<(int)ids.size())target->selectProcessor(lane,ids[result-100]);self->repaint();});
    }
    void parameterMenu(int lane,int index){auto r=node->laneProcessor(lane);if(!r||index<0||index>=r->node->numParams())return;auto& p=r->node->spec.params[index];juce::PopupMenu menu;int count=p.isChoice()?(int)p.choices.size():21;for(int k=0;k<count;++k){float v=p.fromNorm((float)k/std::max(1,count-1));menu.addItem(k+1,p.isChoice()?juce::String(p.choices[k]):juce::String(v,3)+" "+juce::String(p.unit));}juce::Component::SafePointer<ChronoflowEditor> self(this);menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),[self,r,lane,index,count](int k){if(!self||!self->node||self->node->laneProcessor(lane)!=r||k<=0)return;self->proc.pushUndo("Chronoflow parameter");r->node->setParam(index,r->node->spec.params[index].fromNorm((float)(k-1)/std::max(1,count-1)));self->repaint();});}
    void timerCallback() override {if(isShowing()){clampScroll();repaint();}}
    float rowHeight() const {return 48*textZoom;}
    int visibleRows() const {return std::max(1,(int)(area().getHeight()/rowHeight()));}
    void clampScroll(){if(node)first=juce::jlimit(0,std::max(0,node->laneCount()-visibleRows()),first);}
    void settings(int lane){juce::PopupMenu menu, lengths, dirs;for(int k=1;k<=128;++k)lengths.addItem(k,juce::String(k),true,k==node->laneSteps(lane));static const char* names[]={"Forward","Reverse","Ping-Pong","Random"};for(int k=0;k<4;++k)dirs.addItem(200+k,names[k],true,k==node->direction(lane));menu.addSubMenu("Steps",lengths);menu.addSubMenu("Direction",dirs);auto target=node;juce::Component::SafePointer<ChronoflowEditor> self(this);menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),[self,target,lane](int k){if(!self||self->node!=target||!k||lane>=target->laneCount())return;self->proc.pushUndo("Chronoflow lane settings");if(k<=128)target->setSteps(lane,k);else if(k>=200&&k<204)target->setDirection(lane,k-200);self->repaint();});}
    juce::Rectangle<float> area() const {return getLocalBounds().toFloat().withTrimmedTop(84).withTrimmedBottom(54).withTrimmedLeft(170*textZoom).withTrimmedRight(12);}
    void edit(const juce::MouseEvent& e){if(!node)return;auto a=area();if(!a.contains(e.position)||a.isEmpty())return;float y=(e.position.y-a.getY())/rowHeight();int l=first+(int)y;if((int)y>=visibleRows()||l>=node->laneCount())return;int n=node->laneSteps(l);int k=juce::jlimit(0,n-1,(int)((e.position.x-a.getX())/a.getWidth()*n));auto c=node->pattern()[l].cells[k];float v=juce::jlimit(0.f,1.f,1-(y-std::floor(y)));if(e.mods.isRightButtonDown())c.amount=0;else if(e.mods.isShiftDown())c.probability=v;else c.amount=v;node->setCell(l,k,c);repaint();}
    SpectraGridProcessor& proc;std::shared_ptr<sg::ChronoflowNode> node;float textZoom=1;int first=0;
};
}
