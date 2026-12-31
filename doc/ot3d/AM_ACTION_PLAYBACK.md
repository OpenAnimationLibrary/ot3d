# Playing part of an A:M Action

Right-click a model cell with an attached muscle Action in the top Xsheet
or Timeline. Choose **Action > Playback Settings...**. The same command
is available in the Viewer. Each column keeps its own settings in the
scene. Undo and Redo restore them together.

## Fit a repeated movement to the scene

In a 24 fps scene, expose a model through frame 26. Attach a one-second
Action at frame 1. Use **Set Start to This Frame** to reposition it if
needed.

1. Set **Crop in** to 0.25 seconds. Clear **Follow Action end** and set
   **Crop out** to 0.75 seconds.
2. Set **Scene span (frames)** to 24 and **Repeat** to 2. The span is
   the distance between the first and last frames. Each cycle takes 12
   frame intervals. Changing the span leaves the model exposures in place.
3. Clear **Hold last frame** and click **OK**. Scrub the following frames.

| Scene frame | Source time | Result |
| --- | --- | --- |
| 1 | 0.25 s | First cycle begins |
| 7 | 0.50 s | First midpoint |
| 13 | 0.25 s | Second cycle begins |
| 19 | 0.50 s | Second midpoint |
| 25 | 0.75 s | Final endpoint |
| 26 | — | The muscle Action stops contributing |

With **Hold last frame** enabled, frame 26 keeps the final muscle pose.
Bones, Plastic and sculpt animation can continue independently. An empty
cell stays empty.

## Timing and editing

**Restore Defaults** selects the entire source, a single pass, the cropped
duration and a final hold. Setting **Scene span** to zero uses the cropped
duration in seconds at the current scene frame rate. Repeats divide the
same range. An explicit span keeps its frame count when the scene FPS changes.
The summary shows the scene range and cycle length. Timing is linear.

The Control Point Editor writes to the sampled source time within a cycle,
so a key change affects every repetition. A held tail on a retimed Action
is read-only in the Viewer. Restore Defaults to extend the Action with new
keys beyond its original end. The Function Editor always shows the original
source keys once, measured from the column's start at the scene FPS.
**Save Action** exports the full source. Cropping leaves every key intact.
Reset or shorten a crop before reloading a shorter external file.

These controls implement per-column playback of compact muscle Actions
using the crop, choreography range, repeat and hold concepts in the
*Animation:Master Technical Reference*, pp. 125–126. They support whole
cycles and linear ease. Importing choreography playback settings and
custom ease curves remains future work.
