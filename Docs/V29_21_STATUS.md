# Open Grid V29.21: swing / groove detector (Sampler)

## Detector (Source/Core/SGGroove.h)
It runs automatically with the warp/BPM analysis. The result is in WarpInfo::groove.
1. **Reference grid:** an even grid, from a least-squares line through the tracked beats. The beat tracker can snap single beats onto swung hits, which would hide the swing. The grid is then re-centred on the played on-beats.
2. **Fit:** every onset's position within its beat is fitted to two models:
   - 8th swing: {0, s}
   - 16th swing: {0, s/2, ½, ½ + s/2}
   - s runs from 50 to 80 % (66.7 % = triplet). The fit is strength-weighted and robust.
   - 16ths are chosen only if they explain the hits clearly better.
3. **Output:**
   - subdivision, swing %, confidence;
   - a groove template: the median timing offset of every 16th slot in the bar (laid-back snare, pushed hats, …).

## Applying it (SamplerNode::applyGroove, "Groove" button in the sampler editor)
- **Straighten swing:** keeps each hit's own micro-timing.
- **Quantize to a straight grid:** also removes the micro-timing.
- **Set swing to:** 54 / 58 / 62 / 66 / 70 / 75 %.
- **Remove groove markers.**
- Each option writes warp markers on every matched hit. Unmoved hits become anchors, so only the swung notes move. The stretch engine re-times them without changing pitch, and Warp is turned on if it was off.
- The menu header shows the detected swing and the feel (which 16ths are early or late).

## Tests (Tools/sg_test_groove.cpp): ALL OK
Synthetic drum loops at 100 BPM:

| Loop | Detected |
|---|---|
| straight 8ths | 50.0 % |
| 62 % swung 8ths | 62.0 % |
| triplet swing (66.7 %) | 66.5 % |
| straight 16ths | 16th, 50.0 % |
| 60 % swung 16ths | 59.5 % |

- The 60 % swung 16ths were found as 8ths at 200 BPM: the BPM detector took double tempo, which describes the same groove.
- A snare laid back by 0.2 16th shows as +0.20 in its slot (+0.37 on the double-tempo grid).
- A triplet-swung loop was straightened, rendered and analysed again: it now measures 50.5 %.

## Notes
- The Groove button is UI code and is not compiled here.
- The editor metronome clicks beats only, which swing doesn't move, so it stays in sync. It does not click swung off-beats.
