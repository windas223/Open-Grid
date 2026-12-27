"""Portable arithmetic checks of toolbar budgets. Full JUCE runs remain necessary."""
from pathlib import Path
import re
ui = Path(__file__).resolve().parents[1]/'Source/UI'
def threshold(name, variable):
    file = name+'Editor'+('.inc' if name=='Matrix10' else '.cpp')
    source = (ui/file).read_text()
    return int(re.search(r'if \('+variable+r'\.getWidth\(\) < (\d+)\)',source)[1])
matrix = threshold('Matrix10','t')
res = threshold('Resonator','t')
wave = threshold('Wavetable','top')
for w in range(900,1921):
    free = w-20-76-8-124-64-82
    assert (w-20 if free<matrix else free-180)>=104+10+64+64+60+80+60
    h=600-20-40-(38 if free<matrix else 0)-6-92-8
    ow=w-20-min(int((w-20)*.46),h+70)-8
    inner=ow-int(ow*.42)-8-20
    assert inner//6>4 and inner//5>4 and (inner-inner//3)//4>4
    assert (int(h*.56)-20-58-4)//3 >= 38
    free=w-24-80-8-120-6-80
    assert (w-24 if free<res else free-150)>=96+6+82+70+12+118+5+68+6+256
    free=w-16-170-62-8-120-8-80-8-86-10-104-4
    assert (w-16 if free<wave else free)>=100+4+230+10+170
    free=w-32-4*78-10-62-70-6-36-58-58-10-30-30-40-10
    assert free>=0 and ((w-32 if free<710 else free)-326)//6>=64
    for scale in (1,1.5,2):
        # Shared fullscreen overlay: largest toolbar (sampler), including text scaling.
        widths=[138,84,92,78,46,132,190,56,56,106,106,122,105,130]
        row=max(34,round(30*scale))
        x=0; rows=1
        for natural in widths:
            item=min(w-28,round(natural*scale*.9))
            if x and x+item>w-28: x=0; rows+=1
            assert item>4 and x+item<=w-28
            x+=item
        top=10+row+4+rows*row+6
        assert top<=600-30-100, (w,scale,top)
        widths=[100,76,62,70,116,108,96,78,106,106,120,168,174,96,150,78,174]
        row=max(32,round(31*scale)); x=0; rows=1
        for natural in widths:
            item=min(w-16,round(natural*scale*.9))
            if x and x+item>w-16: x=0;rows+=1
            assert item>4 and x+item<=w-16
            x+=item
        assert max(46,row)+rows*row+8<=600-145,(w,scale,rows)
print('Toolbar budgets PASS, 900..1920 px, 600 px minimum height')
