## Highlights

### D1 output: your selected active area, with no black at the sides

The `D1 720x576` / `D1 720x486` output sizes in tbc-analyse, and `tbc-video-export --d1`, now take the width of the picture from the active area of the capture: the box you see and adjust in tbc-analyse. That area is resampled to 720 pixels and nothing is added at the sides. What the box shows is what the export holds.

v3.3.3 decoded the fixed 53.33 µs of each line that Rec.601 samples instead. That is wider than the active area of a capture (946 samples against 922 for PAL), so a D1 export had a black bar at each side and did not match the selection.

| v3.3.3 | v3.3.4 |
| --- | --- |
| ![The test pattern in a v3.3.3 D1 export: a black bar at the left and right edges](d1-before.jpg) | ![The same frame in a v3.3.4 D1 export: the picture fills the 720 pixels](d1-after.jpg) |

* The picture is slightly wider than strict Rec.601 geometry: about 2.6 % for a PAL capture with the default active area, and about 0.5 % for an NTSC one.
* Top and bottom are as in v3.3.3. D1 holds all 576 or 486 lines and is never resampled vertically. A reframe keeps its lines in place, and the lines it leaves out are black.
* 525-line D1 stays bottom field first with a pixel aspect ratio of 10/11.
* A capture whose metadata has no active area is decoded with the Rec.601 window, as in v3.3.3.
