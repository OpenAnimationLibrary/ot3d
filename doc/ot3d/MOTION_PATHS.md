# Motion paths with depth

## Try a floor path

1. Draw a single S curve on a vector level. Make the curve tall enough to see a change in depth.
2. In the Stage Schematic, right-click the vector column at that frame and choose **Create Motion Path from Vector...**. If the drawing contains several strokes, choose the stroke number in drawing order, starting at 1.
3. Choose **Floor (XZ)** and set **Start Z** to 0 cm. Check **End Z**, then accept. The new path is independent of the drawing.
4. Connect the motion path port of a model, drawing, pegbar or camera to the new path. Select the follower. In **Animate > Position**, key **Position** at 0% on frame 1 and 100% on frame 49.
5. Scrub in the 3D Viewer and try the top and side views. In the default camera view the object grows as it approaches the camera. Use **Position** when an end-on path is too short on screen to drag.

For a path you already have, right-click its node and choose **3D Motion Path...**. You can also paste one vector stroke into a linked motion path with the Selection Tool. Selecting the path shows its editable, flat stroke. Selecting the follower shows the projected trajectory.

## Choose a plane

| Preset | Rotation | Result relative to the first point |
| --- | --- | --- |
| Front (XY) | X 0°, Y 0° | The entire curve stays at Start Z. |
| Floor (XZ) | X +90°, Y 0° | Drawing up moves toward the default camera. |
| Side (YZ) | X 0°, Y −90° | Drawing right moves toward the default camera. |

For a slope, enter intermediate angles. Rotation is about the first point, X followed by Y. Tilt preserves arc length, so the same Position keys and speed curve work at every angle. The existing autorotate switch follows the tangent in XY. An exactly end-on tangent leaves the keyed roll unchanged.

**Start Z** belongs to the path. **Z Offset** belongs to the follower and can be animated. For example, two followers at the same percentage with offsets of 0 cm and 5 cm travel 5 cm apart along their shared parent's Z axis. Changing the path affects every connected object. Stacking order (SO) remains independent.

## Read and enter depth

In **Animate > Position**, choose **Fields**, **Stage units** or **cm** next to Z. The choice also applies to the parenthesized No Scale Z value. OT3D remembers the choice. Switching units leaves the keys and expressions intact.

- **Fields** keeps the original camera-width-dependent display and is the default.
- **Stage units** shows the signed stored value. The default camera eye is 1000 stage units in front of the table.
- **cm** shows signed distance at the same scale as the drawing. One inch is 2.54 cm.

Positive Z moves a drawing toward the default camera. Positive camera Z moves the camera farther from the table. No Scale Z sets the reference depth for perspective sizing.

## What is saved

Creating a path captures one vector stroke at the current frame, including its placement relative to the Table. Transforming or redrawing the source later leaves the path alone. Use a Table-parented follower with zero offsets to reproduce that placement. A different parent transforms the path in its own space.

The path has one fixed plane. Edit its original XY curve to change the route, or key a follower's Z Offset for additional depth changes. Each follower can use its own timing. An arbitrary Z value per control point and a live link to the source drawing are outside this version.

Scene files store the plane as optional stroke attributes. Flat paths retain their original file layout. A spatial `.mpath` file adds a plane header before the control points and requires a reader that supports this extension. To export to a legacy reader, set **Front (XY)** and **Start Z** to zero, save the motion path, then undo the change.
