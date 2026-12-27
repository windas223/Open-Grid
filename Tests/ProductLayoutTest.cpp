#include "../Source/UI/ProductLayout.h"
#include <cassert>
#include <iostream>

using namespace sgui::productlayout;

int main()
{
    // Typical older panel: the last module extends beyond the saved design.
    Extent e(960,560);
    e.include(16,16,650,320);
    e.include(960,24,300,440);
    e.include(12,512,936,104);
    assert(e.width()==1276 && e.height()==632);

    // Independent of widget order, including negative positions and multiple pages.
    Extent a(960,560), b(960,560);
    a.include(-24,-8,100,100);
    a.include(1150,600,300,220);
    b.include(1150,600,300,220);
    b.include(-24,-8,100,100);
    assert(a.width()==b.width() && a.height()==b.height());
    assert(a.left==-40 && a.top==-24 && a.right==1466 && a.bottom==836);

    // Exact-fit designs do not grow or gain unnecessary padding.
    Extent k(960,560);
    k.include(0,0,960,560);
    assert(k.width()==960 && k.height()==560);

    const auto product=designSize(e.width(),e.height(),1,true);
    assert(product.w==1276 && product.h==736);
    assert(designSize(960,560,2,true).h==696);
    assert(designSize(500,400,1,false).w==560);
    assert(designSize(500,400,1,false).h==504);
    assert(masterKnobSize>=56 && masterKnobSize<=instrumentHeaderHeight-8);

    for(auto display : {Size{900,650},Size{1920,1080},Size{2560,1440},Size{3840,2160}})
    {
        auto initial=fitScale(product,display,1.);
        auto px=scaledSize(product,initial);
        assert(px.w<=display.w && px.h<=display.h);
        assert(initial>0 && initial<=1.0);
    }

    // Hosts can impose either a narrower or shorter editor.
    for(auto window : {Size{560,850}, Size{1600,450},Size{2400,1600},Size{100,100}})
    {
        auto f=fitScale(product,window);
        auto used=scaledSize(product,f);
        assert(used.w<=window.w && used.h<=window.h);
        assert(f>0);
        const auto x=(window.w-product.w*f)*.5;
        const auto y=(window.h-product.h*f)*.5;
        assert(x>=-1e-8 && y>=-1e-8);
        assert(x+product.w*f<=window.w+1e-8);
        assert(y+product.h*f<=window.h+1e-8);
    }

    // Very large panels still fit instead of forcing a clipping scale of 0.1.
    const auto huge=designSize(18000,12000,3,true);
    assert(fitScale(huge,{900,600},1.)<.1);
    auto shrunk=scaledSize(huge,fitScale(huge,{900,600},1.));
    assert(shrunk.w<=900 && shrunk.h<=600);
    assert(canRestoreProductState(true,true));
    assert(!canRestoreProductState(true,false));
    assert(canRestoreProductState(false,true));
    assert(canRestoreProductState(false,false));

    // Reproduce the ADSHR card at the right of a saved 960 px canvas.
    Extent ads(960,560);
    ads.include(12,12,620,340);
    ads.include(650,12,244,300);
    ads.include(900,12,248,300);
    ads.include(12,456,936,104);
    assert(ads.right>=1148 && ads.bottom>=560);
    auto full=designSize(ads.width(),ads.height(),1,true);
    auto ratio=fitScale(full,{960,560},1.0);
    assert(1148*ratio<=960 && full.h*ratio<=560);
    assert(clampMasterDb(6.0f)==0.0f);
    assert(clampMasterDb(0.0f)==0.0f);
    assert(clampMasterDb(-23.5f)==-23.5f);
    assert(clampMasterDb(-99.0f)==-60.0f);
    assert(clampMasterDb(NAN)==-60.0f);
    assert(clampMasterDb(INFINITY)==-60.0f);
    assert(graphHeight(500,100,10)==390);
    assert(graphHeight(300,400,10)==140);
    assert(graphHeight(0,100)==0);
    for (int available=0;available<=1600;++available)
        for (int ideal : {0, 40, 100, 800, 2000})
            for (int percent : {38,50,100})
            {
                auto split=splitGraphPanel(available,ideal,10,percent);
                assert(split.graph>=0 && split.gap>=0 && split.panel>=0);
                assert(split.graph+split.gap+split.panel==available);
                assert(split.panel<=ideal && split.panel<=available*percent/100);
                if (ideal==0) assert(split.gap==0 && split.graph==available);
            }
    assert(fittedPanelHeight(800,66)==66);
    assert(fittedPanelHeight(800,1200)==400);
    std::cout<<"Product geometry tests passed\n";
}
