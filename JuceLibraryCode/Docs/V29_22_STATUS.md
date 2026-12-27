# Open Grid V29.22: groove-aware automatic warp markers

## What changed
- **The Groove button from V29.21 is removed.** Groove detection is now automatic: it runs with the sample's warp/BPM analysis.
- **Auto warp markers now sit on the loop's own rhythmic grid** instead of a fixed straight 1/16 grid. This covers both the markers placed on analysis and the Auto Warp button.
  - Before, swung, triplet and dotted hits were pulled onto straight 16ths (the groove was flattened), or dropped.
  - Now every hit goes to the simplest place that explains it:
    - beat;
    - swung 8th;
    - swung 16th;
    - 8th triplet;
    - 16th triplet;
    - 32nd.
  - Each place has its own tolerance, and simpler places are preferred. One marker per grid place; density works as before.
- **The detected groove is shown under the BPM badge**, for example "8th swing 62%", "dotted 8ths", "8th triplets", "16th triplets", "straight 8ths + 32nds" or "straight 8ths + dotted".

## Detector additions (Source/Core/SGGroove.h)
- **Triplets:** 8th triplets (1/3, 2/3) and 16th triplets (1/6 …). A "66 % swing" that also uses 1/3 is a triplet figure.
- **32nds:** odd 1/8-beat places, for example rolls and fills.
- **Dotted:**
  - 3:1 pairs (dotted 8th + 16th = 75 % swing). These are no longer mistaken for straight 16ths: the 1/4 and 1/2 places stay empty.
  - Dotted-quarter / dotted-8th / dotted-16th gaps between accented hits, for example 3-3-2.
- **Robustness:**
  - weak re-triggers (decay ringing) don't define the rhythm;
  - the swing fit ignores hits far from the 8th/16th grid, so triplets and 32nds don't bias it.

## Tests (Tools/sg_test_groove.cpp): ALL OK
- **Earlier swing tests:** unchanged (50 / 62 / 66.5 / 50 / 59.5 %).
- **8th triplets:** labelled "8th triplets". All 48 hits get a grid place; markers move at most 1 ms.
- **16th triplets:** labelled "16th triplets". 96 of 96 hits placed; markers move 0 ms.
- **8ths with 32nd rolls:** labelled "straight 8ths + 32nds". 44 of 44 hits placed; markers move 0 ms (before: 15 ms).
- **Dotted 8th + 16th:** labelled "dotted 8ths" (75 %).
- **3-3-2 dotted quarters:** labelled "+ dotted".

## Not compiled here
The marker placement and badge text are UI code (ModuleEditors.cpp).
